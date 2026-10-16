// Encoding skeleton: labels, BOM sniffing, UTF-8 and single-byte decoders are
// real; UTF-16LE/BE, the multi-byte legacy decoders (Big5, EUC-JP, ISO-2022-JP,
// Shift_JIS, EUC-KR, GBK, gb18030) and legacy encoders are the encoding
// package. Unimplemented decoders fall back to windows-1252 so text remains
// visible.
#include "encoding/encoding.h"

#include <cstring>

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

#include "generated/encoding/single_byte_indexes.inc"

const uint16_t* singleByteIndex(EncodingId id) {
  switch (id) {
#define SINGLE_BYTE_INDEX(ident, table) \
  case EncodingId::ident: return table;
#include "generated/encoding/single_byte_indexes.inc"
#undef SINGLE_BYTE_INDEX
    default: return nullptr;
  }
}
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

bool isSingleByte(EncodingId id) { return singleByteIndex(id) != nullptr; }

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
  Bytes pending;      // incomplete trailing sequence
  bool bomSeen = false;
  bool failed = false;
  bool first = true;
};

TextDecoder::TextDecoder(EncodingId encoding, ErrorMode mode, bool ignoreBOM)
    : encoding_(encoding), mode_(mode), ignoreBOM_(ignoreBOM), impl_(std::make_unique<Impl>()) {}
TextDecoder::~TextDecoder() = default;

void TextDecoder::reset() { impl_ = std::make_unique<Impl>(); }

bool TextDecoder::decode(ByteSpan input, StringBuilder& out, bool stream) {
  if (impl_->failed) return false;
  Bytes buffer;
  ByteSpan data = input;
  if (!impl_->pending.empty()) {
    buffer = impl_->pending;
    buffer.insert(buffer.end(), input.begin(), input.end());
    impl_->pending.clear();
    data = buffer;
  }
  // BOM handling (Encoding §7.1 "decode" + TextDecoder ignoreBOM).
  if (impl_->first && !ignoreBOM_) {
    if (data.size() < 3 && stream && (data.empty() || data[0] == 0xEF || data[0] == 0xFE || data[0] == 0xFF)) {
      // Not enough bytes to decide; wait for more.
      bool mayBeBom = true;
      static const uint8_t utf8Bom[3] = {0xEF, 0xBB, 0xBF};
      for (size_t i = 0; i < data.size(); ++i)
        if (data[i] != utf8Bom[i] && !(i == 0 && (data[i] == 0xFE || data[i] == 0xFF)) && !(i == 1 && (data[i] == 0xFF || data[i] == 0xFE)))
          mayBeBom = false;
      if (mayBeBom) {
        impl_->pending.assign(data.begin(), data.end());
        return true;
      }
    }
    size_t bomLen = 0;
    if (auto e = sniffBOM(data, &bomLen); e && *e == encoding_) data = data.subspan(bomLen);
  }
  impl_->first = false;

  if (encoding_ == EncodingId::Utf8) {
    size_t i = 0;
    while (i < data.size()) {
      size_t start = i;
      // Determine if an incomplete sequence ends the buffer.
      uint8_t b = data[i];
      int need = b < 0x80 ? 0 : (b >= 0xC2 && b <= 0xDF) ? 1 : (b >= 0xE0 && b <= 0xEF) ? 2 : (b >= 0xF0 && b <= 0xF4) ? 3 : 0;
      if (need && i + need >= data.size() + 0 && i + 1 + need > data.size() && stream) {
        // Check the available continuation bytes are plausible before buffering.
        bool plausible = true;
        for (size_t k = i + 1; k < data.size(); ++k)
          if ((data[k] & 0xC0) != 0x80) plausible = false;
        if (plausible) {
          impl_->pending.assign(data.begin() + static_cast<long>(i), data.end());
          return true;
        }
      }
      uint32_t cp = decodeUtf8(asStringView(data), i);
      if (cp == kReplacementCharacter && !(i - start == 3 && data[start] == 0xEF && data[start + 1] == 0xBF && data[start + 2] == 0xBD)) {
        if (mode_ == ErrorMode::Fatal) {
          impl_->failed = true;
          return false;
        }
      }
      out.appendCodePoint(cp);
    }
    return true;
  }

  const uint16_t* index = singleByteIndex(encoding_);
  if (!index) index = singleByteIndex(EncodingId::Windows1252);  // multi-byte decoders: encoding package
  for (uint8_t b : data) {
    if (b < 0x80) {
      out.append(static_cast<char16_t>(b));
      continue;
    }
    uint16_t cp = index[b - 0x80];
    if (cp == 0xFFFD && mode_ == ErrorMode::Fatal) {
      impl_->failed = true;
      return false;
    }
    out.append(static_cast<char16_t>(cp));
  }
  return true;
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
  TextDecoder d(EncodingId::Utf8, TextDecoder::ErrorMode::Fatal, false);
  StringBuilder b;
  if (!d.decode(bytes, b, false)) return std::nullopt;
  return b.releaseString();
}

std::string utf8Encode(StringView s) { return utf16ToUtf8(s); }

Bytes encodeLegacy(StringView s, EncodingId encoding, bool htmlErrorMode) {
  if (encoding == EncodingId::Utf8 || !isSingleByte(encoding)) {
    std::string u = utf16ToUtf8(s);
    return Bytes(u.begin(), u.end());
  }
  const uint16_t* index = singleByteIndex(encoding);
  Bytes out;
  for (size_t i = 0; i < s.size();) {
    uint32_t cp = decodeUtf16(s, i);
    if (cp < 0x80) {
      out.push_back(static_cast<uint8_t>(cp));
      continue;
    }
    bool found = false;
    for (int k = 0; k < 128; ++k)
      if (index[k] == cp) {
        out.push_back(static_cast<uint8_t>(0x80 + k));
        found = true;
        break;
      }
    if (!found) {
      if (htmlErrorMode) {
        std::string ref = "&#" + std::to_string(cp) + ";";
        out.insert(out.end(), ref.begin(), ref.end());
      } else {
        out.push_back('?');
      }
    }
  }
  return out;
}

}  // namespace web::encoding
