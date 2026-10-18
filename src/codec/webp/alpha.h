// ALPH chunk decoding (WebP container specification, "Alpha").
#pragma once

#include <cstdint>
#include <vector>

#include "base/bytes.h"

namespace web::codec::webp {

// Decodes the alpha plane of a lossy image: compression (none or VP8L with the
// green channel as alpha) followed by the inverse prediction filter. The plane
// is width * height bytes; rows lost to truncated data are left opaque.
bool decodeAlphaPlane(ByteSpan chunk, int width, int height, std::vector<uint8_t>& plane, int* rowsDecoded = nullptr);

}  // namespace web::codec::webp
