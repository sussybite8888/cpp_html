#include "canvas2d/image_data.h"

#include <cstdint>
#include <cstring>

#if CPP_HTML_ENABLE_JS
#include "js/quickjs_interop.h"
#include "js/realm.h"
#endif

namespace web::canvas2d {
namespace {
constexpr int64_t kMaxPixels = int64_t{1} << 27;  // 512 MiB of RGBA8; Chrome refuses far less than this
}

RefPtr<ImageData> ImageData::createForCanvas(int sw, int sh, const ImageDataSettings& settings, ExceptionState& es) {
  if (sw == 0 || sh == 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The source width or height is zero.");
    return nullptr;
  }
  const int64_t w = sw < 0 ? -int64_t{sw} : sw, h = sh < 0 ? -int64_t{sh} : sh;
  return create(static_cast<uint32_t>(std::min<int64_t>(w, UINT32_MAX)), static_cast<uint32_t>(std::min<int64_t>(h, UINT32_MAX)), settings, es);
}

RefPtr<ImageData> ImageData::create(uint32_t sw, uint32_t sh, const ImageDataSettings& settings, ExceptionState& es) {
  if (sw == 0 || sh == 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The source width or height is zero.");
    return nullptr;
  }
  if (settings.pixelFormat == ImageDataPixelFormat::RgbaFloat16) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The rgba-float16 pixel format is not supported.");
    return nullptr;
  }
  if (static_cast<int64_t>(sw) * static_cast<int64_t>(sh) > kMaxPixels || sw > INT32_MAX || sh > INT32_MAX) {
    es.throwRangeError("The requested image size exceeds the supported range.");
    return nullptr;
  }
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = static_cast<int>(sw);
  d->height_ = static_cast<int>(sh);
  d->storage_.assign(static_cast<size_t>(sw) * sh * 4, 0);
  d->colorSpace_ = settings.colorSpace.value_or(PredefinedColorSpace::Srgb);
  d->pixelFormat_ = settings.pixelFormat;
  return d;
}

RefPtr<ImageData> ImageData::create(Bytes data, uint32_t sw, std::optional<uint32_t> sh, const ImageDataSettings& settings, ExceptionState& es) {
  if (settings.pixelFormat == ImageDataPixelFormat::RgbaFloat16) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The rgba-float16 pixel format is not supported.");
    return nullptr;
  }
  if (data.size() % 4 != 0) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The input data length is not a multiple of 4.");
    return nullptr;
  }
  const size_t pixels = data.size() / 4;
  if (sw == 0 || pixels % sw != 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The input data length is not a multiple of (4 * width).");
    return nullptr;
  }
  const size_t height = pixels / sw;
  if (height == 0 || (sh && *sh != height)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The input data length is not equal to (4 * width * height).");
    return nullptr;
  }
  if (sw > INT32_MAX || height > INT32_MAX) {
    es.throwRangeError("The requested image size exceeds the supported range.");
    return nullptr;
  }
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = static_cast<int>(sw);
  d->height_ = static_cast<int>(height);
  d->storage_ = std::move(data);
  d->colorSpace_ = settings.colorSpace.value_or(PredefinedColorSpace::Srgb);
  d->pixelFormat_ = settings.pixelFormat;
  return d;
}

RefPtr<ImageData> ImageData::fromBitmap(const gfx::Bitmap& bitmap, const ImageDataSettings& settings) {
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = bitmap.width();
  d->height_ = bitmap.height();
  d->storage_ = bitmap.bytes();
  d->colorSpace_ = settings.colorSpace.value_or(PredefinedColorSpace::Srgb);
  d->pixelFormat_ = settings.pixelFormat;
  return d;
}

// Reads the pixels back from the Uint8ClampedArray script holds (`data` hands out one array per ImageData): script may have
// written to it since the last native read. Without a current realm (or once the array's buffer was detached) the native
// copy stands.
void ImageData::syncFromScript() const {
#if CPP_HTML_ENABLE_JS
  if (dataArray_.isEmpty()) return;
  js::Realm* realm = js::Realm::current();
  if (!realm || !realm->isAlive()) return;
  JSContext* ctx = js::context(*realm);
  JSValue array = js::dupSlot(ctx, dataArray_);
  size_t offset = 0, length = 0, bytesPerElement = 0;
  JSValue buffer = JS_GetTypedArrayBuffer(ctx, array, &offset, &length, &bytesPerElement);
  if (!JS_IsException(buffer)) {
    size_t size = 0;
    uint8_t* bytes = JS_GetArrayBuffer(ctx, &size, buffer);
    if (bytes && offset + length <= size && length == storage_.size()) std::memcpy(storage_.data(), bytes + offset, length);
    JS_FreeValue(ctx, buffer);
  }
  if (JS_HasException(ctx)) JS_FreeValue(ctx, JS_GetException(ctx));  // a detached buffer: the native copy stands
  JS_FreeValue(ctx, array);
#endif
}

const Bytes& ImageData::data() const {
  syncFromScript();
  return storage_;
}

RefPtr<gfx::Bitmap> ImageData::toBitmap() const { return makeRef<gfx::Bitmap>(width_, height_, data()); }

}  // namespace web::canvas2d
