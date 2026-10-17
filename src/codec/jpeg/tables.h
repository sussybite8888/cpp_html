// JPEG constant tables and Huffman decode-table construction shared by the
// decoder and the encoder (ITU T.81 Annexes B, C and K).
#pragma once

#include <cstdint>

namespace web::codec::jpeg {

// Zigzag position -> natural (row-major) index, Figure A.6. 16 extra entries
// pointing at 63 keep a corrupt run length from indexing past the block.
extern const uint8_t kZigzag[64 + 16];

// A Huffman table as stored in a DHT segment: BITS (code counts per length)
// and HUFFVAL (symbols in code order), Annex B.2.
struct HuffSpec {
  uint8_t counts[16];
  const uint8_t* symbols;
  int count;
};
// Annex K.3.3 typical tables; also the fallback for motion-JPEG streams that
// omit DHT (libjpeg-turbo does the same).
const HuffSpec& stdHuffSpec(bool ac, bool chroma);
// Annex K.1 and K.2 quantization tables in natural order.
extern const uint8_t kStdLumaQuant[64];
extern const uint8_t kStdChromaQuant[64];

// Decoder-side table (Annex F.2.2.3 "DECODE" procedure) with an 8-bit lookahead (libjpeg's HUFF_LOOKAHEAD).
struct HuffTable {
  static constexpr int kLookBits = 8;
  bool defined = false;
  uint8_t vals[256] = {};
  int32_t maxcode[18] = {};    // largest code of each length, -1 when none; [17] is a sentinel
  int32_t valoffset[17] = {};  // index into vals minus the smallest code of that length
  uint16_t look[1 << kLookBits] = {};  // (length << 8) | symbol, 0 when the code is longer than kLookBits
  // Builds the table. Returns false for an oversubscribed code or a bad count (Annex C: Generate_size_table / code).
  bool build(const uint8_t counts[16], const uint8_t* symbols, int count);
};

}  // namespace web::codec::jpeg
