#include "canvas2d/offscreen_canvas.h"

#include <algorithm>

#include "canvas2d/bitmap_renderer.h"
#include "codec/jpeg.h"
#include "codec/png.h"
#include "webapi/file/blob.h"

namespace web::canvas2d {
namespace {

constexpr uint64_t kMaxSide = uint64_t{1} << 20;
constexpr uint64_t kMaxEncodePixels = uint64_t{1} << 25;

int clampSide(uint64_t v) { return static_cast<int>(std::min(v, kMaxSide)); }

PlaceholderCommitScheduler commitScheduler = nullptr;

}  // namespace

void setPlaceholderCommitScheduler(PlaceholderCommitScheduler scheduler) { commitScheduler = scheduler; }

RefPtr<OffscreenCanvasRenderingContext2D> OffscreenCanvasRenderingContext2D::create(OffscreenCanvas& canvas, const CanvasRenderingContext2DSettings& settings) {
  RefPtr<OffscreenCanvasRenderingContext2D> context = adoptRef(new OffscreenCanvasRenderingContext2D(canvas, settings));
  context->resize(clampSide(canvas.width()), clampSide(canvas.height()));
  return context;
}

const ScriptWrappable* OffscreenCanvasRenderingContext2D::wrapperOwner() const { return &canvas_; }
void OffscreenCanvasRenderingContext2D::contentDidChange() { canvas_.contentDidChange(); }
void OffscreenCanvasRenderingContext2D::originTainted() { canvas_.setOriginClean(false); }

OffscreenCanvas::OffscreenCanvas(uint64_t width, uint64_t height) : width_(width), height_(height) {}
OffscreenCanvas::~OffscreenCanvas() = default;

RefPtr<OffscreenCanvas> OffscreenCanvas::create(uint64_t width, uint64_t height) { return adoptRef(new OffscreenCanvas(width, height)); }

void OffscreenCanvas::setPlaceholder(WeakPtr<ImageBitmapRenderingContext> placeholder) { placeholder_ = std::move(placeholder); }

void OffscreenCanvas::contentDidChange() {
  if (ImageBitmapRenderingContext* p = placeholder_.get()) {
    p->offscreenDidDraw();
    schedulePlaceholderCommit();
  }
}

std::optional<gfx::IntSize> OffscreenCanvas::frameSize() const {
  if (context_) return gfx::IntSize(clampSide(width_), clampSide(height_));
  if (bitmapContext_) {
    if (RefPtr<const gfx::Bitmap> pixels = bitmapContext_->bitmap()) return gfx::IntSize(pixels->width(), pixels->height());
  }
  return std::nullopt;
}

void OffscreenCanvas::schedulePlaceholderCommit() {
  ImageBitmapRenderingContext* p = placeholder_.get();
  if (!p || !p->element() || commitPending_) return;
  const std::optional<gfx::IntSize> size = frameSize();
  if (!size || *size == p->elementSize()) return;
  if (!commitScheduler) return commitPlaceholderSize();
  commitPending_ = true;
  commitScheduler(p->element()->document(), [self = RefPtr<OffscreenCanvas>(this)] { self->commitPlaceholderSize(); });
}

void OffscreenCanvas::commitPlaceholderSize() {
  commitPending_ = false;
  ImageBitmapRenderingContext* p = placeholder_.get();
  const std::optional<gfx::IntSize> size = frameSize();
  if (!p || !p->element() || !size || *size == p->elementSize()) return;
  // The width / height setters of a placeholder throw: the content attributes change (which resizes the context).
  RefPtr<html::HTMLCanvasElement> element(p->element());
  ExceptionState es;
  element->setAttribute(AtomicString("width"), AtomicString(String::number(size->width)), es);
  element->setAttribute(AtomicString("height"), AtomicString(String::number(size->height)), es);
  // A changed canvas size does not dirty its layout box by itself; rebuilding the box picks up the natural size.
  element->setNeedsStyleRecalc(dom::StyleChangeType::Reattach);
}

void OffscreenCanvas::resizeContext() {
  if (context_) context_->resize(clampSide(width_), clampSide(height_));
  if (bitmapContext_) bitmapContext_->resize(clampSide(width_), clampSide(height_));
  originClean_ = true;
}

std::optional<OffscreenCanvas::Moved> OffscreenCanvas::detach(ExceptionState& es) {
  if (detached_) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "An OffscreenCanvas that was already transferred cannot be transferred again.");
    return std::nullopt;
  }
  if (context_ || bitmapContext_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "An OffscreenCanvas with a rendering context cannot be transferred.");
    return std::nullopt;
  }
  Moved moved{width_, height_, originClean_, std::move(placeholder_)};
  placeholder_.reset();
  width_ = height_ = 0;
  detached_ = true;
  return moved;
}

