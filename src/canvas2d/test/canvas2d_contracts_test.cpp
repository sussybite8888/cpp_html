// Wave-0 tests of the canvas2d module: context registration, the drawing state stack, fillRect/clearRect through
// ExtCanvas and bitmap(), colour parsing, paths, gradients and ImageData (docs/design/canvas2d.md §1-§2).
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "canvas2d/canvas_rendering_context_2d.h"
#include "canvas2d/offscreen_canvas.h"
#include "canvas2d/registration.h"
#include "codec/png.h"
#include "framework/test.h"

using namespace web;
using namespace web::canvas2d;

namespace {

// The wave-0 CanvasRenderingContext2D never dereferences its HTMLCanvasElement (html-elements-embedded creates the
// class after wave 0), so tests hand it a reference to scratch storage that is never read.
html::HTMLCanvasElement& fakeCanvasElement() {
  alignas(std::max_align_t) static unsigned char storage[64];
  return *reinterpret_cast<html::HTMLCanvasElement*>(storage);
}

RefPtr<CanvasRenderingContext2D> make2d(int w, int h, bool alpha = true) {
  CanvasRenderingContext2DSettings settings;
  settings.alpha = alpha;
  return CanvasRenderingContext2D::create(fakeCanvasElement(), settings, gfx::IntSize(w, h));
}

struct Px { int r, g, b, a; };
Px at(const RefPtr<const gfx::Bitmap>& bitmap, int x, int y) {
  gfx::Color c = bitmap->pixel(x, y);
  return {c.r8(), c.g8(), c.b8(), c.a8()};
}
bool isPx(Px p, int r, int g, int b, int a) { return p.r == r && p.g == g && p.b == b && p.a == a; }

}  // namespace

TEST(Canvas2D, FillRectThenBitmapPixels) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(20, 10);
  EXPECT_EQ(ctx->contextType(), String("2d"));
  ASSERT_TRUE(ctx->bitmap() != nullptr);
  EXPECT_EQ(ctx->bitmap()->width(), 20);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 5, 5), 0, 0, 0, 0));  // transparent black initially
  uint64_t version = ctx->contentVersion();
  ctx->setFillStyle(String("#ff0000"));
  ctx->fillRect(2, 2, 6, 4);
  EXPECT_GT(ctx->contentVersion(), version);
  RefPtr<const gfx::Bitmap> bmp = ctx->bitmap();
  EXPECT_TRUE(isPx(at(bmp, 4, 3), 255, 0, 0, 255));
  EXPECT_TRUE(isPx(at(bmp, 1, 1), 0, 0, 0, 0));
  EXPECT_TRUE(isPx(at(bmp, 9, 3), 0, 0, 0, 0));
  ctx->setFillStyle(String("blue"));
  ctx->fillRect(8, 0, 4, 10);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 9, 3), 0, 0, 255, 255));
  ctx->clearRect(0, 0, 20, 10);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 4, 3), 0, 0, 0, 0));
  ctx->resize(8, 8);
  EXPECT_EQ(ctx->bitmap()->width(), 8);
  ctx->resize(0, 5);
  EXPECT_TRUE(ctx->bitmap() == nullptr);
  ctx->fillRect(0, 0, 5, 5);  // a context without pixels ignores drawing
}

TEST(Canvas2D, OpaqueContextClearsToBlack) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(4, 4, /*alpha=*/false);
  EXPECT_TRUE(ctx->isOpaque());
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 1, 1), 0, 0, 0, 255));
  ctx->setFillStyle(String("white"));
  ctx->fillRect(0, 0, 4, 4);
  ctx->clearRect(0, 0, 2, 2);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 1, 1), 0, 0, 0, 255));
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 3, 3), 255, 255, 255, 255));
}

