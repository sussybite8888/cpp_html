// ImageData (HTML §4.12.5.1.14): width x height pixels, straight alpha, RGBA8 or half floats, in the colour space its
// colorSpace names. Once script holds the typed array (the one it constructed the object over, or the one `data` handed
// out) that array is the source of truth: the const accessors read the pixels back from it (inside a binding call, where
// the current realm is known), so script writes reach putImageData, createImageBitmap and structured clone.
// The canvases here store sRGB RGBA8; writeSrgb and toBitmap convert at that boundary.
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
  // maximum.
  static RefPtr<ImageData> create(uint32_t sw, uint32_t sh, const ImageDataSettings&, ExceptionState&);
  // new ImageData(data, sw, sh?, settings) over the bytes of the array: InvalidStateError when there are none or not a
  // whole number of pixels, IndexSizeError when that is not a multiple of the width or `sh` disagrees with it. The
  // bytes are copied; the bindings keep the caller's array in dataArraySlot(), which then is the source of truth.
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
  // True once the script's array has no storage any more (its buffer was transferred).
  bool isDetached() const { return !syncFromScript(); }
  PredefinedColorSpace colorSpace() const { return colorSpace_; }
  ImageDataPixelFormat pixelFormat() const { return pixelFormat_; }
  size_t bytesPerPixel() const { return pixelFormat_ == ImageDataPixelFormat::RgbaFloat16 ? 8 : 4; }
  // Stores `count` sRGB RGBA8 pixels from (x, y) on, converted to this object's format (native writes only).
  void writeSrgb(int x, int y, const uint8_t* rgba, int count);
  // The pixels of `rect` (within the image) as sRGB RGBA8.
  RefPtr<gfx::Bitmap> toBitmap(gfx::IntRect rect) const;
  RefPtr<gfx::Bitmap> toBitmap() const { return toBitmap(gfx::IntRect(0, 0, width_, height_)); }
  // The cached typed array of the bindings (same object on every `data` read).
  JSValueSlot& dataArraySlot() { return dataArray_; }
  void traceJS(JSTracer& tracer) const override { dataArray_.trace(tracer); }

 private:
  ImageData() = default;
  int width_ = 0, height_ = 0;
  bool syncFromScript() const;  // false when the array is detached
  mutable Bytes storage_;
  PredefinedColorSpace colorSpace_ = PredefinedColorSpace::Srgb;
  ImageDataPixelFormat pixelFormat_ = ImageDataPixelFormat::RgbaUnorm8;
  JSValueSlot dataArray_;
};

}  // namespace web::canvas2d
