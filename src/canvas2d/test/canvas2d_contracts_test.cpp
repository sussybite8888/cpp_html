// Tests of the canvas2d module's contracts: context registration, the drawing state stack, fillRect/clearRect through
// ExtCanvas and bitmap(), colours, paths, gradients, patterns, ImageData, OffscreenCanvas and ImageBitmap
// (docs/design/canvas2d.md §1-§2).
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "canvas2d/canvas_rendering_context_2d.h"
#include "canvas2d/offscreen_canvas.h"
#include "canvas2d/registration.h"
#include "codec/png.h"
#include "dom/document.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/embedded/html_media_element.h"
#include "canvas2d/image_bitmap.h"
#include "canvas2d/bitmap_renderer.h"

using namespace web;
using namespace web::canvas2d;

namespace {

// A document with one connected-less <canvas> element per call (the element is the context's `canvas`).
struct Page {
  Page() {
    html::registerHTMLElements();
    doc = dom::Document::createHTML();
  }
  RefPtr<html::HTMLCanvasElement> canvas() {
    ExceptionState es;
    return RefPtr<html::HTMLCanvasElement>(static_cast<html::HTMLCanvasElement*>(doc->createElement(AtomicString("canvas"), es).get()));
  }
  RefPtr<dom::Document> doc;
};

Page& page() {
  static Page* p = new Page();
  return *p;
}

RefPtr<CanvasRenderingContext2D> make2d(int w, int h, bool alpha = true) {
  CanvasRenderingContext2DSettings settings;
  settings.alpha = alpha;
  static std::vector<RefPtr<html::HTMLCanvasElement>> keepAlive;  // the context refers to its element
  keepAlive.push_back(page().canvas());
  return CanvasRenderingContext2D::create(*keepAlive.back(), settings, gfx::IntSize(w, h));
}

struct Px { int r, g, b, a; };
Px at(const RefPtr<const gfx::Bitmap>& bitmap, int x, int y) {
  gfx::Color c = bitmap->pixel(x, y);
  return {c.r8(), c.g8(), c.b8(), c.a8()};
}
bool isPx(Px p, int r, int g, int b, int a) { return p.r == r && p.g == g && p.b == b && p.a == a; }
bool near(Px p, int r, int g, int b, int a, int tol = 2) {
  return std::abs(p.r - r) <= tol && std::abs(p.g - g) <= tol && std::abs(p.b - b) <= tol && std::abs(p.a - a) <= tol;
}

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
  ctx->setLineCap(CanvasLineCap::Round);
  EXPECT_EQ(String(toString(ctx->lineCap())), String("round"));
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
  bad.a = 1;
  bad.m11 = 2;  // an alias that disagrees with its primary member: TypeError
  ctx->setTransform(bad, es);
  EXPECT_TRUE(es.hadException());
  es.clear();
  dom::DOMMatrix2DInit infinite;
  infinite.a = std::numeric_limits<double>::infinity();
  ctx->setTransform(infinite, es);  // a non-finite member: the call does nothing
  EXPECT_FALSE(es.hadException());
  ctx->resetTransform();
  EXPECT_TRUE(ctx->getTransform()->isIdentity());
  ExceptionState layerErr;
  ctx->endLayer(layerErr);
  EXPECT_EQ(layerErr.code(), DOMExceptionCode::InvalidStateError);
}

TEST(Canvas2D, ReplaysRunawaySaves) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(4, 4);
  for (int i = 0; i < 300000; ++i) ctx->save();  // bounded: memory does not grow with every call
  ctx->setFillStyle(String("#123456"));
  for (int i = 0; i < 300000; ++i) ctx->restore();
  EXPECT_EQ(std::get<String>(ctx->fillStyle()), String("#000000"));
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
  ctx->roundRect(0, 0, 10, 10, RoundRectRadii{}, es);
  EXPECT_TRUE(es.hadException());
  es.clear();
  ctx->beginPath();
  ctx->roundRect(2, 2, 10, 10, RoundRectRadii{3.0}, es);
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

