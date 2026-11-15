// Display list damage (docs/design/browser.md §8). See damage.h for the model.
#include "browser/interactive/damage.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>
#include <numeric>
#include <type_traits>
#include <variant>

#include "canvas.h"
#include "gfx/canvas_ext.h"
#include "paint/property_trees.h"

namespace web::browser {

using paint::DisplayItem;
using paint::DisplayList;

namespace {

constexpr float kSurfaceFraction = 0.25f;  // a plan beyond this share of the surface looks for a scroll blit
constexpr size_t kMaxRects = 6;            // rectangles one update keeps (merged beyond this)
constexpr size_t kMaxItemRects = 256;      // more changed items than this damage their union at once
constexpr int kMargin = 2;                 // device px added around every damaged rectangle (anti-aliasing, glyph overhang)

// --- equality ------------------------------------------------------------------------------------------------------

bool strokeEqual(const gfx::StrokeStyle& a, const gfx::StrokeStyle& b) {
  return a.width == b.width && a.cap == b.cap && a.join == b.join && a.miterLimit == b.miterLimit && a.dash == b.dash &&
         a.dashOffset == b.dashOffset;
}

bool shadowEqual(const gfx::Shadow& a, const gfx::Shadow& b) {
  return a.color == b.color && a.offset == b.offset && a.blurSigma == b.blurSigma && a.spread == b.spread && a.inset == b.inset;
}

bool gradientEqual(const gfx::Gradient& a, const gfx::Gradient& b) {
  if (a.kind != b.kind || a.start != b.start || a.end != b.end || a.radii != b.radii || a.twoCircle != b.twoCircle ||
      a.focal != b.focal || a.focalRadius != b.focalRadius || a.startAngle != b.startAngle || a.repeating != b.repeating ||
      a.space != b.space || a.hue != b.hue || a.premultiplied != b.premultiplied || !(a.transform == b.transform) ||
      a.stops.size() != b.stops.size())
    return false;
  for (size_t i = 0; i < a.stops.size(); ++i)
    if (a.stops[i].offset != b.stops[i].offset || !(a.stops[i].color == b.stops[i].color)) return false;
  return true;
}

bool bitmapsEqual(const RefPtr<gfx::Bitmap>& a, const RefPtr<gfx::Bitmap>& b) {
  if (a.get() == b.get()) return true;
  if (!a || !b || a->width() != b->width() || a->height() != b->height()) return false;
  const size_t bytes = a->bytes().size();
  return bytes <= (size_t{1} << 20) && std::memcmp(a->bytes().data(), b->bytes().data(), bytes) == 0;  // tiles are small; a big bitmap is a new one
}

// Vector images (gradients, SVG) are made again for every paint, so their identity says nothing. What they look like is: a
// small raster of the image drawn into `size` is hashed once per update (the cache is dropped by DisplayListDamage::update).
std::map<std::tuple<const gfx::Image*, int, int, int, int>, uint64_t>& fingerprintCache() {
  static std::map<std::tuple<const gfx::Image*, int, int, int, int>, uint64_t> cache;
  return cache;
}

uint64_t fingerprint(const gfx::Image& image, gfx::Rect src) {
  auto key = std::make_tuple(&image, static_cast<int>(src.x), static_cast<int>(src.y), static_cast<int>(src.width * 16), static_cast<int>(src.height * 16));
  auto& cache = fingerprintCache();
  if (auto it = cache.find(key); it != cache.end()) return it->second;
  constexpr int kSide = 32;
  ::Canvas canvas = ::Canvas::createVirtual(kSide, kSide);
  gfx::ExtCanvas ext(canvas);
  ext.clear(gfx::Color::transparent());
  image.drawSampled(ext, gfx::Rect(0, 0, kSide, kSide), src, gfx::ImageSampling::Bilinear, 0);
  uint64_t hash = 1469598103934665603ull;
  if (RefPtr<gfx::Bitmap> px = ext.readPixels(gfx::IntRect(0, 0, kSide, kSide)))
    for (uint8_t byte : px->bytes()) hash = (hash ^ byte) * 1099511628211ull;
  cache[key] = hash;
  return hash;
}

bool imagesEqual(const RefPtr<const gfx::Image>& a, const RefPtr<const gfx::Image>& b, gfx::Rect src) {
  if (a.get() == b.get()) return true;
  if (!a || !b || a->isBitmap() || b->isBitmap() || a->isAnimated() || b->isAnimated() || src.isEmpty()) return false;
  return fingerprint(*a, src) == fingerprint(*b, src);
}

bool paintEqual(const gfx::Paint& a, const gfx::Paint& b) {
  if (a.kind != b.kind || !(a.color == b.color) || a.repeatX != b.repeatX || a.repeatY != b.repeatY || a.smooth != b.smooth ||
      !(a.imageTransform == b.imageTransform) || !bitmapsEqual(a.image, b.image))
    return false;
  if (a.gradient.get() == b.gradient.get()) return true;
  return a.gradient && b.gradient && gradientEqual(*a.gradient, *b.gradient);
}

bool filtersEqual(const gfx::FilterChain& a, const gfx::FilterChain& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (a[i].kind != b[i].kind || a[i].amount != b[i].amount || a[i].offset != b[i].offset || !(a[i].color == b[i].color) ||
        a[i].edge != b[i].edge || a[i].reference.get() != b[i].reference.get())
      return false;
  return true;
}

bool listsEqualOrSame(const RefPtr<const DisplayList>& a, const RefPtr<const DisplayList>& b) {
  return a.get() == b.get() || displayListsEqual(a.get(), b.get());
}

bool layerParamsEqual(const paint::LayerParams& a, const paint::LayerParams& b) {
  if (a.opacity != b.opacity || a.blend != b.blend || a.isolate != b.isolate || !filtersEqual(a.filters, b.filters) ||
      !filtersEqual(a.backdropFilters, b.backdropFilters) || a.clipPath != b.clipPath || a.clipRule != b.clipRule ||
      a.mask.get() != b.mask.get() || !(a.maskRect == b.maskRect) || a.luminanceMask != b.luminanceMask ||
      a.maskLayers.size() != b.maskLayers.size() || a.transform3d != b.transform3d || !(a.bounds == b.bounds) ||
      a.keepWhenEmpty != b.keepWhenEmpty || a.reflection.has_value() != b.reflection.has_value())
    return false;
  for (size_t i = 0; i < a.maskLayers.size(); ++i)
    if (a.maskLayers[i].luminance != b.maskLayers[i].luminance || a.maskLayers[i].composite != b.maskLayers[i].composite ||
        !listsEqualOrSame(a.maskLayers[i].list, b.maskLayers[i].list))
      return false;
  if (a.reflection) {
    const paint::Reflection &x = *a.reflection, &y = *b.reflection;
    if (x.direction != y.direction || x.offset != y.offset || !(x.box == y.box) || !listsEqualOrSame(x.maskList, y.maskList)) return false;
  }
  return true;
}

template <typename T>
bool itemEq(const T& a, const T& b) {
  using namespace paint;
  if constexpr (std::is_same_v<T, SaveItem> || std::is_same_v<T, RestoreItem> || std::is_same_v<T, EndLayerItem>) return true;
  else if constexpr (std::is_same_v<T, TransformItem>) return a.transform == b.transform;
  else if constexpr (std::is_same_v<T, ClipRectItem>) return a.rect == b.rect;
  else if constexpr (std::is_same_v<T, ClipRoundedRectItem> || std::is_same_v<T, ClipOutRoundedRectItem>) return a.rect == b.rect;
  else if constexpr (std::is_same_v<T, ClipPathItem>) return a.rule == b.rule && a.path == b.path;
  else if constexpr (std::is_same_v<T, BeginLayerItem>) return layerParamsEqual(a.params, b.params);
  else if constexpr (std::is_same_v<T, FillRectItem>) return a.rect == b.rect && paintEqual(a.paint, b.paint);
  else if constexpr (std::is_same_v<T, FillRoundedRectItem>) return a.rect == b.rect && paintEqual(a.paint, b.paint);
  else if constexpr (std::is_same_v<T, FillPathItem>) return a.rule == b.rule && a.path == b.path && paintEqual(a.paint, b.paint);
  else if constexpr (std::is_same_v<T, StrokePathItem>)
    return a.path == b.path && strokeEqual(a.stroke, b.stroke) && paintEqual(a.paint, b.paint);
  else if constexpr (std::is_same_v<T, DrawBorderItem>) {
    if (!(a.outer == b.outer) || !(a.inner == b.inner)) return false;
    for (size_t i = 0; i < 4; ++i)
      if (!(a.edges[i].color == b.edges[i].color) || a.edges[i].style != b.edges[i].style || a.edges[i].width != b.edges[i].width) return false;
    return true;
  } else if constexpr (std::is_same_v<T, DrawImageItem>)
    // The paint records the timeline time with every image, but only an animated one draws something else at another time.
    return a.dest == b.dest && a.src == b.src && a.sampling == b.sampling && a.opacity == b.opacity &&
           (a.animationTime == b.animationTime || !a.image || !a.image->isAnimated()) &&
           imagesEqual(a.image, b.image, a.src.isEmpty() ? gfx::Rect(0, 0, a.dest.width, a.dest.height) : a.src);
  else if constexpr (std::is_same_v<T, DrawImageTiledItem>)
    return a.tile == b.tile && a.area == b.area && a.spacing == b.spacing && a.sampling == b.sampling &&
           imagesEqual(a.image, b.image, gfx::Rect(0, 0, a.tile.width, a.tile.height));
  else if constexpr (std::is_same_v<T, DrawGlyphsItem>) {
    if (a.glyphs.size() != b.glyphs.size() || a.colorGlyphs != b.colorGlyphs || a.invisible != b.invisible ||
        a.stroke.has_value() != b.stroke.has_value() || !paintEqual(a.paint, b.paint))
      return false;
    if (a.stroke && !strokeEqual(*a.stroke, *b.stroke)) return false;
    for (size_t i = 0; i < a.glyphs.size(); ++i)
      if (a.glyphs[i].glyphId != b.glyphs[i].glyphId || a.glyphs[i].fontId != b.glyphs[i].fontId ||
          !(a.glyphs[i].position == b.glyphs[i].position))
        return false;
    // Without a cache identity the outline is the glyph.
    for (size_t i = 0; i < a.glyphs.size(); ++i)
      if (a.glyphs[i].fontId == 0 && a.glyphs[i].outline != b.glyphs[i].outline &&
          !(a.glyphs[i].outline && b.glyphs[i].outline && *a.glyphs[i].outline == *b.glyphs[i].outline))
        return false;
    return true;
  } else if constexpr (std::is_same_v<T, DrawBoxShadowItem>)
    return a.inset == b.inset && a.box == b.box && a.clipOut == b.clipOut && shadowEqual(a.shadow, b.shadow);
  else if constexpr (std::is_same_v<T, DrawPathShadowItem>) return a.path == b.path && shadowEqual(a.shadow, b.shadow);
  else if constexpr (std::is_same_v<T, DrawChildFrameItem>) return a.clip == b.clip && a.offset == b.offset && listsEqualOrSame(a.list, b.list);
  else if constexpr (std::is_same_v<T, DrawCanvasBitmapItem>) return false;  // a canvas draws into its bitmap in place
  else if constexpr (std::is_same_v<T, DrawCaretItem>) return a.rect == b.rect && a.color == b.color;
  else if constexpr (std::is_same_v<T, DrawFocusRingItem>) return a.rings == b.rings && a.color == b.color && a.width == b.width;
  else return false;
}

// --- rectangles ----------------------------------------------------------------------------------------------------

int64_t areaOf(const gfx::IntRect& r) { return r.isEmpty() ? 0 : static_cast<int64_t>(r.width) * r.height; }

// --- alignment -----------------------------------------------------------------------------------------------------

constexpr size_t kMaxEdits = 400;  // a longer edit script than this damages the whole differing middle instead

// Myers' O(ND) shortest edit script between sequences of `n` and `m` elements ("An O(ND) Difference Algorithm and Its
// Variations", 1986: the greedy forward search, keeping every step's furthest-reaching paths for the backtrack). Marks the
// elements of the first sequence the script deletes and those of the second it inserts; the others pair up equal. A move
// that would leave the edit graph is never taken. False when more than `maxEdits` edits are needed.
template <typename Equal>
bool shortestEditScript(size_t n, size_t m, Equal equal, size_t maxEdits, std::vector<uint8_t>& removed, std::vector<uint8_t>& inserted) {
  removed.assign(n, 0);
  inserted.assign(m, 0);
  const long N = static_cast<long>(n), M = static_cast<long>(m);
  const long limit = std::min<long>(N + M, static_cast<long>(maxEdits));
  const long origin = limit + 1;
  constexpr long kNone = -1;
  std::vector<long> v(static_cast<size_t>(2 * limit + 3), kNone);  // furthest x on each diagonal k = x - y
  v[origin + 1] = 0;
  std::vector<long> ends;      // step d, diagonal k (-d, -d + 2, ..., d) at d (d + 1) / 2 + (k + d) / 2
  std::vector<uint8_t> downs;  // whether that path's last edit was an insertion
  auto at = [](long d, long k) { return static_cast<size_t>(d * (d + 1) / 2 + (k + d) / 2); };
  for (long d = 0; d <= limit; ++d) {
    for (long k = -d; k <= d; k += 2) {
      long x = kNone;
      bool down = true;
      const long above = v[origin + k + 1];  // an insertion keeps x
      if (above != kNone && above - k <= M) x = above;
      const long left = v[origin + k - 1];   // a deletion advances it
      if (left != kNone && left + 1 <= N && left + 1 - k <= M && left + 1 > x) {
        x = left + 1;
        down = false;
      }
      if (x != kNone)
        for (long y = x - k; x < N && y < M && equal(static_cast<size_t>(x), static_cast<size_t>(y)); ++y) ++x;
      v[origin + k] = x;
      ends.push_back(x);
      downs.push_back(down);
      if (x == N && x - k == M) {
        long cx = N, cy = M;
        for (long e = d; e > 0; --e) {
          const long ck = cx - cy;
          const bool wasDown = downs[at(e, ck)];
          const long pk = wasDown ? ck + 1 : ck - 1;
          const long px = ends[at(e - 1, pk)], py = px - pk;
          if (wasDown) inserted[static_cast<size_t>(py)] = 1;
          else removed[static_cast<size_t>(px)] = 1;
          cx = px;
          cy = py;
        }
        return true;
      }
    }
  }
  return false;
}

bool touches(const gfx::IntRect& a, const gfx::IntRect& b) { return a.inflated(1, 1).intersects(b); }

gfx::IntRect toDevice(const gfx::Rect& css, float dsf, const gfx::IntRect& surface) {
  if (css.isEmpty()) return gfx::IntRect();
  gfx::IntRect r = gfx::enclosingIntRect(gfx::Rect(css.x * dsf, css.y * dsf, css.width * dsf, css.height * dsf));
  r.inflate(kMargin, kMargin);
  return r.intersection(surface);
}

}  // namespace

bool displayItemsEqual(const DisplayItem& a, const DisplayItem& b) {
  if (a.index() != b.index()) return false;
  return std::visit([&](const auto& x) { return itemEq(x, std::get<std::decay_t<decltype(x)>>(b)); }, a);
}

bool displayListsEqual(const DisplayList* a, const DisplayList* b) {
  if (a == b) return true;
  if (!a || !b || a->items().size() != b->items().size()) return false;
  for (size_t i = 0; i < a->items().size(); ++i)
    if (!displayItemsEqual(a->items()[i], b->items()[i])) return false;
  return true;
}

std::vector<gfx::IntRect> subtractRect(const gfx::IntRect& a, const gfx::IntRect& b) {
  std::vector<gfx::IntRect> out;
  if (a.isEmpty()) return out;
  if (!a.intersects(b)) return {a};
  gfx::IntRect i = a.intersection(b);
  if (i.y > a.y) out.push_back(gfx::IntRect(a.x, a.y, a.width, i.y - a.y));
  if (i.bottom() < a.bottom()) out.push_back(gfx::IntRect(a.x, i.bottom(), a.width, a.bottom() - i.bottom()));
  if (i.x > a.x) out.push_back(gfx::IntRect(a.x, i.y, i.x - a.x, i.height));
  if (i.right() < a.right()) out.push_back(gfx::IntRect(i.right(), i.y, a.right() - i.right(), i.height));
  return out;
}

void mergeRects(std::vector<gfx::IntRect>& rects, size_t maxCount) {
  rects.erase(std::remove_if(rects.begin(), rects.end(), [](const gfx::IntRect& r) { return r.isEmpty(); }), rects.end());
  // Overlapping or touching rectangles become one when their union covers little else, and one inside another goes; others stay
  // apart even where they overlap (a scroll's exposed strip and a tall fixed sidebar touching it are two rasters, not the
  // whole surface).
  for (bool changed = true; changed;) {
    changed = false;
    for (size_t i = 0; i < rects.size() && !changed; ++i)
      for (size_t j = i + 1; j < rects.size(); ++j) {
        if (!touches(rects[i], rects[j])) continue;
        const gfx::IntRect u = rects[i].unionRect(rects[j]);
        const int64_t covered = areaOf(rects[i]) + areaOf(rects[j]) - areaOf(rects[i].intersection(rects[j]));
        if ((areaOf(u) - covered) * 4 > areaOf(u)) continue;
        rects[i] = u;
        rects.erase(rects.begin() + static_cast<long>(j));
        changed = true;
        break;
      }
  }
  // Too many: join the pair that wastes the least area.
  while (rects.size() > std::max<size_t>(maxCount, 1)) {
    size_t bi = 0, bj = 1;
    int64_t best = -1;
    for (size_t i = 0; i < rects.size(); ++i)
      for (size_t j = i + 1; j < rects.size(); ++j) {
        int64_t waste = areaOf(rects[i].unionRect(rects[j])) - areaOf(rects[i]) - areaOf(rects[j]);
        if (best < 0 || waste < best) best = waste, bi = i, bj = j;
      }
    rects[bi] = rects[bi].unionRect(rects[bj]);
    rects.erase(rects.begin() + static_cast<long>(bj));
    // The wider rectangle may now cover others.
    for (size_t k = rects.size(); k-- > 0;)
      if (k != bi && rects[bi].contains(rects[k])) {
        rects.erase(rects.begin() + static_cast<long>(k));
        if (k < bi) --bi;
      }
  }
}

std::vector<gfx::IntRect> DamageResult::uploads() const {
  std::vector<gfx::IntRect> out;
  if (blit) out.push_back(blit->dest);
  out.insert(out.end(), rects.begin(), rects.end());
  return out;
}

int64_t DamageResult::area() const {
  int64_t total = 0;
  for (const gfx::IntRect& r : rects) total += areaOf(r);
  return total;
}

// --- the walk ------------------------------------------------------------------------------------------------------

// The interpreter of the structural items: after each item the transform and clip a following draw would use. `viewport` is
// the initial clip. Effect layers whose output depends on neighbouring pixels (filters, reflections, 3D) make every draw
// inside them damage the layer's whole extent; the raster must run over all of it.
DisplayListDamage::Walk DisplayListDamage::walk(const DisplayList& list, gfx::Rect viewport, const Override* override_) const {
  Walk w;
  const std::vector<DisplayItem>& items = list.items();
  w.entries.reserve(items.size());
  struct State {
    gfx::AffineTransform ctm;
    gfx::Rect clip;
    gfx::Rect contentClip;
    bool contentClipped = false;
  };
  struct Layer {
    size_t index;
    gfx::Rect wideExtent;  // empty: not wide
    bool hidden = false;   // opacity 0: nothing inside reaches the surface
  };
  std::vector<State> stack;
  std::vector<Layer> layers;
  State cur{gfx::AffineTransform(), viewport, gfx::Rect(), false};
  auto clipTo = [&cur](const gfx::Rect& r) {
    cur.clip = cur.clip.intersection(r);
    cur.contentClip = cur.contentClipped ? cur.contentClip.intersection(r) : r;
    cur.contentClipped = true;
  };
  gfx::Rect wideUnion;  // union of the open wide layers' extents
  int hiddenDepth = 0;  // open layers at opacity 0
  size_t overrideDepth = 0;
  bool overrideActive = false;
  for (size_t i = 0; i < items.size(); ++i) {
    const DisplayItem& item = items[i];
    Entry e;
    e.item = &item;
    switch (paint::typeOf(item)) {
      case paint::DisplayItemType::Save: stack.push_back(cur); break;
      case paint::DisplayItemType::Restore:
        if (!stack.empty()) {
          cur = stack.back();
          stack.pop_back();
        }
        if (overrideActive && stack.size() < overrideDepth) {
          overrideActive = false;
          w.scrollEnd = i;
        }
        break;
      case paint::DisplayItemType::Transform: {
        gfx::AffineTransform t = std::get<paint::TransformItem>(item).transform;
        if (override_ && override_->index == i) {
          t = override_->transform;
          overrideActive = true;
          overrideDepth = stack.size();
        }
        cur.ctm = cur.ctm * t;
        break;
      }
      case paint::DisplayItemType::ClipRect: clipTo(cur.ctm.mapRect(std::get<paint::ClipRectItem>(item).rect)); break;
      case paint::DisplayItemType::ClipRoundedRect: clipTo(cur.ctm.mapRect(std::get<paint::ClipRoundedRectItem>(item).rect.rect)); break;
      case paint::DisplayItemType::ClipPath: clipTo(cur.ctm.mapRect(std::get<paint::ClipPathItem>(item).path.bounds())); break;
      case paint::DisplayItemType::BeginLayer: {
        const paint::LayerParams& p = std::get<paint::BeginLayerItem>(item).params;
        Layer layer{i, gfx::Rect()};
        // A group at opacity 0 shows nothing, a backdrop filter included (Filter Effects 2 §3: the filtered backdrop shows
        // through the element's opacity): what changes inside it damages nothing, and it reads no backdrop.
        layer.hidden = p.opacity <= 0;
        if (layer.hidden) ++hiddenDepth;
        const bool wide = !layer.hidden && (!p.filters.empty() || !p.backdropFilters.empty() || p.transform3d || p.reflection);
        if (wide) {
          // The extent in viewport space: the recorded ink bounds plus how far the filters move pixels; everything when the
          // layer does not say (or sits in a 3D plane).
          gfx::Rect extent = viewport;
          if (!p.reflection && !p.bounds.isEmpty() && (!p.transform3d || p.transform3d->isAffine())) {
            float outset = std::max(paint::filterChainOutset(p.filters), paint::filterChainOutset(p.backdropFilters));
            gfx::Rect reach = p.bounds.inflated(outset, outset);
            // A flat plane (a 3D transform without perspective) lands where its matrix takes its bounds, as the raster culls it.
            if (p.transform3d) reach = p.transform3d->mapRect(reach);
            extent = reach.intersection(viewport);
          }
          if (extent.isEmpty()) extent = gfx::Rect(0, 0, 0.001f, 0.001f);  // wide but nowhere: stays non-empty
          layer.wideExtent = extent;
          wideUnion = wideUnion.unionRect(extent);
          if (!p.backdropFilters.empty()) w.backdropExtents.push_back(extent);
        }
        layers.push_back(layer);
        break;
      }
      case paint::DisplayItemType::EndLayer:
        if (!layers.empty()) {
          w.entries[layers.back().index].layerEnd = static_cast<uint32_t>(i);
          if (layers.back().hidden) --hiddenDepth;
          layers.pop_back();
          wideUnion = gfx::Rect();
          for (const Layer& l : layers) wideUnion = wideUnion.unionRect(l.wideExtent);
        }
        break;
      default: break;
    }
    if (std::optional<gfx::Rect> local = paint::drawItemBounds(item)) {
      e.isDraw = true;
      if (hiddenDepth > 0) e.bounds = gfx::Rect();
      else if (!wideUnion.isEmpty()) e.bounds = wideUnion;
      else e.bounds = cur.ctm.mapRect(*local).intersection(cur.clip);
    }
    e.ctm = cur.ctm;
    e.clip = cur.clip;
    e.contentClip = cur.contentClip;
    e.contentClipped = cur.contentClipped;
    w.entries.push_back(e);
  }
  if (overrideActive) w.scrollEnd = items.size();
  return w;
}

// Draws that are clipped away on both sides change no pixel, whatever they are.
bool DisplayListDamage::sameEntry(const Entry& x, const Entry& y) const {
  if (x.isDraw != y.isDraw || !(x.bounds == y.bounds)) return false;
  if (x.isDraw && x.bounds.isEmpty()) return true;
  return x.ctm == y.ctm && x.clip == y.clip && displayItemsEqual(*x.item, *y.item);
}

void DisplayListDamage::diff(const Walk& before, const Walk& after, std::vector<gfx::Rect>& out) const {
  const std::vector<Entry>& a = before.entries;
  const std::vector<Entry>& b = after.entries;
  auto same = [this](const Entry& x, const Entry& y) { return sameEntry(x, y); };
  const size_t n = a.size(), m = b.size();
  size_t p = 0;
  while (p < n && p < m && same(a[p], b[p])) ++p;
  size_t s = 0;
  while (s < n - p && s < m - p && same(a[n - 1 - s], b[m - 1 - s])) ++s;
  const size_t ao = n - p - s, bo = m - p - s;
  if (ao == 0 && bo == 0) return;
  // A changed draw damages where it was and where it is; a changed effect layer damages everything it composites.
  auto add = [&](const Walk& w, size_t i) {
    const Entry& e = w.entries[i];
    if (e.isDraw) {
      if (!e.bounds.isEmpty()) out.push_back(e.bounds);
    } else if (paint::typeOf(*e.item) == paint::DisplayItemType::BeginLayer) {
      size_t end = e.layerEnd ? e.layerEnd : w.entries.size();
      for (size_t k = i + 1; k < end && k < w.entries.size(); ++k)
        if (w.entries[k].isDraw && !w.entries[k].bounds.isEmpty()) out.push_back(w.entries[k].bounds);
    }
  };
  // The items between are aligned (an item that came or went no longer shifts the ones after it against their
  // neighbours: a hover underline added here and removed there damages those two places, not everything between them).
  // [a0, a1) of the old list against [b0, b1) of the new one; false when the edit script is too long.
  auto align = [&](size_t a0, size_t a1, size_t b0, size_t b1) {
    std::vector<uint8_t> removed, inserted;
    if (!shortestEditScript(a1 - a0, b1 - b0, [&](size_t i, size_t j) { return same(a[a0 + i], b[b0 + j]); }, kMaxEdits, removed, inserted))
      return false;
    for (size_t k = 0; k < a1 - a0; ++k)
      if (removed[k]) add(before, a0 + k);
    for (size_t k = 0; k < b1 - b0; ++k)
      if (inserted[k]) add(after, b0 + k);
    return true;
  };
  auto whole = [&](size_t a0, size_t a1, size_t b0, size_t b1) {
    if (a1 - a0 == b1 - b0) {
      for (size_t k = 0; k < a1 - a0; ++k)
        if (!same(a[a0 + k], b[b0 + k])) add(before, a0 + k), add(after, b0 + k);
      return;
    }
    for (size_t k = a0; k < a1; ++k) add(before, k);
    for (size_t k = b0; k < b1; ++k) add(after, k);
  };
  if (align(p, n - s, p, m - s)) return;
  // Too many edits for one script: a recording of a larger interest rect brings hundreds of items in at its edges (GitHub,
  // 826 -> 1542 items), and damaging everything between dropped every tile of the page. The entries found exactly once on
  // each side and equal are anchors (patience diff), their longest run in order splits the middle, and each gap is aligned
  // on its own (or damaged whole when it is still too long).
  std::vector<std::pair<size_t, size_t>> anchors = uniqueAnchors(a, p, n - s, b, p, m - s);
  size_t a0 = p, b0 = p;
  anchors.emplace_back(n - s, m - s);
  for (const auto& [ai, bi] : anchors) {
    if ((ai > a0 || bi > b0) && !align(a0, ai, b0, bi)) whole(a0, ai, b0, bi);
    a0 = ai + 1, b0 = bi + 1;
  }
}

// Patience-diff anchors between a[a0, a1) and b[b0, b1): entries whose key occurs once on each side and that are equal, the
// longest subsequence of them increasing on both sides, in order.
std::vector<std::pair<size_t, size_t>> DisplayListDamage::uniqueAnchors(const std::vector<Entry>& a, size_t a0, size_t a1,
                                                                         const std::vector<Entry>& b, size_t b0, size_t b1) const {
  auto key = [](const Entry& e) {
    uint64_t h = e.isDraw ? 0x9e3779b97f4a7c15ull : 0x7f4a7c159e3779b9ull;
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 0x100000001b3ull; };
    auto bits = [](float f) { uint32_t u; std::memcpy(&u, &f, 4); return static_cast<uint64_t>(u); };
    mix(bits(e.bounds.x)), mix(bits(e.bounds.y)), mix(bits(e.bounds.width)), mix(bits(e.bounds.height));
    if (!(e.isDraw && e.bounds.isEmpty())) mix(e.item->index());
    return h;
  };
  std::unordered_map<uint64_t, std::pair<int64_t, int64_t>> seen;   // key -> position in a (or -2: twice), in b
  for (size_t i = a0; i < a1; ++i) {
    auto [it, fresh] = seen.try_emplace(key(a[i]), static_cast<int64_t>(i), -1);
    if (!fresh) it->second.first = -2;
  }
  for (size_t j = b0; j < b1; ++j) {
    auto it = seen.find(key(b[j]));
    if (it != seen.end()) it->second.second = it->second.second == -1 ? static_cast<int64_t>(j) : -2;
  }
  std::vector<std::pair<size_t, size_t>> pairs;
  for (const auto& [k, pos] : seen)
    if (pos.first >= 0 && pos.second >= 0 && sameEntry(a[static_cast<size_t>(pos.first)], b[static_cast<size_t>(pos.second)]))
      pairs.emplace_back(static_cast<size_t>(pos.first), static_cast<size_t>(pos.second));
  std::sort(pairs.begin(), pairs.end());
  // Longest increasing subsequence of the b positions (patience sorting with back links).
  std::vector<size_t> tails, back(pairs.size());
  for (size_t i = 0; i < pairs.size(); ++i) {
    auto it = std::lower_bound(tails.begin(), tails.end(), pairs[i].second, [&](size_t t, size_t v) { return pairs[t].second < v; });
    back[i] = it == tails.begin() ? SIZE_MAX : *(it - 1);
    if (it == tails.end()) tails.push_back(i);
    else *it = i;
  }
  std::vector<std::pair<size_t, size_t>> out;
  for (size_t i = tails.empty() ? SIZE_MAX : tails.back(); i != SIZE_MAX; i = back[i]) out.push_back(pairs[i]);
  std::reverse(out.begin(), out.end());
  return out;
}

