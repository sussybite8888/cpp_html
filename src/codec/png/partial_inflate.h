// Tolerant zlib inflater for image data: keeps every byte decoded before an
// error or truncation, ignores the Adler-32 trailer and stops at an output cap
// (decompression-bomb guard). Canonical-Huffman decoding follows RFC 1951.
#pragma once

#include "base/bytes.h"

namespace web::codec {

// Appends the decoded bytes to `out` (at most `cap` of them). Returns true when the stream ended
// cleanly (final block reached or `cap` filled), false on a bad header, error or truncation.
bool inflateZlibPartial(ByteSpan zlib, size_t cap, Bytes& out);

}  // namespace web::codec