// Blink keeps the current path fixed in canvas space while the transform changes (the path is built under the transform
// it was added with): the classic "ellipse by non-uniform scale, restore, stroke" idiom has a uniform line width.
TEST(Canvas2D, PathStaysInCanvasSpaceAcrossTransformChanges) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(40, 40);
  ExceptionState es;
  ctx->save();
  ctx->translate(20, 20);
  ctx->scale(2, 1);
  ctx->beginPath();
  ctx->rect(-5, -5, 10, 10);  // device rectangle x 10..30, y 15..25
  ctx->restore();
  EXPECT_TRUE(ctx->isPointInPath(12, 16));
  EXPECT_TRUE(ctx->isPointInPath(28, 24));
  EXPECT_FALSE(ctx->isPointInPath(8, 20));
  ctx->setFillStyle(String("#0000ff"));
  ctx->fill();
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 20, 20), 0, 0, 255, 255));
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 11, 16), 0, 0, 255, 255));
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 5, 20), 0, 0, 0, 0));
}

TEST(Canvas2D, IsPointInStroke) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(40, 40);
  ctx->beginPath();
  ctx->moveTo(5, 20);
  ctx->lineTo(35, 20);
  ctx->setLineWidth(6);
  EXPECT_TRUE(ctx->isPointInStroke(20, 22));
  EXPECT_FALSE(ctx->isPointInStroke(20, 25));
  EXPECT_FALSE(ctx->isPointInStroke(2, 20));
  ctx->setLineCap(CanvasLineCap::Square);
  EXPECT_TRUE(ctx->isPointInStroke(3, 20));
  RefPtr<canvas2d::Path2D> p = canvas2d::Path2D::create(String("M0 0 L10 10 bogus"));  // geometry up to the error is kept
  EXPECT_TRUE(ctx->isPointInStroke(*p, 5, 5));
}

TEST(Canvas2D, Path2DFromSvgPathData) {
  EXPECT_FALSE(canvas2d::Path2D::create(String("M0 0 L10 0 L10 10 Z"))->path().isEmpty());
  EXPECT_TRUE(canvas2d::Path2D::create(std::optional<std::variant<RefPtr<canvas2d::Path2D>, String>>())->path().isEmpty());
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
  EXPECT_TRUE(ImageData::create(0u, 5u, {}, es) == nullptr);
  EXPECT_EQ(es.code(), DOMExceptionCode::IndexSizeError);
  es.clear();
  EXPECT_TRUE(ImageData::create(Bytes(7), 1u, std::nullopt, {}, es) == nullptr);
  EXPECT_EQ(es.code(), DOMExceptionCode::InvalidStateError);
  es.clear();
  RefPtr<ImageData> data = ImageData::create(Bytes(2 * 3 * 4, 0), 2u, 3u, {}, es);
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
  es.clear();
  RefPtr<ImageData> negative = ctx->createImageData(-3, -2, {}, es);  // the absolute value (§4.12.5.1.14)
  EXPECT_EQ(negative->width(), 3);
  EXPECT_EQ(negative->height(), 2);
  ImageDataSettings float16;
  float16.pixelFormat = ImageDataPixelFormat::RgbaFloat16;
  RefPtr<ImageData> half = ImageData::create(1u, 1u, float16, es);
  ASSERT_TRUE(half != nullptr);
  EXPECT_EQ(half->data().size(), 8u);
  RefPtr<gfx::Bitmap> red = ctx->getImageData(1, 1, 1, 1, float16, es)->toBitmap();  // half floats and back
  EXPECT_EQ(red->row(0)[0], 10);
  EXPECT_EQ(red->row(0)[1], 20);
  EXPECT_EQ(red->row(0)[2], 30);
  ImageDataSettings p3;
  p3.colorSpace = PredefinedColorSpace::DisplayP3;
  RefPtr<ImageData> wide = ImageData::create(Bytes{234, 51, 35, 255}, 1u, std::nullopt, p3, es);
  RefPtr<gfx::Bitmap> narrow = wide->toBitmap();  // display-p3 (234, 51, 35) is sRGB red
  EXPECT_NEAR(narrow->row(0)[0], 255, 1);
  EXPECT_NEAR(narrow->row(0)[1], 0, 2);
  EXPECT_NEAR(narrow->row(0)[2], 0, 2);
  EXPECT_TRUE(ImageData::create(1u << 20, 1u << 20, {}, es) == nullptr);  // too large: RangeError, never an allocation
  EXPECT_EQ(es.kind(), ExceptionState::Kind::RangeError);
}

