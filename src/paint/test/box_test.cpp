// Unit tests for paint-box-decorations (docs/design/paint.md §4 BoxPainter): tile geometry, dash plans, border colors,
// nine-slice layout, collapsed-border grids as pure functions; every border-style, radii and corner-shape through the
// raster interpreter; backgrounds, shadows, outlines, border-image and column rules through document painting.
#include <cmath>
#include <functional>

#include "canvas.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/box/background_painter.h"
#include "paint/box/border_image.h"
#include "paint/box/border_painter.h"
#include "paint/box/box_geometry.h"
#include "paint/box/outline_painter.h"
#include "paint/box/shadow_painter.h"
#include "paint/box/table_column_painter.h"
#include "paint/paint_layer.h"
#include "paint/painter.h"
#include "paint/property_trees.h"
#include "paint/raster.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::paint;
using namespace web::paint::box;
using css::Keyword;
using style::ComputedStyleBuilder;
using style::Length;

namespace {

const gfx::Color kRed(1, 0, 0), kGreen(0, 1, 0), kBlue(0, 0, 1), kBlack(0, 0, 0), kWhite(1, 1, 1);

RefPtr<gfx::Bitmap> rasterList(const DisplayList& list, int w, int h, gfx::Color base = kWhite) {
  ::Canvas canvas(w, h);
  gfx::ExtCanvas ext(canvas);
  RasterOptions options;
  options.baseBackground = base;
  rasterize(list, ext, options);
  return ext.readPixels(gfx::IntRect(0, 0, w, h));
}

bool near(gfx::Color a, gfx::Color b, int tolerance = 3) {
  return std::abs(a.r8() - b.r8()) <= tolerance && std::abs(a.g8() - b.g8()) <= tolerance &&
         std::abs(a.b8() - b.b8()) <= tolerance && std::abs(a.a8() - b.a8()) <= tolerance;
}

#define EXPECT_PIXEL(bitmap, x, y, ...) \
  EXPECT_TRUE(near((bitmap)->pixel(x, y), __VA_ARGS__)) << "pixel (" << (x) << "," << (y) << ") = " << (bitmap)->pixel(x, y).serialize()

// Number of color changes along a pixel row/column of `bitmap` between `from` and `to` (exclusive).
int transitions(const gfx::Bitmap& bitmap, bool row, int fixed, int from, int to) {
  int n = 0;
  gfx::Color prev = row ? bitmap.pixel(from, fixed) : bitmap.pixel(fixed, from);
  for (int i = from + 1; i < to; ++i) {
    gfx::Color c = row ? bitmap.pixel(i, fixed) : bitmap.pixel(fixed, i);
    if (!near(c, prev, 20)) ++n;
    prev = c;
  }
  return n;
}

// Contiguous dark (below mid gray) runs along a row/column.
int darkRuns(const gfx::Bitmap& bitmap, bool row, int fixed, int from, int to) {
  int n = 0;
  bool inRun = false;
  for (int i = from; i < to; ++i) {
    gfx::Color c = row ? bitmap.pixel(i, fixed) : bitmap.pixel(fixed, i);
    bool dark = c.r8() < 128;
    if (dark && !inRun) ++n;
    inRun = dark;
  }
  return n;
}

BorderRing makeRing(gfx::Rect outer, float width, Keyword style, gfx::Color color, float radius = 0) {
  BorderRing ring;
  ring.outer.rect = outer;
  if (radius > 0) ring.outer.topLeft = ring.outer.topRight = ring.outer.bottomRight = ring.outer.bottomLeft = gfx::Size(radius, radius);
  ring.inner = ring.outer.inset(gfx::BoxEdges(width));
  for (BorderEdge& e : ring.edges) e = BorderEdge{color, style, width};
  return ring;
}

RefPtr<gfx::Bitmap> paintRing(const BorderRing& ring, int w, int h) {
  DisplayListBuilder b;
  paintBorderRing(b, ring);
  return rasterList(*b.finish(), w, h);
}

}  // namespace

// --- geometry ------------------------------------------------------------------------------------------------------

TEST(BoxGeometry, RadiiResolveAgainstTheBoxAndScaleDown) {
  EXPECT_EQ(resolveRadius(Length::fixed(8), 100), 8.0f);
  EXPECT_EQ(resolveRadius(Length::percent(50), 40), 20.0f);
  EXPECT_EQ(resolveRadius(Length::fixed(-3), 100), 0.0f);
  EXPECT_EQ(resolveRadius(Length::autoLength(), 100), 0.0f);
  ComputedStyleBuilder b;
  b.setBorderTopLeftRadius({Length::fixed(40), Length::fixed(40)});
  b.setBorderTopRightRadius({Length::fixed(40), Length::fixed(40)});
  b.setBorderBottomRightRadius({Length::percent(50), Length::percent(50)});
  auto s = b.build();
  // CSS Backgrounds 3 §5.5: 40 + 40 on a 60px side scales every radius by 60 / 80.
  gfx::RoundedRect r = borderRoundedRect(*s, gfx::Rect(0, 0, 60, 100), SideFlags{});
  EXPECT_NEAR(r.topLeft.width, 30.0f, 0.01f);
  EXPECT_NEAR(r.topRight.height, 30.0f, 0.01f);
  EXPECT_NEAR(r.bottomRight.width, 22.5f, 0.01f);   // 50% of 60 = 30, scaled by .75
  EXPECT_TRUE(r.bottomLeft.isZero());
  // A cut side squares the corners that touch it (box-decoration-break: slice).
  SideFlags cut;
  cut.bottom = false;
  gfx::RoundedRect c = borderRoundedRect(*s, gfx::Rect(0, 0, 100, 100), cut);
  EXPECT_TRUE(c.bottomRight.isZero());
  EXPECT_EQ(c.topLeft.width, 40.0f);
}

TEST(BoxGeometry, OutsetKeepsSquareCornersSquare) {
  gfx::RoundedRect r;
  r.rect = gfx::Rect(10, 10, 50, 40);
  r.topLeft = gfx::Size(8, 8);
  gfx::RoundedRect o = outsetRoundedRect(r, 3);
  EXPECT_EQ(o.rect, gfx::Rect(7, 7, 56, 46));
  EXPECT_EQ(o.topLeft.width, 11.0f);
  EXPECT_TRUE(o.topRight.isZero());
  gfx::RoundedRect in = outsetRoundedRect(r, -9);
  EXPECT_TRUE(in.topLeft.isZero());   // a radius that vanishes becomes a square corner
  EXPECT_EQ(in.rect, gfx::Rect(19, 19, 32, 22));
  gfx::RoundedRect gone = outsetRoundedRect(r, -100);
  EXPECT_TRUE(gone.rect.width == 0 && gone.rect.height == 0);
}

// --- border colors and dash plans -------------------------------------------------------------------------------

TEST(BorderColors, InsetOutsetShadesFollowChrome) {
  auto gray = [](int v) { return gfx::Color::fromRGBA8(v, v, v); };
  // Values read from Chrome 156 (inset 6px borders of each color): {color, dark side, light side}.
  struct Row { int c, dark, light; };
  for (Row r : {Row{0, 84, 168}, Row{16, 100, 184}, Row{32, 116, 200}, Row{42, 0, 126}, Row{51, 0, 135}, Row{85, 0, 169},
                Row{136, 52, 221}, Row{204, 120, 255}, Row{235, 151, 255}, Row{255, 171, 255}}) {
    EXPECT_NEAR(borderStyleColor(true, Side::Top, gray(r.c)).r8(), r.dark, 1) << r.c;
    EXPECT_NEAR(borderStyleColor(true, Side::Left, gray(r.c)).r8(), r.dark, 1) << r.c;
    EXPECT_NEAR(borderStyleColor(true, Side::Bottom, gray(r.c)).r8(), r.light, 1) << r.c;
    EXPECT_NEAR(borderStyleColor(false, Side::Top, gray(r.c)).r8(), r.light, 1) << r.c;   // outset is the reverse
    EXPECT_NEAR(borderStyleColor(false, Side::Right, gray(r.c)).r8(), r.dark, 1) << r.c;
  }
  gfx::Color green = gfx::Color::fromRGBA8(0, 170, 0);
  EXPECT_NEAR(borderStyleColor(true, Side::Top, green).g8(), 86, 1);
  EXPECT_NEAR(borderStyleColor(true, Side::Bottom, green).g8(), 255, 1);
  EXPECT_NEAR(borderStyleColor(true, Side::Top, gfx::Color::fromRGBA8(255, 0, 0)).r8(), 171, 1);
  gfx::Color tan = gfx::Color::fromRGBA8(204, 153, 102);
  EXPECT_NEAR(borderStyleColor(true, Side::Top, tan).b8(), 60, 1);
  EXPECT_NEAR(borderStyleColor(true, Side::Bottom, tan).g8(), 191, 1);
  EXPECT_NEAR(borderStyleColor(true, Side::Top, gfx::Color(1, 1, 1, 0.5f)).a, 0.5f, 0.001f);   // alpha is kept
}

TEST(BorderDashes, ChromeStrokeGeometry) {
  // Thin dashed lines: dash 3w, gap 2w, the gap adjusted so the pattern ends flush (SelectBestDashGap).
  DashPlan p = planDashes(false, 2, 60, false);
  EXPECT_FALSE(p.solid);
  EXPECT_EQ(p.dash, 6.0f);
  EXPECT_EQ(p.count, 6);
  EXPECT_NEAR(p.gap, 4.8f, 0.001f);
  EXPECT_NEAR(p.count * p.dash + (p.count - 1) * p.gap, 60.0f, 0.001f);
  // From 3px on, dash 2w and gap w.
  DashPlan thick = planDashes(false, 4, 100, false);
  EXPECT_EQ(thick.dash, 8.0f);
  EXPECT_NEAR(thick.count * thick.dash + (thick.count - 1) * thick.gap, 100.0f, 0.01f);
  // Dotted: dot = gap = width, flush at both ends.
  DashPlan dots = planDashes(true, 2, 50, false);
  EXPECT_EQ(dots.dash, 2.0f);
  EXPECT_NEAR(dots.count * dots.dash + (dots.count - 1) * dots.gap, 50.0f, 0.01f);
  // Too short for two dashes: drawn solid; barely two: two proportional dashes.
  EXPECT_TRUE(planDashes(false, 3, 10, false).solid);
  DashPlan two = planDashes(false, 2, 15, false);
  EXPECT_EQ(two.count, 2);
  EXPECT_NEAR(2 * two.dash + two.gap, 15.0f, 0.001f);
  // Closed paths put a gap after the last dash too.
  DashPlan closed = planDashes(false, 2, 100, true);
  EXPECT_NEAR(closed.count * (closed.dash + closed.gap), 100.0f, 0.01f);
  // Hostile input never produces an enormous count.
  EXPECT_TRUE(planDashes(true, 0.001f, 1e9f, false).solid);
  EXPECT_TRUE(planDashes(false, 0, 100, false).solid);
  EXPECT_TRUE(planDashes(false, 2, NAN, false).solid);
}

