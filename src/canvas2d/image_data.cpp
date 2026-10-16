#include "canvas2d/image_data.h"

#include <cstdint>

namespace web::canvas2d {
namespace {
constexpr int64_t kMaxPixels = int64_t{1} << 28;  // 1 GiB of RGBA8, far above any canvas Chrome allocates
}

RefPtr<ImageData> ImageData::create(int sw, int sh, const ImageDataSettings& settings, ExceptionState& es) {
  if (sw == 0 || sh == 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The source width or height is zero.");
    return nullptr;
  }
  int64_t w = sw < 0 ? -int64_t{sw} : sw, h = sh < 0 ? -int64_t{sh} : sh;  // createImageData uses the absolute value
  if (w * h > kMaxPixels) {
    es.throwRangeError("The requested image size exceeds the supported range.");
    return nullptr;
  }
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = static_cast<int>(w);
  d->height_ = static_cast<int>(h);
  d->data_.assign(static_cast<size_t>(w * h * 4), 0);
  d->settings_ = settings;
  return d;
}

RefPtr<ImageData> ImageData::create(Bytes data, int sw, std::optional<int> sh, const ImageDataSettings& settings, ExceptionState& es) {
  if (data.size() % 4 != 0) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The input data length is not a multiple of 4.");
    return nullptr;
  }
  size_t pixels = data.size() / 4;
  if (sw <= 0 || pixels % static_cast<size_t>(sw) != 0) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The input data length is not a multiple of (4 * width).");
    return nullptr;
  }
  size_t height = pixels / static_cast<size_t>(sw);
  if (height == 0 || (sh && static_cast<size_t>(*sh) != height)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The input data length is not equal to (4 * width * height).");
    return nullptr;
  }
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = sw;
  d->height_ = static_cast<int>(height);
  d->data_ = std::move(data);
  d->settings_ = settings;
  return d;
}

RefPtr<ImageData> ImageData::fromBitmap(const gfx::Bitmap& bitmap, const ImageDataSettings& settings) {
  RefPtr<ImageData> d = adoptRef(new ImageData());
  d->width_ = bitmap.width();
  d->height_ = bitmap.height();
  d->data_ = bitmap.bytes();
  d->settings_ = settings;
  return d;
}

RefPtr<gfx::Bitmap> ImageData::toBitmap() const { return makeRef<gfx::Bitmap>(width_, height_, data_); }

}  // namespace web::canvas2d