TEST(Canvas2D, PutImageDataIgnoresTransformAndCompositing) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(6, 6);
  ExceptionState es;
  RefPtr<ImageData> data = ImageData::create(Bytes{1, 2, 3, 128}, 1u, std::nullopt, {}, es);
  ctx->setFillStyle(String("white"));
  ctx->fillRect(0, 0, 6, 6);
  ctx->setTransform(3, 0, 0, 3, 100, 100);
  ctx->setGlobalAlpha(0.1);
  ctx->setGlobalCompositeOperation(String("destination-out"));
  ctx->putImageData(*data, 2, 2, es);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 2, 2), 1, 2, 3, 128));  // replaced, not blended
  ctx->putImageData(*data, 1000000000, -1000000000, es);       // far outside: nothing, no overflow
  ctx->putImageData(*data, std::numeric_limits<int>::min(), std::numeric_limits<int>::max(), es);
}

TEST(Canvas2D, ShadowsBlurAndCompositing) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(40, 40);
  ctx->setShadowColor(String("rgba(0,0,0,1)"));
  ctx->setShadowOffsetX(10);
  ctx->setShadowOffsetY(10);
  ctx->setFillStyle(String("#ff0000"));
  ctx->fillRect(5, 5, 10, 10);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 8, 8), 255, 0, 0, 255));      // the shape
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 22, 22), 0, 0, 0, 255));      // its shadow, shifted by (10, 10)
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 30, 30), 0, 0, 0, 0));
  ctx->clearRect(0, 0, 40, 40);
  ctx->setShadowOffsetX(0);
  ctx->setShadowOffsetY(0);
  ctx->setShadowBlur(8);  // sigma 4
  ctx->fillRect(15, 15, 10, 10);
  Px edge = at(ctx->bitmap(), 13, 20);  // outside the shape, inside the blur
  EXPECT_GT(edge.a, 0);
  EXPECT_LT(edge.a, 128);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 20, 20), 255, 0, 0, 255));
  EXPECT_EQ(at(ctx->bitmap(), 2, 2).a, 0);
}

TEST(Canvas2D, CompositeOperations) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(10, 10);
  ctx->setFillStyle(String("#ff0000"));
  ctx->fillRect(0, 0, 10, 10);
  ctx->setGlobalCompositeOperation(String("destination-out"));
  ctx->fillRect(0, 0, 5, 10);
  EXPECT_EQ(at(ctx->bitmap(), 2, 5).a, 0);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 7, 5), 255, 0, 0, 255));
  ctx->setGlobalCompositeOperation(String("source-in"));  // acts on the whole canvas, not only on the shape
  ctx->setFillStyle(String("#00ff00"));
  ctx->fillRect(7, 0, 2, 10);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 7, 5), 0, 255, 0, 255));
  EXPECT_EQ(at(ctx->bitmap(), 9, 5).a, 0);
  ctx->setGlobalCompositeOperation(String("copy"));
  ctx->setFillStyle(String("#0000ff"));
  ctx->fillRect(0, 0, 2, 2);
  EXPECT_TRUE(isPx(at(ctx->bitmap(), 1, 1), 0, 0, 255, 255));
  EXPECT_EQ(at(ctx->bitmap(), 7, 5).a, 0);
  ctx->setGlobalCompositeOperation(String("multiply"));
  ctx->setFillStyle(String("#808080"));
  ctx->fillRect(0, 0, 2, 2);
  EXPECT_TRUE(near(at(ctx->bitmap(), 1, 1), 0, 0, 128, 255));
}

