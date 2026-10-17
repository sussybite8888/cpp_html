// Internal codec layer of the encoding package: one streaming decoder state
// machine per Encoding Standard decoder (section 4 to 14 of the standard) and
// the legacy encoders. Not part of the public API; encoding.h wraps it.
#pragma once

#include <cstdint>
#include <memory>

#include "base/bytes.h"
#include "base/string.h"
#include "encoding/encoding.h"

namespace web::encoding::detail {

// Output side of a decoder run. `error()` is the standard's "error" result:
// U+FFFD in replacement mode, a sticky failure in fatal mode.
struct Sink {
  StringBuilder* out = nullptr;
  bool fatal = false;
  bool stripBom = false;  // TextDecoder: drop a leading U+FEFF (UTF-8/UTF-16 only)
  bool bomDone = false;
  bool failed = false;

  void emit(uint32_t cp) {
    if (!bomDone) {
      bomDone = true;
      if (stripBom && cp == 0xFEFF) return;
    }
    out->appendCodePoint(cp);
  }
  void error() {
    if (fatal) failed = true;
    else emit(0xFFFD);
  }
};

class Decoder {
 public:
  virtual ~Decoder() = default;
  virtual void feed(ByteSpan input, Sink& sink);
  // End of the byte stream ("end-of-queue"): flushes incomplete sequences as errors.
  void finish(Sink& sink);

 protected:
  virtual void handle(uint8_t byte, Sink& sink) = 0;
  // Handles end-of-queue; returns true when finished, false after prepending
  // bytes that must be handled before end-of-queue is seen again.
  virtual bool eof(Sink& sink) = 0;
  // "prepend": the listed bytes are read next, in the given order.
  void prepend(std::initializer_list<uint8_t> bytes);
  void drain(Sink& sink);

 private:
  uint8_t stack_[8];
  size_t depth_ = 0;
};

std::unique_ptr<Decoder> makeDecoder(EncodingId id);
// Table for the 128 high bytes of a single-byte encoding, or nullptr.
const uint16_t* singleByteTable(EncodingId id);
// Legacy encoder; unmappable code points become &#N; (html) or '?'.
Bytes encodeText(StringView s, EncodingId id, bool htmlErrorMode);

}  // namespace web::encoding::detail
