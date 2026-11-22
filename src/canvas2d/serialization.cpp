// Structured serialization of ImageData and ImageBitmap (HTML §2.7 "serializable objects", js.md §8): the pixel data is
// copied. OffscreenCanvas is [Transferable] but not [Serializable], and there is no worker to transfer it to: its ops
// serialize nothing, so structuredClone(offscreenCanvas) throws DataCloneError.
#include "canvas2d/image_bitmap.h"
#include "canvas2d/image_data.h"
#include "canvas2d/offscreen_canvas.h"

#if CPP_HTML_ENABLE_JS
#include "js/structured_clone.h"
#include "js/wrapper.h"

namespace web::canvas2d {
namespace {

RefPtr<RefCountedBase> corrupt(ExceptionState& es) {
  es.throwDOMException(DOMExceptionCode::DataCloneError, "The serialized image object is corrupt.");
  return nullptr;
}

constexpr uint64_t kMaxPixels = uint64_t{1} << 26;

}  // namespace

const js::SerializableOps& ImageData::serializableOps() {
  static const js::SerializableOps ops{
      [](ScriptWrappable& o, js::SerializedWriter& w, ExceptionState&) {
        auto& data = static_cast<ImageData&>(o);
        w.writeUint32(static_cast<uint32_t>(data.width()));
        w.writeUint32(static_cast<uint32_t>(data.height()));
        w.writeUint8(static_cast<uint8_t>(data.colorSpace()));
        w.writeBytes(ByteSpan(data.data().data(), data.data().size()));
        return true;
      },
      [](js::Realm&, js::SerializedReader& r, ExceptionState& es) -> RefPtr<RefCountedBase> {
        uint32_t width = 0, height = 0;
        uint8_t space = 0;
        Bytes bytes;
        if (!r.readUint32(width) || !r.readUint32(height) || !r.readUint8(space) || !r.readBytes(bytes)) return corrupt(es);
        if (width == 0 || height == 0 || space > static_cast<uint8_t>(PredefinedColorSpace::DisplayP3Linear) ||
            static_cast<uint64_t>(width) * height > kMaxPixels || bytes.size() != static_cast<uint64_t>(width) * height * 4)
          return corrupt(es);
        ImageDataSettings settings;
        settings.colorSpace = static_cast<PredefinedColorSpace>(space);
        return ImageData::create(std::move(bytes), width, height, settings, es);
      },
      nullptr, nullptr};
  return ops;
}

const js::SerializableOps& ImageBitmap::serializableOps() {
  static const js::SerializableOps ops{
      [](ScriptWrappable& o, js::SerializedWriter& w, ExceptionState& es) {
        auto& bitmap = static_cast<ImageBitmap&>(o);
        if (bitmap.isClosed() || !bitmap.pixels()) {  // HTML §4.12.5.1.15 serialization steps: a detached bitmap cannot be cloned
          es.throwDOMException(DOMExceptionCode::DataCloneError, "An ImageBitmap that has been closed cannot be cloned.");
          return false;
        }
        w.writeUint32(bitmap.width());
        w.writeUint32(bitmap.height());
        w.writeUint8(bitmap.originClean() ? 1 : 0);
        w.writeBytes(ByteSpan(bitmap.pixels()->data(), bitmap.pixels()->bytes().size()));
        return true;
      },
      [](js::Realm&, js::SerializedReader& r, ExceptionState& es) -> RefPtr<RefCountedBase> {
        uint32_t width = 0, height = 0;
        uint8_t clean = 0;
        Bytes bytes;
        if (!r.readUint32(width) || !r.readUint32(height) || !r.readUint8(clean) || !r.readBytes(bytes)) return corrupt(es);
        if (width == 0 || height == 0 || static_cast<uint64_t>(width) * height > kMaxPixels || bytes.size() != static_cast<uint64_t>(width) * height * 4)
          return corrupt(es);
        return ImageBitmap::create(makeRef<gfx::Bitmap>(static_cast<int>(width), static_cast<int>(height), std::move(bytes)), clean != 0);
      },
      nullptr, nullptr};
  return ops;
}

const js::SerializableOps& OffscreenCanvas::serializableOps() {
  static const js::SerializableOps ops{nullptr, nullptr, nullptr, nullptr};
  return ops;
}

}  // namespace web::canvas2d
#endif
