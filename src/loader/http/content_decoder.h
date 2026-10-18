// Streaming Content-Encoding decoder (RFC 9110 §8.4, Fetch §4.? "HTTP-network fetch" step "decode"): gzip/x-gzip,
// deflate (zlib wrapper, raw deflate tolerated, as Chrome), br (brotli, buffered until the end because the vendored
// decoder is one-shot) and identity, applied in reverse order of the header list. A coding the decoder does not know
// disables decoding altogether (the body is delivered as received).
#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include "base/bytes.h"

namespace web::loader {

class ContentDecoder {
 public:
  static constexpr size_t kMaxDecodedBytes = size_t(1) << 30;  // decompression-bomb cap
  explicit ContentDecoder(std::string_view contentEncodingHeader);
  ~ContentDecoder();
  static constexpr size_t kMaxCodings = 5;  // more stacked codings than this is a decoding error (as Chrome)
  bool active() const { return tooMany_ || !stages_.empty(); }
  // Appends decoded bytes to `out`; false on corrupt input or when the output cap is exceeded.
  bool feed(ByteSpan in, Bytes& out);
  // End of the encoded stream: flushes buffered stages. A stream that merely ends early (no corruption) is accepted,
  // as Chrome delivers the bytes it could decode.
  bool finish(Bytes& out);

 private:
  struct Stage;
  bool run(size_t stage, ByteSpan in, Bytes& out, bool last);
  std::vector<std::unique_ptr<Stage>> stages_;
  size_t produced_ = 0;
  bool tooMany_ = false;
};

}  // namespace web::loader
