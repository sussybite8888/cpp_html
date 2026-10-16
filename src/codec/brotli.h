// Brotli decoding (RFC 7932) through the vendored google/brotli decoder.
// Used for Content-Encoding: br and WOFF2 font tables.
#pragma once

#include <optional>

#include "base/bytes.h"

namespace web::codec {

// One-shot decode; `expectedSize` (if known, e.g. WOFF2 totalSfntSize) sizes
// the output buffer up front.
std::optional<Bytes> brotliDecode(ByteSpan data, size_t expectedSize = 0);

}  // namespace web::codec
