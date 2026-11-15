// LayerTreeHost (see layer_tree_host.h).
#include "browser/compositor/layer_tree_host.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "base/time.h"
#include "layout/layout_view.h"
#include "paint/display_list.h"
#include "paint/property_trees.h"
#include "paint/raster.h"

namespace web::browser::compositor {

namespace {

constexpr size_t kMaxLayers = 32;

gfx::IntRect toDevice(const gfx::Rect& css, float dsf) {
  return gfx::enclosingIntRect(gfx::Rect(css.x * dsf, css.y * dsf, css.width * dsf, css.height * dsf));
}

// How far a backdrop filter in the list reads around what it covers (device px): a tile is rasterized with that much of its
// neighbourhood so the filter sees the same backdrop as in a full repaint.
int backdropReach(const paint::DisplayList& list, float dsf) {
  float reach = 0;
  for (const paint::DisplayItem& item : list.items())
    if (const auto* begin = std::get_if<paint::BeginLayerItem>(&item))
      if (!begin->params.backdropFilters.empty()) reach = std::max(reach, paint::filterChainOutset(begin->params.backdropFilters) + 1);
  return static_cast<int>(std::ceil(reach * dsf));
}

}  // namespace

struct LayerTreeHost::Layer {
  LayerSpec spec;
  RefPtr<const paint::DisplayList> list;
  std::set<std::pair<int, int>> tiles;   // (row, column) the compositor holds
  // Held tiles whose content changed there (device px, layer space): a few rectangles, not their bounds (GitHub animates two
  // small marks at the far ends of one row, and their bounds were the row's whole width, rasterized again every frame).
  std::map<std::pair<int, int>, std::vector<gfx::IntRect>> dirty;
  DisplayListDamage damage;              // the previous list, for invalidation
  // Where a layer above the bottom one draws, per tile (device px, the union within the tile): its only tiles.
  std::map<std::pair<int, int>, gfx::IntRect> ink;
  int margin = 0;
  // A tile a layer can need: any of the bottom layer's, only those with ink for the others (a sparse layer over a long page).
  bool inks(int column, int row, const gfx::IntRect& cell) const { return spec.opaque ? cell.intersects(spec.bounds) : ink.count({row, column}) > 0; }
};

LayerTreeHost::LayerTreeHost() = default;
LayerTreeHost::~LayerTreeHost() = default;

void LayerTreeHost::reset(float deviceScaleFactor, gfx::IntSize viewportPixels) {
  dsf_ = deviceScaleFactor;
  viewport_ = viewportPixels;
  tile_ = gfx::IntSize((std::max(1, viewportPixels.width) + 63) / 64 * 64, kTileHeight);
  layers_.clear();
  specs_.clear();
  drops_.clear();
  bytes_ = 0;
  scratch_.reset();
  scratchExt_.reset();
  patchesStale_ = true;
  patchesPartial_ = false;
  bottomChanges_.clear();
}

const std::vector<LayerSpec>& LayerTreeHost::layers() const { return specs_; }

gfx::IntRect LayerTreeHost::tileRect(int column, int row) const {
  return gfx::IntRect(column * tile_.width, row * tile_.height, tile_.width, tile_.height);
}

gfx::IntRect LayerTreeHost::visibleIn(const Layer& l, gfx::Point scroll) const {
  const gfx::IntPoint at = layerOffset(l.spec, scroll, dsf_);
  return gfx::IntRect(-at.x, -at.y, viewport_.width, viewport_.height);
}

bool LayerTreeHost::update(const paint::CompositedPaint& p, const paint::PropertyTrees& trees, const layout::LayoutView& view,
                           gfx::Point scroll, gfx::Rect interestRect, std::string* reason) {
  auto fail = [&](std::string r) {
    *reason = std::move(r);
    return false;
  };
  if (!p.unsupported.empty()) return fail(p.unsupported);
  // Scroll offsets are whole CSS px: at a whole scale factor a scroll moves tiles by whole device px, which composes exactly.
  if (std::fabs(dsf_ - std::round(dsf_)) > 1e-3) return fail("a fractional device scale factor");
  if (p.segments.empty()) return fail("nothing was painted");
  if (p.segments.size() > kMaxLayers) return fail("more than 32 layers");
  std::vector<std::unique_ptr<Layer>> next;
  std::vector<LayerSpec> specs;
  for (size_t i = 0; i < p.segments.size(); ++i) {
    const paint::PaintSegment& segment = p.segments[i];
    LayerSpec spec;
    spec.id = static_cast<uint32_t>(i + 1);
    spec.opaque = i == 0;
    gfx::Rect css = segment.list->bounds();
    css.inflate(2, 2);   // anti-aliasing just past the recorded ink
    switch (segment.key.kind) {
      case paint::SegmentKind::Contents:
        spec.kind = LayerKind::Contents;
        spec.scrollsWithRoot = true;
        if (i == 0) css = interestRect;   // the bottom layer is the whole recorded interest rect (the canvas fills it)
        break;
      case paint::SegmentKind::Fixed: spec.kind = LayerKind::Fixed; break;
      case paint::SegmentKind::Scrollbar:
        if (std::optional<paint::ViewportThumb> thumb = paint::viewportThumb(view)) {
          spec.kind = LayerKind::Scrollbar;
          spec.scrollbar = {thumb->trackLength, thumb->thumbLength, thumb->visible, thumb->content, thumb->minOffset, scroll.y};
        } else {
          spec.kind = LayerKind::Fixed;
        }
        break;
      case paint::SegmentKind::Sticky: {
        // The stick offsets the recording has baked in come with the segment: the trees have moved on since if only scrolls
        // happened after the paint; the constraints themselves do not change with the scroll offset.
        spec.kind = LayerKind::Sticky;
        spec.scrollsWithRoot = segment.scrollsWithViewport;
        for (const auto& [node, recorded] : segment.stickies)
          if (const layout::StickyConstraints* constraints = trees.transform(node).sticky) spec.sticky.push_back({*constraints, recorded});
        std::reverse(spec.sticky.begin(), spec.sticky.end());
        break;
      }
      case paint::SegmentKind::Unsupported: return fail("a clip that scrolls differently from what it clips");
    }
    spec.bounds = toDevice(css, dsf_);
    spec.clip = segment.clip;
    spec.clipScrolls = segment.clipScrolls;
    spec.fromPatches = segment.readsBackdrop;
    if (spec.kind == LayerKind::Fixed) spec.bounds = spec.bounds.intersection(gfx::IntRect(gfx::IntPoint(), viewport_));
    // The same layer as before keeps its tiles where its content did not change.
    std::unique_ptr<Layer> layer;
    for (auto& old : layers_)
      if (old && old->spec.id == spec.id && old->spec.kind == spec.kind) {
        layer = std::move(old);
        break;
      }
    if (!layer) layer = std::make_unique<Layer>();
    // Invalidation (cc's invalidation region): where the new recording draws differently is rasterized again in the tiles it
    // touches (partial raster); a tile outside the recording goes.
    std::vector<gfx::IntRect> changed;
    if (layer->list != segment.list) {
      for (const gfx::Rect& r : layer->damage.changedRects(segment.list)) changed.push_back(toDevice(r, dsf_).inflated(1, 1));
      // The patches repaint the layers above the bottom one: a change there makes them stale, one in the bottom layer only
      // where it reaches them (commit()).
      if (i == 0) bottomChanges_.insert(bottomChanges_.end(), changed.begin(), changed.end());
      else if (!changed.empty()) patchesStale_ = true;
      layer->ink.clear();
      if (!spec.opaque)
        for (const gfx::Rect& css : layer->damage.inkRects()) {
          const gfx::IntRect r = toDevice(css, dsf_).inflated(2, 2).intersection(spec.bounds);
          for (int row = r.y / tile_.height - (r.y < 0); !r.isEmpty() && row * tile_.height < r.bottom(); ++row)
            for (int col = r.x / tile_.width - (r.x < 0); col * tile_.width < r.right(); ++col) {
              gfx::IntRect& in = layer->ink[{row, col}];
              const gfx::IntRect part = r.intersection(tileRect(col, row));
              in = in.isEmpty() ? part : in.unionRect(part);
            }
        }
    }
    for (auto it = layer->tiles.begin(); it != layer->tiles.end();) {
      const gfx::IntRect cell = tileRect(it->second, it->first);
      if (!cell.intersects(spec.bounds) || (spec.opaque && !spec.bounds.contains(cell))) {
        drops_.push_back({spec.id, it->second, it->first});
        bytes_ -= static_cast<int64_t>(tile_.width) * tile_.height * 4;
        layer->dirty.erase(*it);
        it = layer->tiles.erase(it);
        patchesStale_ = true;
        continue;
      }
      for (const gfx::IntRect& r : changed) {
        const gfx::IntRect part = r.intersection(cell);
        if (part.isEmpty()) continue;
        std::vector<gfx::IntRect>& d = layer->dirty[*it];
        if (d.size() < 32) {
          d.push_back(part);
        } else {   // many: their bounds (mergeRects is quadratic)
          for (const gfx::IntRect& r : d) d[0] = d[0].unionRect(r);
          d.resize(1);
          d[0] = d[0].unionRect(part);
        }
      }
      ++it;
    }
    layer->spec = spec;
    layer->list = segment.list;
    layer->margin = backdropReach(*segment.list, dsf_);
    specs.push_back(spec);
    next.push_back(std::move(layer));
  }
  // Layers that are gone (or changed kind) take their tiles with them.
  for (auto& old : layers_)
    if (old)
      for (const auto& [row, column] : old->tiles) {
        drops_.push_back({old->spec.id, column, row});
        bytes_ -= static_cast<int64_t>(tile_.width) * tile_.height * 4;
        patchesStale_ = true;
      }
  // Layers above the bottom one that came, went or moved make other patches.
  auto sameOverlays = [](const std::vector<LayerSpec>& a, const std::vector<LayerSpec>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 1; i < a.size(); ++i)
      if (a[i].id != b[i].id || a[i].kind != b[i].kind || a[i].bounds != b[i].bounds || a[i].clip != b[i].clip ||
          a[i].fromPatches != b[i].fromPatches || a[i].scrollsWithRoot != b[i].scrollsWithRoot)
        return false;
    return true;
  };
  if (!sameOverlays(specs_, specs)) patchesStale_ = true;
  if (scroll.y != lastScroll_.y || scroll.x != lastScroll_.x) lastDirection_ = scroll - lastScroll_;
  lastScroll_ = scroll;
  layers_ = std::move(next);
  specs_ = std::move(specs);
  return true;
}

