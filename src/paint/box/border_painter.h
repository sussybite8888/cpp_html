// Border painting (CSS Backgrounds 3 §4, Blink's BoxBorderPainter): every border-style, per-side colors with diagonal
// joins, rounded outer and inner edges, Chrome's dash and dot geometry. Shared by borders, outlines, column rules and
// collapsed table borders. Emits ordinary display items (fills, clips, strokes), never DrawBorder, so the raster
// interpreter needs no knowledge of border styles.
#pragma once

#include <array>
#include <vector>

#include "gfx/geometry.h"
#include "gfx/path.h"
#include "paint/display_list.h"

namespace web::paint::box {

enum class Side : uint8_t { Top = 0, Right = 1, Bottom = 2, Left = 3 };

// The region between two rounded rectangles plus the four edges drawn in it (top, right, bottom, left).
struct BorderRing {
  gfx::RoundedRect outer, inner;
  std::array<BorderEdge, 4> edges;
};

// Blink's Color::Light()/Color::Dark() and CalculateBorderStyleColor: the shade an inset, outset, groove or ridge
// border uses for `side`. `bandIsInset` selects the darker top-left variant (inset, groove outer half, ridge inner half).
gfx::Color darkenedBorderColor(gfx::Color);
gfx::Color lightenedBorderColor(gfx::Color);
gfx::Color borderStyleColor(bool inset, Side, gfx::Color);

// Chrome's StrokeData dash geometry (SetupPaintDashPathEffect + SelectBestDashGap) for a dashed or dotted line of
// `thickness` along `length`: dash/dot length and the gap, adjusted so the pattern ends flush. `solid` when no pattern
// fits (the line is drawn solid).
struct DashPlan {
  float dash = 0, gap = 0;
  int count = 0;       // dashes along the line
  bool solid = false;
};
DashPlan planDashes(bool dotted, float thickness, float length, bool closedPath);

// Paints the border ring. Sides with width 0, style none/hidden or a transparent color draw nothing.
void paintBorderRing(DisplayListBuilder&, const BorderRing&);

// A ring made of one straight side `thickness` wide filling `rect` (column rules, collapsed table edges).
BorderRing straightSideRing(const gfx::Rect& rect, Side, css::Keyword style, gfx::Color color);

// The polygon of a run of `count` sides starting at `first` between the outer and inner corners (diagonal joins).
gfx::Path sideRunPolygon(const BorderRing&, Side first, int count);

}  // namespace web::paint::box
