// Encoding Standard §7.4-§7.5. Wave-0 stubs (w0-webapi-browser); owner: webapi-streams.
#include "webapi/streams/text_streams.h"

namespace web::webapi {

namespace {
RefPtr<TransformStream> emptyTransform(dom::ExecutionContext& context, ExceptionState& es) {
  return TransformStream::create(context, js::ScriptValue(), QueuingStrategy(), QueuingStrategy(), es);
}
}  // namespace

RefPtr<TextEncoderStream> TextEncoderStream::create(dom::ExecutionContext& context, ExceptionState& es) {
  auto stream = makeRef<TextEncoderStream>();
  stream->transform_ = emptyTransform(context, es);
  return stream;
}

RefPtr<TextDecoderStream> TextDecoderStream::create(dom::ExecutionContext& context, const String& label,
                                                    const TextDecoderOptions& options, ExceptionState& es) {
  RefPtr<TextDecoder> decoder = TextDecoder::create(context, label, options, es);
  if (!decoder) return nullptr;
  auto stream = makeRef<TextDecoderStream>();
  stream->decoder_ = std::move(decoder);
  stream->transform_ = emptyTransform(context, es);
  return stream;
}

}  // namespace web::webapi
