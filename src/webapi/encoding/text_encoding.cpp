// Encoding Standard §7. Wave-0 stubs (w0-webapi-browser): UTF-8 through encoding::utf8Encode / the module's
// decoder, without encodeInto or streaming. Owner: webapi-url-encoding-file.
#include "webapi/encoding/text_encoding.h"

namespace web::webapi {

RefPtr<TextEncoder> TextEncoder::create(dom::ExecutionContext&, ExceptionState&) { return makeRef<TextEncoder>(); }
Bytes TextEncoder::encode(const String& input) const {
  std::string utf8 = encoding::utf8Encode(input.view());
  return Bytes(utf8.begin(), utf8.end());
}
TextEncoderEncodeIntoResult TextEncoder::encodeInto(const String&, std::span<uint8_t>) const { return {}; }

TextDecoder::TextDecoder(encoding::EncodingId id, bool fatal, bool ignoreBOM)
    : encoding_(id), fatal_(fatal), ignoreBOM_(ignoreBOM) {}
TextDecoder::~TextDecoder() = default;
RefPtr<TextDecoder> TextDecoder::create(dom::ExecutionContext&, const String& label, const TextDecoderOptions& options,
                                        ExceptionState& es) {
  std::optional<encoding::EncodingId> id = encoding::encodingForLabel(label.view());
  if (!id) {
    es.throwRangeError(String("The encoding label provided is invalid."));
    return nullptr;
  }
  return adoptRef(new TextDecoder(*id, options.fatal, options.ignoreBOM));
}
String TextDecoder::encoding() const { return String(encoding::encodingName(encoding_)).toLowerASCII(); }
String TextDecoder::decode(ByteSpan input, const TextDecodeOptions&, ExceptionState&) {
  return encoding::TextDecoder(encoding_, encoding::TextDecoder::ErrorMode::Replacement, ignoreBOM_).decode(input);
}

}  // namespace web::webapi