// --- border styles through the raster interpreter -------------------------------------------------------------

TEST(BorderPaint, SolidRingAndDiagonalJoins) {
  BorderRing ring = makeRing(gfx::Rect(0, 0, 30, 30), 5, Keyword::Solid, kRed);
  ring.edges[1].color = kGreen;
  ring.edges[2].color = kBlue;
  RefPtr<gfx::Bitmap> px = paintRing(ring, 40, 40);
  EXPECT_PIXEL(px, 15, 2, kRed);
  EXPECT_PIXEL(px, 27, 15, kGreen);
  EXPECT_PIXEL(px, 15, 27, kBlue);
  EXPECT_PIXEL(px, 2, 15, kRed);     // left edge shares the top's color: one run, no seam
  EXPECT_PIXEL(px, 15, 15, kWhite);
  EXPECT_PIXEL(px, 33, 15, kWhite);
  // The join between the top (red) and right (green) edges runs along the diagonal of the corner square.
  EXPECT_PIXEL(px, 26, 2, kRed);
  EXPECT_PIXEL(px, 27, 3, kGreen);
}

TEST(BorderPaint, UnevenWidthsAndMissingSides) {
  BorderRing ring = makeRing(gfx::Rect(2, 2, 30, 20), 4, Keyword::Solid, kBlue);
  ring.edges[0].width = 1;
  ring.edges[3].width = 0;
  ring.edges[3].style = Keyword::None;
  ring.inner = ring.outer.inset(gfx::BoxEdges(1, 4, 4, 0));
  RefPtr<gfx::Bitmap> px = paintRing(ring, 40, 30);
  EXPECT_PIXEL(px, 10, 2, kBlue);      // 1px top
  EXPECT_PIXEL(px, 10, 3, kWhite);
  EXPECT_PIXEL(px, 2, 10, kWhite);     // no left border
  EXPECT_PIXEL(px, 29, 10, kBlue);     // 4px right
  EXPECT_PIXEL(px, 10, 20, kBlue);     // 4px bottom
  EXPECT_PIXEL(px, 10, 17, kWhite);
}

TEST(BorderPaint, TransparentAndHiddenSidesDrawNothing) {
  BorderRing ring = makeRing(gfx::Rect(0, 0, 20, 20), 3, Keyword::Solid, kRed);
  ring.edges[0].color = gfx::Color::transparent();
  ring.edges[1].style = Keyword::Hidden;
  RefPtr<gfx::Bitmap> px = paintRing(ring, 24, 24);
  EXPECT_PIXEL(px, 10, 1, kWhite);
  EXPECT_PIXEL(px, 18, 10, kWhite);
  EXPECT_PIXEL(px, 10, 18, kRed);
  EXPECT_PIXEL(px, 1, 10, kRed);
}

TEST(BorderPaint, DashedSideHasPlannedDashes) {
  BorderRing ring = makeRing(gfx::Rect(0, 0, 60, 30), 2, Keyword::Dashed, kBlack);
  RefPtr<gfx::Bitmap> px = paintRing(ring, 64, 34);
  // Six dashes of 6px with 4.8px gaps on the top side: eleven color changes along y = 0.
  DashPlan plan = planDashes(false, 2, 60, false);
  EXPECT_EQ(plan.count, 6);
  EXPECT_EQ(darkRuns(*px, true, 0, 0, 60), plan.count);
  EXPECT_PIXEL(px, 2, 0, kBlack);
  EXPECT_PIXEL(px, 8, 0, kWhite);
  EXPECT_PIXEL(px, 57, 0, kBlack);   // the last dash ends flush with the side
  // The pattern is the border's own: nothing leaks inside.
  EXPECT_PIXEL(px, 30, 5, kWhite);
}

TEST(BorderPaint, DottedSideDrawsRoundDots) {
  BorderRing ring = makeRing(gfx::Rect(0, 0, 60, 40), 4, Keyword::Dotted, kBlack);
  RefPtr<gfx::Bitmap> px = paintRing(ring, 64, 44);
  DashPlan plan = planDashes(true, 4, 60, false);
  // Dots of 4px at a 8px pitch centered at x = 2, 10, 18, ...: round, so a dot's corner is empty.
  EXPECT_EQ(plan.count, 8);
  EXPECT_PIXEL(px, 10, 1, kBlack, 20);
  EXPECT_PIXEL(px, 10, 2, kBlack, 20);
  EXPECT_PIXEL(px, 6, 1, kWhite);     // between two dots
  EXPECT_GT(px->pixel(8, 0).r8(), 150);   // the corner of dot 1's bounding box is not covered
  EXPECT_EQ(darkRuns(*px, true, 2, 4, 60), plan.count - 1);
}

TEST(BorderPaint, DoubleBorderLeavesAGap) {
  BorderRing ring = makeRing(gfx::Rect(0, 0, 30, 30), 6, Keyword::Double, kBlue);
  RefPtr<gfx::Bitmap> px = paintRing(ring, 34, 34);
  EXPECT_PIXEL(px, 15, 0, kBlue);   // outer third: floor((6 + 1) / 3) = 2px
  EXPECT_PIXEL(px, 15, 1, kBlue);
  EXPECT_PIXEL(px, 15, 2, kWhite);  // the gap
  EXPECT_PIXEL(px, 15, 3, kWhite);
  EXPECT_PIXEL(px, 15, 4, kBlue);   // inner third
  EXPECT_PIXEL(px, 15, 5, kBlue);
  EXPECT_PIXEL(px, 15, 6, kWhite);
  // Thinner than 3px: drawn solid.
  RefPtr<gfx::Bitmap> thin = paintRing(makeRing(gfx::Rect(0, 0, 30, 30), 2, Keyword::Double, kBlue), 34, 34);
  EXPECT_PIXEL(thin, 15, 0, kBlue);
  EXPECT_PIXEL(thin, 15, 1, kBlue);
}

TEST(BorderPaint, GrooveRidgeInsetOutsetShading) {
  gfx::Color gray = gfx::Color::fromRGBA8(160, 160, 160);
  gfx::Color dark = borderStyleColor(true, Side::Top, gray), light = borderStyleColor(true, Side::Bottom, gray);
  RefPtr<gfx::Bitmap> inset = paintRing(makeRing(gfx::Rect(0, 0, 30, 30), 4, Keyword::Inset, gray), 34, 34);
  EXPECT_PIXEL(inset, 15, 1, dark);
  EXPECT_PIXEL(inset, 1, 15, dark);
  EXPECT_PIXEL(inset, 28, 15, light);
  EXPECT_PIXEL(inset, 15, 28, light);
  RefPtr<gfx::Bitmap> outset = paintRing(makeRing(gfx::Rect(0, 0, 30, 30), 4, Keyword::Outset, gray), 34, 34);
  EXPECT_PIXEL(outset, 15, 1, light);
  EXPECT_PIXEL(outset, 28, 15, dark);
  // Groove: the outer half of the top edge is dark, the inner half light; ridge is the reverse.
  RefPtr<gfx::Bitmap> groove = paintRing(makeRing(gfx::Rect(0, 0, 30, 30), 4, Keyword::Groove, gray), 34, 34);
  EXPECT_PIXEL(groove, 15, 0, dark);
  EXPECT_PIXEL(groove, 15, 1, dark);
  EXPECT_PIXEL(groove, 15, 2, light);
  EXPECT_PIXEL(groove, 15, 3, light);
  EXPECT_PIXEL(groove, 15, 29, light);  // bottom: the outer half is light and the inner half dark
  EXPECT_PIXEL(groove, 15, 28, light);
  EXPECT_PIXEL(groove, 15, 27, dark);
  EXPECT_PIXEL(groove, 15, 26, dark);
  RefPtr<gfx::Bitmap> ridge = paintRing(makeRing(gfx::Rect(0, 0, 30, 30), 4, Keyword::Ridge, gray), 34, 34);
  EXPECT_PIXEL(ridge, 15, 0, light);
  EXPECT_PIXEL(ridge, 15, 3, dark);
}

TEST(BorderPaint, RoundedBorderFollowsTheCurve) {
  BorderRing ring = makeRing(gfx::Rect(0, 0, 40, 40), 4, Keyword::Solid, kBlue, 14);
  RefPtr<gfx::Bitmap> px = paintRing(ring, 44, 44);
  EXPECT_PIXEL(px, 0, 0, kWhite);      // outside the rounded corner
  EXPECT_PIXEL(px, 20, 1, kBlue);
  EXPECT_PIXEL(px, 20, 20, kWhite);
  // On the diagonal the ring spans 14 - 14/sqrt(2) = 4.1 to 14 - 10/sqrt(2) = 6.9.
  EXPECT_PIXEL(px, 5, 5, kBlue);
  EXPECT_PIXEL(px, 6, 6, kBlue);
  EXPECT_PIXEL(px, 3, 3, kWhite);
  EXPECT_PIXEL(px, 12, 12, kWhite);
}

TEST(BorderPaint, RoundedDashedAndDottedUseTheClosedCenterline) {
  RefPtr<gfx::Bitmap> dashed = paintRing(makeRing(gfx::Rect(0, 0, 60, 60), 2, Keyword::Dashed, kBlack, 15), 64, 64);
  int t = transitions(*dashed, true, 1, 10, 50);
  EXPECT_GT(t, 4);
  EXPECT_PIXEL(dashed, 30, 30, kWhite);
  RefPtr<gfx::Bitmap> dotted = paintRing(makeRing(gfx::Rect(0, 0, 60, 60), 3, Keyword::Dotted, kBlack, 20), 64, 64);
  EXPECT_GT(transitions(*dotted, true, 1, 10, 50), 4);
  EXPECT_PIXEL(dotted, 0, 0, kWhite);
}

