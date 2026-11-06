// box-shadow painting (CSS Backgrounds 3 §7.1): outer shadows under the box, inset shadows inside the padding edge.
// Blur radius r is a Gaussian of standard deviation r / 2 (docs/design/paint.md §4 blur table).
#pragma once

#include "gfx/color.h"
#include "paint/box/box_geometry.h"
#include "paint/paint_context.h"

namespace web::paint::box {

// Outer shadows, last listed first so the first one ends up on top (§7.1.1). Painted before the background.
void paintOuterShadows(PaintContext&, const style::ComputedStyle&, const BoxGeometry&, gfx::Color currentColor);
// Inset shadows, painted over the background and under the border (§7.1.2).
void paintInsetShadows(PaintContext&, const style::ComputedStyle&, const BoxGeometry&, gfx::Color currentColor);

// The extent outer shadows reach beyond the border box (for culling and ink overflow): blur and spread plus offset.
gfx::BoxEdges boxShadowOutsets(const style::ComputedStyle&);

}  // namespace web::paint::box
