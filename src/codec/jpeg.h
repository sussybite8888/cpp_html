// JPEG codec (ITU T.81 / JFIF). The decoder handles baseline, extended
// sequential and progressive Huffman streams, 8-bit, 1/3/4 components
// (grayscale, YCbCr, RGB, Adobe CMYK/YCCK), all sampling factors, restart
// markers, EXIF orientation (applied by decodeJpeg) and truncated files
// (undecoded MCUs come out mid-gray, like Chrome). Arithmetic coding, lossless
// and 12-bit streams are out of scope (browsers reject them too). Output is
// opaque RGBA8; the IDCT, chroma upsampling and color conversion follow
// libjpeg-turbo exactly (jidctint, fancy upsampling, jdcolor). An embedded ICC profile
// (APP2, assembled like iccjpeg.c) converts Gray, RGB and CMYK/YCCK files to sRGB (codec/color/).
// The encoder is a baseline 4:2:0 JFIF writer for canvas toDataURL("image/jpeg").
#pragma once

#include <functional>
#include <optional>

#include "base/bytes.h"
#include "codec/image_decoder.h"
#include "gfx/image.h"

namespace web {
class EventLoop;
}

namespace web::codec {

struct JpegInfo {
  int width = 0, height = 0;  // as stored in the file, before EXIF orientation
  int components = 0;
  bool progressive = false;
  int orientation = 1;  // EXIF orientation 1..8
};
// Parses the headers only. Fails for non-JPEG data and unsupported processes.
std::optional<JpegInfo> readJpegInfo(ByteSpan data);
// ImageHeader with the *displayed* size (width/height swapped for orientations 5-8),
// so it agrees with decodeJpeg's bitmap. ImageHeader has no orientation field;
// readJpegInfo reports it.
std::optional<ImageHeader> readJpegHeader(ByteSpan data);
// Decodes to an opaque RGBA image with EXIF orientation applied; nullptr when nothing usable.
RefPtr<gfx::BitmapImage> decodeJpeg(ByteSpan data);

// Decodes on base::WorkerPool when the image is larger than kJpegWorkerPixels (smaller ones decode inline)
// and delivers the result on `loop`'s thread through EventLoop::postCrossThread. `loop` must outlive the call
// (WorkerPool::waitForIdle() before destroying it). The callback receives nullptr on failure.
constexpr int64_t kJpegWorkerPixels = 1'000'000;
void decodeJpegAsync(RefPtr<SharedBuffer> data, EventLoop& loop, std::function<void(RefPtr<gfx::BitmapImage>)> done);

// Baseline 4:2:0 JFIF encoder with the Annex K tables scaled like libjpeg. `quality` is 0..1 (canvas
// toDataURL); values outside the range (or NaN) use the default 0.92. Transparent pixels are composited on black.
Bytes encodeJpeg(const gfx::Bitmap& bitmap, float quality = 0.92f);

}  // namespace web::codec
