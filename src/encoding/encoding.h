// WHATWG Encoding Standard.
//
// An Encoding identifies one of the standard's encodings (by canonical name).
// TextDecoder is a streaming decoder with the spec's error modes; TextEncoder
// is UTF-8 only (as in the API) while encodeLegacy() provides the legacy
// encoders needed for form submission and URL query encoding in documents
// with a legacy charset.
//
// Code points flow out as UTF-16 (web::String / StringBuilder); the decoder
// handles BOM sniffing per the "decode" algorithm when `ignoreBOM` is false.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "base/bytes.h"
#include "base/string.h"

namespace web::encoding {

enum class EncodingId : uint8_t {
#define ENCODING(ident, name) ident,
#include "generated/encoding/encoding_labels.inc"
#undef ENCODING
  Count
};

// "get an encoding": label matching is ASCII case-insensitive after stripping
// ASCII whitespace. Returns nullopt for unknown labels.
std::optional<EncodingId> encodingForLabel(std::string_view label);
std::optional<EncodingId> encodingForLabel(StringView label);
const char* encodingName(EncodingId id);  // canonical name, e.g. "UTF-8", "windows-1252"
inline EncodingId utf8() { return EncodingId::Utf8; }
bool isSingleByte(EncodingId id);
// "BOM sniff": returns the encoding and the BOM length (2 or 3) if present.
std::optional<EncodingId> sniffBOM(ByteSpan bytes, size_t* bomLength);
// "get an output encoding": replacement/UTF-16 map to UTF-8.
EncodingId outputEncoding(EncodingId id);

class TextDecoder {
 public:
  enum class ErrorMode { Replacement, Fatal };
  TextDecoder(EncodingId encoding, ErrorMode mode = ErrorMode::Replacement, bool ignoreBOM = false);
  ~TextDecoder();
  TextDecoder(const TextDecoder&) = delete;
  TextDecoder& operator=(const TextDecoder&) = delete;

  EncodingId encoding() const { return encoding_; }
  // Appends decoded code units to `out`. With `stream` true, incomplete
  // trailing sequences are buffered for the next call; with false (the final
  // chunk) they are emitted as errors. Returns false only in Fatal mode on an
  // error (the decoder then starts afresh, as after reset()).
  bool decode(ByteSpan input, StringBuilder& out, bool stream);
  String decode(ByteSpan input) {
    StringBuilder b;
    decode(input, b, false);
    return b.releaseString();
  }
  void reset();

  struct Impl;

 private:
  EncodingId encoding_;
  ErrorMode mode_;
  bool ignoreBOM_;
  std::unique_ptr<Impl> impl_;
};

// Convenience: full "decode" algorithm (BOM sniff overrides `fallback`).
String decode(ByteSpan bytes, EncodingId fallback = EncodingId::Utf8);
// "UTF-8 decode without BOM" / "UTF-8 decode without BOM or fail".
String utf8Decode(ByteSpan bytes);
std::optional<String> utf8DecodeOrFail(ByteSpan bytes);
std::string utf8Encode(StringView s);  // lone surrogates -> U+FFFD

// Legacy encoder for form submission / query strings ("encode" with the
// error mode "html": unmappable code points become &#NNN;). The result for
// UTF-8 is plain UTF-8.
Bytes encodeLegacy(StringView s, EncodingId encoding, bool htmlErrorMode);

}  // namespace web::encoding