TEST(Canvas2D, StyleParsingAndSerialization) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(8, 8);
  RefPtr<OffscreenCanvasRenderingContext2D> ctx = canvas->getContext2D();
  auto style = [&] { return std::get<String>(ctx->fillStyle()); };
  EXPECT_EQ(style(), String("#000000"));
  ctx->setFillStyle(String("RED"));
  EXPECT_EQ(style(), String("#ff0000"));
  ctx->setFillStyle(String("#0f0"));
  EXPECT_EQ(style(), String("#00ff00"));
  ctx->setFillStyle(String("#ff000080"));
  EXPECT_EQ(style(), String("rgba(255, 0, 0, 0.5)"));
  ctx->setFillStyle(String("not a color"));  // invalid values are ignored
  EXPECT_EQ(style(), String("rgba(255, 0, 0, 0.5)"));
  ctx->setFillStyle(String("transparent"));
  EXPECT_EQ(style(), String("rgba(0, 0, 0, 0)"));
  ctx->setShadowColor(String("#123456"));
  EXPECT_EQ(ctx->shadowColor(), String("#123456"));
  ctx->setLineWidth(-1);
  ctx->setLineWidth(0);
  EXPECT_EQ(ctx->lineWidth(), 1.0);
  ctx->setLineCap(String("round"));
  ctx->setLineCap(String("bogus"));
  EXPECT_EQ(ctx->lineCap(), String("round"));
  ctx->setGlobalCompositeOperation(String("xor"));
  ctx->setGlobalCompositeOperation(String("nonsense"));
  EXPECT_EQ(ctx->globalCompositeOperation(), String("xor"));
  ctx->setLineDash({1, 2, 3});
  EXPECT_EQ(ctx->getLineDash().size(), 6u);
  ctx->setLineDash({-1});
  EXPECT_EQ(ctx->getLineDash().size(), 6u);
  ctx->setFont(String("bold 12px Arial"));
  ctx->setFont(String("garbage"));
  EXPECT_EQ(ctx->font(), String("bold 12px Arial"));
  ctx->setGlobalAlpha(2);
  EXPECT_EQ(ctx->globalAlpha(), 1.0);
}

TEST(Canvas2D, StateStackAndTransforms) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(10, 10);
  ctx->setFillStyle(String("#00ff00"));
  ctx->save();
  ctx->setFillStyle(String("#0000ff"));
  ctx->translate(5, 5);
  ctx->setGlobalAlpha(0.5);
  ctx->fillRect(0, 0, 2, 2);
  EXPECT_EQ(ctx->getTransform()->e(), 5.0);
  ctx->restore();
  EXPECT_EQ(std::get<String>(ctx->fillStyle()), String("#00ff00"));
  EXPECT_EQ(ctx->getTransform()->e(), 0.0);
  EXPECT_EQ(ctx->globalAlpha(), 1.0);
  Px p = at(ctx->bitmap(), 6, 6);
  EXPECT_EQ(p.b, 255);
  EXPECT_NEAR(p.a, 128, 2);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 1, 1), 0, 0, 0, 0));
  ctx->restore();  // restore on an empty stack does nothing
  ctx->setTransform(2, 0, 0, 2, 0, 0);
  ctx->fillRect(0, 0, 1, 1);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 1, 1), 0, 255, 0, 255));
  ExceptionState es;
  dom::DOMMatrix2DInit bad;
  bad.a = std::numeric_limits<double>::infinity();
  ctx->setTransform(bad, es);
  EXPECT_TRUE(es.hadException());
  ctx->resetTransform();
  EXPECT_TRUE(ctx->getTransform()->isIdentity());
  ExceptionState layerErr;
  ctx->endLayer(layerErr);
  EXPECT_EQ(layerErr.code(), DOMExceptionCode::InvalidStateError);
}

TEST(Canvas2D, PathsAndClip) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(20, 20);
  ExceptionState es;
  ctx->arcTo(10, 0, 10, 10, -1, es);
  EXPECT_EQ(es.code(), DOMExceptionCode::IndexSizeError);
  es.clear();
  ctx->arc(5, 5, -1, 0, 3, false, es);
  EXPECT_TRUE(es.hadException());
  es.clear();
  ctx->roundRect(0, 0, 10, 10, {}, es);
  EXPECT_TRUE(es.hadException());
  es.clear();
  ctx->beginPath();
  ctx->roundRect(2, 2, 10, 10, {3.0}, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(ctx->isPointInPath(7, 7));
  EXPECT_FALSE(ctx->isPointInPath(2, 2));  // the rounded corner is cut
  ctx->beginPath();
  ctx->moveTo(0, 0);
  ctx->arcTo(10, 0, 10, 10, 4, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_FALSE(ctx->path().isEmpty());
  ctx->beginPath();
  ctx->rect(0, 0, 10, 10);
  ctx->clip();
  ctx->setFillStyle(String("#ff0000"));
  ctx->fillRect(0, 0, 20, 20);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 5, 5), 255, 0, 0, 255));
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 15, 15), 0, 0, 0, 0));
  ctx->beginPath();
  ctx->moveTo(std::nan(""), 0);  // non-finite arguments are ignored
  EXPECT_TRUE(ctx->path().isEmpty());
  RefPtr<canvas2d::Path2D> p2 = canvas2d::Path2D::create();
  p2->rect(0, 0, 10, 10);
  RefPtr<canvas2d::Path2D> merged = canvas2d::Path2D::create(*p2);
  dom::DOMMatrix2DInit shift;
  shift.e = 100;
  merged->addPath(*p2, shift, es);
  EXPECT_NEAR(merged->path().bounds().x, 0, 0.01);
  EXPECT_NEAR(merged->path().bounds().right(), 110, 0.01);
}

