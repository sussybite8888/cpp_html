// GIF87a/89a decoder with LZW, interlacing, local/global palettes,
// transparency, animation (Graphic Control Extension delays, disposal
// methods 0-3) and the Netscape loop extension. Frame delays of 10 ms or less are
// clamped to 100 ms like Chrome.
#pragma once

#include <optional>

#include "base/bytes.h"
#include "codec/image_decoder.h"
#include "gfx/image.h"

namespace web::codec {

std::optional<ImageHeader> readGifHeader(ByteSpan data);
RefPtr<gfx::BitmapImage> decodeGif(ByteSpan data);

}  // namespace web::codec