double LayerTreeHost::priority(const Layer& l, int column, int row) const {
  const gfx::IntRect v = visibleIn(l, priorityOffset_), c = tileRect(column, row);
  const int dx = std::max({0, v.x - c.right(), c.x - v.right()}), dy = std::max({0, v.y - c.bottom(), c.y - v.bottom()});
  double d = std::max(dx, dy);
  // cc's TilePriority: the tiles the scroll is heading for come before those it leaves behind.
  if ((lastDirection_.y > 0 && c.y >= v.bottom()) || (lastDirection_.y < 0 && c.bottom() <= v.y)) d *= 0.5;
  return d;
}

void LayerTreeHost::evictFor(Commit& c, const Layer& keepLayer) {
  const int64_t tileBytes = static_cast<int64_t>(tile_.width) * tile_.height * 4;
  while (bytes_ + tileBytes > kTileBudgetBytes) {
    Layer* worst = nullptr;
    std::pair<int, int> worstTile;
    double worstPriority = 0;
    for (auto& l : layers_)
      for (const auto& t : l->tiles) {
        const double p = priority(*l, t.second, t.first);
        if (p > worstPriority) worst = l.get(), worstTile = t, worstPriority = p;
      }
    if (!worst) return;   // everything held is visible: the budget gives way
    (void)keepLayer;
    c.tiles.push_back({{worst->spec.id, worstTile.second, worstTile.first}, {}});
    worst->tiles.erase(worstTile);
    bytes_ -= tileBytes;
  }
}