TEST(Canvas2D, Path2DFromSvgPathData) {
  TEST_SKIP_UNTIL("gfx-raster-core");  // gfx::Path::parseSvgPathData is a wave-0 stub
  EXPECT_FALSE(canvas2d::Path2D::create("M0 0 L10 0 L10 10 Z")->path().isEmpty());
}

TEST(Canvas2D, GradientsAndPatterns) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(10, 2);
  RefPtr<CanvasGradient> gradient = ctx->createLinearGradient(0, 0, 10, 0);
  ExceptionState es;
  gradient->addColorStop(1.5, "red", es);
  EXPECT_EQ(es.code(), DOMExceptionCode::IndexSizeError);
  es.clear();
  gradient->addColorStop(0.5, "nonsense", es);
  EXPECT_EQ(es.code(), DOMExceptionCode::SyntaxError);
  es.clear();
  gradient->addColorStop(0, "black", es);
  gradient->addColorStop(1, "white", es);
  EXPECT_FALSE(es.hadException());
  ctx->setFillStyle(gradient);
  ctx->fillRect(0, 0, 10, 2);
  RefPtr<const gfx::Bitmap> bmp = ctx->bitmap();
  EXPECT_LT(at(bmp, 1, 0).r, at(bmp, 8, 0).r);
  EXPECT_TRUE(ctx->createRadialGradient(0, 0, -1, 0, 0, 1, es) == nullptr);
  EXPECT_EQ(es.code(), DOMExceptionCode::IndexSizeError);
  es.clear();
  RefPtr<gfx::Bitmap> tile = makeRef<gfx::Bitmap>(1, 1);
  tile->fill(gfx::Color::fromRGBA8(0, 0, 255, 255));
  EXPECT_TRUE(CanvasPattern::create(tile.get(), "bogus", true, es) == nullptr && es.code() == DOMExceptionCode::SyntaxError);
  es.clear();
  RefPtr<CanvasPattern> pattern = CanvasPattern::create(tile.get(), "repeat", true, es);
  ASSERT_TRUE(pattern != nullptr);
  ctx->setFillStyle(pattern);
  ctx->fillRect(0, 0, 10, 2);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 5, 1), 0, 0, 255, 255));
}

TEST(Canvas2D, ImageDataAndPixelAccess) {
  ExceptionState es;
  EXPECT_TRUE(ImageData::create(0, 5, {}, es) == nullptr);
  EXPECT_EQ(es.code(), DOMExceptionCode::IndexSizeError);
  es.clear();
  EXPECT_TRUE(ImageData::create(Bytes(7), 1, std::nullopt, {}, es) == nullptr);
  EXPECT_EQ(es.code(), DOMExceptionCode::InvalidStateError);
  es.clear();
  RefPtr<ImageData> data = ImageData::create(Bytes(2 * 3 * 4, 0), 2, 3, {}, es);
  ASSERT_TRUE(data != nullptr);
  EXPECT_EQ(data->height(), 3);
  RefPtr<CanvasRenderingContext2D> ctx = make2d(6, 6);
  for (size_t i = 0; i < data->data().size(); i += 4) {
    data->data()[i] = 10;
    data->data()[i + 1] = 20;
    data->data()[i + 2] = 30;
    data->data()[i + 3] = 255;
  }
  ctx->putImageData(*data, 1, 1, es);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 1, 1), 10, 20, 30, 255));
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 3, 1), 0, 0, 0, 0));
  RefPtr<ImageData> back = ctx->getImageData(0, 0, 4, 4, {}, es);
  ASSERT_TRUE(back != nullptr);
  EXPECT_EQ(back->data()[(1 * 4 + 1) * 4], 10);
  EXPECT_EQ(back->data()[0], 0);
  RefPtr<ImageData> partial = ctx->getImageData(-1, -1, 3, 3, {}, es);  // partly outside: transparent there
  EXPECT_EQ(partial->data()[3], 0);
  EXPECT_EQ(partial->data()[(1 * 3 + 1) * 4 + 3], 0);
  EXPECT_EQ(partial->data()[(2 * 3 + 2) * 4], 10);
  EXPECT_TRUE(ctx->getImageData(0, 0, 0, 4, {}, es) == nullptr);
  EXPECT_EQ(es.code(), DOMExceptionCode::IndexSizeError);
}

