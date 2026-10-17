// VP8L lossless decoder (WebP lossless bitstream specification). Also decodes
// the headerless stream of a losslessly compressed ALPH chunk.
#pragma once

#include <cstdint>
#include <vector>

#include "base/bytes.h"

namespace web::codec::webp {

struct Vp8lHeader {
  int width = 0, height = 0;
  bool hasAlpha = false;  // the header's alpha_is_used hint
};

// Spec section 3: 0x2f signature, 14-bit width/height minus one, alpha hint, version 0.
bool parseVp8lHeader(ByteSpan data, Vp8lHeader& out);

enum class LosslessStatus { Ok, Partial, Error };

// Decodes a "VP8L" chunk payload to 0xAARRGGBB pixels. Partial means the data
// ended early; `rowsDecoded` complete rows are valid and the rest is zero.
LosslessStatus decodeVp8l(ByteSpan data, Vp8lHeader& header, std::vector<uint32_t>& argb, int& rowsDecoded);

// Decodes an image stream without the 5-byte header (ALPH payload after its
// header byte); the dimensions come from the enclosing container.
LosslessStatus decodeVp8lStream(ByteSpan data, int width, int height, std::vector<uint32_t>& argb, int& rowsDecoded);

}  // namespace web::codec::webp
