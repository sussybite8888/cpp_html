// outline painting (CSS UI 4 §4.3, Blink's OutlinePainter): every outline-style around the border edge moved by
// outline-offset, following border-radius, and the focus ring of `outline-style: auto`.
#pragma once

#include "gfx/color.h"
#include "paint/box/box_geometry.h"
#include "paint/paint_context.h"

namespace web::paint::box {

// Paints the outline of a box whose border-edge rounded rectangle is `borderEdge`. Does nothing for outline-style none.
void paintOutline(PaintContext&, const style::ComputedStyle&, const gfx::RoundedRect& borderEdge, gfx::Color currentColor);

// The distance the outline reaches beyond the border edge (0 when there is none): offset plus width, or the focus ring.
float outlineReach(const style::ComputedStyle&);

// Blink's focus ring widths for `outline-style: auto` at zoom `zoom`: the dark outer ring is two thirds of the
// 3px total and the white inner ring one third.
struct FocusRingWidths {
  float outer, inner;
};
FocusRingWidths focusRingWidths(float zoom);

}  // namespace web::paint::box