TEST(Canvas2D, OffscreenCanvasAndImageBitmap) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(4, 4);
  ExceptionState es;
  EXPECT_TRUE(canvas->transferToImageBitmap(es) == nullptr);  // no context yet
  EXPECT_TRUE(es.hadException());
  es.clear();
  RefPtr<OffscreenCanvasRenderingContext2D> ctx = canvas->getContext2D();
  EXPECT_EQ(canvas->getContext2D().get(), ctx.get());
  ctx->setFillStyle(String("#010203"));
  ctx->fillRect(0, 0, 4, 4);
  RefPtr<ImageBitmap> bitmap = canvas->transferToImageBitmap(es);
  ASSERT_TRUE(bitmap != nullptr);
  EXPECT_EQ(bitmap->width(), 4u);
  EXPECT_TRUE(isPx(at(bitmap->pixels(), 2, 2), 1, 2, 3, 255));
  EXPECT_TRUE(isPx(at(canvas->currentBitmap(), 2, 2), 0, 0, 0, 0));  // cleared by the transfer
  ctx->drawImage(bitmap, 0, 0, es);
  EXPECT_TRUE(isPx(at(canvas->currentBitmap(), 2, 2), 1, 2, 3, 255));
  ctx->drawImage(CanvasImageSource(bitmap), 1, 1, 2, 2, 0, 0, 4, 4, es);
  EXPECT_FALSE(es.hadException());
  bitmap->close();
  EXPECT_EQ(bitmap->width(), 0u);
  ctx->drawImage(bitmap, 0, 0, es);
  EXPECT_EQ(es.code(), DOMExceptionCode::InvalidStateError);
  RefPtr<Promise> blob = canvas->convertToBlob();
  ASSERT_TRUE(blob->state() == Promise::State::Fulfilled);
  const Bytes& png = std::get<Bytes>(blob->value());
  EXPECT_TRUE(codec::isPng(png));
  canvas->setWidth(0);
  EXPECT_TRUE(canvas->currentBitmap() == nullptr);
}

TEST(Canvas2D, ContextFactoriesAreRegistered) {
  registerCanvasContexts();
  ASSERT_TRUE(html::canvasContextFactory("2d") != nullptr);
  ASSERT_TRUE(html::canvasContextFactory("bitmaprenderer") != nullptr);
  ASSERT_TRUE(html::canvasContextFactory("webgl") != nullptr);
  EXPECT_TRUE(html::canvasContextFactory("nonsense") == nullptr);
  html::CanvasContextAttributes attributes;
  RefPtr<html::CanvasRenderingContext> ctx = (*html::canvasContextFactory("2d"))(fakeCanvasElement(), attributes);
  ASSERT_TRUE(ctx != nullptr);
  EXPECT_EQ(ctx->contextType(), String("2d"));
  EXPECT_EQ(ctx->bitmap()->width(), 300);
  EXPECT_EQ(ctx->bitmap()->height(), 150);
  EXPECT_TRUE((*html::canvasContextFactory("webgl"))(fakeCanvasElement(), attributes) == nullptr);
  RefPtr<html::CanvasRenderingContext> bitmapRenderer = (*html::canvasContextFactory("bitmaprenderer"))(fakeCanvasElement(), attributes);
  EXPECT_EQ(bitmapRenderer->contextType(), String("bitmaprenderer"));
  EXPECT_TRUE(bitmapRenderer->bitmap() == nullptr);
}