void DisplayListDamage::reset() {
  previous_ = nullptr;
  previousWalk_ = Walk();
  previousRootScroll_.reset();
}

// --- scrolling -----------------------------------------------------------------------------------------------------

// A Transform that moved by whole device pixels is a scroll: move the surface's pixels instead of painting them again.
std::optional<DamageResult> DisplayListDamage::tryScrollBlit(const DisplayList& next, const Walk& before, const Walk& after, gfx::Rect viewport, float dsf) {
  const std::vector<Entry>& a = before.entries;
  const std::vector<Entry>& b = after.entries;
  const size_t limit = std::min(a.size(), b.size());
  std::optional<size_t> t;
  for (size_t i = 0; i < limit; ++i) {
    if (a[i].isDraw && b[i].isDraw) continue;
    if (a[i].isDraw != b[i].isDraw || a[i].item->index() != b[i].item->index()) break;
    if (displayItemsEqual(*a[i].item, *b[i].item)) continue;
    if (paint::typeOf(*a[i].item) == paint::DisplayItemType::Transform) t = i;
    break;
  }
  if (!t) return std::nullopt;
  const gfx::AffineTransform& to = std::get<paint::TransformItem>(*a[*t].item).transform;
  const gfx::AffineTransform& tn = std::get<paint::TransformItem>(*b[*t].item).transform;
  if (to.a != tn.a || to.b != tn.b || to.c != tn.c || to.d != tn.d) return std::nullopt;
  const gfx::AffineTransform parent = *t == 0 ? gfx::AffineTransform() : b[*t - 1].ctm;
  if (!parent.isIdentityOrTranslation()) return std::nullopt;
  const double fx = (tn.e - to.e) * dsf, fy = (tn.f - to.f) * dsf;
  if (!std::isfinite(fx) || !std::isfinite(fy) || std::fabs(fx) > 1e6 || std::fabs(fy) > 1e6) return std::nullopt;
  const int dx = static_cast<int>(std::lround(fx)), dy = static_cast<int>(std::lround(fy));
  if ((dx == 0 && dy == 0) || std::fabs(fx - dx) > 0.02 || std::fabs(fy - dy) > 0.02) return std::nullopt;

  const gfx::Rect regionCss = *t == 0 ? viewport : b[*t - 1].clip;
  const gfx::IntRect surface(0, 0, static_cast<int>(std::lround(viewport.width * dsf)), static_cast<int>(std::lround(viewport.height * dsf)));
  const gfx::Rect regionDev(regionCss.x * dsf, regionCss.y * dsf, regionCss.width * dsf, regionCss.height * dsf);
  const gfx::IntRect outer = gfx::enclosingIntRect(regionDev).intersection(surface);
  const gfx::IntRect inner = gfx::IntRect::fromEdges(static_cast<int>(std::ceil(regionDev.x)), static_cast<int>(std::ceil(regionDev.y)),
                                                      static_cast<int>(std::floor(regionDev.right())), static_cast<int>(std::floor(regionDev.bottom())))
                                 .intersection(surface);
  if (outer.isEmpty() || inner.isEmpty()) return std::nullopt;
  // Where the moved pixels land inside the region: new p comes from old p - d.
  const gfx::IntRect valid = inner.intersection(inner.moved(gfx::IntPoint(dx, dy)));
  if (valid.isEmpty()) return std::nullopt;

  // Both lists again with the old translation replaced by the new one: the scrolled content then compares equal and only
  // its real changes remain.
  const Override ov{*t, tn};
  const Walk oldShifted = walk(*previous_, viewport, &ov);
  const Walk newShifted = walk(next, viewport, &ov);
  const size_t oldEnd = oldShifted.scrollEnd.value_or(oldShifted.entries.size());
  const size_t newEnd = newShifted.scrollEnd.value_or(newShifted.entries.size());
  auto inScroll = [&](size_t i, size_t end) { return i >= *t && i <= end; };
  std::vector<gfx::Rect> css;
  diff(oldShifted, newShifted, css);
  // Draws outside the scrolled subtree stay where they are, so the moved pixels are wrong under them (and under where they
  // used to be): they are painted again. A fill that is one opaque colour all over the region is the exception, being the
  // same colour wherever the pixels moved to.
  auto uniform = [&](const Entry& e, const Entry& old) {
    if (!displayItemsEqual(*e.item, *old.item) || !(e.bounds == old.bounds) || !e.bounds.contains(regionCss)) return false;
    if (const auto* r = std::get_if<paint::FillRectItem>(e.item)) return r->paint.kind == gfx::Paint::Kind::Solid && r->paint.color.a >= 1;
    if (const auto* r = std::get_if<paint::FillRoundedRectItem>(e.item))
      return !r->rect.isRounded() && r->paint.kind == gfx::Paint::Kind::Solid && r->paint.color.a >= 1;
    return false;
  };
  for (size_t i = 0; i < newShifted.entries.size(); ++i) {
    const Entry& e = newShifted.entries[i];
    if (!e.isDraw || e.bounds.isEmpty() || inScroll(i, newEnd)) continue;
    gfx::Rect hit = e.bounds.intersection(regionCss);
    if (hit.isEmpty() || (i < *t && i < oldShifted.entries.size() && uniform(e, oldShifted.entries[i]))) continue;
    css.push_back(hit);
  }
  const gfx::Point moved(static_cast<float>(tn.e - to.e), static_cast<float>(tn.f - to.f));
  for (size_t i = 0; i < oldShifted.entries.size(); ++i) {
    const Entry& e = oldShifted.entries[i];
    if (!e.isDraw || e.bounds.isEmpty() || inScroll(i, oldEnd)) continue;
    if (i < *t && i < newShifted.entries.size() && uniform(newShifted.entries[i], e)) continue;
    gfx::Rect hit = e.bounds.moved(moved).intersection(regionCss);
    if (!hit.isEmpty()) css.push_back(hit);
  }
  addBackdropExtents(css, {&oldShifted, &newShifted});
  if (css.size() > kMaxItemRects) css = {std::accumulate(css.begin(), css.end(), gfx::Rect(), [](const gfx::Rect& u, const gfx::Rect& r) { return u.unionRect(r); })};
    std::vector<gfx::IntRect> dev = subtractRect(outer, valid);
  for (const gfx::Rect& r : css) dev.push_back(toDevice(r, dsf, surface));
  mergeRects(dev, kMaxRects);
  DamageResult result;
  result.kind = DamageResult::Kind::ScrollBlit;
  result.blit = ScrollBlit{valid, dx, dy};
  result.rects = std::move(dev);
  return result;
}