void LayerTreeHost::rasterTile(Layer& l, int column, int row, Commit& c, std::optional<gfx::IntRect> part) {
  const double start = monotonicNow();
  const bool whole = !part;
  const gfx::IntRect cell = part ? *part : tileRect(column, row);
  const int m = l.margin;
  const gfx::IntSize size(cell.width + 2 * m, cell.height + 2 * m);
  if (!scratch_ || scratch_->pixelWidth() != size.width || scratch_->pixelHeight() != size.height) {
    scratchExt_.reset();
    scratch_ = std::make_unique<::Canvas>(::Canvas::createVirtual(size.width, size.height));
    scratchExt_ = std::make_unique<gfx::ExtCanvas>(*scratch_);
  }
  if (!l.spec.opaque) scratchExt_->clear(gfx::Color::transparent());
  paint::RasterOptions options;
  options.translationInvariant = true;
  options.deviceScaleFactor = dsf_;
  options.origin = gfx::IntPoint(cell.x - m, cell.y - m);
  options.baseBackground = l.spec.opaque ? gfx::Color::white() : gfx::Color::transparent();
  paint::rasterize(*l.list, *scratchExt_, options);
  TileUpdate t;
  t.key = {l.spec.id, column, row};
  t.pixels.rect = cell;
  t.pixels.rgba.resize(static_cast<size_t>(cell.width) * cell.height * 4);
  const uint8_t* pixels = scratch_->pixelData();
  const size_t stride = static_cast<size_t>(size.width) * 4, rowBytes = static_cast<size_t>(cell.width) * 4;
  for (int y = 0; y < cell.height; ++y)
    std::memcpy(t.pixels.rgba.data() + static_cast<size_t>(y) * rowBytes, pixels + static_cast<size_t>(y + m) * stride + static_cast<size_t>(m) * 4, rowBytes);
  c.tiles.push_back(std::move(t));
  l.dirty.erase({row, column});
  if (whole && l.tiles.insert({row, column}).second) bytes_ += static_cast<int64_t>(tile_.width) * tile_.height * 4;
  ++(l.spec.kind == LayerKind::Scrollbar ? counters_.scrollbarTiles : counters_.tiles);
  counters_.pixels += static_cast<uint64_t>(cell.width) * cell.height;
  counters_.ms += (monotonicNow() - start) * 1000.0;
}