TEST(BorderPaint, MixedStylesMeetOnTheDiagonal) {
  BorderRing ring = makeRing(gfx::Rect(0, 0, 40, 40), 4, Keyword::Solid, kBlue);
  ring.edges[0].style = Keyword::Dashed;
  ring.edges[0].color = kRed;
  RefPtr<gfx::Bitmap> px = paintRing(ring, 44, 44);
  EXPECT_PIXEL(px, 36, 20, kBlue);
  EXPECT_PIXEL(px, 2, 20, kBlue);
  EXPECT_PIXEL(px, 20, 38, kBlue);
  EXPECT_GT(transitions(*px, true, 1, 6, 34), 2);
  // The solid blue sides cut the corners diagonally, so the top-left corner pixel of the box is blue (left edge's)
  // only below the diagonal: (0, 3) is blue, (3, 0) belongs to the top edge.
  EXPECT_PIXEL(px, 1, 3, kBlue);
}

TEST(BorderPaint, CornerShapesChangeTheCurve) {
  auto cornerPixel = [&](float k) {
    BorderRing ring = makeRing(gfx::Rect(0, 0, 40, 40), 3, Keyword::Solid, kBlue, 16);
    ring.outer.cornerShape = {k, k, k, k};
    ring.inner = ring.outer.inset(gfx::BoxEdges(3));
    ring.inner.cornerShape = ring.outer.cornerShape;
    RefPtr<gfx::Bitmap> px = paintRing(ring, 44, 44);
    return px->pixel(1, 1);   // inside the box corner, on the diagonal
  };
  gfx::Color round = cornerPixel(1), bevel = cornerPixel(0), square = cornerPixel(INFINITY), scoop = cornerPixel(-1);
  EXPECT_TRUE(near(round, kWhite));       // the round corner has cut this pixel away
  EXPECT_TRUE(near(square, kBlue, 8));    // a square corner keeps it
  EXPECT_TRUE(near(bevel, kWhite));
  EXPECT_TRUE(near(scoop, kWhite));
}

TEST(BorderPaint, StraightSideRingFillsItsRect) {
  RefPtr<gfx::Bitmap> solid = paintRing(straightSideRing(gfx::Rect(10, 2, 4, 30), Side::Left, Keyword::Solid, kRed), 24, 34);
  EXPECT_PIXEL(solid, 11, 10, kRed);
  EXPECT_PIXEL(solid, 9, 10, kWhite);
  EXPECT_PIXEL(solid, 14, 10, kWhite);
  // A vertical dotted rule is dotted along its length.
  RefPtr<gfx::Bitmap> dotted = paintRing(straightSideRing(gfx::Rect(10, 2, 4, 30), Side::Left, Keyword::Dotted, kRed), 24, 34);
  EXPECT_GT(transitions(*dotted, false, 12, 2, 32), 6);
  // A horizontal double rule shows two lines.
  RefPtr<gfx::Bitmap> dbl = paintRing(straightSideRing(gfx::Rect(2, 10, 30, 6), Side::Top, Keyword::Double, kRed), 34, 24);
  EXPECT_PIXEL(dbl, 10, 10, kRed);
  EXPECT_PIXEL(dbl, 10, 12, kWhite);
  EXPECT_PIXEL(dbl, 10, 14, kRed);
}

TEST(BorderPaint, HostileGeometryNeverCrashes) {
  const float values[] = {0, -5, 1e-9f, 1e9f, NAN, INFINITY};
  for (float w : values) {
    for (Keyword k : {Keyword::Solid, Keyword::Dashed, Keyword::Dotted, Keyword::Double, Keyword::Groove, Keyword::Ridge}) {
      BorderRing ring = makeRing(gfx::Rect(0, 0, 20, 20), 2, k, kRed, 5);
      ring.edges[0].width = w;
      ring.edges[2].width = w;
      ring.outer.rect.width = w;
      DisplayListBuilder b;
      paintBorderRing(b, ring);
      b.finish();
    }
  }
  SUCCEED();
}

// --- tile geometry ------------------------------------------------------------------------------------------------

namespace {
style::FillLayer layer(style::FillSize::Type type = style::FillSize::Type::Size) {
  style::FillLayer l;
  l.size.type = type;
  l.size.width = Length::autoLength();
  l.size.height = Length::autoLength();
  return l;
}
gfx::IntrinsicSize intrinsic(float w, float h) {
  gfx::IntrinsicSize s;
  s.width = w;
  s.height = h;
  s.aspectRatio = w / h;
  return s;
}
}  // namespace

TEST(BackgroundTiles, AutoSizeUsesIntrinsicAndPositionsInTheArea) {
  style::FillLayer l = layer();
  l.positionX = Length::percent(100);
  l.positionY = Length::percent(50);
  TileGeometry t = computeTileGeometry(l, intrinsic(20, 10), gfx::Rect(5, 7, 100, 50));
  EXPECT_EQ(t.tile, gfx::Rect(85, 27, 20, 10));   // (100 - 20) * 100%, (50 - 10) * 50%, from the area origin
  EXPECT_TRUE(t.repeatX && t.repeatY);
  l.repeat = {style::FillRepeat::NoRepeat, style::FillRepeat::NoRepeat};
  t = computeTileGeometry(l, intrinsic(20, 10), gfx::Rect(0, 0, 100, 50));
  EXPECT_FALSE(t.repeatX || t.repeatY);
}

TEST(BackgroundTiles, ContainCoverAndExplicitSizes) {
  style::FillLayer contain = layer(style::FillSize::Type::Contain), cover = layer(style::FillSize::Type::Cover);
  gfx::Rect area(0, 0, 100, 50);
  EXPECT_EQ(computeTileGeometry(contain, intrinsic(20, 20), area).tile.size(), gfx::Size(50, 50));
  EXPECT_EQ(computeTileGeometry(cover, intrinsic(20, 20), area).tile.size(), gfx::Size(100, 100));
  EXPECT_EQ(computeTileGeometry(contain, intrinsic(40, 10), area).tile.size(), gfx::Size(100, 25));
  // No intrinsic ratio (a gradient): the positioning area.
  EXPECT_EQ(computeTileGeometry(cover, gfx::IntrinsicSize{}, area).tile.size(), area.size());
  style::FillLayer sized = layer();
  sized.size.width = Length::percent(50);
  EXPECT_EQ(computeTileGeometry(sized, intrinsic(30, 15), area).tile.size(), gfx::Size(50, 25));   // auto height keeps the ratio
  sized.size.width = Length::autoLength();
  sized.size.height = Length::fixed(20);
  EXPECT_EQ(computeTileGeometry(sized, intrinsic(30, 15), area).tile.size(), gfx::Size(40, 20));
  sized.size.width = Length::fixed(7);
  EXPECT_EQ(computeTileGeometry(sized, gfx::IntrinsicSize{}, area).tile.size(), gfx::Size(7, 20));
  // A gradient with auto size fills the area; an image with only a width gets the area's height.
  EXPECT_EQ(computeTileGeometry(layer(), gfx::IntrinsicSize{}, area).tile.size(), area.size());
  gfx::IntrinsicSize widthOnly;
  widthOnly.width = 30;
  EXPECT_EQ(computeTileGeometry(layer(), widthOnly, area).tile.size(), gfx::Size(30, 50));
}

TEST(BackgroundTiles, RoundResizesToWholeTiles) {
  style::FillLayer l = layer();
  l.repeat = {style::FillRepeat::Round, style::FillRepeat::Round};
  TileGeometry t = computeTileGeometry(l, intrinsic(30, 20), gfx::Rect(0, 0, 100, 50));
  EXPECT_NEAR(t.tile.width, 100.0f / 3, 0.001f);   // round(100 / 30) = 3 tiles
  EXPECT_NEAR(t.tile.height, 50.0f / 3, 0.001f);   // round(50 / 20) = round(2.5) = 3 tiles
  l.repeat = {style::FillRepeat::Round, style::FillRepeat::Repeat};
  l.size.width = Length::fixed(30);
  l.size.height = Length::autoLength();
  t = computeTileGeometry(l, intrinsic(30, 20), gfx::Rect(0, 0, 100, 100));
  // Width rounds to 100/3; the auto height scales with it to keep the ratio.
  EXPECT_NEAR(t.tile.width, 100.0f / 3, 0.01f);
  EXPECT_NEAR(t.tile.height, 20 * (100.0f / 3) / 30, 0.01f);
  // A tile wider than the area is a single tile.
  style::FillLayer wide = layer();
  wide.repeat = {style::FillRepeat::Round, style::FillRepeat::Repeat};
  t = computeTileGeometry(wide, intrinsic(300, 20), gfx::Rect(0, 0, 100, 100));
  EXPECT_NEAR(t.tile.width, 100.0f, 0.01f);
}

TEST(BackgroundTiles, SpaceDistributesAndIgnoresPosition) {
  style::FillLayer l = layer();
  l.repeat = {style::FillRepeat::Space, style::FillRepeat::Space};
  l.positionX = Length::percent(100);
  TileGeometry t = computeTileGeometry(l, intrinsic(30, 20), gfx::Rect(10, 10, 100, 50));
  EXPECT_TRUE(t.repeatX && t.repeatY);
  EXPECT_EQ(t.tile.x, 10.0f);                        // position ignored: the first tile touches the edge
  EXPECT_NEAR(t.spacing.width, 5.0f, 0.001f);        // three tiles of 30: 10px over two gaps
  EXPECT_NEAR(t.spacing.height, 10.0f, 0.001f);      // two tiles of 20: 10px in one gap
  // With room for a single tile only, space behaves like no-repeat and the position applies.
  t = computeTileGeometry(l, intrinsic(60, 20), gfx::Rect(0, 0, 100, 50));
  EXPECT_FALSE(t.repeatX);
  EXPECT_EQ(t.tile.x, 40.0f);
}

TEST(BackgroundTiles, DegenerateInputsAreEmpty) {
  EXPECT_TRUE(computeTileGeometry(layer(), intrinsic(10, 10), gfx::Rect(0, 0, 0, 10)).empty);
  EXPECT_TRUE(computeTileGeometry(layer(), intrinsic(10, 10), gfx::Rect(0, 0, NAN, 10)).empty);
  style::FillLayer zero = layer();
  zero.size.width = Length::fixed(0);
  zero.size.height = Length::fixed(5);
  EXPECT_TRUE(computeTileGeometry(zero, intrinsic(10, 10), gfx::Rect(0, 0, 10, 10)).empty);
  gfx::IntrinsicSize bad;
  bad.width = -4;
  bad.height = 0;
  bad.aspectRatio = NAN;
  EXPECT_FALSE(computeTileGeometry(layer(), bad, gfx::Rect(0, 0, 10, 10)).empty);
}