RefPtr<OffscreenCanvas> OffscreenCanvas::receive(const Moved& moved) {
  RefPtr<OffscreenCanvas> canvas = create(moved.width, moved.height);
  canvas->originClean_ = moved.originClean;
  if (ImageBitmapRenderingContext* renderer = moved.placeholder.get()) {
    renderer->mirrorOffscreen(*canvas);
    canvas->placeholder_ = moved.placeholder;
  }
  return canvas;
}

void OffscreenCanvas::setWidth(uint64_t width) {
  if (detached_) return;
  width_ = width;
  resizeContext();
  if (context_) schedulePlaceholderCommit();
}

void OffscreenCanvas::setHeight(uint64_t height) {
  if (detached_) return;
  height_ = height;
  resizeContext();
  if (context_) schedulePlaceholderCommit();
}

RefPtr<OffscreenCanvasRenderingContext2D> OffscreenCanvas::getContext2D(const CanvasRenderingContext2DSettings& settings) {
  if (bitmapContext_ || detached_) return nullptr;
  if (!context_) context_ = OffscreenCanvasRenderingContext2D::create(*this, settings);
  return context_;
}

RefPtr<ImageBitmapRenderingContext> OffscreenCanvas::getBitmapRenderer(const ImageBitmapRenderingContextSettings& settings) {
  if (context_ || detached_) return nullptr;
  if (!bitmapContext_) bitmapContext_ = ImageBitmapRenderingContext::createForOffscreen(*this, settings.alpha);
  return bitmapContext_;
}

RefPtr<const gfx::Bitmap> OffscreenCanvas::currentBitmap() const {
  if (width_ == 0 || height_ == 0 || width_ > kMaxSide || height_ > kMaxSide || width_ * height_ > (uint64_t{1} << 26)) return nullptr;
  if (context_) return context_->bitmap();
  if (bitmapContext_) {
    RefPtr<const gfx::Bitmap> pixels = bitmapContext_->bitmap();
    if (pixels) return pixels;
  }
  return makeRef<gfx::Bitmap>(static_cast<int>(width_), static_cast<int>(height_));
}

RefPtr<ImageBitmap> OffscreenCanvas::transferToImageBitmap(ExceptionState& es) {
  if (!context_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The canvas has no 2d rendering context.");
    return nullptr;
  }
  RefPtr<const gfx::Bitmap> pixels = context_->bitmap();
  // HTML §4.12.5.2 transferToImageBitmap: the bitmap moves to the result and the canvas is cleared (to transparent black).
  RefPtr<ImageBitmap> result = ImageBitmap::create(pixels ? RefPtr<const gfx::Bitmap>(pixels->clone()) : makeRef<gfx::Bitmap>(1, 1), originClean_);
  context_->clearBitmap();
  return result;
}

RefPtr<Promise> OffscreenCanvas::convertToBlob(const ImageEncodeOptions& options) {
  auto reject = [](DOMExceptionCode code, const char* message) {
    RefPtr<Promise> p = Promise::create();
    p->rejectWithDOMException(code, message);
    return p;
  };
  if (!originClean_) return reject(DOMExceptionCode::SecurityError, "Tainted canvases may not be exported.");
  if (!context_ && !bitmapContext_) return reject(DOMExceptionCode::InvalidStateError, "The OffscreenCanvas has no rendering context.");
  if (width_ == 0 || height_ == 0) return reject(DOMExceptionCode::IndexSizeError, "The canvas has a zero width or height.");
  RefPtr<const gfx::Bitmap> pixels = currentBitmap();
  if (!pixels || width_ * height_ > kMaxEncodePixels) return reject(DOMExceptionCode::EncodingError, "The canvas is too large to encode.");
  Bytes data;
  String mime;
  if (options.type.stripWhitespace().toLowerASCII() == "image/jpeg") {
    const float q = options.quality && *options.quality >= 0 && *options.quality <= 1 ? static_cast<float>(*options.quality) : 0.92f;
    data = codec::encodeJpeg(*pixels, q);
    mime = "image/jpeg";
  } else {
    data = codec::encodePng(*pixels);
    mime = "image/png";
  }
  if (data.empty()) return reject(DOMExceptionCode::EncodingError, "The canvas could not be encoded.");
  RefPtr<webapi::Blob> blob = webapi::Blob::create(SharedBuffer::create(std::move(data)), mime);
  return Promise::resolved(WrappableRef::of(blob.get()));
}

}  // namespace web::canvas2d
