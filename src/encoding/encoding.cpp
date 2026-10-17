// Encoding Standard front end: labels, BOM sniffing and the TextDecoder driver.
// The decoders and encoders themselves are in codec.cpp.
#include "encoding/encoding.h"

#include <cstring>

#include "encoding/codec.h"
#include "base/string_utils.h"

namespace web::encoding {

namespace {
struct LabelEntry {
  const char* label;
  EncodingId id;
};
const LabelEntry kLabels[] = {
#define LABEL(label, ident) {label, EncodingId::ident},
#include "generated/encoding/encoding_labels.inc"
#undef LABEL
};
const char* const kNames[] = {
#define ENCODING(ident, name) name,
#include "generated/encoding/encoding_labels.inc"
#undef ENCODING
};

}  // namespace

std::optional<EncodingId> encodingForLabel(std::string_view label) {
  std::string key = toASCIILowerString(stripASCIIWhitespace(label));
  for (const LabelEntry& e : kLabels)
    if (key == e.label) return e.id;
  return std::nullopt;
}

std::optional<EncodingId> encodingForLabel(StringView label) {
  std::string ascii;
  for (char16_t c : label) {
    if (c >= 0x80) return std::nullopt;
    ascii.push_back(static_cast<char>(c));
  }
  return encodingForLabel(std::string_view(ascii));
}

const char* encodingName(EncodingId id) { return kNames[static_cast<size_t>(id)]; }

bool isSingleByte(EncodingId id) { return id == EncodingId::XUserDefined || detail::singleByteTable(id) != nullptr; }

std::optional<EncodingId> sniffBOM(ByteSpan b, size_t* bomLength) {
  if (b.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) {
    if (bomLength) *bomLength = 3;
    return EncodingId::Utf8;
  }
  if (b.size() >= 2 && b[0] == 0xFE && b[1] == 0xFF) {
    if (bomLength) *bomLength = 2;
    return EncodingId::Utf16be;
  }
  if (b.size() >= 2 && b[0] == 0xFF && b[1] == 0xFE) {
    if (bomLength) *bomLength = 2;
    return EncodingId::Utf16le;
  }
  return std::nullopt;
}

EncodingId outputEncoding(EncodingId id) {
  if (id == EncodingId::Replacement || id == EncodingId::Utf16be || id == EncodingId::Utf16le) return EncodingId::Utf8;
  return id;
}

struct TextDecoder::Impl {
  std::unique_ptr<detail::Decoder> decoder;
  detail::Sink sink;
};

static std::unique_ptr<TextDecoder::Impl> makeImpl(EncodingId e, TextDecoder::ErrorMode mode, bool ignoreBOM) {
  auto impl = std::make_unique<TextDecoder::Impl>();
  impl->decoder = detail::makeDecoder(e);
  impl->sink.fatal = mode == TextDecoder::ErrorMode::Fatal;
  // TextDecoder "serialize I/O queue": a leading U+FEFF is dropped for UTF-8 and UTF-16 unless ignoreBOM.
  impl->sink.stripBom = !ignoreBOM && (e == EncodingId::Utf8 || e == EncodingId::Utf16le || e == EncodingId::Utf16be);
  return impl;
}

TextDecoder::TextDecoder(EncodingId encoding, ErrorMode mode, bool ignoreBOM)
    : encoding_(encoding), mode_(mode), ignoreBOM_(ignoreBOM), impl_(makeImpl(encoding, mode, ignoreBOM)) {}
TextDecoder::~TextDecoder() = default;

void TextDecoder::reset() { impl_ = makeImpl(encoding_, mode_, ignoreBOM_); }

bool TextDecoder::decode(ByteSpan input, StringBuilder& out, bool stream) {
  impl_->sink.out = &out;
  impl_->decoder->feed(input, impl_->sink);
  if (!stream && !impl_->sink.failed) impl_->decoder->finish(impl_->sink);
  bool ok = !impl_->sink.failed;
  // A fatal error or the final chunk ends the stream: the next decode() starts afresh.
  if (!stream || !ok) reset();
  return ok;
}

String decode(ByteSpan bytes, EncodingId fallback) {
  size_t bomLen = 0;
  EncodingId enc = fallback;
  if (auto sniffed = sniffBOM(bytes, &bomLen)) {
    enc = *sniffed;
    bytes = bytes.subspan(bomLen);
  }
  TextDecoder d(enc, TextDecoder::ErrorMode::Replacement, true);
  return d.decode(bytes);
}

String utf8Decode(ByteSpan bytes) {
  if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) bytes = bytes.subspan(3);
  return String::fromUtf8(asStringView(bytes));
}

std::optional<String> utf8DecodeOrFail(ByteSpan bytes) {
  TextDecoder d(EncodingId::Utf8, TextDecoder::ErrorMode::Fatal, true);  // "without BOM": nothing is stripped
  StringBuilder b;
  if (!d.decode(bytes, b, false)) return std::nullopt;
  return b.releaseString();
}

std::string utf8Encode(StringView s) { return utf16ToUtf8(s); }

Bytes encodeLegacy(StringView s, EncodingId encoding, bool htmlErrorMode) {
  return detail::encodeText(s, encoding, htmlErrorMode);
}

}  // namespace web::encoding