TEST(Canvas2D, FilterIsParsedAndApplied) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(20, 20);
  EXPECT_EQ(ctx->filter(), String("none"));
  ctx->setFilter(String("bogus"));
  EXPECT_EQ(ctx->filter(), String("none"));
  ctx->setFilter(String("blur(-1px)"));
  EXPECT_EQ(ctx->filter(), String("none"));
  ctx->setFilter(String("invert(1)"));
  EXPECT_EQ(ctx->filter(), String("invert(1)"));
  ctx->setFillStyle(String("#ff0000"));
  ctx->fillRect(0, 0, 10, 10);
  EXPECT_TRUE(near(at(ctx->bitmap(), 5, 5), 0, 255, 255, 255));
  ctx->setFilter(String("url(#missing)"));
  EXPECT_EQ(ctx->filter(), String("url(#missing)"));
  ctx->setFilter(String("grayscale(1) blur(2px)"));
  ctx->clearRect(0, 0, 20, 20);
  ctx->fillRect(5, 5, 10, 10);
  EXPECT_TRUE(near(at(ctx->bitmap(), 10, 10), 54, 54, 54, 255, 8));
  EXPECT_GT(at(ctx->bitmap(), 3, 10).a, 0);  // blurred beyond the shape
}

TEST(Canvas2D, OffscreenCanvasAndImageBitmap) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(4, 4);
  ExceptionState es;
  EXPECT_TRUE(canvas->transferToImageBitmap(es) == nullptr);  // no context yet
  EXPECT_TRUE(es.hadException());
  es.clear();
  RefPtr<OffscreenCanvasRenderingContext2D> ctx = canvas->getContext2D();
  EXPECT_EQ(canvas->getContext2D().get(), ctx.get());
  EXPECT_TRUE(canvas->getBitmapRenderer() == nullptr);  // another context type was chosen
  ctx->setFillStyle(String("#010203"));
  ctx->fillRect(0, 0, 4, 4);
  RefPtr<ImageBitmap> bitmap = canvas->transferToImageBitmap(es);
  ASSERT_TRUE(bitmap != nullptr);
  EXPECT_EQ(bitmap->width(), 4u);
  EXPECT_TRUE(isPx(at(bitmap->pixels(), 2, 2), 1, 2, 3, 255));
  EXPECT_TRUE(isPx(at(canvas->currentBitmap(), 2, 2), 0, 0, 0, 0));  // cleared by the transfer
  ctx->drawImage(canvas2d::resolveImageSourceObject(bitmap.get()), 0, 0, es);
  EXPECT_TRUE(isPx(at(canvas->currentBitmap(), 2, 2), 1, 2, 3, 255));
  CanvasImageSource variant(bitmap);
  ctx->drawImage(variant, 1, 1, 2, 2, 0, 0, 4, 4, es);
  EXPECT_FALSE(es.hadException());
  bitmap->close();
  EXPECT_EQ(bitmap->width(), 0u);
  ctx->drawImage(variant, 0, 0, es);
  EXPECT_EQ(es.code(), DOMExceptionCode::InvalidStateError);
  es.clear();
  RefPtr<Promise> blob = canvas->convertToBlob();
  ASSERT_TRUE(blob->state() == Promise::State::Fulfilled);
  canvas->setWidth(0);
  EXPECT_TRUE(canvas->currentBitmap() == nullptr);
  RefPtr<Promise> empty = canvas->convertToBlob();
  EXPECT_TRUE(empty->state() == Promise::State::Rejected);
}

