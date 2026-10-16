// ImageData (HTML §4.12.5.1.14): width x height RGBA8 pixels, straight alpha. `data` stands for the
// Uint8ClampedArray; the bindings wrap the buffer. Owner after wave 0: canvas2d.
#pragma once

#include <optional>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/script_wrappable.h"
#include "canvas2d/canvas_types.h"
#include "gfx/bitmap.h"

namespace web::canvas2d {

class ImageData final : public RefCounted<ImageData>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // new ImageData(sw, sh, settings): IndexSizeError for a zero dimension, RangeError for sizes over the supported
  // maximum. createImageData(ImageData) copies the size only.
  static RefPtr<ImageData> create(int sw, int sh, const ImageDataSettings&, ExceptionState&);
  // new ImageData(data, sw, sh?, settings): InvalidStateError when the length is not a multiple of 4, IndexSizeError when
  // it is not a multiple of the width or `sh` disagrees with it.
  static RefPtr<ImageData> create(Bytes data, int sw, std::optional<int> sh, const ImageDataSettings&, ExceptionState&);
  static RefPtr<ImageData> fromBitmap(const gfx::Bitmap& bitmap, const ImageDataSettings& = {});
  int width() const { return width_; }
  int height() const { return height_; }
  Bytes& data() { return data_; }
  const Bytes& data() const { return data_; }
  const String& colorSpace() const { return settings_.colorSpace; }
  const String& pixelFormat() const { return settings_.pixelFormat; }
  RefPtr<gfx::Bitmap> toBitmap() const;

 private:
  ImageData() = default;
  int width_ = 0, height_ = 0;
  Bytes data_;
  ImageDataSettings settings_;
};

}  // namespace web::canvas2d
