// DEFLATE (RFC 1951), zlib (RFC 1950) and gzip (RFC 1952) codecs.
//
// inflate* return nullopt on malformed input. deflate* produce valid streams;
// the compressor is a simple LZ77 + fixed/dynamic Huffman implementation
// tuned for correctness and reasonable size, not speed (used by the PNG
// encoder and by tests). A streaming inflater (for HTTP Content-Encoding and
// progressive PNG) is provided by Inflater.
#pragma once

#include <optional>

#include "base/bytes.h"

namespace web::codec {

std::optional<Bytes> inflateRaw(ByteSpan deflateData);
std::optional<Bytes> inflateZlib(ByteSpan zlibData);
std::optional<Bytes> inflateGzip(ByteSpan gzipData);
// Chooses by header: gzip magic, zlib header, else raw.
std::optional<Bytes> inflateAuto(ByteSpan data);

// level 0 = stored blocks, 1 = fixed Huffman LZ77, 2..9 = dynamic Huffman with
// increasing match effort.
Bytes deflateRaw(ByteSpan data, int level = 6);
Bytes deflateZlib(ByteSpan data, int level = 6);
Bytes deflateGzip(ByteSpan data, int level = 6);

// Incremental decoder: feed bytes as they arrive, read output as produced.
class Inflater {
 public:
  enum class Format { Raw, Zlib, Gzip, Auto };
  explicit Inflater(Format format = Format::Auto);
  ~Inflater();
  // Returns false on error; output is appended to `out`.
  bool feed(ByteSpan input, Bytes& out);
  bool finished() const;
  bool failed() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::codec