// The root scroller moved by `delta` CSS px (dx, dy device px). The builder writes the scroll offset into every item it
// scrolls: each state change is a save, its clips and its whole transform in the root plane, and layer bounds are in the
// root plane too. So instead of one transform to override, the scrolled items are found by aligning the two lists (the
// draws and the layers; saves, clips and transforms live on in the draws' ctm and clips): a new item that is an old one
// moved by `delta` sits on pixels the blit moved there. Every other item, including one that did not move (a fixed box),
// is painted again where it is and where the blit took its old pixels.
std::optional<DamageResult> DisplayListDamage::tryRootScrollBlit(const Walk& before, const Walk& after, gfx::Rect viewport, float dsf, gfx::Point delta,
                                                                 int dx, int dy) const {
  const gfx::IntRect surface(0, 0, static_cast<int>(std::lround(viewport.width * dsf)), static_cast<int>(std::lround(viewport.height * dsf)));
  const gfx::IntRect valid = surface.intersection(surface.moved(gfx::IntPoint(dx, dy)));
  if (valid.isEmpty()) return std::nullopt;
  auto relevant = [](const Entry& e) {
    const paint::DisplayItemType t = paint::typeOf(*e.item);
    return e.isDraw || t == paint::DisplayItemType::BeginLayer || t == paint::DisplayItemType::EndLayer;
  };
  std::vector<uint32_t> ai, bi;
  for (uint32_t i = 0; i < before.entries.size(); ++i)
    if (relevant(before.entries[i])) ai.push_back(i);
  for (uint32_t i = 0; i < after.entries.size(); ++i)
    if (relevant(after.entries[i])) bi.push_back(i);
  const gfx::AffineTransform shift = gfx::AffineTransform::translation(delta.x, delta.y);
  // `n` is `o` scrolled: the same item under the same transform and clips, all moved by delta.
  auto moved = [&](const Entry& o, const Entry& n) {
    if (o.isDraw != n.isDraw || o.item->index() != n.item->index() || o.contentClipped != n.contentClipped) return false;
    if (o.contentClipped && !(n.contentClip == o.contentClip.moved(delta))) return false;
    if (!(n.ctm == shift * o.ctm)) return false;
    if (o.isDraw) return displayItemsEqual(*o.item, *n.item);
    if (const auto* layer = std::get_if<paint::BeginLayerItem>(o.item)) {
      // Layer bounds and clip paths are in the root plane. Masks and reflections hold geometry of their own: such a group
      // counts as changed.
      paint::LayerParams p = layer->params;
      const paint::LayerParams& q = std::get<paint::BeginLayerItem>(*n.item).params;
      if (p.mask || !p.maskLayers.empty() || p.reflection || p.transform3d) return false;
      if (!p.bounds.isEmpty()) p.bounds = p.bounds.moved(delta);
      if (p.clipPath) p.clipPath = p.clipPath->transformed(shift);
      return layerParamsEqual(p, q);
    }
    return true;  // EndLayer
  };
  std::vector<uint8_t> removed, inserted;
  const bool aligned = shortestEditScript(
      ai.size(), bi.size(), [&](size_t i, size_t j) {
        const Entry& o = before.entries[ai[i]];
        const Entry& n = after.entries[bi[j]];
        return moved(o, n) || sameEntry(o, n);
      },
      kMaxEdits, removed, inserted);
  if (!aligned) return std::nullopt;
  std::vector<gfx::Rect> css;
  // Damage where an old item's pixels went (moved by the blit) or where a new item is; a group damages what it holds.
  auto addOld = [&](uint32_t index) {
    const Entry& e = before.entries[index];
    const size_t end = paint::typeOf(*e.item) == paint::DisplayItemType::BeginLayer ? (e.layerEnd ? e.layerEnd : before.entries.size()) : index + 1;
    for (size_t k = index; k < end && k < before.entries.size(); ++k)
      if (before.entries[k].isDraw && !before.entries[k].bounds.isEmpty()) {
        gfx::Rect r = before.entries[k].bounds.moved(delta).intersection(viewport);
        if (!r.isEmpty()) css.push_back(r);
      }
  };
  auto addNew = [&](uint32_t index) {
    const Entry& e = after.entries[index];
    const size_t end = paint::typeOf(*e.item) == paint::DisplayItemType::BeginLayer ? (e.layerEnd ? e.layerEnd : after.entries.size()) : index + 1;
    for (size_t k = index; k < end && k < after.entries.size(); ++k)
      if (after.entries[k].isDraw && !after.entries[k].bounds.isEmpty()) css.push_back(after.entries[k].bounds);
  };
  // A fill of one opaque colour over the whole viewport (the canvas background) looks the same wherever the pixels moved.
  auto uniform = [&](const Entry& e) {
    if (!e.bounds.contains(viewport)) return false;
    if (const auto* r = std::get_if<paint::FillRectItem>(e.item)) return r->paint.kind == gfx::Paint::Kind::Solid && r->paint.color.a >= 1;
    if (const auto* r = std::get_if<paint::FillRoundedRectItem>(e.item))
      return !r->rect.isRounded() && r->paint.kind == gfx::Paint::Kind::Solid && r->paint.color.a >= 1;
    return false;
  };
  size_t i = 0, j = 0;
  while (i < ai.size() || j < bi.size()) {
    if (i < ai.size() && removed[i]) {
      addOld(ai[i++]);
    } else if (j < bi.size() && inserted[j]) {
      addNew(bi[j++]);
    } else if (i < ai.size() && j < bi.size()) {
      const Entry& o = before.entries[ai[i]];
      const Entry& n = after.entries[bi[j]];
      if (!moved(o, n) && !(n.isDraw && uniform(n))) {  // it stayed: painted again at both places
        addOld(ai[i]);
        addNew(bi[j]);
      }
      ++i, ++j;
    } else {
      break;
    }
  }
  std::vector<gfx::Rect> backdrops = after.backdropExtents;
  for (const gfx::Rect& r : before.backdropExtents) backdrops.push_back(r.moved(delta).intersection(viewport));
  Walk extents;
  extents.backdropExtents = std::move(backdrops);
  addBackdropExtents(css, {&extents});
  if (css.size() > kMaxItemRects) css = {std::accumulate(css.begin(), css.end(), gfx::Rect(), [](const gfx::Rect& u, const gfx::Rect& r) { return u.unionRect(r); })};
  std::vector<gfx::IntRect> dev = subtractRect(surface, valid);
  for (const gfx::Rect& r : css) dev.push_back(toDevice(r, dsf, surface));
  mergeRects(dev, kMaxRects);
  DamageResult result;
  result.kind = DamageResult::Kind::ScrollBlit;
  result.blit = ScrollBlit{valid, dx, dy};
  result.rects = std::move(dev);
  return result;
}

