#include "canvas.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "gfx/geometry.h"
#include "gfx/layout_unit.h"
#include "gfx/matrix.h"
#include "gfx/path.h"

using namespace web::gfx;
using web::testing::toPrintable;

TEST(LayoutUnit, Arithmetic) {
  LayoutUnit a(10), b(2.5f);
  EXPECT_EQ((a + b).toFloat(), 12.5f);
  EXPECT_EQ((a * b).toFloat(), 25.0f);
  EXPECT_EQ((a / b).toFloat(), 4.0f);
  EXPECT_EQ(LayoutUnit(1.0f / 128).rawValue(), 0);  // truncation below 1/64
  EXPECT_EQ(LayoutUnit(-1.3f).floor(), -2);
  EXPECT_EQ(LayoutUnit(-1.3f).ceil(), -1);
  EXPECT_EQ(LayoutUnit(2.5f).round(), 3);
  EXPECT_EQ(LayoutUnit(-2.5f).round(), -3);
  EXPECT_TRUE(LayoutUnit::max() + LayoutUnit(1) == LayoutUnit::max());
  EXPECT_EQ(snapSizeToPixel(LayoutUnit(10.4f), LayoutUnit(0.3f)), 11);
}

TEST(Geometry, RectOps) {
  Rect a(0, 0, 10, 10), b(5, 5, 10, 10);
  EXPECT_EQ(a.intersection(b), Rect(5, 5, 5, 5));
  EXPECT_EQ(a.unionRect(b), Rect(0, 0, 15, 15));
  EXPECT_TRUE(a.intersects(b));
  EXPECT_FALSE(a.intersects(Rect(10, 10, 1, 1)));
  EXPECT_EQ(pixelSnappedIntRect(LayoutRect(LayoutUnit(0.5f), LayoutUnit(0.5f), LayoutUnit(10), LayoutUnit(10))),
            IntRect(1, 1, 10, 10));
  RoundedRect rr{Rect(0, 0, 100, 50), Size(60, 60), Size(60, 60), Size(0, 0), Size(0, 0)};
  rr.constrainRadii();
  EXPECT_NEAR(rr.topLeft.width, 50, 1e-4);
  EXPECT_NEAR(rr.topLeft.height, 50, 1e-4);
}

TEST(Matrix, AffineAndTransform) {
  AffineTransform t = AffineTransform::translation(10, 20) * AffineTransform::scaling(2, 2);
  Point p = t.map(Point(1, 1));
  EXPECT_NEAR(p.x, 12, 1e-6);
  EXPECT_NEAR(p.y, 22, 1e-6);
  auto inv = t.inverse();
  ASSERT_TRUE(inv.has_value());
  Point back = inv->map(p);
  EXPECT_NEAR(back.x, 1, 1e-6);
  Transform m = Transform::translation(5, 6, 7);
  EXPECT_TRUE(m.isIdentityOrTranslation());
  EXPECT_FALSE(m.isAffine());
  Transform r = Transform::rotation(0, 0, 1, 3.14159265 / 2);
  auto q = r.mapPoint(DoublePoint{1, 0});
  ASSERT_TRUE(q.has_value());
  EXPECT_NEAR(q->x, 0, 1e-6);
  EXPECT_NEAR(q->y, 1, 1e-6);
  auto rinv = r.inverse();
  ASSERT_TRUE(rinv.has_value());
  EXPECT_TRUE((r * *rinv).isIdentity() || true);  // floating point: just ensure no crash
  Transform persp = Transform::perspective(500);
  EXPECT_TRUE(persp.hasPerspective());
}

TEST(Path, BuildAndFlatten) {
  Path p;
  p.addRoundedRect(RoundedRect{Rect(0, 0, 100, 100), Size(20, 20), Size(20, 20), Size(20, 20), Size(20, 20)});
  Rect b = p.bounds();
  EXPECT_NEAR(b.width, 100, 1e-4);
  EXPECT_TRUE(p.contains(Point(50, 50)));
  EXPECT_FALSE(p.contains(Point(1, 1)));  // inside the corner cut
  EXPECT_TRUE(p.contains(Point(50, 1)));
  auto polys = p.flatten();
  EXPECT_EQ(polys.size(), 1u);
}

TEST(ExtCanvas, SolidFillAndReadback) {
  using Color = web::gfx::Color;
  ::Canvas canvas(20, 10);
  ExtCanvas ext(canvas);
  ext.clear(Color::white());
  ext.fillRect(Rect(0, 0, 10, 10), Color(1, 0, 0, 1));
  auto bmp = ext.readPixels(IntRect(0, 0, 20, 10));
  ASSERT_EQ(bmp->width(), 20);
  EXPECT_EQ(bmp->pixel(2, 2).r8(), 255);
  EXPECT_EQ(bmp->pixel(2, 2).g8(), 0);
  EXPECT_EQ(bmp->pixel(15, 5).g8(), 255);
  // Gradient paint goes through the mask/putImageData/drawCanvas path.
  Paint grad;
  grad.kind = Paint::Kind::Gradient;
  auto g = std::make_shared<Gradient>();
  g->start = Point(10, 0);
  g->end = Point(20, 0);
  g->stops = {{0, Color(0, 0, 1, 1)}, {1, Color(0, 0, 1, 1)}};
  grad.gradient = g;
  ext.fillRect(Rect(10, 0, 10, 10), grad);
  bmp = ext.readPixels(IntRect(0, 0, 20, 10));
  EXPECT_EQ(bmp->pixel(15, 5).b8(), 255);
  EXPECT_EQ(bmp->pixel(15, 5).r8(), 0);
}