TEST(Canvas2D, CreateImageBitmapCropsResizesAndFlips) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(8, 4);
  RefPtr<OffscreenCanvasRenderingContext2D> ctx = canvas->getContext2D();
  ctx->setFillStyle(String("#ff0000"));
  ctx->fillRect(0, 0, 8, 2);
  ctx->setFillStyle(String("#0000ff"));
  ctx->fillRect(0, 2, 8, 2);
  ResolvedImageSource source = resolveImageSourceObject(canvas.get());
  auto bitmapOf = [](RefPtr<Promise> p) -> RefPtr<ImageBitmap> {
    if (p->state() != Promise::State::Fulfilled) return nullptr;
    return RefPtr<ImageBitmap>(static_cast<ImageBitmap*>(std::get<WrappableRef>(p->value()).object));
  };
  RefPtr<ImageBitmap> whole = bitmapOf(createImageBitmap(source, std::nullopt, {}));
  ASSERT_TRUE(whole != nullptr);
  EXPECT_EQ(whole->width(), 8u);
  RefPtr<ImageBitmap> crop = bitmapOf(createImageBitmap(source, gfx::IntRect(2, 1, 4, 2), {}));
  ASSERT_TRUE(crop != nullptr);
  EXPECT_EQ(crop->width(), 4u);
  EXPECT_TRUE(isPx(at(crop->pixels(), 0, 0), 255, 0, 0, 255));
  EXPECT_TRUE(isPx(at(crop->pixels(), 0, 1), 0, 0, 255, 255));
  RefPtr<ImageBitmap> outside = bitmapOf(createImageBitmap(source, gfx::IntRect(6, 0, 4, 1), {}));  // pixels past the source are transparent
  ASSERT_TRUE(outside != nullptr);
  EXPECT_TRUE(isPx(at(outside->pixels(), 3, 0), 0, 0, 0, 0));
  EXPECT_TRUE(isPx(at(outside->pixels(), 0, 0), 255, 0, 0, 255));
  ImageBitmapOptions flip;
  flip.imageOrientation = ImageOrientation::FlipY;
  RefPtr<ImageBitmap> flipped = bitmapOf(createImageBitmap(source, std::nullopt, flip));
  EXPECT_TRUE(isPx(at(flipped->pixels(), 0, 0), 0, 0, 255, 255));
  ImageBitmapOptions resize;
  resize.resizeWidth = 4;  // the height follows the aspect ratio
  RefPtr<ImageBitmap> small = bitmapOf(createImageBitmap(source, std::nullopt, resize));
  ASSERT_TRUE(small != nullptr);
  EXPECT_EQ(small->width(), 4u);
  EXPECT_EQ(small->height(), 2u);
  EXPECT_TRUE(createImageBitmap(source, gfx::IntRect(0, 0, 0, 5), {})->state() == Promise::State::Rejected);
  ImageBitmapOptions zero;
  zero.resizeHeight = 0;
  EXPECT_TRUE(createImageBitmap(source, std::nullopt, zero)->state() == Promise::State::Rejected);
  whole->close();
  ResolvedImageSource closed = resolveImageSourceObject(whole.get());
  EXPECT_TRUE(createImageBitmap(closed, std::nullopt, {})->state() == Promise::State::Rejected);
}

