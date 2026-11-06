// Encoding Standard §7 API objects: TextEncoder and TextDecoder. The stream variants (TextEncoderStream,
// TextDecoderStream) live in streams/text_streams.h (webapi-streams). Owner: webapi-url-encoding-file.
#pragma once

#include <memory>

#include "encoding/encoding.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

struct TextEncoderEncodeIntoResult {
  uint64_t read = 0;     // UTF-16 code units consumed
  uint64_t written = 0;  // bytes written
};

class TextEncoder final : public RefCounted<TextEncoder>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TextEncoder> create(dom::ExecutionContext&, ExceptionState&);
  String encoding() const { return "utf-8"; }
  Bytes encode(const String& input) const;  // Uint8Array; USVString input (lone surrogates -> U+FFFD)
  // §7.1 encodeInto(): UTF-8 encodes `source` into `destination` until the next code point would not fit.
  TextEncoderEncodeIntoResult encodeInto(const String& source, std::span<uint8_t> destination) const;
};

// Manifest impl of TextEncoder.encodeInto (bufferMode "inPlace": `view` is js::ArrayBufferViewRef, whose `bytes` is
// the caller's Uint8Array storage for the call; duck-typed so this header needs no QuickJS types).
template <class View>
TextEncoderEncodeIntoResult textEncoderEncodeInto(TextEncoder& encoder, const String& source, View&& view) {
  return encoder.encodeInto(source, std::span<uint8_t>(view.bytes));
}

struct TextDecoderOptions {
  bool fatal = false;
  bool ignoreBOM = false;
};
struct TextDecodeOptions {
  bool stream = false;
};

class TextDecoder final : public RefCounted<TextDecoder>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // §7.2: RangeError for an unknown label or "replacement".
  static RefPtr<TextDecoder> create(dom::ExecutionContext&, const String& label, const TextDecoderOptions&,
                                    ExceptionState&);
  ~TextDecoder() override;
  String encoding() const;  // lowercase canonical name ("utf-8", "windows-1252")
  bool fatal() const { return fatal_; }
  bool ignoreBOM() const { return ignoreBOM_; }
  // `input` is the AllowSharedBufferSource bytes (copied by the binding); absent = empty. TypeError on a fatal
  // error. With `stream` the incomplete tail is kept for the next call; a call without it flushes.
  String decode(const std::optional<Bytes>& input, const TextDecodeOptions&, ExceptionState&);

 private:
  TextDecoder(encoding::EncodingId, bool fatal, bool ignoreBOM);
  encoding::EncodingId encoding_;
  bool fatal_, ignoreBOM_;
  std::unique_ptr<encoding::TextDecoder> decoder_;
};

}  // namespace web::webapi
