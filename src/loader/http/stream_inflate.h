// Incremental DEFLATE (RFC 1951) with gzip (RFC 1952) and zlib (RFC 1950) framing for Content-Encoding. codec::Inflater
// re-inflates its whole buffer on every feed and emits nothing until the stream ends, so streamed response bodies use
// this decoder: it resumes at symbol boundaries, keeps a 32 KiB window and verifies the CRC-32 / Adler-32 trailer.
#pragma once

#include <cstdint>
#include <vector>

#include "base/bytes.h"

namespace web::loader {

class StreamInflater {
 public:
  // Deflate: a zlib wrapper if the first two bytes form a valid zlib header, otherwise raw deflate (what browsers accept
  // for "Content-Encoding: deflate").
  enum class Format : uint8_t { Gzip, Deflate };
  explicit StreamInflater(Format format);
  // Appends decoded bytes to `out`. False on corrupt data (bad block, bad distance, trailer mismatch).
  bool feed(ByteSpan in, Bytes& out);
  bool finished() const { return stage_ == Stage::Done; }

 private:
  enum class Stage : uint8_t { Header, BlockHeader, Stored, Codes, Trailer, Done };
  struct Huffman {
    uint16_t count[16] = {};
    uint16_t symbol[320] = {};
  };
  bool run(Bytes& out);
  bool readBits(unsigned n, uint32_t& value);
  int decodeSymbol(const Huffman& h);  // >= 0 symbol, -1 need more input, -2 invalid code
  static bool buildHuffman(Huffman& h, const uint8_t* lengths, unsigned n);
  int readBlockHeader();               // 1 ok, 0 need more input, -1 corrupt
  int parseStreamHeader();
  void emit(uint8_t byte, Bytes& out);

  Format format_;
  Stage stage_ = Stage::Header;
  bool failed_ = false, final_ = false, zlib_ = false, checksummed_ = false;
  std::vector<uint8_t> buf_;
  size_t bitPos_ = 0;
  Huffman lit_, dist_;
  uint32_t storedLeft_ = 0;
  std::vector<uint8_t> window_ = std::vector<uint8_t>(32768);
  size_t windowPos_ = 0, windowFill_ = 0;
  uint32_t crc_ = 0xffffffffu, adlerA_ = 1, adlerB_ = 0;
  uint64_t total_ = 0;
};

}  // namespace web::loader