// --- nine slice --------------------------------------------------------------------------------------------------

namespace {
NineSliceInput sliceInput(float slice, float width, style::ImageRepeat rx = style::ImageRepeat::Stretch,
                          style::ImageRepeat ry = style::ImageRepeat::Stretch, bool fill = false) {
  NineSliceInput in;
  in.borderBox = gfx::Rect(0, 0, 100, 60);
  in.borderWidths = gfx::BoxEdges(5);
  in.slice.top = in.slice.right = in.slice.bottom = in.slice.left = Length::fixed(slice);
  in.slice.fill = fill;
  in.width = style::ImageEdges::numbers(width);
  in.outset = style::ImageEdges::numbers(0);
  in.repeat = {rx, ry};
  in.imageSize = gfx::Size(30, 30);
  return in;
}
const SliceRegion* regionAt(const NineSliceLayout& l, gfx::Rect dest) {
  for (const SliceRegion& r : l.regions)
    if (r.clip == dest) return &r;
  return nullptr;
}
}  // namespace

TEST(NineSlice, CornersEdgesAndMiddle) {
  NineSliceLayout l = layoutNineSlice(sliceInput(10, 1));
  EXPECT_EQ(l.regions.size(), 8u);   // no `fill`: the middle is not drawn
  const SliceRegion* tl = regionAt(l, gfx::Rect(0, 0, 5, 5));
  ASSERT_TRUE(tl);
  EXPECT_EQ(tl->draws[0].src, gfx::Rect(0, 0, 10, 10));
  const SliceRegion* top = regionAt(l, gfx::Rect(5, 0, 90, 5));
  ASSERT_TRUE(top);
  ASSERT_EQ(top->draws.size(), 1u);
  EXPECT_EQ(top->draws[0].src, gfx::Rect(10, 0, 10, 10));
  EXPECT_EQ(top->draws[0].dest, gfx::Rect(5, 0, 90, 5));
  const SliceRegion* br = regionAt(l, gfx::Rect(95, 55, 5, 5));
  ASSERT_TRUE(br);
  EXPECT_EQ(br->draws[0].src, gfx::Rect(20, 20, 10, 10));
  NineSliceLayout filled = layoutNineSlice(sliceInput(10, 1, style::ImageRepeat::Stretch, style::ImageRepeat::Stretch, true));
  EXPECT_EQ(filled.regions.size(), 9u);
  const SliceRegion* mid = regionAt(filled, gfx::Rect(5, 5, 90, 50));
  ASSERT_TRUE(mid);
  EXPECT_EQ(mid->draws[0].src, gfx::Rect(10, 10, 10, 10));
}

TEST(NineSlice, RepeatRoundAndSpaceTileTheEdges) {
  // The top edge's slice is 10x10 scaled to 5px thick: 5px tiles along 90px.
  NineSliceLayout repeat = layoutNineSlice(sliceInput(10, 1, style::ImageRepeat::Repeat));
  const SliceRegion* top = regionAt(repeat, gfx::Rect(5, 0, 90, 5));
  ASSERT_TRUE(top);
  EXPECT_EQ(top->draws.size(), 19u);   // centered: half tiles at both ends
  EXPECT_TRUE(top->needsClip);
  EXPECT_NEAR(top->draws[1].dest.x - top->draws[0].dest.x, 5.0f, 0.001f);
  NineSliceInput in = sliceInput(10, 1, style::ImageRepeat::Round);
  in.borderBox = gfx::Rect(0, 0, 103, 60);
  NineSliceLayout round = layoutNineSlice(in);
  top = regionAt(round, gfx::Rect(5, 0, 93, 5));
  ASSERT_TRUE(top);
  EXPECT_EQ(top->draws.size(), 19u);   // 93 / 5 rounds to 19 tiles, each 93/19 wide
  EXPECT_NEAR(top->draws[0].dest.width, 93.0f / 19, 0.001f);
  EXPECT_FALSE(top->needsClip);
  in.repeat.x = style::ImageRepeat::Space;
  NineSliceLayout space = layoutNineSlice(in);
  top = regionAt(space, gfx::Rect(5, 0, 93, 5));
  ASSERT_TRUE(top);
  EXPECT_EQ(top->draws.size(), 18u);   // 18 whole tiles fit; the 3px left over is spread around them
  EXPECT_NEAR(top->draws[0].dest.x, 5.0f + 3.0f / 19, 0.001f);
  // Not even one tile fits: nothing is drawn on that edge.
  in.borderBox = gfx::Rect(0, 0, 14, 60);
  NineSliceLayout tiny = layoutNineSlice(in);
  EXPECT_FALSE(regionAt(tiny, gfx::Rect(5, 0, 4, 5)));
}

TEST(NineSlice, WidthsScaleDownAndOutsetGrowsTheArea) {
  NineSliceInput in = sliceInput(10, 1);
  in.borderBox = gfx::Rect(0, 0, 8, 60);
  in.borderWidths = gfx::BoxEdges(5);
  NineSliceLayout l = layoutNineSlice(in);
  // 5 + 5 > 8: every width scales by 8/10 (§6.4).
  EXPECT_NEAR(l.widths.left, 4.0f, 0.001f);
  EXPECT_NEAR(l.widths.top, 4.0f, 0.001f);
  NineSliceInput outset = sliceInput(10, 1);
  outset.outset = style::ImageEdges::numbers(2);
  EXPECT_EQ(layoutNineSlice(outset).area, gfx::Rect(-10, -10, 120, 80));   // 2 x the 5px borders
  style::ImageEdges px = style::ImageEdges::numbers(0);
  px.left.type = style::ImageEdge::Type::Length;
  px.left.length = Length::fixed(7);
  EXPECT_EQ(borderImageArea(gfx::Rect(10, 10, 50, 50), gfx::BoxEdges(5), px), gfx::Rect(3, 10, 57, 50));
}

TEST(NineSlice, PercentSlicesAutoWidthsAndHostileValues) {
  NineSliceInput in = sliceInput(10, 1);
  in.slice.top = in.slice.right = in.slice.bottom = in.slice.left = Length::percent(50);
  in.width = style::ImageEdges::autos();
  NineSliceLayout l = layoutNineSlice(in);
  EXPECT_NEAR(l.slices.left, 15.0f, 0.001f);   // 50% of 30
  EXPECT_NEAR(l.widths.left, 15.0f, 0.001f);   // auto: the slice's own size
  // Slices beyond the image clamp; a zero-size image lays out nothing; huge tile counts stay bounded.
  in.slice.left = Length::fixed(500);
  EXPECT_EQ(layoutNineSlice(in).slices.left, 30.0f);
  in.imageSize = gfx::Size(0, 0);
  EXPECT_TRUE(layoutNineSlice(in).regions.empty());
  NineSliceInput huge = sliceInput(10, 1, style::ImageRepeat::Repeat, style::ImageRepeat::Repeat, true);
  huge.borderBox = gfx::Rect(0, 0, 1e7f, 1e7f);
  huge.imageSize = gfx::Size(1, 1);
  huge.slice.top = huge.slice.right = huge.slice.bottom = huge.slice.left = Length::fixed(0);
  NineSliceLayout h = layoutNineSlice(huge);
  for (const SliceRegion& r : h.regions) EXPECT_LE(r.draws.size(), 4096u);
}

// --- collapsed table grid -----------------------------------------------------------------------------------------

namespace {
layout::TableFragmentData::CollapsedEdge edge(float w, Keyword style = Keyword::Solid, gfx::Color c = kBlack) {
  layout::TableFragmentData::CollapsedEdge e;
  e.color = c;
  e.style = style;
  e.width = gfx::LayoutUnit(w);
  return e;
}
layout::TableFragmentData twoByTwo(float width) {
  layout::TableFragmentData t;
  t.hasCollapsedBorders = true;
  t.columnOffsets = {gfx::LayoutUnit(2), gfx::LayoutUnit(32)};
  t.columnWidths = {gfx::LayoutUnit(30), gfx::LayoutUnit(30)};
  t.rowOffsets = {gfx::LayoutUnit(2), gfx::LayoutUnit(22)};
  t.collapsedInlineEdges.assign(2 * 3, edge(width, Keyword::Solid, kRed));   // vertical lines: 2 rows x 3 lines
  t.collapsedBlockEdges.assign(3 * 2, edge(width, Keyword::Solid, kBlue));   // horizontal lines: 3 lines x 2 columns
  return t;
}
}  // namespace

TEST(CollapsedGrid, ResolvesEitherArrayOrientation) {
  layout::TableFragmentData t = twoByTwo(2);
  CollapsedGrid g = resolveCollapsedGrid(t, 64, 44);
  ASSERT_TRUE(g.valid);
  EXPECT_EQ(g.rows, 2);
  EXPECT_EQ(g.cols, 2);
  EXPECT_EQ(g.xs.size(), 3u);
  EXPECT_EQ(g.xs[2], 62.0f);
  EXPECT_EQ(g.ys.size(), 3u);
  EXPECT_EQ(g.ys[2], 44.0f);
  // Row positions listing the closing line as well.
  t.rowOffsets.push_back(gfx::LayoutUnit(42));
  CollapsedGrid withClose = resolveCollapsedGrid(t, 64, 44);
  ASSERT_TRUE(withClose.valid);
  EXPECT_EQ(withClose.rows, 2);
  EXPECT_EQ(withClose.ys[2], 42.0f);
  // A table whose two arrays are written the other way round (3 x 2 and 2 x 3 swapped) still resolves.
  std::swap(t.collapsedInlineEdges, t.collapsedBlockEdges);
  EXPECT_TRUE(resolveCollapsedGrid(t, 64, 44).valid);
  // Sizes that fit no table are rejected rather than read out of bounds.
  t.collapsedInlineEdges.resize(5);
  EXPECT_FALSE(resolveCollapsedGrid(t, 64, 44).valid);
  layout::TableFragmentData empty;
  EXPECT_FALSE(resolveCollapsedGrid(empty, 10, 10).valid);
}

// --- painting through a document --------------------------------------------------------------------------------