TEST(Canvas2D, TransferFromImageBitmapMovesPixels) {
  RefPtr<OffscreenCanvas> source = OffscreenCanvas::create(2, 2);
  source->getContext2D()->setFillStyle(String("#00ff00"));
  source->getContext2D()->fillRect(0, 0, 2, 2);
  ExceptionState es;
  RefPtr<ImageBitmap> bitmap = source->transferToImageBitmap(es);
  RefPtr<OffscreenCanvas> target = OffscreenCanvas::create(2, 2);
  RefPtr<ImageBitmapRenderingContext> renderer = target->getBitmapRenderer();
  ASSERT_TRUE(renderer != nullptr);
  EXPECT_TRUE(target->getContext2D() == nullptr);
  renderer->transferFromImageBitmap(bitmap, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(bitmap->isClosed());
  EXPECT_TRUE(isPx(at(renderer->bitmap(), 1, 1), 0, 255, 0, 255));
  renderer->transferFromImageBitmap(bitmap, es);  // a closed bitmap cannot be transferred
  EXPECT_EQ(es.code(), DOMExceptionCode::InvalidStateError);
  es.clear();
  renderer->transferFromImageBitmap(nullptr, es);
  EXPECT_TRUE(renderer->bitmap() == nullptr);
}

TEST(Canvas2D, ContextFactoriesAreRegistered) {
  registerCanvasContexts();
  ASSERT_TRUE(html::canvasContextFactory("2d") != nullptr);
  ASSERT_TRUE(html::canvasContextFactory("bitmaprenderer") != nullptr);
  ASSERT_TRUE(html::canvasContextFactory("webgl") != nullptr);
  EXPECT_TRUE(html::canvasContextFactory("nonsense") == nullptr);
  html::CanvasContextAttributes attributes;
  RefPtr<html::HTMLCanvasElement> element = page().canvas();
  RefPtr<html::CanvasRenderingContext> ctx = (*html::canvasContextFactory("2d"))(*element, attributes);
  ASSERT_TRUE(ctx != nullptr);
  EXPECT_EQ(ctx->contextType(), String("2d"));
  EXPECT_EQ(ctx->bitmap()->width(), 300);
  EXPECT_EQ(ctx->bitmap()->height(), 150);
  EXPECT_TRUE((*html::canvasContextFactory("webgl"))(*element, attributes) == nullptr);
  RefPtr<html::CanvasRenderingContext> bitmapRenderer = (*html::canvasContextFactory("bitmaprenderer"))(*element, attributes);
  EXPECT_EQ(bitmapRenderer->contextType(), String("bitmaprenderer"));
  EXPECT_TRUE(bitmapRenderer->bitmap() == nullptr);
  // The element's getContext goes through the same registry and resizes to the element's size.
  ExceptionState es;
  element->setAttribute(dom::QualifiedName::attribute(AtomicString("width")), AtomicString("20"));
  element->setAttribute(dom::QualifiedName::attribute(AtomicString("height")), AtomicString("10"));
  RefPtr<html::CanvasRenderingContext> viaElement = element->getContext("2d", es);
  ASSERT_TRUE(viaElement != nullptr);
  EXPECT_EQ(viaElement->bitmap()->width(), 20);
  EXPECT_TRUE(element->getContext("bitmaprenderer", es) == nullptr);  // the context mode is fixed by the first call
}

TEST(Canvas2D, DrawingATaintedSourceMakesTheCanvasUnreadable) {
  RefPtr<CanvasRenderingContext2D> ctx = make2d(4, 4);
  ResolvedImageSource dirty;
  dirty.bitmap = makeRef<gfx::Bitmap>(2, 2);
  dirty.width = dirty.height = 2;
  dirty.originClean = false;
  ExceptionState es;
  ctx->drawImage(dirty, 0, 0, es);
  EXPECT_FALSE(ctx->originClean());
  EXPECT_FALSE(ctx->canvas().originClean());
  EXPECT_TRUE(ctx->getImageData(0, 0, 1, 1, {}, es) == nullptr);
  EXPECT_EQ(es.kind(), ExceptionState::Kind::SecurityError);
}

// Untrusted script can pass any number to any method: nothing may crash, hang or allocate without bound.
TEST(Canvas2D, HostileInputsStayBounded) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(40, 40);
  RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
  ExceptionState es;
  const double huge = 1e300, inf = std::numeric_limits<double>::infinity(), nan = std::nan("");
  c->setFillStyle(String("#f00"));
  c->setShadowColor(String("#000"));
  c->setShadowBlur(huge);
  c->setShadowOffsetX(huge);
  c->setShadowOffsetY(-huge);
  c->fillRect(0, 0, 10, 10);
  c->fillRect(-huge, -huge, 2 * huge, 2 * huge);
  c->setShadowBlur(0);
  c->setShadowOffsetX(0);
  c->setShadowOffsetY(0);
  c->setLineWidth(huge);
  c->strokeRect(1, 1, 5, 5);
  c->setLineWidth(1);
  c->scale(huge, huge);
  c->fillRect(0, 0, 1, 1);
  c->setTransform(nan, 0, 0, 1, 0, 0);
  c->setTransform(1e-300, 0, 0, 1e-300, 0, 0);
  c->fillRect(0, 0, huge, huge);
  c->resetTransform();
  c->setFilter(String("blur(1e300px)"));
  c->setFilter(String("drop-shadow(1e300px 1e300px 1e300px red) blur(100px)"));
  c->fillRect(0, 0, 40, 40);
  c->setFilter(String("none"));
  c->setFont(String("1e9px Helvetica"));
  c->fillText("Huge", 0, 20);
  c->setFont(String("10px Helvetica"));
  c->setLetterSpacing(String("1e300px"));
  c->setWordSpacing(String("-1e300px"));
  c->fillText("a b c", 0, 20);
  RefPtr<TextMetrics> metrics = c->measureText(String(std::u16string(20000, u'W')));
  EXPECT_TRUE(metrics != nullptr);
  c->setLetterSpacing(String("0px"));
  c->setWordSpacing(String("0px"));
  c->fillText(String(std::u16string(30000, u'x')), 0, 20, 5);
  c->setLineDash(std::vector<double>(40000, 0.001));
  c->setLineDash({0.001, 0.001});
  c->beginPath();
  c->moveTo(0, 0);
  c->lineTo(40, 40);
  c->stroke();
  c->setLineDash({});
  RefPtr<ImageData> data = c->getImageData(std::numeric_limits<int>::min(), std::numeric_limits<int>::min(), 5, 5, {}, es);
  EXPECT_TRUE(data != nullptr);
  EXPECT_TRUE(c->getImageData(0, 0, std::numeric_limits<int>::max(), std::numeric_limits<int>::max(), {}, es) == nullptr);
  EXPECT_EQ(es.kind(), ExceptionState::Kind::RangeError);
  es.clear();
  RefPtr<CanvasGradient> g = c->createLinearGradient(0, 0, huge, inf);
  for (int i = 0; i < 70000; ++i) g->addColorStop(i / 70000.0, "red", es);
  c->setFillStyle(g);
  c->fillRect(0, 0, 40, 40);
  c->createConicGradient(nan, inf, huge)->addColorStop(0.5, "blue", es);
  RefPtr<OffscreenCanvas> tiny = OffscreenCanvas::create(2, 2);
  tiny->getContext2D()->fillRect(0, 0, 2, 2);
  RefPtr<ImageBitmap> bitmap = tiny->transferToImageBitmap(es);
  c->drawImage(resolveImageSourceObject(bitmap.get()), 0, 0, huge, huge, es);
  c->drawImage(resolveImageSourceObject(bitmap.get()), -huge, -huge, 2 * huge, 2 * huge, es);
  c->drawImage(resolveImageSourceObject(bitmap.get()), 0, 0, 2, 2, -inf, 0, 5, 5, es);
  ImageBitmapOptions big;
  big.resizeWidth = 1u << 31;
  EXPECT_TRUE(createImageBitmap(resolveImageSourceObject(tiny.get()), std::nullopt, big)->state() == Promise::State::Rejected);
  createImageBitmap(resolveImageSourceObject(tiny.get()), gfx::IntRect(std::numeric_limits<int>::min(), 0, std::numeric_limits<int>::max(), 1), {});  // extreme crop: no overflow
  RefPtr<OffscreenCanvas> enormous = OffscreenCanvas::create(uint64_t{1} << 40, uint64_t{1} << 40);
  RefPtr<OffscreenCanvasRenderingContext2D> none = enormous->getContext2D();
  none->fillRect(0, 0, 10, 10);  // no backing store: ignored
  none->fillText("x", 0, 0);
  EXPECT_TRUE(enormous->currentBitmap() == nullptr);
  EXPECT_TRUE(enormous->convertToBlob()->state() == Promise::State::Rejected);
  for (int i = 0; i < 2000; ++i) {  // paths grow, transforms accumulate: both stay finite
    c->rotate(0.5);
    c->arc(20, 20, 1e6, 0, 7, false, es);
  }
  c->fill();
  EXPECT_TRUE(c->bitmap() != nullptr);
}
