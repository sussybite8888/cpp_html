// WOFF 1.0 (W3C Recommendation, https://www.w3.org/TR/WOFF/): an sfnt whose tables are individually zlib compressed.
// decodeWoff() turns a WOFF file back into the plain sfnt byte stream that the rest of the font code parses. This header
// also holds the sfnt assembly and bounded inflate helpers shared with WOFF 2.0 and SVG-in-OpenType.
//
// Everything here treats its input as hostile: every offset and length is range checked, decompression is bounded by
// the declared output size (a 1 KB zlib bomb cannot expand past the table's origLength), and failure is a nullopt.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "base/bytes.h"

namespace web::fonts::opentype {

// One table of an sfnt being assembled.
struct SfntTableData {
  uint32_t tag = 0;
  Bytes data;
  std::optional<uint32_t> checksum;  // keep the file's own checksum instead of recomputing it
};

// Sum of big-endian uint32 words of `data` zero padded to a multiple of four (OpenType, "Table checksum").
uint32_t sfntChecksum(ByteSpan data);

// Writes an sfnt: offset table (searchRange/entrySelector/rangeShift computed), table records sorted by tag,
// four-byte aligned table data. When `fixHeadAdjustment` is set and a 'head' table of at least 12 bytes exists,
// head.checkSumAdjustment is recomputed so that the whole file sums to 0xB1B0AFBA (OpenType, 'head').
Bytes assembleSfnt(uint32_t flavor, std::vector<SfntTableData> tables, bool fixHeadAdjustment);

// Inflates a zlib (RFC 1950) or raw DEFLATE (RFC 1951) stream into at most `maxOutput` bytes. Returns nullopt for a
// malformed stream or one that would produce more than `maxOutput` bytes; trailing bytes after the stream are
// ignored (WOFF pads tables). Unlike codec::inflateZlib this never allocates beyond `maxOutput`.
std::optional<Bytes> inflateBounded(ByteSpan data, size_t maxOutput, bool zlibWrapper = true);

// True when `bytes` starts with the 'wOFF' signature.
bool isWoff(ByteSpan bytes);

// Decodes a WOFF 1.0 file to an sfnt. Metadata and private blocks are ignored. nullopt on any structural error
// (WOFF 1.0 section 5/6: bad directory, overlapping or misaligned tables, compLength > origLength, inflate failure
// or a decompressed size that differs from origLength).
std::optional<Bytes> decodeWoff(ByteSpan woff);

// Largest sfnt (sum of all table sizes) the web font decoders will produce; OTS uses the same 30 MB ceiling.
constexpr size_t kMaxDecodedFontSize = 30u * 1024 * 1024;

}  // namespace web::fonts::opentype
