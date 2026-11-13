// WebP decoder: VP8 lossy key frames (RFC 6386 intra prediction, boolean
// decoder, loop filter), VP8L lossless, ALPH chunks, and the extended format
// with animation (ANIM/ANMF). An ICCP chunk (VP8X flag set) converts every frame to sRGB
// (codec/color/). Output straight-alpha RGBA8.
#pragma once

#include <optional>

#include "base/bytes.h"
#include "codec/image_decoder.h"
#include "gfx/image.h"

namespace web::codec {

std::optional<ImageHeader> readWebPHeader(ByteSpan data);
RefPtr<gfx::BitmapImage> decodeWebP(ByteSpan data);

}  // namespace web::codec