// A layer whose backdrop filter reads the pixels behind it changes wherever those changed: its whole extent is damaged then.
void DisplayListDamage::addBackdropExtents(std::vector<gfx::Rect>& css, std::initializer_list<const Walk*> walks) const {
  std::vector<gfx::Rect> pending;
  for (const Walk* w : walks) pending.insert(pending.end(), w->backdropExtents.begin(), w->backdropExtents.end());
  for (bool changed = true; changed && !pending.empty();) {
    changed = false;
    for (size_t i = 0; i < pending.size(); ++i) {
      bool hit = std::any_of(css.begin(), css.end(), [&](const gfx::Rect& r) { return r.intersects(pending[i]); });
      if (!hit) continue;
      css.push_back(pending[i]);
      pending.erase(pending.begin() + static_cast<long>(i));
      changed = true;
      break;
    }
  }
}

std::vector<gfx::Rect> DisplayListDamage::changedRects(RefPtr<const DisplayList> next) {
  if (!next) return {};
  fingerprintCache().clear();
  Walk now = walk(*next, paint::infiniteRect(), nullptr);
  std::vector<gfx::Rect> css;
  if (!previous_) {
    css.push_back(paint::infiniteRect());
  } else {
    diff(previousWalk_, now, css);
    addBackdropExtents(css, {&previousWalk_, &now});
  }
  fingerprintCache().clear();
  previous_ = std::move(next);
  previousWalk_ = std::move(now);
  return css;
}

