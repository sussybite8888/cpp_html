// Encoding Standard §7. Owner after wave 0: webapi-url-encoding-file.
#include "webapi/encoding/text_encoding.h"

#include <cstring>

#include "base/utf.h"

namespace web::webapi {

RefPtr<TextEncoder> TextEncoder::create(dom::ExecutionContext&, ExceptionState&) { return makeRef<TextEncoder>(); }

Bytes TextEncoder::encode(const String& input) const {
  std::string utf8 = encoding::utf8Encode(input.view());
  return Bytes(utf8.begin(), utf8.end());
}

// Encoding §7.1 encodeInto(): encode code points while they fit entirely; `read` counts UTF-16 units.
TextEncoderEncodeIntoResult TextEncoder::encodeInto(const String& source, std::span<uint8_t> destination) const {
  TextEncoderEncodeIntoResult result;
  StringView s = source.view();
  size_t i = 0;
  while (i < s.size()) {
    char32_t cp = s[i];
    size_t units = 1;
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
      units = 2;
    } else if (cp >= 0xD800 && cp <= 0xDFFF) {
      cp = 0xFFFD;  // USVString conversion of a lone surrogate
    }
    uint8_t buf[4];
    size_t n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (n == 1) {
      buf[0] = static_cast<uint8_t>(cp);
    } else if (n == 2) {
      buf[0] = static_cast<uint8_t>(0xC0 | (cp >> 6));
      buf[1] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    } else if (n == 3) {
      buf[0] = static_cast<uint8_t>(0xE0 | (cp >> 12));
      buf[1] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
      buf[2] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    } else {
      buf[0] = static_cast<uint8_t>(0xF0 | (cp >> 18));
      buf[1] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F));
      buf[2] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
      buf[3] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    }
    if (result.written + n > destination.size()) break;
    std::memcpy(destination.data() + result.written, buf, n);
    result.written += n;
    result.read += units;
    i += units;
  }
  return result;
}

TextDecoder::TextDecoder(encoding::EncodingId id, bool fatal, bool ignoreBOM)
    : encoding_(id), fatal_(fatal), ignoreBOM_(ignoreBOM) {}
TextDecoder::~TextDecoder() = default;

// Encoding §7.2 constructor steps 1-2: get an encoding from the label; failure or "replacement" is a RangeError.
RefPtr<TextDecoder> TextDecoder::create(dom::ExecutionContext&, const String& label, const TextDecoderOptions& options,
                                        ExceptionState& es) {
  std::optional<encoding::EncodingId> id = encoding::encodingForLabel(label.view());
  if (!id || String(encoding::encodingName(*id)).equalsIgnoringASCIICase(u"replacement")) {
    es.throwRangeError(String("Failed to construct 'TextDecoder': The encoding label provided ('") + label +
                       "') is invalid.");
    return nullptr;
  }
  return adoptRef(new TextDecoder(*id, options.fatal, options.ignoreBOM));
}

String TextDecoder::encoding() const { return String(encoding::encodingName(encoding_)).toLowerASCII(); }

// Encoding §7.2 decode(): a new decoder unless the previous call was streaming ("do not flush").
String TextDecoder::decode(ByteSpan input, const TextDecodeOptions& options, ExceptionState& es) {
  if (!doNotFlush_ || !decoder_)
    decoder_ = std::make_unique<encoding::TextDecoder>(
        encoding_, fatal_ ? encoding::TextDecoder::ErrorMode::Fatal : encoding::TextDecoder::ErrorMode::Replacement,
        ignoreBOM_);
  doNotFlush_ = options.stream;
  StringBuilder out;
  if (!decoder_->decode(input, out, options.stream)) {
    decoder_.reset();
    doNotFlush_ = false;
    es.throwTypeError("Failed to execute 'decode' on 'TextDecoder': The encoded data was not valid.");
    return String();
  }
  return out.releaseString();
}

}  // namespace web::webapi
