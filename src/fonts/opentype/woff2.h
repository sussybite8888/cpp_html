// WOFF 2.0 (W3C Recommendation, https://www.w3.org/TR/WOFF2/): a brotli compressed stream of all tables with a compact
// table directory, optionally transformed glyf/loca (section 5.1) and hmtx (section 5.4), and TrueType Collections
// (section 4.2, "CollectionDirectory"). decodeWoff2() reconstructs a standalone sfnt for one face.
//
// Hooks for FontData::loadFromMemory (owned by another package, see the package report): installContainerDecoders()
// registers woffContainerDecoder/woff2ContainerDecoder (FontData::setContainerDecoders); alternatively call
// decodeWebFont(bytes, faceIndex) and parse the returned sfnt as face 0. FontData::faceCount() can use woff2FaceCount().
//
// Input is untrusted: all sizes are bounded (kMaxDecodedFontSize), all reads checked, brotli output limited to the
// declared sizes; failure returns nullopt/0.
#pragma once

#include <cstdint>
#include <optional>

#include "base/bytes.h"
#include "fonts/opentype/woff.h"

namespace web::fonts::opentype {

bool isWoff2(ByteSpan bytes);  // 'wOF2' signature

// Number of faces: 1 for a plain WOFF2 font, the CollectionDirectory count for a collection, 0 when the header or
// table directory is invalid.
int woff2FaceCount(ByteSpan woff2);

// Reconstructs the sfnt of face `faceIndex` (tables sorted by tag, 4-byte aligned, head.checkSumAdjustment valid).
// glyf/loca/hmtx come back in the original untransformed layout; glyphs are re-encoded the way the reference decoder
// does (canonical flag repeats, 4-byte glyph padding, bbox computed when absent, overlap bit from the bitmap).
std::optional<Bytes> decodeWoff2(ByteSpan woff2, int faceIndex = 0);

// A WOFF2 collection as a TrueType Collection ('ttcf'; tables byte-identical between faces are stored once), so that
// FontData::loadFromMemory(bytes, faceIndex) can pick the face. nullopt unless the file is a valid WOFF2 collection.
std::optional<Bytes> decodeWoff2Collection(ByteSpan woff2);

// 'wOFF' or 'wOF2' to sfnt; nullopt for anything else (plain sfnt and ttcf data are the caller's own format).
std::optional<Bytes> decodeWebFont(ByteSpan bytes, int faceIndex = 0);

// FontData::ContainerDecoder-shaped entry points (bool (*)(ByteSpan input, Bytes& sfntOut)): WOFF 1.0 to an sfnt; WOFF 2.0
// to an sfnt, or to a TrueType Collection when the file is a collection.
bool woffContainerDecoder(ByteSpan input, Bytes& sfntOut);
bool woff2ContainerDecoder(ByteSpan input, Bytes& sfntOut);

// Registers the two decoders above with FontData::setContainerDecoders (a no-op when FontData has no such hook). Call
// once at startup; a static library only links this file when something references it.
void installContainerDecoders();

}  // namespace web::fonts::opentype