std::vector<gfx::Rect> DisplayListDamage::inkRects() const {
  std::vector<gfx::Rect> out;
  for (const Entry& e : previousWalk_.entries)
    if (e.isDraw && !e.bounds.isEmpty()) out.push_back(e.bounds);
  return out;
}

DamageResult DisplayListDamage::update(RefPtr<const DisplayList> next, gfx::IntSize viewportCss, float dsf, std::optional<gfx::Point> rootScroll) {
  DamageResult result;
  if (!next) return result;
  fingerprintCache().clear();
  const gfx::Rect viewport(0, 0, static_cast<float>(viewportCss.width), static_cast<float>(viewportCss.height));
  const gfx::IntRect surface(0, 0, static_cast<int>(std::lround(viewport.width * dsf)), static_cast<int>(std::lround(viewport.height * dsf)));
  const int64_t surfaceArea = areaOf(surface);
  Walk now = walk(*next, viewport, nullptr);
  if (!previous_ || viewport_ != viewportCss || dsf_ != dsf) {
    result.kind = DamageResult::Kind::Full;
    result.rects = {surface};
  } else {
    std::vector<gfx::Rect> css;
    diff(previousWalk_, now, css);
    addBackdropExtents(css, {&previousWalk_, &now});
    if (css.size() > kMaxItemRects)
      css = {std::accumulate(css.begin(), css.end(), gfx::Rect(), [](const gfx::Rect& u, const gfx::Rect& r) { return u.unionRect(r); })};
    std::vector<gfx::IntRect> dev;
    for (const gfx::Rect& r : css) dev.push_back(toDevice(r, dsf, surface));
    mergeRects(dev, kMaxRects);
    int64_t area = 0;
    for (const gfx::IntRect& r : dev) area += areaOf(r);
    if (area > static_cast<int64_t>(static_cast<double>(surfaceArea) * kSurfaceFraction)) {
      std::optional<DamageResult> blit = tryScrollBlit(*next, previousWalk_, now, viewport, dsf);
      // The root scroller moved: its content moved by the opposite of the offset change, whole CSS px (ScrollableArea rounds).
      if (rootScroll && previousRootScroll_ && !(*rootScroll == *previousRootScroll_)) {
        const gfx::Point delta(previousRootScroll_->x - rootScroll->x, previousRootScroll_->y - rootScroll->y);
        const double fx = static_cast<double>(delta.x) * dsf, fy = static_cast<double>(delta.y) * dsf;
        const int dx = static_cast<int>(std::lround(fx)), dy = static_cast<int>(std::lround(fy));
        if (std::fabs(fx - dx) <= 0.02 && std::fabs(fy - dy) <= 0.02 && std::abs(dx) < surface.width && std::abs(dy) < surface.height)
          if (std::optional<DamageResult> root = tryRootScrollBlit(previousWalk_, now, viewport, dsf, delta, dx, dy))
            if (!blit || root->area() < blit->area()) blit = std::move(root);
      }
      if (blit && blit->area() * 5 < area * 4) result = std::move(*blit);
    }
    if (result.kind != DamageResult::Kind::ScrollBlit) {
      if (area * 10 >= surfaceArea * 7) {
        result.kind = DamageResult::Kind::Full;
        result.rects = {surface};
      } else {
        result.kind = dev.empty() ? DamageResult::Kind::None : DamageResult::Kind::Partial;
        result.rects = std::move(dev);
      }
    }
  }
  fingerprintCache().clear();
  previous_ = std::move(next);
  previousWalk_ = std::move(now);
  previousRootScroll_ = rootScroll;
  viewport_ = viewportCss;
  dsf_ = dsf;
  return result;
}


}  // namespace web::browser
