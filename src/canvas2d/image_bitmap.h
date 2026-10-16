// ImageBitmap and createImageBitmap (HTML §4.12.5.1.15 / §8.9.1). Owner after wave 0: canvas2d.
#pragma once

#include <optional>

#include "base/promise.h"
#include "base/script_wrappable.h"
#include "canvas2d/canvas_types.h"
#include "gfx/bitmap.h"

namespace web::canvas2d {

// ImageBitmapOptions (HTML §8.9.1).
struct ImageBitmapOptions {
  String imageOrientation = "from-image";  // "from-image" | "flipY" | "none"
  String premultiplyAlpha = "default";     // "none" | "premultiply" | "default"
  String colorSpaceConversion = "default";  // "none" | "default"
  std::optional<unsigned> resizeWidth, resizeHeight;
  String resizeQuality = "low";  // "pixelated" | "low" | "medium" | "high"
};

class ImageBitmap final : public RefCounted<ImageBitmap>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // Takes ownership of already-cropped pixels (straight alpha).
  static RefPtr<ImageBitmap> create(RefPtr<const gfx::Bitmap> pixels);
  unsigned width() const { return closed_ || !pixels_ ? 0 : static_cast<unsigned>(pixels_->width()); }
  unsigned height() const { return closed_ || !pixels_ ? 0 : static_cast<unsigned>(pixels_->height()); }
  // close(): releases the pixels; width and height read 0 afterwards.
  void close() { closed_ = true; pixels_ = nullptr; }
  bool isClosed() const { return closed_; }
  const RefPtr<const gfx::Bitmap>& pixels() const { return pixels_; }

 private:
  explicit ImageBitmap(RefPtr<const gfx::Bitmap> pixels) : pixels_(std::move(pixels)) {}
  RefPtr<const gfx::Bitmap> pixels_;
  bool closed_ = false;
};

// createImageBitmap(image[, sx, sy, sw, sh][, options]): crop (a negative size mirrors the rectangle), resize
// (`resizeWidth`/`resizeHeight`, aspect-preserving when only one is given), flip. Resolves with an ImageBitmap, or
// rejects with InvalidStateError for an unusable source and IndexSizeError for a zero crop. Wave 0 crops and flips;
// resize quality is nearest/bilinear (the canvas2d package adds the rest).
RefPtr<Promise> createImageBitmap(const CanvasImageSource& source, std::optional<gfx::IntRect> crop, const ImageBitmapOptions& options);

}  // namespace web::canvas2d
