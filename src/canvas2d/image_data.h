// ImageData (HTML §4.12.5.1.14): width x height RGBA8 pixels, straight alpha. Once script has read `data` the
// Uint8ClampedArray it got is the source of truth: the const accessors read the pixels back from it (inside a binding call,
// where the current realm is known), so script writes reach putImageData, createImageBitmap and structured clone.
#pragma once

#include <optional>

#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/script_wrappable.h"
#include "canvas2d/canvas_types.h"
#include "gfx/bitmap.h"

namespace web::js {
struct SerializableOps;
}  // namespace web::js

namespace web::canvas2d {

class ImageData final : public RefCounted<ImageData>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // new ImageData(sw, sh, settings): IndexSizeError for a zero dimension, RangeError for sizes over the supported
  // maximum (and NotSupportedError for the rgba-float16 format, which this engine does not implement).
  static RefPtr<ImageData> create(uint32_t sw, uint32_t sh, const ImageDataSettings&, ExceptionState&);
  // new ImageData(data, sw, sh?, settings): InvalidStateError when the length is not a multiple of 4, IndexSizeError when
  // it is not a multiple of the width or `sh` disagrees with it. The bytes are copied.
  static RefPtr<ImageData> create(Bytes data, uint32_t sw, std::optional<uint32_t> sh, const ImageDataSettings&, ExceptionState&);
  // createImageData(sw, sh) of a context: negative sizes are taken as their absolute value (§4.12.5.1.14).
  static RefPtr<ImageData> createForCanvas(int sw, int sh, const ImageDataSettings&, ExceptionState&);
  // [Serializable] (structured clone copies the pixels; serialization.cpp).
  static const js::SerializableOps& serializableOps();
  static RefPtr<ImageData> fromBitmap(const gfx::Bitmap& bitmap, const ImageDataSettings& = {});
  int width() const { return width_; }
  int height() const { return height_; }
  Bytes& data() { return storage_; }             // native writes: only before script has seen the array
  const Bytes& data() const;                      // the current pixels (synchronised with the script-visible array)
  PredefinedColorSpace colorSpace() const { return colorSpace_; }
  ImageDataPixelFormat pixelFormat() const { return pixelFormat_; }
  RefPtr<gfx::Bitmap> toBitmap() const;
  // The cached Uint8ClampedArray of the bindings (same object on every `data` read).
  JSValueSlot& dataArraySlot() { return dataArray_; }
  void traceJS(JSTracer& tracer) const override { dataArray_.trace(tracer); }

 private:
  ImageData() = default;
  int width_ = 0, height_ = 0;
  void syncFromScript() const;
  mutable Bytes storage_;
  PredefinedColorSpace colorSpace_ = PredefinedColorSpace::Srgb;
  ImageDataPixelFormat pixelFormat_ = ImageDataPixelFormat::RgbaUnorm8;
  JSValueSlot dataArray_;
};

}  // namespace web::canvas2d
