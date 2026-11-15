// LayerTreeHost (docs/design/compositor.md §3-§4; Chrome's LayerTreeHost, PictureLayerTiling and TileManager on the engine
// side): turns the frame's composited paint into layers, keeps which tiles of each layer the compositor holds, rasterizes
// the tiles a commit needs (the visible ones) and, between frames, the others nearest to the viewport first, within the
// tile memory budget, evicting the farthest. It runs on the engine thread, which owns cpp_canvas (ARCHITECTURE.md §16).
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/ref_counted.h"
#include "browser/compositor/compositor_frame.h"
#include "browser/interactive/damage.h"
#include "canvas.h"
#include "gfx/canvas_ext.h"
#include "paint/compositing.h"

namespace web::layout {
class LayoutView;
}
namespace web::paint {
class PropertyTrees;
}

namespace web::browser::compositor {

class LayerTreeHost {
 public:
  static constexpr int kTileHeight = 256;                   // device px; tiles span the viewport's width (cc's GPU raster tiles)
  static constexpr int64_t kTileBudgetBytes = 128ll << 20;  // an 8 GB machine: about 48 tiles of 2560 px

  LayerTreeHost();
  ~LayerTreeHost();
  LayerTreeHost(const LayerTreeHost&) = delete;
  LayerTreeHost& operator=(const LayerTreeHost&) = delete;

  // The surface changed size or scale: every tile is gone.
  void reset(float deviceScaleFactor, gfx::IntSize viewportPixels);
  gfx::IntSize tileSize() const { return tile_; }

  // Builds the layers of a frame painted for compositing at `scroll` (CSS px; the paint has it at zero) and invalidates the
  // tiles whose content changed. False with `reason` when the frame cannot be composited.
  bool update(const paint::CompositedPaint&, const paint::PropertyTrees&, const layout::LayoutView&, gfx::Point scroll,
              gfx::Rect interestRect, std::string* reason);
  // The newest offset the compositor has shown (tiles are prioritized around it; the engine's own offset trails it).
  void setPriorityOffset(gfx::Point scroll) { priorityOffset_ = scroll; }
  // Fills the commit: layer specs, the tiles every layer needs at the priority offset (and every tile of the layers that
  // move with nothing), the evictions, and the patches at `scroll`. The paint's reference list draws the patches.
  // `scrollOnly`: nothing but scrolls changed the page since the last commit (what changed above the bottom layer, the scrollbar
  // thumb and the sticky offsets, follows from the scroll).
  void commit(Commit&, gfx::Point scroll, const paint::DisplayList& reference, bool scrollOnly = false);
  // The last commit left the patches over the layers that do not read their backdrop for later: the root was scrolling.
  // The next commit at an unchanged offset makes them.
  bool patchesPartial() const { return patchesPartial_; }
  // Raster-ahead: the next missing tile within the interest rect and the budget, nearest the viewport first; an eviction
  // may come with it. False when nothing is left to do.
  bool rasterAhead(Commit&);
  // The same for the tiles the compositor shows or is about to (cc's NOW and SOON bins: within a viewport ahead of the scroll,
  // half a viewport behind): the engine rasterizes them before it services an animation frame. False when none is missing.
  bool rasterSoon(Commit&);
  bool hasPendingRaster();

  // Counters for html_view --bench: tiles rasterized and their device px since the last call.
  struct Counters {
    uint64_t tiles = 0, pixels = 0;
    uint64_t scrollbarTiles = 0;   // of the scrollbar layer (its thumb is recorded again at each offset)
    double ms = 0;
  };
  Counters takeCounters();
  const std::vector<LayerSpec>& layers() const;

 private:
  struct Layer;
  void rasterTile(Layer&, int column, int row, Commit&, std::optional<gfx::IntRect> part = std::nullopt);
  void evictFor(Commit&, const Layer& keep);
  bool nextAhead(Layer*& layer, int& column, int& row, double* priority = nullptr);
  double priority(const Layer&, int column, int row) const;
  gfx::IntRect visibleIn(const Layer&, gfx::Point scroll) const;   // the viewport in the layer's device space
  gfx::IntRect tileRect(int column, int row) const;

  float dsf_ = 0;
  gfx::IntSize viewport_, tile_;
  std::vector<std::unique_ptr<Layer>> layers_;
  std::vector<LayerSpec> specs_;
  std::vector<TileKey> drops_;   // tiles invalidated or gone since the last commit
  gfx::Point priorityOffset_, lastScroll_, lastDirection_;
  int64_t bytes_ = 0;
  std::unique_ptr<::Canvas> scratch_;
  std::unique_ptr<gfx::ExtCanvas> scratchExt_;
  gfx::Point lastPatchScroll_, lastCommitScroll_;
  bool patchesStale_ = true, patchesPartial_ = false;
  std::vector<gfx::IntRect> bottomChanges_;   // what changed in the bottom layer since the last commit (its device px)
  Counters counters_;
};

}  // namespace web::browser::compositor