void LayerTreeHost::commit(Commit& c, gfx::Point scroll, const paint::DisplayList& reference, bool scrollOnly) {
  c.layered = true;
  c.tileSize = tile_;
  c.layers = specs_;
  for (const TileKey& k : drops_) c.tiles.push_back({k, {}});
  drops_.clear();
  // What the commit needs: every tile of the layers above the bottom one (they are small and the patches assume them), and
  // the bottom layer's tiles visible where the compositor is now (cc's tiles required for activation).
  for (auto& l : layers_) {
    if (l->spec.fromPatches) continue;   // drawn from the patches
    // Each layer's tiles visible at the committed offset and where the compositor is (two places while it is ahead); the rest
    // of the interest rect comes from raster-ahead.
    const std::vector<gfx::IntRect> needs = {l->spec.bounds.intersection(visibleIn(*l, scroll)), l->spec.bounds.intersection(visibleIn(*l, priorityOffset_))};
    // Changed tiles: the changed part again (cc's partial raster), or, far from the viewport with much changed, dropped.
    for (auto it = l->dirty.begin(); it != l->dirty.end();) {
      const auto [row, column] = it->first;
      std::vector<gfx::IntRect> parts = std::move(it->second);
      ++it;
      mergeRects(parts, 4);
      int64_t area = 0;
      for (const gfx::IntRect& part : parts) area += static_cast<int64_t>(part.width) * part.height;
      const gfx::IntRect cell = tileRect(column, row);
      const bool visible = std::any_of(needs.begin(), needs.end(), [&](const gfx::IntRect& n) { return cell.intersects(n); });
      if (visible || area * 4 < static_cast<int64_t>(cell.width) * cell.height) {
        for (const gfx::IntRect& part : parts) rasterTile(*l, column, row, c, part);
      } else {
        c.tiles.push_back({{l->spec.id, column, row}, {}});
        l->tiles.erase({row, column});
        l->dirty.erase({row, column});
        bytes_ -= static_cast<int64_t>(tile_.width) * tile_.height * 4;
      }
    }
    for (const gfx::IntRect& n : needs) {
      if (n.isEmpty()) continue;
      for (int row = n.y / tile_.height - (n.y < 0); row * tile_.height < n.bottom(); ++row)
        for (int column = n.x / tile_.width - (n.x < 0); column * tile_.width < n.right(); ++column)
          if (!l->tiles.count({row, column}) && l->inks(column, row, tileRect(column, row))) {
            evictFor(c, *l);
            rasterTile(*l, column, row, c);
          }
    }
  }
  // The patches: a full repaint at `scroll` over every layer above the bottom one, exact where those layers blend.
  // A layer that reads its backdrop is repainted whole in one canvas: a backdrop filter reads around each pixel within its
  // element (Filter Effects 2 §3), so a piece of it rasterized alone would see less backdrop than the full repaint does.
  // The other layers' ink is repainted outside those.
  std::vector<gfx::IntRect> whole, region;
  const gfx::IntRect page(gfx::IntPoint(), viewport_);
  for (size_t i = 1; i < layers_.size(); ++i) {
    const LayerSpec& l = layers_[i]->spec;
    const gfx::IntRect clip = layerClip(l, scroll, dsf_, page);
    if (l.fromPatches) {
      const gfx::IntRect r = l.bounds.moved(layerOffset(l, scroll, dsf_)).intersection(clip);
      if (!r.isEmpty()) whole.push_back(r);
      continue;
    }
    for (const auto& [tile, ink] : layers_[i]->ink) {
      const gfx::IntRect r = ink.moved(layerOffset(l, scroll, dsf_)).intersection(clip);
      if (!r.isEmpty()) region.push_back(r);
    }
  }
  for (bool merged = true; merged;) {   // overlapping wholes become one
    merged = false;
    for (size_t a = 0; a < whole.size() && !merged; ++a)
      for (size_t b = a + 1; b < whole.size() && !merged; ++b)
        if (whole[a].intersects(whole[b])) {
          whole[a] = whole[a].unionRect(whole[b]);
          whole.erase(whole.begin() + static_cast<std::ptrdiff_t>(b));
          merged = true;
        }
  }
  mergeRects(region, 8);
  // While the root scrolls the patches over the other layers wait (they only make the frame exact, which a frame of a moving
  // page is not anyway: Wikipedia repainted its sticky header and sidebars at every offset, 12 ms an engine frame); the layers
  // that read their backdrop show nothing but their patches and are repainted at every offset.
  const bool scrolling = scroll != lastCommitScroll_;
  lastCommitScroll_ = scroll;
  const bool partial = scrolling && (scrollOnly || !patchesStale_);
  if (partial) region.clear();
  for (const gfx::IntRect& w : whole) {
    std::vector<gfx::IntRect> outside;
    for (const gfx::IntRect& r : region)
      for (const gfx::IntRect& piece : subtractRect(r, w)) outside.push_back(piece);
    region = std::move(outside);
  }
  region.insert(region.end(), whole.begin(), whole.end());
  // Kept while nothing they show changed: a hover in the bottom layer away from the overlays leaves them as they are (with
  // the reach of the overlays' backdrop filters around each change).
  bool keep = !patchesStale_ && !patchesPartial_ && scroll == lastPatchScroll_;
  if (keep && !bottomChanges_.empty() && !layers_.empty()) {
    int reach = 0;
    for (size_t i = 1; i < layers_.size(); ++i) reach = std::max(reach, layers_[i]->margin);
    const gfx::IntPoint at = layerOffset(layers_[0]->spec, scroll, dsf_);
    for (const gfx::IntRect& change : bottomChanges_) {
      const gfx::IntRect moved = change.moved(at).inflated(reach, reach);
      for (const gfx::IntRect& r : region) keep = keep && !moved.intersects(r);
    }
  }
  bottomChanges_.clear();
  c.keepPatches = keep;
  if (keep) return;
  for (const gfx::IntRect& r : region) {
    ::Canvas canvas = ::Canvas::createVirtual(r.width, r.height);
    gfx::ExtCanvas ext(canvas);
    paint::RasterOptions options;
    options.translationInvariant = true;
    options.deviceScaleFactor = dsf_;
    options.origin = r.origin();
    paint::rasterize(reference, ext, options);
    Pixels p;
    p.rect = r;
    p.rgba.assign(canvas.pixelData(), canvas.pixelData() + static_cast<size_t>(r.width) * r.height * 4);
    c.patches.push_back(std::move(p));
  }
  c.patchesPartial = partial;
  patchesPartial_ = partial;
  patchesStale_ = false;
  lastPatchScroll_ = scroll;
}

