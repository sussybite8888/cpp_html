// Tests for the wave-0 gfx contracts (ARCHITECTURE.md §3.5): writing_mode.h,
// RoundedRect::cornerShape/toPath, DoubleQuad, FilterOp::Reference/BitmapFilter,
// EdgeMode, ImageSampling and CanvasCaps.
#include <type_traits>

#include "canvas.h"
#include "framework/test.h"
#include "gfx/canvas_caps.h"
#include "gfx/canvas_ext.h"
#include "gfx/geometry.h"
#include "gfx/image.h"
#include "gfx/path.h"
#include "gfx/writing_mode.h"

using namespace web::gfx;
using web::RefPtr;

TEST(WritingMode, SharedEnums) {
  static_assert(std::is_enum_v<WritingMode> && std::is_enum_v<TextDirection> && std::is_enum_v<TextOrientation>);
  EXPECT_EQ(static_cast<int>(WritingMode::HorizontalTb), 0);
  EXPECT_TRUE(isHorizontal(WritingMode::HorizontalTb));
  EXPECT_TRUE(isVertical(WritingMode::VerticalRl));
  EXPECT_TRUE(isVertical(WritingMode::SidewaysLr));
  EXPECT_EQ(static_cast<int>(TextDirection::Ltr), 0);
  EXPECT_EQ(static_cast<int>(TextOrientation::Mixed), 0);
}

TEST(RoundedRect, ToPathHonoursRoundCorners) {
  RoundedRect rr{Rect(0, 0, 100, 100), Size(30, 30), Size(30, 30), Size(30, 30), Size(30, 30)};
  EXPECT_EQ(rr.cornerShape, (std::array<float, 4>{1, 1, 1, 1}));
  Path p = rr.toPath();
  EXPECT_NEAR(p.bounds().width, 100, 1e-3);
  EXPECT_TRUE(p.contains(Point(50, 50)));
  EXPECT_FALSE(p.contains(Point(2, 2)));    // cut off by the round corner
  EXPECT_TRUE(p.contains(Point(50, 2)));    // straight edge
  EXPECT_TRUE(p.contains(Point(10, 10)) == false || p.contains(Point(20, 20)));
  // Square rect: the path is the plain rect.
  RoundedRect square{Rect(0, 0, 10, 10), Size(), Size(), Size(), Size()};
  EXPECT_TRUE(square.toPath().contains(Point(0.5f, 0.5f)));
}

TEST(RoundedRect, ToPathAppliesRadiusAdjustmentWithoutMutating) {
  // CSS Backgrounds 3 §5.5: 60+60 > 100 scales every radius by 100/120.
  RoundedRect rr{Rect(0, 0, 100, 100), Size(60, 60), Size(60, 60), Size(60, 60), Size(60, 60)};
  Path p = rr.toPath();
  EXPECT_NEAR(rr.topLeft.width, 60, 1e-6);  // the source is untouched
  EXPECT_TRUE(p.contains(Point(50, 50)));
  EXPECT_NEAR(p.bounds().width, 100, 1e-3);
  EXPECT_FALSE(p.contains(Point(3, 3)));
  RoundedRect other = rr;
  other.cornerShape = {2, 1, 1, 1};
  EXPECT_FALSE(rr == other);
}

TEST(DoubleQuad, BoundingBox) {
  DoubleQuad q({10, 0}, {20, 10}, {10, 20}, {0, 10});  // a diamond
  DoubleRect b = q.boundingBox();
  EXPECT_NEAR(b.x, 0, 1e-9);
  EXPECT_NEAR(b.y, 0, 1e-9);
  EXPECT_NEAR(b.width, 20, 1e-9);
  EXPECT_NEAR(b.height, 20, 1e-9);
  DoubleQuad r = DoubleQuad::fromRect(DoubleRect(1, 2, 3, 4));
  EXPECT_TRUE(r.p3 == DoublePoint(4, 6));
  EXPECT_TRUE(r.boundingBox() == DoubleRect(1, 2, 3, 4));
}

namespace {
class FixedFilter : public BitmapFilter {
 public:
  RefPtr<Bitmap> apply(const Bitmap& source, const Rect& referenceBoxDevice, float dsf) const override {
    lastDsf = dsf;
    lastWidth = referenceBoxDevice.width;
    return web::makeRef<Bitmap>(source.width() + 1, source.height());
  }
  mutable float lastDsf = 0, lastWidth = 0;
};
}  // namespace

TEST(FilterOp, ReferenceAndEdgeMode) {
  auto filter = std::make_shared<FixedFilter>();
  FilterOp op;
  op.kind = FilterOp::Kind::Reference;
  op.reference = filter;
  FilterChain chain;
  FilterOp blur;
  blur.kind = FilterOp::Kind::Blur;
  blur.amount = 2;
  EXPECT_EQ(static_cast<int>(blur.edge), static_cast<int>(EdgeMode::None));  // filter: blur() reads transparent edges
  blur.edge = EdgeMode::Mirror;                                              // backdrop-filter
  chain.push_back(blur);
  chain.push_back(op);
  EXPECT_EQ(chain.size(), 2u);
  Bitmap src(4, 4);
  RefPtr<Bitmap> out = chain[1].reference->apply(src, Rect(0, 0, 8, 8), 2);
  ASSERT_TRUE(out);
  EXPECT_EQ(out->width(), 5);
  EXPECT_NEAR(filter->lastDsf, 2, 1e-6);
  EXPECT_NEAR(filter->lastWidth, 8, 1e-6);
  ExtCanvas::blur(src, 1, EdgeMode::Mirror);  // stub must accept the edge mode
}

TEST(ExtCanvas, DrawBitmapTakesImageSampling) {
  ::Canvas canvas(8, 8);
  ExtCanvas ext(canvas);
  ext.clear(web::gfx::Color::white());
  Bitmap red(2, 2);
  red.fill(web::gfx::Color(1, 0, 0, 1));
  for (ImageSampling s : {ImageSampling::Nearest, ImageSampling::Bilinear, ImageSampling::HighQuality}) {
    ext.drawBitmap(red, Rect(0, 0, 4, 4), Rect(0, 0, 2, 2), s);
    auto px = ext.readPixels(IntRect(0, 0, 8, 8));
    EXPECT_EQ(px->pixel(1, 1).r8(), 255);
    EXPECT_EQ(px->pixel(1, 1).g8(), 0);
  }
  // Image::drawSampled forwards the sampling to drawBitmap.
  auto image = BitmapImage::create(web::makeRef<Bitmap>(red));
  ext.clear(web::gfx::Color::white());
  image->drawSampled(ext, Rect(4, 4, 4, 4), Rect(0, 0, 2, 2), ImageSampling::Nearest, 0);
  EXPECT_EQ(ext.readPixels(IntRect(0, 0, 8, 8))->pixel(5, 5).g8(), 0);
}

TEST(CanvasCaps, NativeBackendHasNoShortcuts) {
  ::Canvas canvas(2, 2);
  CanvasCaps caps = capsFor(canvas);
#ifndef __EMSCRIPTEN__
  EXPECT_FALSE(caps.hasBlendModes);
  EXPECT_FALSE(caps.putImageReplaces);
  EXPECT_FALSE(caps.shapedText);
#else
  EXPECT_TRUE(caps.putImageReplaces);
#endif
}
