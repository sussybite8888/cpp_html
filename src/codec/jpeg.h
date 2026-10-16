// JPEG decoder (ITU T.81): baseline and progressive Huffman, 8-bit, all
// chroma subsamplings, restart markers, Adobe/JFIF color transforms, EXIF
// orientation applied, CMYK/YCCK converted. Arithmetic coding and 12-bit are
// out of scope (browsers reject them too). Output is opaque RGBA8.
#pragma once

#include <optional>

#include "base/bytes.h"
#include "codec/image_decoder.h"
#include "gfx/image.h"

namespace web::codec {

std::optional<ImageHeader> readJpegHeader(ByteSpan data);
RefPtr<gfx::BitmapImage> decodeJpeg(ByteSpan data);
// Encoder (baseline, 4:2:0) used by canvas toDataURL("image/jpeg").
Bytes encodeJpeg(const gfx::Bitmap& bitmap, float quality = 0.92f);

}  // namespace web::codec