bool LayerTreeHost::nextAhead(Layer*& layer, int& column, int& row, double* priorityOut) {
  layer = nullptr;
  double best = 0;
  const int64_t tileBytes = static_cast<int64_t>(tile_.width) * tile_.height * 4;
  for (auto& l : layers_) {
    const gfx::IntRect b = l->spec.bounds;
    if (b.isEmpty() || l->spec.fromPatches) continue;
    for (int r = b.y / tile_.height - (b.y < 0); r * tile_.height < b.bottom(); ++r)
      for (int col = b.x / tile_.width - (b.x < 0); col * tile_.width < b.right(); ++col) {
        if (l->tiles.count({r, col}) || !l->inks(col, r, tileRect(col, r))) continue;
        const double p = priority(*l, col, r);
        if (!layer || p < best) layer = l.get(), column = col, row = r, best = p;
      }
  }
  if (!layer) return false;
  if (priorityOut) *priorityOut = best;
  if (bytes_ + tileBytes <= kTileBudgetBytes) return true;
  // Full: only a tile nearer than the farthest one held is worth an eviction.
  for (auto& l : layers_)
    for (const auto& t : l->tiles)
      if (priority(*l, t.second, t.first) > best) return true;
  layer = nullptr;
  return false;
}

bool LayerTreeHost::hasPendingRaster() {
  Layer* layer;
  int column, row;
  return nextAhead(layer, column, row);
}

bool LayerTreeHost::rasterAhead(Commit& c) {
  Layer* layer;
  int column, row;
  c.tileSize = tile_;
  if (!nextAhead(layer, column, row)) return false;
  evictFor(c, *layer);
  rasterTile(*layer, column, row, c);
  return true;
}

bool LayerTreeHost::rasterSoon(Commit& c) {
  Layer* layer;
  int column, row;
  double p = 0;
  c.tileSize = tile_;
  if (!nextAhead(layer, column, row, &p) || p > viewport_.height / 2.0) return false;
  evictFor(c, *layer);
  rasterTile(*layer, column, row, c);
  return true;
}

LayerTreeHost::Counters LayerTreeHost::takeCounters() {
  Counters out = counters_;
  counters_ = Counters();
  return out;
}

}  // namespace web::browser::compositor
