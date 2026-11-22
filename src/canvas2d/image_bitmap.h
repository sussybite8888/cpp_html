// ImageBitmap and createImageBitmap (HTML §4.12.5.1.15, §8.9.1).
#pragma once

#include <optional>

#include "base/bytes.h"
#include "base/promise.h"
#include "base/script_wrappable.h"
#include "canvas2d/canvas_image_source.h"
#include "canvas2d/canvas_types.h"
#include "gfx/bitmap.h"

namespace web::js {
struct SerializableOps;
}  // namespace web::js

namespace web::canvas2d {

class ImageBitmap final : public RefCounted<ImageBitmap>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // Takes ownership of already-cropped pixels (straight alpha). `originClean` false marks pixels that came from a
  // cross-origin source (drawing the bitmap then taints the canvas).
  static RefPtr<ImageBitmap> create(RefPtr<const gfx::Bitmap> pixels, bool originClean = true);
  // [Serializable] (structured clone copies the pixels; serialization.cpp).
  static const js::SerializableOps& serializableOps();
  unsigned width() const { return closed_ || !pixels_ ? 0 : static_cast<unsigned>(pixels_->width()); }
  unsigned height() const { return closed_ || !pixels_ ? 0 : static_cast<unsigned>(pixels_->height()); }
  // close(): releases the pixels; width and height read 0 afterwards.
  void close() { closed_ = true; pixels_ = nullptr; }
  bool isClosed() const { return closed_; }
  bool originClean() const { return originClean_; }
  const RefPtr<const gfx::Bitmap>& pixels() const { return pixels_; }

 private:
  ImageBitmap(RefPtr<const gfx::Bitmap> pixels, bool originClean) : pixels_(std::move(pixels)), originClean_(originClean) {}
  RefPtr<const gfx::Bitmap> pixels_;
  bool closed_ = false, originClean_ = true;
};

// createImageBitmap(image[, sx, sy, sw, sh][, options]) over an already resolved source (§8.9.1): crop (a zero size
// rejects with RangeError; out-of-source pixels are transparent black), resize (`resizeWidth`/`resizeHeight`,
// aspect-preserving when only one is given; a zero value rejects with InvalidStateError), flipY. Resolves with an
// ImageBitmap, or rejects with InvalidStateError for an unusable source.
RefPtr<Promise> createImageBitmap(const ResolvedImageSource& source, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options);
template <class... Ts>
RefPtr<Promise> createImageBitmap(const std::variant<Ts...>& source, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options) {
  return createImageBitmap(resolveCanvasImageSource(source), crop, options);
}
// ImageData sources (the pixels are copied) and encoded images (a Blob's bytes, decoded; an undecodable blob rejects
// with InvalidStateError).
RefPtr<Promise> createImageBitmapFromImageData(const ImageData& data, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options);
RefPtr<Promise> createImageBitmapFromBytes(ByteSpan encoded, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options);

// The crop / flip / resize step of createImageBitmap, for tests and OffscreenCanvas.transferToImageBitmap: `source` is
// not modified. Returns null when the requested size is empty or beyond the supported pixel count.
RefPtr<gfx::Bitmap> cropAndResizeBitmap(const gfx::Bitmap& source, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options);

}  // namespace web::canvas2d
