// Structured serialization of ImageData and ImageBitmap (HTML §2.7 "serializable objects", js.md §8): the pixel data is
// copied. ImageBitmap and OffscreenCanvas are also [Transferable] (HTML §4.12.5.1.15, §4.12.5.2); OffscreenCanvas is
// not [Serializable], so structuredClone(offscreenCanvas) without a transfer list throws DataCloneError.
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

// What a transferred object leaves behind until it is received. The pixels are copied out of the refcounted bitmap,
// which other objects of this thread may share.
struct BitmapTransfer final : ThreadSafeRefCounted<BitmapTransfer> {
  int width = 0, height = 0;
  Bytes pixels;
  bool originClean = true;
};
struct CanvasTransfer final : ThreadSafeRefCounted<CanvasTransfer> {
  OffscreenCanvas::Moved moved;  // the placeholder link is same-thread only
};

bool transferBitmap(ScriptWrappable& o, js::TransferWriter& w, ExceptionState& es) {
  auto& bitmap = static_cast<ImageBitmap&>(o);
  if (bitmap.isClosed() || !bitmap.pixels()) {
    es.throwDOMException(DOMExceptionCode::DataCloneError, "An ImageBitmap that has been closed cannot be transferred.");
    return false;
  }
  RefPtr<BitmapTransfer> state = adoptRef(new BitmapTransfer());
  state->width = bitmap.pixels()->width();
  state->height = bitmap.pixels()->height();
  state->pixels = bitmap.pixels()->bytes();
  state->originClean = bitmap.originClean();
  w.addTransferred(std::move(state));
  bitmap.close();
  return true;
}

RefPtr<RefCountedBase> receiveBitmap(js::Realm&, ThreadSafeRefCountedBase* state, ExceptionState& es) {
  auto* from = dynamic_cast<BitmapTransfer*>(state);
  if (!from) return corrupt(es);
  return ImageBitmap::create(makeRef<gfx::Bitmap>(from->width, from->height, from->pixels), from->originClean);
}

bool transferCanvas(ScriptWrappable& o, js::TransferWriter& w, ExceptionState& es) {
  std::optional<OffscreenCanvas::Moved> moved = static_cast<OffscreenCanvas&>(o).detach(es);
  if (!moved) return false;
  RefPtr<CanvasTransfer> state = adoptRef(new CanvasTransfer());
  state->moved = std::move(*moved);
  w.addTransferred(std::move(state));
  return true;
}

RefPtr<RefCountedBase> receiveCanvas(js::Realm&, ThreadSafeRefCountedBase* state, ExceptionState& es) {
  auto* from = dynamic_cast<CanvasTransfer*>(state);
  if (!from) return corrupt(es);
  return OffscreenCanvas::receive(from->moved);
}

}  // namespace

const js::SerializableOps& ImageData::serializableOps() {
  static const js::SerializableOps ops{
      [](ScriptWrappable& o, js::SerializedWriter& w, ExceptionState&) {
        auto& data = static_cast<ImageData&>(o);
        w.writeUint32(static_cast<uint32_t>(data.width()));
        w.writeUint32(static_cast<uint32_t>(data.height()));
        w.writeUint8(static_cast<uint8_t>(data.colorSpace()));
        w.writeUint8(static_cast<uint8_t>(data.pixelFormat()));
        w.writeBytes(ByteSpan(data.data().data(), data.data().size()));
        return true;
      },
      [](js::Realm&, js::SerializedReader& r, ExceptionState& es) -> RefPtr<RefCountedBase> {
        uint32_t width = 0, height = 0;
        uint8_t space = 0, format = 0;
        Bytes bytes;
        if (!r.readUint32(width) || !r.readUint32(height) || !r.readUint8(space) || !r.readUint8(format) || !r.readBytes(bytes)) return corrupt(es);
        if (width == 0 || height == 0 || space > static_cast<uint8_t>(PredefinedColorSpace::DisplayP3Linear) ||
            format > static_cast<uint8_t>(ImageDataPixelFormat::RgbaFloat16) || static_cast<uint64_t>(width) * height > kMaxPixels ||
            bytes.size() != static_cast<uint64_t>(width) * height * (format ? 8 : 4))
          return corrupt(es);
        ImageDataSettings settings;
        settings.colorSpace = static_cast<PredefinedColorSpace>(space);
        settings.pixelFormat = static_cast<ImageDataPixelFormat>(format);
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
      transferBitmap, receiveBitmap};
  return ops;
}

const js::SerializableOps& OffscreenCanvas::serializableOps() {
  static const js::SerializableOps ops{nullptr, nullptr, transferCanvas, receiveCanvas};
  return ops;
}

}  // namespace web::canvas2d
#endif