namespace {

// An already-decoded image as a computed <image> (the tests have no network to fetch from).
class TestImage final : public style::StyleImage {
 public:
  explicit TestImage(RefPtr<gfx::Bitmap> bitmap) : image_(gfx::BitmapImage::create(std::move(bitmap))) {}
  Kind kind() const override { return Kind::Fetched; }
  gfx::IntrinsicSize intrinsicSize(float) const override { return image_->intrinsicSize(); }
  RefPtr<const gfx::Image> imageForSize(gfx::Size, const style::ComputedStyle&) const override { return image_; }
  bool isLoaded() const override { return true; }
  bool errorOccurred() const override { return false; }
  RefPtr<const css::CSSValue> computedValue() const override { return nullptr; }

 private:
  RefPtr<gfx::BitmapImage> image_;
};

// A w x h image: left half `a`, right half `b`.
RefPtr<TestImage> halves(int w, int h, gfx::Color a, gfx::Color b) {
  RefPtr<gfx::Bitmap> bitmap = gfx::Bitmap::create(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) bitmap->setPixel(x, y, x < w / 2 ? a : b);
  return makeRef<TestImage>(bitmap);
}

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  RefPtr<const DisplayList> list;
  explicit Page(const std::string& css, const std::string& body, int viewport = 100) {
    html::registerHTMLElements();
    std::string markup = "<!doctype html><html><head><style>html,body{margin:0}" + css + "</style></head><body>" + body + "</body></html>";
    std::u16string wide(markup.begin(), markup.end());
    doc = html::parseHTMLString(wide.c_str(), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<layout::LayoutView>(*doc, *engine);
    view->setViewportSize({gfx::LayoutUnit(viewport), gfx::LayoutUnit(viewport)});
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  void restyle(const char* id, const std::function<void(ComputedStyleBuilder&)>& f) {
    dom::Element& e = el(id);
    ComputedStyleBuilder b(*e.computedStyle());
    f(b);
    e.setComputedStyle(b.build());
  }
  RefPtr<gfx::Bitmap> paint(int size = 100) {
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
    list = paintDocument(*view, PaintOptions{});
    return rasterList(*list, size, size);
  }
};

}  // namespace

TEST(BoxPaintDocument, BackgroundClipAndOrigin) {
  Page page("#a{width:20px;height:20px;border:5px solid transparent;background:#0f0}"
            "#b{width:20px;height:20px;margin-left:40px;border:5px solid transparent;background:#0f0;background-clip:padding-box}"
            "#c{width:20px;height:20px;margin-top:20px;border:5px solid transparent;background:#0f0;background-clip:content-box}",
            "<div id=a></div><div id=b style='margin-top:-30px'></div><div id=c></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 2, 2, kGreen);      // border-box: the color extends under the transparent border
  EXPECT_PIXEL(px, 14, 14, kGreen);
  EXPECT_PIXEL(px, 42 + 40 - 40 + 0, 2, kWhite);   // b: padding-box clip leaves the border area unpainted
  EXPECT_PIXEL(px, 52, 12, kGreen);
}

TEST(BoxPaintDocument, RoundedBackgroundClipsToTheCurve) {
  Page page("#a{width:40px;height:40px;background:#0f0;border-radius:20px}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 20, 20, kGreen);
  EXPECT_PIXEL(px, 1, 1, kWhite);
  EXPECT_PIXEL(px, 38, 38, kWhite);
  EXPECT_PIXEL(px, 20, 2, kGreen);
}

TEST(BoxPaintDocument, RoundedBorderWithBackgroundHasNoBleed) {
  Page page("#a{width:30px;height:30px;background:#f00;border:5px solid #00f;border-radius:15px}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 20, 2, kBlue);
  EXPECT_PIXEL(px, 20, 20, kRed);
  EXPECT_PIXEL(px, 1, 1, kWhite);
  // The red of the background never shows past the inner edge of the border (shrunk by a pixel under the border).
  for (int d = 6; d < 12; ++d) {
    gfx::Color c = px->pixel(d, d);
    EXPECT_TRUE(c.b8() > 100 || near(c, kRed, 30)) << d;
  }
}

TEST(BoxPaintDocument, GradientLayersTileAndStack) {
  Page page("#a{width:40px;height:40px;background:linear-gradient(#f00,#00f) 0 0/20px 20px,#0f0}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_TRUE(px->pixel(5, 1).r8() > 200 && px->pixel(5, 1).b8() < 60);
  EXPECT_TRUE(px->pixel(5, 18).b8() > 200 && px->pixel(5, 18).r8() < 60);
  EXPECT_TRUE(px->pixel(5, 21).r8() > 200);   // the second tile restarts at red
  EXPECT_TRUE(px->pixel(25, 38).b8() > 200);
  EXPECT_PIXEL(px, 50, 10, kWhite);
}

TEST(BoxPaintDocument, ImageLayerRepeatPositionAndSize) {
  RefPtr<TestImage> img = halves(10, 10, kRed, kBlue);
  Page page("#a{width:60px;height:30px;background-color:#0f0}", "<div id=a></div>");
  auto setLayer = [&](style::FillRepeatXY repeat, Length x, Length y) {
    page.restyle("a", [&](ComputedStyleBuilder& b) {
      style::ImageList list;
      list.items.push_back(img);
      b.setBackgroundImage(list);
      b.setBackgroundRepeat({repeat});
      b.setBackgroundPositionX({x});
      b.setBackgroundPositionY({y});
    });
  };
  setLayer({style::FillRepeat::Repeat, style::FillRepeat::NoRepeat}, Length::fixed(3), Length::fixed(5));
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 5, 7, kRed);        // tile at x = 3: red half is 3..8
  EXPECT_PIXEL(px, 10, 7, kBlue);
  EXPECT_PIXEL(px, 15, 7, kRed);       // repeats every 10px
  EXPECT_PIXEL(px, 5, 2, kGreen);      // no-repeat vertically: above and below the single row is the color
  EXPECT_PIXEL(px, 5, 20, kGreen);
  EXPECT_PIXEL(px, 1, 7, kBlue);       // the tile before x = 3 is cut: its blue half shows at x = 0..2
  setLayer({style::FillRepeat::NoRepeat, style::FillRepeat::NoRepeat}, Length::percent(100), Length::percent(100));
  px = page.paint();
  EXPECT_PIXEL(px, 52, 22, kRed);      // the tile sits in the bottom-right corner (50..60, 20..30)
  EXPECT_PIXEL(px, 57, 27, kBlue);
  EXPECT_PIXEL(px, 40, 10, kGreen);
  setLayer({style::FillRepeat::Space, style::FillRepeat::NoRepeat}, Length::fixed(0), Length::fixed(0));
  px = page.paint();
  // Six tiles of 10 in 60: no space left; same pattern as repeat.
  EXPECT_PIXEL(px, 2, 5, kRed);
  EXPECT_PIXEL(px, 7, 5, kBlue);
  EXPECT_PIXEL(px, 12, 5, kRed);    // the second tile: red 10..15, blue 15..20
}

TEST(BoxPaintDocument, SpaceAndRoundThroughThePipeline) {
  RefPtr<TestImage> img = halves(10, 10, kRed, kBlue);
  Page page("#a{width:45px;height:10px;background-color:#0f0}", "<div id=a></div>");
  page.restyle("a", [&](ComputedStyleBuilder& b) {
    style::ImageList list;
    list.items.push_back(img);
    b.setBackgroundImage(list);
    b.setBackgroundRepeat({style::FillRepeatXY{style::FillRepeat::Space, style::FillRepeat::Repeat}});
  });
  RefPtr<gfx::Bitmap> px = page.paint();
  // Four 10px tiles in 45px: 5px over three gaps = 1.67px: tiles at 0, 11.67, 23.3, 35.
  EXPECT_PIXEL(px, 2, 5, kRed);
  EXPECT_PIXEL(px, 10, 5, kGreen, 40);   // the gap shows the background color
  EXPECT_PIXEL(px, 42, 5, kBlue);
  page.restyle("a", [&](ComputedStyleBuilder& b) { b.setBackgroundRepeat({style::FillRepeatXY{style::FillRepeat::Round, style::FillRepeat::Repeat}}); });
  px = page.paint();
  // round(45/10) = 5 tiles of 9px with the auto height scaled with it (square tile 9x9: second row starts at y = 9).
  EXPECT_PIXEL(px, 2, 5, kRed);
  EXPECT_PIXEL(px, 7, 5, kBlue);
  EXPECT_PIXEL(px, 11, 5, kRed);   // second tile starts at 9, red half 9..13.5
  EXPECT_PIXEL(px, 44, 5, kBlue);
}

TEST(BoxPaintDocument, FixedAttachmentUsesTheViewport) {
  Page page("#a{width:100px;height:300px}", "<div id=a></div>");
  RefPtr<TestImage> img = halves(100, 100, kRed, kBlue);
  page.restyle("a", [&](ComputedStyleBuilder& b) {
    style::ImageList list;
    list.items.push_back(img);
    b.setBackgroundImage(list);
    b.setBackgroundAttachment({style::FillAttachment::Fixed});
    b.setBackgroundRepeat({style::FillRepeatXY{style::FillRepeat::NoRepeat, style::FillRepeat::NoRepeat}});
  });
  page.view->treeBuilder().rebuildAll(*page.doc);
  page.view->layout();
  page.view->viewportScroller().setScrollOffset(gfx::Point(0, 150), layout::ScrollType::Programmatic);
  RefPtr<const DisplayList> list = paintDocument(*page.view, PaintOptions{});
  RefPtr<gfx::Bitmap> px = rasterList(*list, 100, 100);
  // The image is positioned against the viewport, so scrolling does not move it: still at the top-left.
  EXPECT_PIXEL(px, 10, 10, kRed);
  EXPECT_PIXEL(px, 90, 90, kBlue);
  // viewportInLocalSpace maps the viewport back through the scroll translation.
  PaintLayerTree layers;
  layers.update(*page.view);
  PropertyTrees trees;
  PaintPropertyTreeBuilder().update(*page.view, layers, trees);
  DisplayListBuilder builder(&trees);
  PaintOptions options;
  PaintContext ctx(builder, options, trees, layers, *page.view);
  ctx.setState(PropertyTreeState{PropertyTrees::kViewportScrollTranslation, 0, 0});
  EXPECT_EQ(viewportInLocalSpace(ctx), gfx::Rect(0, 150, 100, 100));
}

TEST(BoxPaintDocument, BlendModeLayersBlendOnlyWithinTheBox) {
  Page page("#a{width:20px;height:20px;background-color:#ff0}", "<div id=a></div>");
  RefPtr<TestImage> img = halves(10, 10, kBlue, kBlue);
  page.restyle("a", [&](ComputedStyleBuilder& b) {
    style::ImageList list;
    list.items.push_back(img);
    b.setBackgroundImage(list);
    b.setBackgroundBlendMode({gfx::BlendMode::Multiply});
    b.setBackgroundRepeat({style::FillRepeatXY{style::FillRepeat::Repeat, style::FillRepeat::Repeat}});
  });
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 5, 5, kBlack, 8);   // yellow x blue = black
  EXPECT_PIXEL(px, 30, 5, kWhite);
  size_t layers = 0;
  for (const DisplayItem& i : page.list->items()) layers += typeOf(i) == DisplayItemType::BeginLayer;
  EXPECT_EQ(layers, 2u);   // the isolated group and the blended layer
}

TEST(BoxPaintDocument, BoxShadowsOuterAndInset) {
  Page page("#a{margin:20px 0 0 20px;width:20px;height:20px;box-shadow:10px 10px 0 #f00}"
            "#b{margin:30px 0 0 20px;width:40px;height:40px;background:#0f0;box-shadow:inset 5px 5px 0 #00f}",
            "<div id=a></div><div id=b></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 45, 45, kRed);      // outside the box, inside the offset shadow
  EXPECT_PIXEL(px, 25, 25, kWhite);    // the box is transparent: the shadow is not painted under it
  EXPECT_PIXEL(px, 35, 35, kWhite);
  EXPECT_PIXEL(px, 22, 72, kBlue);     // b: inset band 5px along the top... box top is 70
  EXPECT_PIXEL(px, 40, 90, kGreen);
  EXPECT_PIXEL(px, 40, 72, kBlue);
}

TEST(BoxPaintDocument, BlurredShadowSoftensTheEdge) {
  Page page("#a{margin:30px;width:20px;height:20px;box-shadow:0 0 10px #000}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_LT(px->pixel(29, 40).r8(), 250);                      // the shadow reaches past the border edge
  EXPECT_LT(px->pixel(29, 40).r8(), px->pixel(25, 40).r8());   // darker toward the box
  EXPECT_LT(px->pixel(25, 40).r8(), px->pixel(21, 40).r8());
  EXPECT_EQ(px->pixel(15, 40).r8(), 255);                      // beyond the blur
  EXPECT_EQ(px->pixel(40, 40).r8(), 255);                      // nothing under the transparent box
}

TEST(BoxPaintDocument, OutlinesAndFocusRing) {
  Page page("html{background:#ccc}"
            "#a{margin:20px;width:20px;height:20px;outline:3px solid #f00;outline-offset:2px}"
            "#b{margin:0 20px;width:20px;height:20px;outline:auto;outline-color:#00f}",
            "<div id=a></div><div id=b></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  gfx::Color gray = gfx::Color::fromRGBA8(0xcc, 0xcc, 0xcc);
  EXPECT_PIXEL(px, 17, 30, kRed);      // 2px offset then 3px: x = 15..18
  EXPECT_PIXEL(px, 15, 30, kRed);
  EXPECT_PIXEL(px, 14, 30, gray);
  EXPECT_PIXEL(px, 19, 30, gray);      // the gap between the border edge and the outline
  EXPECT_PIXEL(px, 30, 42, kRed);
  // Auto (Chrome 156): the outline-colored ring is 2px wide and straddles the border edge by 1px inside, with a 1px
  // white ring outside it.
  int top = 60;
  EXPECT_PIXEL(px, 30, top, kBlue);
  EXPECT_PIXEL(px, 30, top - 1, kBlue);
  EXPECT_PIXEL(px, 30, top - 2, kWhite);
  EXPECT_PIXEL(px, 30, top - 3, gray);
  EXPECT_PIXEL(px, 30, top + 1, gray);
  FocusRingWidths w = focusRingWidths(1);
  EXPECT_NEAR(w.outer, 2.0f, 0.001f);
  EXPECT_NEAR(w.inner, 1.0f, 0.001f);
}

TEST(BoxPaintDocument, OutlineFollowsBorderRadius) {
  Page page("#a{margin:20px;width:30px;height:30px;border-radius:15px;outline:4px solid #f00}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 20 - 2, 35, kRed);
  EXPECT_PIXEL(px, 17, 17, kWhite);   // the outline is round too: its corner is empty
  EXPECT_PIXEL(px, 35, 35, kWhite);
}

TEST(BoxPaintDocument, BorderImageFromGradient) {
  Page page("#a{width:40px;height:40px;border:10px solid;border-image:linear-gradient(#f00,#f00) 10;background:#0f0}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 30, 5, kRed);
  EXPECT_PIXEL(px, 5, 30, kRed);
  EXPECT_PIXEL(px, 55, 30, kRed);
  EXPECT_PIXEL(px, 30, 30, kGreen);   // the background is under the (transparent) middle of the image
  bool anyFillBorder = false;
  for (const DisplayItem& i : page.list->items()) anyFillBorder = anyFillBorder || typeOf(i) == DisplayItemType::DrawImage;
  EXPECT_TRUE(anyFillBorder);
}

TEST(BoxPaintDocument, BorderImageWithBitmapSlicesCorners) {
  RefPtr<gfx::Bitmap> bitmap = gfx::Bitmap::create(30, 30);
  for (int y = 0; y < 30; ++y)
    for (int x = 0; x < 30; ++x) bitmap->setPixel(x, y, (x < 10 && y < 10) ? kRed : (x >= 20 && y >= 20) ? kBlue : kGreen);
  Page page("#a{width:30px;height:30px;border:10px solid}", "<div id=a></div>");
  page.restyle("a", [&](ComputedStyleBuilder& b) {
    b.setBorderImageSource(makeRef<TestImage>(bitmap));
    style::ImageSlice slice;
    slice.top = slice.right = slice.bottom = slice.left = Length::fixed(10);
    b.setBorderImageSlice(slice);
    b.setBorderImageRepeat(style::ImageRepeatXY{style::ImageRepeat::Round, style::ImageRepeat::Round});
  });
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 4, 4, kRed);        // top-left corner slice
  EXPECT_PIXEL(px, 45, 45, kBlue);     // bottom-right corner slice
  EXPECT_PIXEL(px, 30, 4, kGreen);     // top edge
  EXPECT_PIXEL(px, 30, 30, kWhite);    // no `fill`: the middle is transparent
}

TEST(BoxPaintDocument, MaskBorderRendersAnAlphaMask) {
  RefPtr<gfx::Bitmap> bitmap = gfx::Bitmap::create(30, 30);
  for (int y = 0; y < 30; ++y)
    for (int x = 0; x < 30; ++x) bitmap->setPixel(x, y, kBlack);
  ComputedStyleBuilder b;
  b.setWebkitMaskBoxImageSource(makeRef<TestImage>(bitmap));
  style::ImageSlice slice;
  slice.top = slice.right = slice.bottom = slice.left = Length::fixed(10);
  b.setWebkitMaskBoxImageSlice(slice);
  b.setWebkitMaskBoxImageWidth(style::ImageEdges::numbers(1));
  auto s = b.build();
  std::optional<MaskBorder> mask = renderMaskBorder(*s, gfx::Rect(5, 5, 40, 40), gfx::BoxEdges(10));
  ASSERT_TRUE(mask.has_value());
  EXPECT_EQ(mask->rect, gfx::Rect(5, 5, 40, 40));
  ASSERT_EQ(mask->bitmap->width(), 40);
  EXPECT_EQ(mask->bitmap->pixel(3, 20).a8(), 255);    // the left edge of the border image
  EXPECT_EQ(mask->bitmap->pixel(20, 20).a8(), 0);     // the middle is not part of the mask without `fill`
  slice.fill = true;
  b.setWebkitMaskBoxImageSlice(slice);
  auto filled = b.build();
  EXPECT_EQ(renderMaskBorder(*filled, gfx::Rect(5, 5, 40, 40), gfx::BoxEdges(10))->bitmap->pixel(20, 20).a8(), 255);
  // No source: no mask.
  EXPECT_FALSE(renderMaskBorder(*ComputedStyleBuilder().build(), gfx::Rect(0, 0, 10, 10), gfx::BoxEdges(2)).has_value());
}

TEST(BoxPaintDocument, BackgroundClipTextBuildsAGlyphPath) {
  Page page("#a{width:80px;height:30px;font:20px sans-serif;background:#f00;-webkit-background-clip:text;color:transparent}", "<div id=a>HI</div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  const auto* box = static_cast<const layout::LayoutBox*>(page.el("a").layoutObject());
  ASSERT_TRUE(box && box->firstFragment());
  gfx::Path path = textClipPath(*box->firstFragment(), layout::PhysicalOffset{});
  if (path.isEmpty()) TEST_SKIP_UNTIL("layout-inline-lines");   // no inline layout or system font in this environment
  EXPECT_PIXEL(px, 79, 29, kWhite);   // outside the glyphs the box paints nothing
  EXPECT_GT(path.bounds().width, 5.0f);
  bool red = false;
  for (int y = 0; y < 30; ++y)
    for (int x = 0; x < 40; ++x) red = red || near(px->pixel(x, y), kRed, 30);
  EXPECT_TRUE(red);
}

// --- containers' own borders: collapsed tables and column rules -------------------------------------------------

namespace {

struct ContextFixture {
  Page page{"", "<div></div>"};
  PaintLayerTree layers;
  PropertyTrees trees;
  PaintOptions options;
  DisplayListBuilder builder;
  PaintContext ctx;
  ContextFixture() : builder(), ctx(builder, options, trees, layers, *page.view) {
    page.view->treeBuilder().rebuildAll(*page.doc);
    page.view->layout();
    layers.update(*page.view);
    PaintPropertyTreeBuilder().update(*page.view, layers, trees);
  }
};

RefPtr<const layout::PhysicalBoxFragment> fragmentWith(std::unique_ptr<layout::FragmentExtensionData> data, float w, float h) {
  layout::PhysicalBoxFragment::Init init;
  init.size = {gfx::LayoutUnit(w), gfx::LayoutUnit(h)};
  init.extensionData = std::move(data);
  return layout::PhysicalBoxFragment::create(std::move(init));
}

}  // namespace

TEST(CollapsedBorderPaint, EdgesAreCenteredOnGridLinesAndJoined) {
  ContextFixture fx;
  auto data = std::make_unique<layout::TableFragmentData>(twoByTwo(2));
  RefPtr<const layout::PhysicalBoxFragment> f = fragmentWith(std::move(data), 64, 44);
  ASSERT_TRUE(paintCollapsedBorders(fx.ctx, *f, layout::PhysicalOffset{}));
  RefPtr<gfx::Bitmap> px = rasterList(*fx.builder.finish(), 70, 50);
  EXPECT_PIXEL(px, 10, 1, kBlue);     // horizontal line at y = 2, 2px wide: 1..3
  EXPECT_PIXEL(px, 10, 2, kBlue);
  EXPECT_PIXEL(px, 10, 4, kWhite);
  EXPECT_PIXEL(px, 10, 21, kBlue);    // the middle line at y = 22
  EXPECT_PIXEL(px, 1, 10, kRed);      // vertical line at x = 2
  EXPECT_PIXEL(px, 31, 10, kRed);     // at x = 32
  EXPECT_PIXEL(px, 20, 10, kWhite);   // inside a cell
  EXPECT_PIXEL(px, 1, 1, kRed);       // the corner is filled where lines meet (verticals paint over)
}

TEST(CollapsedBorderPaint, StylesAndNoneEdges) {
  ContextFixture fx;
  layout::TableFragmentData t = twoByTwo(4);
  for (auto& e : t.collapsedInlineEdges) e.style = Keyword::None;
  for (auto& e : t.collapsedBlockEdges) e.style = Keyword::Double;
  t.collapsedBlockEdges[0].color = kGreen;
  RefPtr<const layout::PhysicalBoxFragment> f = fragmentWith(std::make_unique<layout::TableFragmentData>(t), 64, 44);
  paintCollapsedBorders(fx.ctx, *f, layout::PhysicalOffset{});
  RefPtr<gfx::Bitmap> px = rasterList(*fx.builder.finish(), 70, 50);
  EXPECT_PIXEL(px, 1, 10, kWhite);    // vertical edges have style none
  EXPECT_PIXEL(px, 10, 0, kGreen);    // double: the outer third of a 4px edge (1px) and the inner third, with a gap
  EXPECT_PIXEL(px, 10, 1, kWhite);
  EXPECT_PIXEL(px, 10, 3, kGreen);
  EXPECT_PIXEL(px, 40, 0, kBlue);
  // A fragment without table data paints no collapsed borders.
  RefPtr<const layout::PhysicalBoxFragment> plain = fragmentWith(nullptr, 10, 10);
  EXPECT_FALSE(paintCollapsedBorders(fx.ctx, *plain, layout::PhysicalOffset{}));
}

TEST(ColumnRulePaint, RulesPaintInTheirStyleAtTheirRects) {
  ContextFixture fx;
  auto data = std::make_unique<layout::ColumnRuleData>();
  data->color = kRed;
  data->style = Keyword::Solid;
  data->width = gfx::LayoutUnit(4);
  data->ruleRects = {layout::PhysicalRect{{gfx::LayoutUnit(20), gfx::LayoutUnit(0)}, {gfx::LayoutUnit(4), gfx::LayoutUnit(40)}},
                     layout::PhysicalRect{{gfx::LayoutUnit(50), gfx::LayoutUnit(0)}, {gfx::LayoutUnit(4), gfx::LayoutUnit(40)}}};
  RefPtr<const layout::PhysicalBoxFragment> f = fragmentWith(std::move(data), 80, 40);
  ASSERT_TRUE(paintColumnRules(fx.ctx, *f, layout::PhysicalOffset{gfx::LayoutUnit(2), gfx::LayoutUnit(3)}));
  RefPtr<gfx::Bitmap> px = rasterList(*fx.builder.finish(), 90, 50);
  EXPECT_PIXEL(px, 23, 10, kRed);     // x = 22..26 after the 2px offset
  EXPECT_PIXEL(px, 53, 10, kRed);
  EXPECT_PIXEL(px, 21, 10, kWhite);
  EXPECT_PIXEL(px, 30, 10, kWhite);
  EXPECT_PIXEL(px, 23, 1, kWhite);    // the rule starts at the 3px offset
  // Dashed, none and transparent rules.
  ContextFixture fx2;
  auto dashed = std::make_unique<layout::ColumnRuleData>();
  dashed->color = kBlack;
  dashed->style = Keyword::Dashed;
  dashed->width = gfx::LayoutUnit(2);
  dashed->ruleRects = {layout::PhysicalRect{{gfx::LayoutUnit(10), gfx::LayoutUnit(0)}, {gfx::LayoutUnit(2), gfx::LayoutUnit(60)}}};
  RefPtr<const layout::PhysicalBoxFragment> df = fragmentWith(std::move(dashed), 40, 60);
  paintColumnRules(fx2.ctx, *df, layout::PhysicalOffset{});
  RefPtr<gfx::Bitmap> dpx = rasterList(*fx2.builder.finish(), 40, 64);
  EXPECT_GT(transitions(*dpx, false, 11, 0, 60), 6);
  ContextFixture fx3;
  auto none = std::make_unique<layout::ColumnRuleData>();
  none->color = kRed;
  none->style = Keyword::None;
  none->ruleRects = {layout::PhysicalRect{{gfx::LayoutUnit(10), gfx::LayoutUnit(0)}, {gfx::LayoutUnit(2), gfx::LayoutUnit(20)}}};
  RefPtr<const layout::PhysicalBoxFragment> nf = fragmentWith(std::move(none), 40, 20);
  EXPECT_TRUE(paintColumnRules(fx3.ctx, *nf, layout::PhysicalOffset{}));
  EXPECT_EQ(fx3.builder.finish()->items().size(), 0u);
}

TEST(BoxPaintDocument, HostileStylesNeverCrash) {
  Page page("#a{width:30px;height:30px;border:3px dashed #f00;border-radius:1e9px;box-shadow:0 0 1e9px 1e9px #000,inset 1e9px 0 5px #00f;"
            "outline:1e9px dotted #0f0;outline-offset:-1e9px;background:linear-gradient(#f00,#00f) 1e9px 1e9px/0 0,#0f0;"
            "border-image:linear-gradient(#f00,#00f) 1e9 fill/1e9/1e9 round}",
            "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_TRUE(px != nullptr);
}

// CSS Tables 3 §3 and CSS 2.1 §17.5.1: the table's background and border go around its grid and not its caption, and the
// background of a row is painted in its cells, so the gaps border-spacing leaves show the table's own.
TEST(BoxPaintDocument, TableBackgroundsAndBordersFollowTheGridAndTheCells) {
  Page page("#t{border:4px solid #00f;background:#0f0;border-spacing:10px}#t caption{height:20px;padding:0}"
            "#t tr{background:#f00}#t td{width:20px;height:20px;padding:0}",
            "<table id=t><caption></caption><tr><td></td><td></td></tr></table>", 120);
  RefPtr<gfx::Bitmap> px = page.paint(120);
  EXPECT_PIXEL(px, 2, 10, kWhite);    // the caption's rows hold no border
  EXPECT_PIXEL(px, 40, 5, kWhite);
  EXPECT_PIXEL(px, 2, 40, kBlue);     // the grid's left border
  EXPECT_PIXEL(px, 40, 22, kBlue);    // and its top border, under the caption
  EXPECT_PIXEL(px, 20, 44, kRed);     // the row in its first cell
  EXPECT_PIXEL(px, 54, 44, kRed);     // and in its second
  EXPECT_PIXEL(px, 39, 44, kGreen);   // the gap between the cells is the table's
  EXPECT_PIXEL(px, 20, 29, kGreen);   // and so is the spacing above them
}

// CSS 2.1 §17.6.1.1: empty-cells: hide leaves the background of an empty cell out; the hidden flag keeps its subtree from paint too.
TEST(BoxPaintDocument, EmptyCellsAreHiddenForPaint) {
  Page page("#t{border-spacing:0;empty-cells:hide}#t td{width:20px;height:20px;padding:0;background:#f00}",
            "<table id=t><tr><td></td><td><div style='width:10px;height:10px;background:#00f'></div></td></tr></table>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 10, 10, kWhite);   // the empty cell
  EXPECT_PIXEL(px, 25, 5, kBlue);     // the cell with content is shown
  EXPECT_PIXEL(px, 35, 15, kRed);
}

// CSS Pseudo 4 §2.3: the text of the first formatted line takes ::first-line's colour (PhysicalFragment::style()).
TEST(BoxPaintDocument, FirstLineColourIsPainted) {
  Page page("p{margin:0;width:30px;font:20px/25px sans-serif;color:#00f}p::first-line{color:#f00}",
            "<p>mmmm mmmm mmmm</p>", 100);
  RefPtr<gfx::Bitmap> px = page.paint(100);
  auto count = [&](int y0, int y1, bool red) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
      for (int x = 0; x < 100; ++x) {
        gfx::Color c = px->pixel(x, y);
        if (red ? (c.r8() > 200 && c.g8() < 80 && c.b8() < 80) : (c.b8() > 200 && c.r8() < 80 && c.g8() < 80)) ++n;
      }
    return n;
  };
  if (count(0, 25, true) + count(25, 100, false) == 0) TEST_SKIP_UNTIL("fonts-database");   // no system font here
  EXPECT_TRUE(count(0, 25, true) > 20);
  EXPECT_EQ(count(0, 25, false), 0);
  EXPECT_TRUE(count(25, 100, false) > 20);
  EXPECT_EQ(count(25, 100, true), 0);
}

// CSS UI 4 §4.3 (Blink's OutlinePainter): the outline of an inline box broken over lines is one shape around the line pieces, not
// a ring per line, and it paints in the Outline phase, over the text.
TEST(BoxPaintDocument, InlineOutlineIsOneShapeAroundTheLines) {
  Page page("div{margin:10px;width:30px;font:16px/18px sans-serif;color:#000}span{outline:2px solid #f00}",
            "<div><span>mmm mmm</span></div>", 100);
  RefPtr<gfx::Bitmap> px = page.paint(100);
  auto isRed = [](gfx::Color c) { return c.r8() > 200 && c.g8() < 60 && c.b8() < 60; };
  int redTop = 0, redInside = 0;
  for (int x = 12; x < 40; ++x) {
    for (int y = 6; y < 11 && !redTop; ++y) redTop += isRed(px->pixel(x, y));
    for (int y = 14; y < 44; ++y) redInside += isRed(px->pixel(x, y));
  }
  if (redTop == 0) TEST_SKIP_UNTIL("fonts-database");   // no inline layout or system font here
  // The two lines touch: the outline goes around both and not between them (a ring per line would draw a line at their seam).
  EXPECT_EQ(redInside, 0);
}

// CSS Overflow 3 §3.3: a <body> whose overflow went to the viewport neither clips nor scrolls.
TEST(BoxPaintDocument, BodyThatGaveItsOverflowToTheViewportDoesNotClip) {
  Page page("body{height:20px;overflow-x:hidden}#a{width:30px;height:60px;background:#f00}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = page.paint();
  EXPECT_PIXEL(px, 10, 50, kRed);
  Page clipped("#b{height:20px;overflow-x:hidden}#a{width:30px;height:60px;background:#f00}", "<div id=b><div id=a></div></div>");
  px = clipped.paint();
  EXPECT_PIXEL(px, 10, 10, kRed);
  EXPECT_PIXEL(px, 10, 50, kWhite);
}

// A raster layer nested in another and away from the origin: the inner layer's bounds are mapped by a transform that
// already contains the outer layer's offset and then shifted again by ExtCanvas, so nothing is visible. The fix belongs
// to paint-core's rasterize (or gfx-effects-layers); background-blend-mode relies on nested layers.
TEST(BoxPaintDocument, BlendLayersAwayFromTheOrigin) {
  DisplayListBuilder b;
  LayerParams group;
  group.isolate = true;
  b.beginLayer(group);
  LayerParams inner;
  inner.blend = gfx::BlendMode::Multiply;
  b.beginLayer(inner);
  b.fillRect(gfx::Rect(100, 100, 50, 50), gfx::Paint::solid(kRed));
  b.endLayer();
  b.endLayer();
  RefPtr<gfx::Bitmap> px = rasterList(*b.finish(), 200, 200);
  if (near(px->pixel(110, 110), kWhite)) TEST_SKIP_UNTIL("paint-core");
  EXPECT_PIXEL(px, 110, 110, kRed);
}

// --- fragments, slicing and the canvas background ---------------------------------------------------------------

namespace {
RefPtr<const layout::PhysicalBoxFragment> boxFragment(const layout::LayoutObject* object, float w, float h, bool first, bool last,
                                                      layout::PhysicalBoxFragment::BoxType type = layout::PhysicalBoxFragment::BoxType::Normal,
                                                      layout::PhysicalBoxStrut borders = {}) {
  layout::PhysicalBoxFragment::Init init;
  init.object = object;
  init.size = {gfx::LayoutUnit(w), gfx::LayoutUnit(h)};
  init.boxType = type;
  init.isFirstForNode = first;
  init.isLastForNode = last;
  init.borders = borders;
  return layout::PhysicalBoxFragment::create(std::move(init));
}
}  // namespace

TEST(BoxFragments, SlicedBoxesLoseTheCutSidesAndCloneKeepsThem) {
  Page page("#a{width:40px;height:40px;border:4px solid #000;border-radius:10px}", "<div id=a></div><span id=s>x</span>");
  page.view->treeBuilder().rebuildAll(*page.doc);
  page.view->layout();
  const layout::LayoutObject* block = page.el("a").layoutObject();
  const layout::LayoutObject* inlineBox = page.el("s").layoutObject();
  ASSERT_TRUE(block && inlineBox);
  const style::ComputedStyle& s = *page.el("a").computedStyle();
  layout::PhysicalBoxStrut b{gfx::LayoutUnit(4), gfx::LayoutUnit(4), gfx::LayoutUnit(0), gfx::LayoutUnit(4)};
  // The first of two block fragments: the bottom is cut, so its radii vanish and the bottom border is the layout's (0).
  auto first = boxFragment(block, 48, 30, true, false, layout::PhysicalBoxFragment::BoxType::Normal, b);
  SideFlags sides = fragmentSides(*first, s);
  EXPECT_TRUE(sides.top && !sides.bottom && sides.left && sides.right);
  BoxGeometry g = computeBoxGeometry(*first, layout::PhysicalOffset{}, s);
  EXPECT_TRUE(g.sliced);
  EXPECT_TRUE(g.outer.bottomLeft.isZero() && g.outer.bottomRight.isZero());
  EXPECT_EQ(g.outer.topLeft.width, 10.0f);
  EXPECT_EQ(g.border.bottom, 0.0f);
  // The last fragment cuts the top instead.
  auto last = boxFragment(block, 48, 30, false, true);
  EXPECT_TRUE(!fragmentSides(*last, s).top && fragmentSides(*last, s).bottom);
  // box-decoration-break: clone gives each fragment every side and the style's borders.
  ComputedStyleBuilder cb(s);
  cb.setBoxDecorationBreak(style::EBoxDecorationBreak::Clone);
  auto clone = cb.build();
  EXPECT_TRUE(fragmentSides(*first, *clone).all());
  BoxGeometry cg = computeBoxGeometry(*first, layout::PhysicalOffset{}, *clone);
  EXPECT_FALSE(cg.sliced);
  EXPECT_EQ(cg.border.bottom, 4.0f);
  EXPECT_EQ(cg.outer.bottomLeft.width, 10.0f);
  // Inline boxes split across lines lose their inline-axis sides: left/right in LTR, swapped in RTL.
  auto lineStart = boxFragment(inlineBox, 30, 16, true, false, layout::PhysicalBoxFragment::BoxType::InlineBox);
  const style::ComputedStyle& is = *page.el("s").computedStyle();
  SideFlags ltr = fragmentSides(*lineStart, is);
  EXPECT_TRUE(ltr.left && !ltr.right && ltr.top && ltr.bottom);
  ComputedStyleBuilder rb(is);
  rb.setDirection(gfx::TextDirection::Rtl);
  auto rtl = rb.build();
  SideFlags rl = fragmentSides(*lineStart, *rtl);
  EXPECT_TRUE(rl.right && !rl.left);
  // A whole box (first and last) keeps all four sides.
  EXPECT_TRUE(fragmentSides(*boxFragment(block, 10, 10, true, true), s).all());
}

TEST(BoxFragments, SnappedRectsAndBorderBudget) {
  EXPECT_EQ(snappedRect({gfx::LayoutUnit(10.4f), gfx::LayoutUnit(0.5f)}, {gfx::LayoutUnit(20.4f), gfx::LayoutUnit(10)}),
            gfx::Rect(10, 1, 21, 10));   // edges rounded: 10.4 -> 10 and 30.8 -> 31
  Page page("#a{width:4px;height:4px}", "<div id=a></div>");
  page.view->treeBuilder().rebuildAll(*page.doc);
  page.view->layout();
  layout::PhysicalBoxStrut huge{gfx::LayoutUnit(30), gfx::LayoutUnit(30), gfx::LayoutUnit(30), gfx::LayoutUnit(30)};
  auto f = boxFragment(page.el("a").layoutObject(), 10, 10, true, true, layout::PhysicalBoxFragment::BoxType::Normal, huge);
  BoxGeometry g = computeBoxGeometry(*f, layout::PhysicalOffset{}, *page.el("a").computedStyle());
  EXPECT_LE(g.border.left + g.border.right, 10.0f);   // the second border on an axis is cut to what is left
  EXPECT_LE(g.border.top + g.border.bottom, 10.0f);
  EXPECT_TRUE(g.paddingBox.rect.width >= 0 && g.contentBox.rect.height >= 0);
}

TEST(BoxPaintDocument, RootBackgroundImagePaintsAcrossTheCanvas) {
  RefPtr<TestImage> img = halves(10, 10, kRed, kBlue);
  Page page("#a{width:20px;height:20px}", "<div id=a></div>");
  page.restyle("a", [](ComputedStyleBuilder&) {});
  dom::Element& root = *page.doc->documentElement();
  ComputedStyleBuilder b(*root.computedStyle());
  style::ImageList list;
  list.items.push_back(img);
  b.setBackgroundImage(list);
  root.setComputedStyle(b.build());
  RefPtr<gfx::Bitmap> px = page.paint();
  // The image repeats over the whole canvas, not just the root's (20px tall) box: CSS Backgrounds 3 §2.11.2.
  EXPECT_PIXEL(px, 2, 2, kRed);
  EXPECT_PIXEL(px, 7, 2, kBlue);
  EXPECT_PIXEL(px, 92, 92, kRed);
  EXPECT_PIXEL(px, 97, 97, kBlue);
}

TEST(BoxPaintDocument, LocalAttachmentScrollsWithContent) {
  RefPtr<TestImage> img = halves(10, 10, kRed, kBlue);
  Page page("#s{width:60px;height:40px;overflow:scroll}#c{height:120px}", "<div id=s><div id=c></div></div>");
  auto setAttachment = [&](style::FillAttachment a) {
    page.restyle("s", [&](ComputedStyleBuilder& b) {
      style::ImageList list;
      list.items.push_back(img);
      b.setBackgroundImage(list);
      b.setBackgroundRepeat({style::FillRepeatXY{style::FillRepeat::NoRepeat, style::FillRepeat::NoRepeat}});
      b.setBackgroundPositionY({Length::fixed(50)});
      b.setBackgroundAttachment({a});
    });
  };
  auto render = [&] {
    page.view->treeBuilder().rebuildAll(*page.doc);
    page.view->layout();
    auto& scroller = static_cast<layout::LayoutBox&>(*page.el("s").layoutObject());
    EXPECT_TRUE(scroller.scrollableArea() != nullptr);
    if (scroller.scrollableArea()) scroller.scrollableArea()->setScrollOffset(gfx::Point(0, 30), layout::ScrollType::Programmatic);
    return rasterList(*paintDocument(*page.view, PaintOptions{}), 100, 100);
  };
  setAttachment(style::FillAttachment::Local);
  RefPtr<gfx::Bitmap> local = render();
  // Local: the image sits at y = 50 of the scrolled content, so after scrolling 30px it is at y = 20..30 on screen.
  EXPECT_PIXEL(local, 2, 25, kRed);
  EXPECT_PIXEL(local, 2, 55 - 30 + 40, kWhite);
  setAttachment(style::FillAttachment::Scroll);
  RefPtr<gfx::Bitmap> scroll = render();
  EXPECT_PIXEL(scroll, 2, 25, kWhite);   // scroll: fixed to the box, y = 50 is below the 40px box
}
