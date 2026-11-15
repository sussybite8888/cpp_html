// Background painting (CSS Backgrounds 3 §2, Compositing 1 §3 background-blend-mode): the color and every image layer
// with clip, origin, size, position, repeat (repeat, no-repeat, space, round), attachment (scroll, fixed, local) and
// background-clip: text. The tile geometry is a pure function so it is unit tested without a document.
#pragma once

#include <optional>

#include "gfx/geometry.h"
#include "gfx/image.h"
#include "paint/box/box_geometry.h"
#include "paint/paint_context.h"
#include "style/types/backgrounds.h"

namespace web::paint::box {

// Where the tiles of one background layer go.
struct TileGeometry {
  gfx::Rect tile;           // the first tile: origin = resolved background-position, size = resolved background-size
  gfx::Size spacing;        // gap between tiles (background-repeat: space)
  bool repeatX = false, repeatY = false;
  bool empty = false;       // nothing to paint (degenerate positioning area or tile)
};

// CSS Backgrounds 3 §3.5-§3.9 with the CSS Images 3 §5.3 default sizing algorithm: `intrinsic` is the image's
// intrinsic size and ratio in CSS px (empty for gradients), `positioningArea` the background positioning area.
TileGeometry computeTileGeometry(const style::FillLayer&, const gfx::IntrinsicSize& intrinsic, const gfx::Rect& positioningArea);

struct BackgroundOptions {
  bool paintColor = true;                    // false for the box whose background became the canvas background
  std::optional<gfx::Rect> positioningArea;  // overrides every layer's origin box (canvas: the root element's box)
  std::optional<gfx::Rect> paintingArea;     // overrides every layer's clip (canvas: all that is visible)
};

// Paints background-color and the image layers (bottom layer first) of `fragment`.
void paintBackground(PaintContext&, const layout::PhysicalBoxFragment&, layout::PhysicalOffset offset, const BoxGeometry&,
                     const style::ComputedStyle&, gfx::Color currentColor, const BackgroundOptions&);

// The glyph outlines of the text inside `fragment`, in the current transform space (background-clip: text).
gfx::Path textClipPath(const layout::PhysicalBoxFragment&, layout::PhysicalOffset offset);

// The viewport rectangle in the current transform space (the positioning area of background-attachment: fixed).
gfx::Rect viewportInLocalSpace(const PaintContext&);
// What of the canvas can ever be visible, in the current transform space: the viewport, or the whole document when painting
// for the compositor (every scroll offset).
gfx::Rect canvasAreaInLocalSpace(const PaintContext&);

}  // namespace web::paint::box
