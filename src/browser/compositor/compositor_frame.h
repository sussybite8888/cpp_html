// What crosses from the engine thread to the compositor (docs/design/compositor.md §2): a Commit, Chrome's commit of the
// main frame's layer list, property-tree state and raster output to the impl thread. Everything here is plain data owned by
// the message: pixels are copied out of the engine's cpp_canvas surfaces, sticky constraints are copied values, nothing
// points back into the engine. Scroll offsets go the other way as a ScrollSync.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "gfx/color.h"
#include "gfx/geometry.h"
#include "layout/fragment/fragment_data.h"

namespace web::browser::compositor {

// Straight-alpha RGBA rows of `rect` (device px), tightly packed.
struct Pixels {
  gfx::IntRect rect;
  std::vector<uint8_t> rgba;
};

// How a layer moves when the root scroller scrolls (Blink's property-tree state of the layer, reduced to what the
// compositor animates): with the root's scroll offset, plus each sticky translation from the root down to the layer's.
enum class LayerKind : uint8_t {
  Contents,   // the root scroller's contents (document space): moves by the scroll offset
  Fixed,      // viewport space: does not move
  Sticky,     // under sticky translations (CSS Position 3 §3.4) whose scroll container is the viewport
  Scrollbar,  // the viewport's overlay scrollbar thumb: moves along its track
};

struct StickyNode {
  layout::StickyConstraints constraints;  // copied; computeOffset reads only the rectangles
  gfx::Point recordedOffset;              // the stick offset the recording has baked in (CSS px)
};

// The thumb of the viewport's vertical overlay scrollbar (paint/scroll/scroll_painter.cpp paintThumb): the compositor moves
// the texture recorded at `recordedOffset` to where the thumb is at the current offset.
struct ScrollbarTrack {
  float trackStart = 0, trackLength = 0, thumbLength = 0;  // CSS px along the track
  float visible = 0, content = 0, minOffset = 0;
  float recordedOffset = 0;
  bool vertical = true;
};

struct LayerSpec {
  uint32_t id = 0;              // stable while the layer keeps its place and kind (tiles are keyed by it)
  LayerKind kind = LayerKind::Contents;
  bool scrollsWithRoot = false; // Contents, and Sticky inside the scrolling contents
  bool opaque = false;          // the bottom layer: rasterized over the base background
  gfx::IntRect bounds;          // device px in the layer's space: what is recorded (tiles never reach past it)
  std::vector<StickyNode> sticky;  // outermost first
  ScrollbarTrack scrollbar;
  // The layer's clip (cc's clip node): CSS px in the document (moves with the scroll offset) or in the viewport.
  std::optional<gfx::Rect> clip;
  bool clipScrolls = false;
  // It reads the layers below (a backdrop filter, a blend mode), which a texture copy cannot: it has no tiles and shows the
  // patches (the engine's full repaint at the committed offset) over its area, moved with it.
  bool fromPatches = false;
};

// The layer's clip in the page area (device px) when the root scroller is at `scroll`; the whole page area without one.
gfx::IntRect layerClip(const LayerSpec&, gfx::Point scroll, float deviceScaleFactor, const gfx::IntRect& page);

struct TileKey {
  uint32_t layer = 0;
  int32_t column = 0, row = 0;
  bool operator==(const TileKey&) const = default;
};

// A rasterized tile (empty pixels: the tile is dropped).
struct TileUpdate {
  TileKey key;
  Pixels pixels;
};

// The engine's view of the root scroller when it committed.
struct ScrollState {
  gfx::Point offset, minimum, maximum;  // CSS px
  uint64_t appliedSync = 0;             // the newest ScrollSync the engine applied before this commit
};

// Where the compositor may not scroll by itself (Chrome's MainThreadScrollingReasons and non-fast scrollable regions):
// the wheel goes to the engine, which dispatches a cancelable event and scrolls.
struct ScrollHitRegions {
  bool everywhere = false;   // a blocking wheel listener on window, document, <html> or <body>
  bool rootSnaps = false;    // the root scroller snaps (CSS Scroll Snap 1): the engine chooses where a scroll ends
  // Rectangles in document space when the flag is set (they move with the root scroller), viewport space otherwise.
  std::vector<std::pair<gfx::Rect, bool>> blocking;     // boxes with a non-passive wheel listener and what they hold
  std::vector<std::pair<gfx::Rect, bool>> mainThread;   // frames the compositor does not scroll
  // Scrollers inside the page that can move along x, along y: a wheel along an axis a scroller under it cannot move in
  // chains to the root (scroll_input.cpp; cc chains on the impl thread too), so only those axes go to the engine.
  std::vector<std::pair<gfx::Rect, bool>> scrollersX, scrollersY;
};

struct Commit {
  uint64_t frame = 0;           // 0: tiles from raster-ahead only
  float deviceScaleFactor = 1;
  gfx::IntSize viewportPixels;  // the page area (device px)
  int stripPixels = 0;          // the address strip above it
  gfx::IntSize tileSize;        // device px of every tile (layer space grid anchored at 0, 0)
  gfx::Color background;        // the page's background: what shows where a tile is missing (checkerboard)
  uint32_t wheelId = 0;         // html_view --bench: the newest wheel event the engine handled before this commit
  // Layered: the compositor draws `layers` and may scroll the root itself. Otherwise `reason` says why not and the page
  // is the flat texture the engine damage-paints (the view-perf path).
  bool layered = false;
  std::string reason;
  ScrollState scroll;
  ScrollHitRegions regions;
  std::vector<LayerSpec> layers;  // paint order
  std::vector<TileUpdate> tiles;
  // Layered: the page as a full repaint shows it at scroll.offset, over every layer but the bottom one. Drawn instead of
  // those layers while the compositor's offset equals scroll.offset, so a settled frame is exactly a full repaint.
  std::vector<Pixels> patches;
  bool keepPatches = false;          // the compositor's patches are still those of this commit
  // While the root scrolls, only the layers that read their backdrop are repainted (they show nothing else); the patches over
  // the other layers wait until the scroll pauses, and the frame is drawn from the layers until then.
  bool patchesPartial = false;
  std::vector<Pixels> flat;          // flat: the parts of the page texture that changed (viewport device px)
  std::optional<Pixels> strip;       // the address strip, when it changed
  bool resized = false;              // sizes changed: every texture is rebuilt
};

// A scroll of the root scroller the compositor did, sent back to the engine (Chrome's scroll deltas in BeginMainFrame). The
// engine applies the pending ones at the start of its next rendering update, before the scroll steps (HTML §8.1.7.3).
struct ScrollSync {
  uint64_t id = 0;
  gfx::Point delta;   // CSS px
};

// Where a layer's (0, 0) is in the page area (device px) when the root scroller is at `scroll`: the scroll offset for what
// scrolls with it, each sticky translation's change since the recording (StickyConstraints::computeOffset, as cc does),
// the scrollbar thumb's travel along its track. Shared by the compositor and the engine's tile priorities.
gfx::IntPoint layerOffset(const LayerSpec&, gfx::Point scroll, float deviceScaleFactor);

}  // namespace web::browser::compositor
