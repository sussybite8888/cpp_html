// Encoding Standard §7 API (TextEncoder, TextDecoder) over src/encoding. Owner: webapi-url-encoding-file.
#include "webapi/encoding/text_encoding.h"

namespace web::webapi {

RefPtr<TextEncoder> TextEncoder::create(dom::ExecutionContext&, ExceptionState&) { return makeRef<TextEncoder>(); }

// §7.1 encode(): "convert" the USVString (lone surrogates became U+FFFD) and UTF-8 encode.
Bytes TextEncoder::encode(const String& input) const {
  std::string utf8 = encoding::utf8Encode(input.view());
  return Bytes(utf8.begin(), utf8.end());
}

// §7.1 encodeInto() / "encode or fail"-free loop of the Encoding Standard "encode into": code point by code point;
// stops before one that does not fit, so `written` never splits a sequence and `read` counts UTF-16 code units
// (a surrogate pair counts 2).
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
      cp = 0xFFFD;  // lone surrogate
    }
    size_t need = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (result.written + need > destination.size()) break;
    uint8_t* out = destination.data() + result.written;
    if (need == 1) {
      out[0] = static_cast<uint8_t>(cp);
    } else if (need == 2) {
      out[0] = static_cast<uint8_t>(0xC0 | (cp >> 6));
      out[1] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    } else if (need == 3) {
      out[0] = static_cast<uint8_t>(0xE0 | (cp >> 12));
      out[1] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
      out[2] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    } else {
      out[0] = static_cast<uint8_t>(0xF0 | (cp >> 18));
      out[1] = static_cast<uint8_t>(0x80 | ((cp >> 12) & 0x3F));
      out[2] = static_cast<uint8_t>(0x80 | ((cp >> 6) & 0x3F));
      out[3] = static_cast<uint8_t>(0x80 | (cp & 0x3F));
    }
    result.written += need;
    result.read += units;
    i += units;
  }
  return result;
}

TextDecoder::TextDecoder(encoding::EncodingId id, bool fatal, bool ignoreBOM)
    : encoding_(id),
      fatal_(fatal),
      ignoreBOM_(ignoreBOM),
      decoder_(std::make_unique<encoding::TextDecoder>(
          id, fatal ? encoding::TextDecoder::ErrorMode::Fatal : encoding::TextDecoder::ErrorMode::Replacement, ignoreBOM)) {}
TextDecoder::~TextDecoder() = default;

// §7.2 constructor: "get an encoding" from the label; failure or "replacement" throws a RangeError.
RefPtr<TextDecoder> TextDecoder::create(dom::ExecutionContext&, const String& label, const TextDecoderOptions& options,
                                        ExceptionState& es) {
  std::optional<encoding::EncodingId> id = encoding::encodingForLabel(label.view());
  if (!id || *id == encoding::EncodingId::Replacement) {
    es.throwRangeError("Failed to construct 'TextDecoder': The encoding label provided ('" + label + "') is invalid.");
    return nullptr;
  }
  return adoptRef(new TextDecoder(*id, options.fatal, options.ignoreBOM));
}

String TextDecoder::encoding() const { return String(encoding::encodingName(encoding_)).toLowerASCII(); }

// §7.2 decode(): the shared decoder keeps its state across `stream: true` calls and starts afresh after a flushing
// call or a fatal error (encoding::TextDecoder resets itself in both cases).
String TextDecoder::decode(const std::optional<Bytes>& input, const TextDecodeOptions& options, ExceptionState& es) {
  StringBuilder out;
  if (!decoder_->decode(input ? ByteSpan(*input) : ByteSpan(), out, options.stream)) {
    es.throwTypeError("Failed to execute 'decode' on 'TextDecoder': The encoded data was not valid for encoding " + encoding());
    return String();
  }
  return out.releaseString();
}

}  // namespace web::webapi
