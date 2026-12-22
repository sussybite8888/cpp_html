#include "canvas2d/image_bitmap.h"

#include <algorithm>
#include <cmath>

#include "canvas.h"
#include "canvas2d/image_data.h"
#include "codec/image_decoder.h"
#include "gfx/canvas_ext.h"

namespace web::canvas2d {
namespace {

constexpr int64_t kMaxBitmapPixels = int64_t{1} << 25;  // 128 MiB of RGBA8: far above any bitmap a page needs

RefPtr<Promise> rejected(DOMExceptionCode code, const char* message) {
  RefPtr<Promise> p = Promise::create();
  p->rejectWithDOMException(code, message);
  return p;
}
RefPtr<Promise> rejectedRange(const char* message) {
  PromiseRejection r;
  r.kind = ExceptionState::Kind::RangeError;
  r.message = message;
  return Promise::rejected(std::move(r));
}

gfx::ImageSampling samplingFor(ResizeQuality q) {
  switch (q) {
    case ResizeQuality::Pixelated: return gfx::ImageSampling::Nearest;
    case ResizeQuality::Low: return gfx::ImageSampling::Bilinear;
    default: return gfx::ImageSampling::HighQuality;
  }
}

// Draws `source` scaled to w x h with the sampling of the resize quality (§8.9.1 "resize the image data").
RefPtr<gfx::Bitmap> resample(const gfx::Bitmap& source, int w, int h, gfx::ImageSampling sampling) {
  if (source.width() == w && source.height() == h) return source.clone();
  ::Canvas surface = ::Canvas::createVirtual(w, h);
  surface.clear(::Color{0, 0, 0, 0});
  gfx::ExtCanvas ext(surface);
  ext.drawBitmap(source, gfx::Rect(0, 0, static_cast<float>(w), static_cast<float>(h)),
                 gfx::Rect(0, 0, static_cast<float>(source.width()), static_cast<float>(source.height())), sampling);
  return ext.readPixels(gfx::IntRect(0, 0, w, h));
}

RefPtr<Promise> finish(RefPtr<gfx::Bitmap> out, bool originClean) {
  if (!out) return rejectedRange("The requested image bitmap size is empty or too large.");
  return Promise::resolved(WrappableRef::of(ImageBitmap::create(out, originClean).get()));
}

}  // namespace

RefPtr<ImageBitmap> ImageBitmap::create(RefPtr<const gfx::Bitmap> pixels, bool originClean) {
  return adoptRef(new ImageBitmap(std::move(pixels), originClean));
}

RefPtr<gfx::Bitmap> cropAndResizeBitmap(const gfx::Bitmap& source, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options) {
  int64_t rx = 0, ry = 0, rw = source.width(), rh = source.height();
  if (crop) {
    rx = crop->x;
    ry = crop->y;
    rw = crop->width;
    rh = crop->height;
    if (rw < 0) { rx += rw; rw = -rw; }  // a negative size names the same rectangle (64-bit: no overflow at INT_MIN)
    if (rh < 0) { ry += rh; rh = -rh; }
  }
  if (rw <= 0 || rh <= 0 || rw * rh > kMaxBitmapPixels) return nullptr;
  const gfx::IntRect rect(static_cast<int>(rx), static_cast<int>(ry), static_cast<int>(rw), static_cast<int>(rh));
  if (rx != rect.x || ry != rect.y) return nullptr;  // a crop origin beyond int range lies outside any source
  // §8.9.1 step "crop": pixels outside the source are transparent black.
  RefPtr<gfx::Bitmap> out = makeRef<gfx::Bitmap>(rect.width, rect.height);
  const gfx::IntRect inside = rect.intersection(gfx::IntRect(0, 0, source.width(), source.height()));
  for (int y = inside.y; y < inside.y + inside.height; ++y)
    std::copy_n(source.row(y) + static_cast<size_t>(inside.x) * 4, static_cast<size_t>(inside.width) * 4,
                out->row(y - rect.y) + static_cast<size_t>(inside.x - rect.x) * 4);
  if (options.resizeWidth || options.resizeHeight) {
    const double w = out->width(), h = out->height();
    // Only one dimension: the other follows the cropped aspect ratio (§8.9.1 "resize the image data").
    double rw = options.resizeWidth ? *options.resizeWidth : std::round(w * *options.resizeHeight / h);
    double rh = options.resizeHeight ? *options.resizeHeight : std::round(h * *options.resizeWidth / w);
    rw = std::max(rw, 1.0);
    rh = std::max(rh, 1.0);
    if (rw * rh > static_cast<double>(kMaxBitmapPixels)) return nullptr;
    out = resample(*out, static_cast<int>(rw), static_cast<int>(rh), samplingFor(options.resizeQuality));
  }
  if (options.imageOrientation == ImageOrientation::FlipY) {
    const size_t stride = out->stride();
    std::vector<uint8_t> tmp(stride);
    for (int y = 0; y < out->height() / 2; ++y) {
      uint8_t* a = out->row(y);
      uint8_t* b = out->row(out->height() - 1 - y);
      std::copy_n(a, stride, tmp.begin());
      std::copy_n(b, stride, a);
      std::copy_n(tmp.begin(), stride, b);
    }
  }
  return out;
}

RefPtr<Promise> createImageBitmap(const ResolvedImageSource& source, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options) {
  if (crop && (crop->width == 0 || crop->height == 0)) return rejectedRange("The crop rectangle has a zero dimension.");
  if ((options.resizeWidth && *options.resizeWidth == 0) || (options.resizeHeight && *options.resizeHeight == 0))
    return rejected(DOMExceptionCode::InvalidStateError, "The resize dimension is zero.");
  if (source.broken) return rejected(DOMExceptionCode::InvalidStateError, "The image source is not usable.");
  // Chrome needs both natural dimensions of an SVG image (or both resize options) to make a bitmap of it.
  if (source.vector && source.naturalSizeMissing && !(options.resizeWidth && options.resizeHeight))
    return rejected(DOMExceptionCode::InvalidStateError, "The image element contains an SVG image without intrinsic dimensions.");
  RefPtr<const gfx::Bitmap> pixels = source.rasterize();
  if (!pixels) {
    // A canvas without a context is a transparent bitmap of its size; an image that is not available yet is an error.
    if (source.width < 1 || source.height < 1) return rejected(DOMExceptionCode::InvalidStateError, "The image source is not available.");
    if (static_cast<int64_t>(source.width) * static_cast<int64_t>(source.height) > kMaxBitmapPixels) return rejectedRange("The image is too large.");
    pixels = makeRef<gfx::Bitmap>(static_cast<int>(source.width), static_cast<int>(source.height));
  }
  return finish(cropAndResizeBitmap(*pixels, crop, options), source.originClean);
}

RefPtr<Promise> createImageBitmapFromImageData(const ImageData& data, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options) {
  if (crop && (crop->width == 0 || crop->height == 0)) return rejectedRange("The crop rectangle has a zero dimension.");
  if ((options.resizeWidth && *options.resizeWidth == 0) || (options.resizeHeight && *options.resizeHeight == 0))
    return rejected(DOMExceptionCode::InvalidStateError, "The resize dimension is zero.");
  if (data.isDetached()) return rejected(DOMExceptionCode::InvalidStateError, "The source data has been detached.");
  RefPtr<gfx::Bitmap> pixels = data.toBitmap();
  return finish(cropAndResizeBitmap(*pixels, crop, options), true);
}

RefPtr<Promise> createImageBitmapFromBytes(ByteSpan encoded, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options) {
  if (crop && (crop->width == 0 || crop->height == 0)) return rejectedRange("The crop rectangle has a zero dimension.");
  if ((options.resizeWidth && *options.resizeWidth == 0) || (options.resizeHeight && *options.resizeHeight == 0))
    return rejected(DOMExceptionCode::InvalidStateError, "The resize dimension is zero.");
  RefPtr<gfx::BitmapImage> image = codec::decodeImage(encoded);
  RefPtr<gfx::Bitmap> frame = image ? image->frameAt(0) : nullptr;
  if (!frame || frame->isEmpty()) return rejected(DOMExceptionCode::InvalidStateError, "The source image could not be decoded.");
  return finish(cropAndResizeBitmap(*frame, crop, options), true);
}

}  // namespace web::canvas2d
