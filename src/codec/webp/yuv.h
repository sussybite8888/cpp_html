// YUV 4:2:0 to RGBA conversion matching libwebp's "fancy" upsampler.
#pragma once

#include <cstdint>

#include "codec/webp/vp8.h"

namespace web::codec::webp {

// Converts the first `rows` luma rows to straight RGBA (alpha 255) in `rgba`,
// width * rows * 4 bytes. Chroma is upsampled with the 9-3-3-1 bilinear filter
// of libwebp (upsampling.c), which is what Chrome's decoder uses.
void yuvToRgba(const Yuv420& yuv, int rows, uint8_t* rgba);

}  // namespace web::codec::webp
