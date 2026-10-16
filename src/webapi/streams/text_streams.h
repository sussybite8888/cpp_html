// Encoding Standard §7.4-§7.5: TextEncoderStream and TextDecoderStream (manifest entries in streams.json).
// Owner after wave 0: webapi-streams. Wave 0: the transform pairs are created empty.
#pragma once

#include "webapi/encoding/text_encoding.h"
#include "webapi/streams/streams.h"

namespace web::webapi {

class TextEncoderStream final : public RefCounted<TextEncoderStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TextEncoderStream> create(dom::ExecutionContext&, ExceptionState&);
  String encoding() const { return "utf-8"; }
  ReadableStream* readable() const { return transform_->readable(); }
  WritableStream* writable() const { return transform_->writable(); }

 private:
  RefPtr<TransformStream> transform_;
};

class TextDecoderStream final : public RefCounted<TextDecoderStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TextDecoderStream> create(dom::ExecutionContext&, const String& label, const TextDecoderOptions&,
                                          ExceptionState&);
  String encoding() const { return decoder_->encoding(); }
  bool fatal() const { return decoder_->fatal(); }
  bool ignoreBOM() const { return decoder_->ignoreBOM(); }
  ReadableStream* readable() const { return transform_->readable(); }
  WritableStream* writable() const { return transform_->writable(); }

 private:
  RefPtr<TextDecoder> decoder_;
  RefPtr<TransformStream> transform_;
};

}  // namespace web::webapi
