// Display list damage (docs/design/browser.md §8). See damage.h for the model.
#include "browser/interactive/damage.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <tuple>
#include <numeric>
#include <type_traits>
#include <variant>

#include "canvas.h"
#include "gfx/canvas_ext.h"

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
    return a.dest == b.dest && a.src == b.src && a.sampling == b.sampling && a.opacity == b.opacity && a.animationTime == b.animationTime &&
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
  // Overlapping or touching rectangles are one.
  for (bool changed = true; changed;) {
    changed = false;
    for (size_t i = 0; i < rects.size() && !changed; ++i)
      for (size_t j = i + 1; j < rects.size(); ++j)
        if (touches(rects[i], rects[j])) {
          rects[i] = rects[i].unionRect(rects[j]);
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
    // The wider rectangle may now cover or touch others.
    for (size_t k = 0; k < rects.size(); ++k)
      if (k != bi && touches(rects[bi], rects[k])) {
        rects[bi] = rects[bi].unionRect(rects[k]);
        rects.erase(rects.begin() + static_cast<long>(k));
        break;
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
  };
  struct Layer {
    size_t index;
    gfx::Rect wideExtent;  // empty: not wide
  };
  std::vector<State> stack;
  std::vector<Layer> layers;
  State cur{gfx::AffineTransform(), viewport};
  gfx::Rect wideUnion;  // union of the open wide layers' extents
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
      case paint::DisplayItemType::ClipRect:
        cur.clip = cur.clip.intersection(cur.ctm.mapRect(std::get<paint::ClipRectItem>(item).rect));
        break;
      case paint::DisplayItemType::ClipRoundedRect:
        cur.clip = cur.clip.intersection(cur.ctm.mapRect(std::get<paint::ClipRoundedRectItem>(item).rect.rect));
        break;
      case paint::DisplayItemType::ClipPath:
        cur.clip = cur.clip.intersection(cur.ctm.mapRect(std::get<paint::ClipPathItem>(item).path.bounds()));
        break;
      case paint::DisplayItemType::BeginLayer: {
        const paint::LayerParams& p = std::get<paint::BeginLayerItem>(item).params;
        Layer layer{i, gfx::Rect()};
        const bool wide = !p.filters.empty() || !p.backdropFilters.empty() || p.transform3d || p.reflection;
        if (wide) {
          // The extent in viewport space: the recorded ink bounds plus how far the filters move pixels; everything when the
          // layer does not say (or sits in a 3D plane).
          gfx::Rect extent = viewport;
          if (!p.transform3d && !p.reflection && !p.bounds.isEmpty()) {
            float outset = std::max(paint::filterChainOutset(p.filters), paint::filterChainOutset(p.backdropFilters));
            extent = p.bounds.inflated(outset, outset).intersection(viewport);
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
          layers.pop_back();
          wideUnion = gfx::Rect();
          for (const Layer& l : layers) wideUnion = wideUnion.unionRect(l.wideExtent);
        }
        break;
      default: break;
    }
    if (std::optional<gfx::Rect> local = paint::drawItemBounds(item)) {
      e.isDraw = true;
      if (!wideUnion.isEmpty()) e.bounds = wideUnion;
      else e.bounds = cur.ctm.mapRect(*local).intersection(cur.clip);
    }
    e.ctm = cur.ctm;
    e.clip = cur.clip;
    w.entries.push_back(e);
  }
  if (overrideActive) w.scrollEnd = items.size();
  return w;
}

void DisplayListDamage::diff(const Walk& before, const Walk& after, std::vector<gfx::Rect>& out) const {
  const std::vector<Entry>& a = before.entries;
  const std::vector<Entry>& b = after.entries;
  auto same = [](const Entry& x, const Entry& y) {
    return x.ctm == y.ctm && x.clip == y.clip && x.bounds == y.bounds && displayItemsEqual(*x.item, *y.item);
  };
  const size_t n = a.size(), m = b.size();
  size_t p = 0;
  while (p < n && p < m && same(a[p], b[p])) ++p;
  size_t s = 0;
  while (s < n - p && s < m - p && same(a[n - 1 - s], b[m - 1 - s])) ++s;
  const size_t ao = n - p - s, bo = m - p - s;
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
  if (ao == bo) {
    for (size_t k = 0; k < ao; ++k)
      if (!same(a[p + k], b[p + k])) {
        add(before, p + k);
        add(after, p + k);
      }
  } else {
    for (size_t k = 0; k < ao; ++k) add(before, p + k);
    for (size_t k = 0; k < bo; ++k) add(after, p + k);
  }
}

void DisplayListDamage::reset() {
  previous_ = nullptr;
  previousWalk_ = Walk();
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

DamageResult DisplayListDamage::update(RefPtr<const DisplayList> next, gfx::IntSize viewportCss, float dsf) {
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
      if (std::optional<DamageResult> blit = tryScrollBlit(*next, previousWalk_, now, viewport, dsf)) {
        if (blit->area() * 5 < area * 4) result = std::move(*blit);
      }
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
  viewport_ = viewportCss;
  dsf_ = dsf;
  return result;
}

}  // namespace web::browser
