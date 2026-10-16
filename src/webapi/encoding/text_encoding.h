// Encoding Standard §7 API objects: TextEncoder and TextDecoder. The stream variants (TextEncoderStream,
// TextDecoderStream) live in streams/text_streams.h. Owner after wave 0: webapi-url-encoding-file.
// Wave 0: real over encoding::TextDecoder / utf8Encode.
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
  // bufferMode "inPlace" (js.md §5): `destination` is the caller's Uint8Array storage for the call.
  TextEncoderEncodeIntoResult encodeInto(const String& source, std::span<uint8_t> destination) const;
};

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
  // Encoding §7.2: RangeError for an unknown label or "replacement".
  static RefPtr<TextDecoder> create(dom::ExecutionContext&, const String& label, const TextDecoderOptions&,
                                    ExceptionState&);
  ~TextDecoder() override;
  String encoding() const;  // lowercase canonical name ("utf-8", "windows-1252")
  bool fatal() const { return fatal_; }
  bool ignoreBOM() const { return ignoreBOM_; }
  // `input` is the AllowSharedBufferSource bytes (copied by the binding); TypeError on a fatal error.
  String decode(ByteSpan input, const TextDecodeOptions&, ExceptionState&);

 private:
  TextDecoder(encoding::EncodingId, bool fatal, bool ignoreBOM);
  encoding::EncodingId encoding_;
  bool fatal_, ignoreBOM_;
  bool doNotFlush_ = false;
  std::unique_ptr<encoding::TextDecoder> decoder_;
};

}  // namespace web::webapi
