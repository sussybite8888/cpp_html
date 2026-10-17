// Public JPEG entry points; the decoder lives in codec/jpeg/, the encoder in codec/jpeg/encoder.cpp.
#include "codec/jpeg.h"

#include <memory>

#include "base/event_loop.h"
#include "base/worker_pool.h"
#include "codec/jpeg/decoder.h"

namespace web::codec {
namespace {

struct Pixels {
  int width = 0, height = 0;
  Bytes rgba;
};

// Pure function of the input bytes: safe to run on a pool thread (no refcounted objects are created).
std::unique_ptr<Pixels> decodePixels(ByteSpan data) {
  jpeg::Decoder dec(data);
  if (!dec.parse(true) || !dec.sawScan()) return nullptr;
  auto px = std::make_unique<Pixels>();
  if (!dec.render(px->rgba)) return nullptr;
  px->width = dec.info().width;
  px->height = dec.info().height;
  jpeg::applyOrientation(px->rgba, px->width, px->height, dec.info().orientation);
  return px;
}

RefPtr<gfx::BitmapImage> toImage(std::unique_ptr<Pixels> px) {
  if (!px) return nullptr;
  return gfx::BitmapImage::create(makeRef<gfx::Bitmap>(px->width, px->height, std::move(px->rgba)));
}

}  // namespace

std::optional<JpegInfo> readJpegInfo(ByteSpan data) {
  jpeg::Decoder dec(data);
  if (!dec.parse(false)) return std::nullopt;
  const jpeg::StreamInfo& i = dec.info();
  return JpegInfo{i.width, i.height, i.components, i.progressive, i.orientation};
}

std::optional<ImageHeader> readJpegHeader(ByteSpan data) {
  auto info = readJpegInfo(data);
  if (!info) return std::nullopt;
  ImageHeader h;
  h.format = ImageFormat::Jpeg;
  bool swap = info->orientation >= 5;
  h.width = swap ? info->height : info->width;
  h.height = swap ? info->width : info->height;
  return h;
}

RefPtr<gfx::BitmapImage> decodeJpeg(ByteSpan data) { return toImage(decodePixels(data)); }

void decodeJpegAsync(RefPtr<SharedBuffer> data, EventLoop& loop, std::function<void(RefPtr<gfx::BitmapImage>)> done) {
  auto result = std::make_shared<std::unique_ptr<Pixels>>();
  auto work = [data, result]() { *result = decodePixels(data->span()); };
  auto info = readJpegInfo(data->span());
  // Plain buffers cross the thread boundary; the BitmapImage (non-atomic refcount) is built on the loop's thread.
  auto reply = [result, done = std::move(done)]() {
    if (done) done(toImage(std::move(*result)));
  };
  if (info && int64_t{info->width} * info->height > kJpegWorkerPixels) {
    WorkerPool::shared().post(std::move(work), loop, std::move(reply));
  } else {
    work();
    loop.postCrossThread(std::move(reply));
  }
}

}  // namespace web::codec
