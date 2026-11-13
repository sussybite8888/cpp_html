// Public JPEG entry points; the decoder lives in codec/jpeg/, the encoder in codec/jpeg/encoder.cpp.
#include "codec/jpeg.h"

#include <memory>

#include "base/event_loop.h"
#include "base/worker_pool.h"
#include "codec/color/transform.h"
#include "codec/jpeg/decoder.h"

namespace web::codec {
namespace {

struct Pixels {
  int width = 0, height = 0;
  Bytes rgba;
};

// Chrome converts a JPEG with an embedded ICC profile to sRGB. The profile must match the file's components
// (Gray, RGB/YCbCr, CMYK/YCCK) and be parseable; otherwise the file is decoded as untagged.
std::unique_ptr<color::Transform> profileTransform(const jpeg::Decoder& dec) {
  Bytes icc = dec.iccProfile();
  if (icc.empty()) return nullptr;
  auto profile = color::parseIcc(icc);
  if (!profile) return nullptr;
  int n = dec.info().components;
  color::Space want = n == 1 ? color::Space::Gray : n == 3 ? color::Space::Rgb : color::Space::Cmyk;
  if (profile->space != want) return nullptr;
  auto t = color::Transform::create(*profile);
  if (t && want != color::Space::Cmyk && t->isSrgbEquivalent()) return nullptr;
  return t;
}

// Pure function of the input bytes: safe to run on a pool thread (no refcounted objects are created).
std::unique_ptr<Pixels> decodePixels(ByteSpan data) {
  jpeg::Decoder dec(data);
  if (!dec.parse(true) || !dec.sawScan()) return nullptr;
  auto px = std::make_unique<Pixels>();
  auto toSrgb = profileTransform(dec);
  if (!dec.render(px->rgba, toSrgb && toSrgb->space() == color::Space::Cmyk ? toSrgb.get() : nullptr)) return nullptr;
  px->width = dec.info().width;
  px->height = dec.info().height;
  if (toSrgb && toSrgb->space() != color::Space::Cmyk) toSrgb->convertRgba(px->rgba.data(), px->rgba.size() / 4);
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
