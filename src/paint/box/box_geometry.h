// Box geometry shared by the box painters (docs/design/paint.md §4 BoxPainter): the pixel-snapped border box of a
// fragment, its used border and padding widths under box-decoration-break, the border, padding and content edge
// rounded rectangles (CSS Backgrounds 3 §5, CSS Borders 4 corner-shape) and the unsliced box that backgrounds
// position against. Pure functions of the fragment and style, so they are unit tested directly.
#pragma once

#include "gfx/geometry.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/physical.h"
#include "style/computed_style.h"

namespace web::paint::box {

// Which sides of the box this fragment contains (false = the box is cut there). Only box-decoration-break: slice cuts
// borders and radii; clone gives every fragment all four sides (CSS Break 3 §5.3).
struct SideFlags {
  bool top = true, right = true, bottom = true, left = true;
  bool all() const { return top && right && bottom && left; }
};

struct BoxGeometry {
  gfx::Rect borderBox;            // pixel snapped, in the current transform space
  gfx::BoxEdges border, padding;  // used widths in CSS px
  gfx::RoundedRect outer;         // border edge
  gfx::RoundedRect paddingBox;    // padding edge (outer inset by the border)
  gfx::RoundedRect contentBox;    // content edge (padding edge inset by the padding)
  gfx::Rect positioningBox;       // border box of the whole, unsliced box (== borderBox when not sliced)
  SideFlags sides;                // sides present in this fragment under slice
  bool sliced = false;            // a fragment of a box split over several fragments with box-decoration-break: slice
};

// CSS Backgrounds 3 §5.1-§5.5 + CSS Borders 4 §5: the border-box rounded rectangle for `box` (radii resolved against
// the box size, corner-shape per corner, cut sides squared, overlapping radii scaled).
gfx::RoundedRect borderRoundedRect(const style::ComputedStyle&, const gfx::Rect& box, const SideFlags& sides);

// A radius component: a length-percentage against `base`; negative, NaN and non-length values give 0.
float resolveRadius(const style::Length&, float base);

// The edge of `r` moved outward by `d` px (negative moves it inward): each non-zero radius grows by `d` and square
// corners stay square (outline, CSS Backgrounds 3 §5.3 border-image-outset geometry; Blink's outline radii).
gfx::RoundedRect outsetRoundedRect(const gfx::RoundedRect& r, float d);
// The same with a distance per side (double borders and groove/ridge bands grow the inner edge outward).
gfx::RoundedRect outsetRoundedRect(const gfx::RoundedRect& r, const gfx::BoxEdges& d);

// Fragment geometry. `offset` is the border-box origin of the fragment in the current transform space.
BoxGeometry computeBoxGeometry(const layout::PhysicalBoxFragment&, layout::PhysicalOffset offset, const style::ComputedStyle&);

// The sides of a fragment that exist under box-decoration-break: slice, from its position among the fragments of its
// layout object (block fragmentation cuts the block-axis sides, inline fragmentation the inline-axis sides).
SideFlags fragmentSides(const layout::PhysicalBoxFragment&, const style::ComputedStyle&);

// Position of the fragment among the fragments of its box in the box's fragmentation axis (px): the extents of the
// fragments before it, of all of them, and whether the fragments are laid out along x (inline split, or vertical
// block flow). Zero total when the box is not fragmented.
struct SliceExtent {
  float before = 0, total = 0;
  bool alongX = false;
  bool reversed = false;  // fragments run right-to-left (RTL inline, vertical-rl block flow)
};
SliceExtent sliceExtent(const layout::PhysicalBoxFragment&, const style::ComputedStyle&);

// Snaps an absolute LayoutUnit rect to whole px as Chrome snaps box edges (edges rounded, size derived).
gfx::Rect snappedRect(layout::PhysicalOffset, layout::PhysicalSize);

}  // namespace web::paint::box
