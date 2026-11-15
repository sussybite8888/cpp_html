// The compositor (see compositor.h, docs/design/compositor.md).
#include "browser/compositor/compositor.h"

#include <algorithm>
#include <cmath>

#include "base/time.h"
#include "browser/interactive/presenter.h"

namespace web::browser::compositor {

namespace {

gfx::Point clampTo(gfx::Point p, const ScrollState& s) {
  return {std::clamp(std::round(p.x), s.minimum.x, std::max(s.minimum.x, s.maximum.x)),
          std::clamp(std::round(p.y), s.minimum.y, std::max(s.minimum.y, s.maximum.y))};
}

int toDevice(float css, float dsf) { return static_cast<int>(std::lround(static_cast<double>(css) * dsf)); }

// paint/scroll/scroll_painter.cpp paintThumb: where the thumb starts along its track at scroll offset `offset`.
float thumbPosition(const ScrollbarTrack& t, float offset) {
  if (!(t.content > t.visible)) return 0;
  return std::clamp((offset - t.minOffset) / (t.content - t.visible) * (t.trackLength - t.thumbLength), 0.0f, t.trackLength - t.thumbLength);
}

}  // namespace

gfx::IntRect layerClip(const LayerSpec& l, gfx::Point scroll, float dsf, const gfx::IntRect& page) {
  if (!l.clip) return page;
  const gfx::Rect c = l.clipScrolls ? l.clip->moved(gfx::Point(-scroll.x, -scroll.y)) : *l.clip;
  return gfx::enclosingIntRect(gfx::Rect(c.x * dsf, c.y * dsf, c.width * dsf, c.height * dsf)).moved(page.origin()).intersection(page);
}

Compositor::Compositor(Presenter& presenter) : presenter_(presenter) {}

Compositor::~Compositor() { dropAll(); }

uint32_t Compositor::texture(gfx::IntSize size, bool) {
  auto it = free_.find({size.width, size.height});
  if (it != free_.end()) {
    const uint32_t id = it->second;
    free_.erase(it);
    return id;
  }
  return presenter_.createTexture(size);
}

void Compositor::release(uint32_t id, gfx::IntSize size) {
  if (!id) return;
  // A few spare textures of each size spare the allocations of the next tiles; the rest go.
  if (free_.count({size.width, size.height}) < 8) free_.emplace(std::make_pair(size.width, size.height), id);
  else presenter_.destroyTexture(id);
}

void Compositor::damage(const gfx::IntRect& r) { damage_ = damage_.unionRect(r); }

void Compositor::upload(uint32_t id, const Pixels& p, gfx::IntPoint at) {
  if (p.rgba.empty() || p.rect.isEmpty()) return;
  presenter_.updateTexture(id, gfx::IntRect(at.x, at.y, p.rect.width, p.rect.height), p.rgba.data(), p.rect.width * 4);
  ++uploadsSinceDraw_;
}

void Compositor::dropAll() {
  for (auto& [key, t] : tiles_) presenter_.destroyTexture(t.id);
  tiles_.clear();
  for (auto* list : {&patches_, &flat_})
    for (auto& [t, r] : *list) presenter_.destroyTexture(t.id);
  patches_.clear();
  flat_.clear();
  if (page_) presenter_.destroyTexture(page_->id);
  if (strip_) presenter_.destroyTexture(strip_->id);
  page_.reset();
  strip_.reset();
  for (auto& [size, id] : free_) presenter_.destroyTexture(id);
  free_.clear();
}

void Compositor::apply(Commit&& c) {
  needsDraw_ = true;
  if (c.resized) dropAll(), fullDamage_ = true;
  const gfx::IntPoint page(0, commit_.stripPixels);
  if (c.strip && !c.strip->rect.isEmpty()) {
    damage(c.strip->rect);
    const gfx::IntSize size = c.strip->rect.size();
    if (strip_ && strip_->size != size) presenter_.destroyTexture(strip_->id), strip_.reset();
    if (!strip_) strip_ = Texture{presenter_.createTexture(size), size};
    upload(strip_->id, *c.strip, {0, 0});
  }
  // Tiles (raster-ahead between frames arrives as a commit without a frame).
  for (TileUpdate& t : c.tiles) {
    const auto key = std::make_tuple(t.key.layer, t.key.column, t.key.row);
    auto it = tiles_.find(key);
    if (t.pixels.rgba.empty() || t.pixels.rect.isEmpty()) {
      if (it != tiles_.end()) release(it->second.id, it->second.size), tiles_.erase(it);
      continue;
    }
    // A whole tile, or the changed part of one held (partial raster): pixels.rect is in the layer's space.
    const gfx::IntRect cell(t.key.column * c.tileSize.width, t.key.row * c.tileSize.height, c.tileSize.width, c.tileSize.height);
    for (const LayerSpec& l : commit_.layers)
      if (l.id == t.key.layer) damage((t.pixels.rect.isEmpty() ? cell : t.pixels.rect).moved(layerOffset(l, offset_, commit_.deviceScaleFactor) + page));
    if (t.pixels.rect != cell) {
      if (it != tiles_.end() && cell.contains(t.pixels.rect)) upload(it->second.id, t.pixels, t.pixels.rect.origin() - cell.origin());
      continue;
    }
    const gfx::IntSize size = cell.size();
    if (it != tiles_.end() && it->second.size != size) release(it->second.id, it->second.size), tiles_.erase(it), it = tiles_.end();
    if (it == tiles_.end()) it = tiles_.emplace(key, Texture{texture(size, false), size}).first;
    upload(it->second.id, t.pixels, {0, 0});
  }
  if (c.frame == 0) return;
  // A new layer list, patches or flat page: drawn whole (the offset may move too).
  fullDamage_ = true;
  // The page itself: the flat texture or the layers' patches.
  auto replace = [&](std::vector<std::pair<Texture, gfx::IntRect>>& list, std::vector<Pixels>& pixels) {
    for (auto& [t, r] : list) release(t.id, t.size);
    list.clear();
    for (Pixels& p : pixels) {
      if (p.rect.isEmpty()) continue;
      Texture t{texture(p.rect.size(), false), p.rect.size()};
      upload(t.id, p, {0, 0});
      list.emplace_back(t, p.rect);
    }
  };
  if (c.layered) {
    if (page_) presenter_.destroyTexture(page_->id), page_.reset();
    if (!c.keepPatches) replace(patches_, c.patches), patchesPartial_ = c.patchesPartial;
    // Layers gone from the list take their tiles with them.
    for (auto it = tiles_.begin(); it != tiles_.end();) {
      const bool live = std::any_of(c.layers.begin(), c.layers.end(), [&](const LayerSpec& l) { return l.id == std::get<0>(it->first); });
      if (live) ++it;
      else release(it->second.id, it->second.size), it = tiles_.erase(it);
    }
  } else {
    for (auto& [key, t] : tiles_) release(t.id, t.size);
    tiles_.clear();
    replace(patches_, c.patches);
    patchesPartial_ = false;
    if (page_ && page_->size != c.viewportPixels) presenter_.destroyTexture(page_->id), page_.reset();
    if (!page_) page_ = Texture{presenter_.createTexture(c.viewportPixels), c.viewportPixels};
    for (const Pixels& p : c.flat) upload(page_->id, p, p.rect.origin());
  }
  // Chrome's scroll offset reconciliation (cc's SyncedScrollOffset): the engine's offset plus what was scrolled here that it
  // has not applied yet. Without impl scrolling (flat) the engine's offset is the truth.
  gfx::Point pending = unsent_;
  std::erase_if(unacknowledged_, [&](const auto& s) { return s.first <= c.scroll.appliedSync; });
  for (const auto& [id, delta] : unacknowledged_) pending = pending + delta;
  if (!c.layered) {
    unacknowledged_.clear();
    unsent_ = {};
    pending = {};
    animation_.reset();
  }
  c.tiles.clear();
  c.patches.clear();
  c.flat.clear();
  c.strip.reset();
  commit_ = std::move(c);
  offset_ = clampTo(commit_.scroll.offset + pending, commit_.scroll);
}

void Compositor::setOffset(gfx::Point offset) {
  const gfx::Point clamped = clampTo(offset, commit_.scroll);
  if (clamped == offset_) return;
  fullDamage_ = true;
  unsent_ = unsent_ + (clamped - offset_);
  offset_ = clamped;
  needsDraw_ = true;
}

bool Compositor::hits(const std::vector<std::pair<gfx::Rect, bool>>& regions, gfx::Point viewportPoint) const {
  for (const auto& [rect, scrolls] : regions)
    if (rect.contains(scrolls ? viewportPoint + offset_ : viewportPoint)) return true;
  return false;
}

bool Compositor::scrollByWheel(const PlatformWheelEvent& w, double nowSeconds) {
  auto toEngine = [&](std::string reason) {
    mainThreadReason_ = std::move(reason);
    ++mainThreadWheels_;
    return false;
  };
  if (!commit_.layered) return toEngine(commit_.reason.empty() ? "no layered frame yet" : commit_.reason);
  // Zoom and the horizontal shift gesture are the engine's (EventHandler).
  if (w.modifiers & (kModifierControl | kModifierMeta | kModifierShift)) return toEngine("modified wheel");
  const ScrollHitRegions& r = commit_.regions;
  if (r.everywhere) return toEngine("blocking wheel listener on the document");
  if (hits(r.blocking, w.position)) return toEngine("blocking wheel listener");
  if (hits(r.mainThread, w.position)) return toEngine("frame the compositor does not scroll");
  if ((w.deltaX != 0 && hits(r.scrollersX, w.position)) || (w.deltaY != 0 && hits(r.scrollersY, w.position)))
    return toEngine("scroller the compositor does not scroll");
  if (r.rootSnaps) return toEngine("root scroll snapping");
  // UI Events: positive deltas scroll right and down; a notch is a line of 40 px (ScrollManager's line).
  const double scale = w.precise ? 1.0 : 40.0;
  const gfx::Point delta(static_cast<float>(w.deltaX * scale), static_cast<float>(w.deltaY * scale));
  if (w.precise) {
    animation_.reset();
    setOffset(offset_ + delta);
    return true;
  }
  // Wheel notches animate as on the engine (scroll_input.cpp: InverseDelta, retargeted while it runs).
  const double nowMs = nowSeconds * 1000.0;
  const gfx::Point target = clampTo((animation_ ? animation_->target() : offset_) + delta, commit_.scroll);
  if (animation_) animation_->retarget(nowMs, target);
  else animation_.emplace(offset_, target, nowMs, DurationBehavior::InverseDelta);
  needsDraw_ = true;
  return true;
}

std::optional<ScrollSync> Compositor::takeScrollSync() {
  if (unsent_ == gfx::Point()) return std::nullopt;
  ScrollSync sync{nextSync_++, unsent_};
  unacknowledged_.emplace_back(sync.id, unsent_);
  unsent_ = {};
  return sync;
}

bool Compositor::isSettled() const {
  return !animation_ && unacknowledged_.empty() && unsent_ == gfx::Point() && offset_ == commit_.scroll.offset;
}

gfx::IntPoint layerOffset(const LayerSpec& l, gfx::Point scroll, float dsf) {
  gfx::Point css;
  if (l.scrollsWithRoot) css = gfx::Point(-scroll.x, -scroll.y);
  for (const StickyNode& s : l.sticky) {
    const layout::PhysicalOffset now = s.constraints.computeOffset(scroll);
    css = css + gfx::Point(now.left.toFloat() - s.recordedOffset.x, now.top.toFloat() - s.recordedOffset.y);
  }
  if (l.kind == LayerKind::Scrollbar) {
    const ScrollbarTrack& t = l.scrollbar;
    const float along = thumbPosition(t, t.vertical ? scroll.y : scroll.x) - thumbPosition(t, t.recordedOffset);
    css = css + (t.vertical ? gfx::Point(0, along) : gfx::Point(along, 0));
  }
  return {toDevice(css.x, dsf), toDevice(css.y, dsf)};
}

Compositor::FrameStats Compositor::draw(double nowSeconds) {
  const double start = monotonicNow();
  FrameStats stats;
  if (animation_) {
    const double nowMs = nowSeconds * 1000.0;
    setOffset(animation_->valueAt(nowMs));
    if (animation_->finishedAt(nowMs)) animation_.reset();
  }
  needsDraw_ = false;
  presenter_.beginFrame();
  // What changed since the last frame, when the window keeps that frame (cc's partial swap); everything otherwise.
  const gfx::IntRect window(0, 0, commit_.viewportPixels.width, commit_.stripPixels + commit_.viewportPixels.height);
  const gfx::IntRect redraw = fullDamage_ || !presenter_.keepsFrame() ? window : damage_.intersection(window);
  fullDamage_ = false;
  damage_ = gfx::IntRect();
  const gfx::IntRect pageArea(0, commit_.stripPixels, commit_.viewportPixels.width, commit_.viewportPixels.height);
  const gfx::IntRect page = pageArea.intersection(redraw);
  if (!commit_.layered) {
    if (page_) presenter_.drawTexture(page_->id, gfx::IntRect(gfx::IntPoint(), page_->size), pageArea.origin(), page, false);
  } else {
    stats.settled = isSettled() && !patches_.empty() && !patchesPartial_;
    const gfx::IntSize tile = commit_.tileSize;
    for (size_t i = 0; i < commit_.layers.size(); ++i) {
      const LayerSpec& layer = commit_.layers[i];
      if (i > 0 && stats.settled) continue;   // the patches show these exactly
      const gfx::IntPoint at = layerOffset(layer, offset_, commit_.deviceScaleFactor) + pageArea.origin();
      const gfx::IntRect clip = layerClip(layer, offset_, commit_.deviceScaleFactor, pageArea).intersection(page).intersection(layer.bounds.moved(at));
      if (layer.fromPatches) {
        // What it shows is the engine's last full repaint of its area, moved as the layer moved since (exact once settled).
        const gfx::IntPoint moved = at - pageArea.origin() - layerOffset(layer, commit_.scroll.offset, commit_.deviceScaleFactor);
        for (const auto& [t, r] : patches_)
          presenter_.drawTexture(t.id, gfx::IntRect(gfx::IntPoint(), t.size), r.origin() + pageArea.origin() + moved, clip, false);
        continue;
      }
      const gfx::IntRect visible = gfx::IntRect(clip.x - at.x, clip.y - at.y, clip.width, clip.height).intersection(layer.bounds);
      if (visible.isEmpty() || tile.isEmpty()) continue;
      const auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
      for (int row = floorDiv(visible.y, tile.height); row * tile.height < visible.bottom(); ++row)
        for (int col = floorDiv(visible.x, tile.width); col * tile.width < visible.right(); ++col) {
          const gfx::IntRect cell(col * tile.width, row * tile.height, tile.width, tile.height);
          auto it = tiles_.find(std::make_tuple(layer.id, col, row));
          if (it != tiles_.end()) {
            presenter_.drawTexture(it->second.id, gfx::IntRect(gfx::IntPoint(), it->second.size), cell.origin() + at, clip, !layer.opaque);
            ++stats.tilesDrawn;
          } else if (layer.opaque) {
            // Checkerboarding: what has not been rasterized yet shows the page's background (Chrome's safe background color).
            const gfx::IntRect missing = cell.intersection(visible);
            presenter_.fillRect(gfx::IntRect(missing.x + at.x, missing.y + at.y, missing.width, missing.height), commit_.background);
            stats.checkerboard += static_cast<int64_t>(missing.width) * missing.height;
          }
        }
    }
    if (stats.settled)
      for (const auto& [t, r] : patches_) presenter_.drawTexture(t.id, gfx::IntRect(gfx::IntPoint(), t.size), r.origin() + pageArea.origin(), page, false);
  }
  if (strip_) presenter_.drawTexture(strip_->id, gfx::IntRect(gfx::IntPoint(), strip_->size), gfx::IntPoint(), gfx::IntRect(gfx::IntPoint(), strip_->size).intersection(redraw), false);
  presenter_.present();
  stats.uploads = uploadsSinceDraw_;
  uploadsSinceDraw_ = 0;
  stats.drawMs = (monotonicNow() - start) * 1000.0;
  return stats;
}

}  // namespace web::browser::compositor
