// BMP (BITMAPINFOHEADER v3/v4/v5, 1/4/8/16/24/32 bpp, RLE4/RLE8, bitfields)
// and ICO/CUR containers (PNG- or BMP-encoded entries; largest entry chosen).
#pragma once

#include <optional>

#include "base/bytes.h"
#include "codec/image_decoder.h"
#include "gfx/image.h"

namespace web::codec {

std::optional<ImageHeader> readBmpHeader(ByteSpan data);
RefPtr<gfx::BitmapImage> decodeBmp(ByteSpan data);

}  // namespace web::codec
