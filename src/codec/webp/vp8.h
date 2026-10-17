// VP8 key-frame decoder (RFC 6386) for the lossy WebP "VP8 " chunk. Produces
// the decoded Y, U, V planes; conversion to RGBA is in yuv.h.
#pragma once

#include <cstdint>
#include <vector>

#include "base/bytes.h"

namespace web::codec::webp {

struct Vp8Header {
  int width = 0, height = 0;
};

// RFC 6386 9.1 (frame tag) and 9.2 (start code, dimensions). Accepts only
// shown key frames; the scaling bits are ignored like browsers do.
bool parseVp8Header(ByteSpan data, Vp8Header& out);

// Planes are allocated for whole macroblocks; only width x height is visible.
struct Yuv420 {
  int width = 0, height = 0;
  int mbWidth = 0, mbHeight = 0;
  int yStride = 0, uvStride = 0;
  std::vector<uint8_t> y, u, v;
  // Luma rows that were fully decoded (all of them unless the data ended early).
  int rowsDecoded = 0;
};

// Decodes the first frame. Returns false when the headers are invalid or no
// macroblock row could be decoded; truncated data yields rowsDecoded < height.
bool decodeVp8(ByteSpan data, Yuv420& out);

}  // namespace web::codec::webp
