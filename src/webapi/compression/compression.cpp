// Compression Standard. Wave-0 stubs (w0-webapi-browser); owner: webapi-streams.
#include "webapi/compression/compression.h"

namespace web::webapi {

std::optional<CompressionFormat> parseCompressionFormat(const String& format) {
  if (format == "gzip") return CompressionFormat::Gzip;
  if (format == "deflate") return CompressionFormat::Deflate;
  if (format == "deflate-raw") return CompressionFormat::DeflateRaw;
  return std::nullopt;
}

namespace {
void createStream(dom::ExecutionContext& context, const String& format, ExceptionState& es, const char* name,
                       CompressionFormat& outFormat, RefPtr<TransformStream>& outTransform) {
  std::optional<CompressionFormat> parsed = parseCompressionFormat(format);
  if (!parsed) {
    es.throwTypeError(String("Failed to construct '") + name + "': Unsupported compression format: '" + format + "'");
    return;
  }
  outFormat = *parsed;
  outTransform = TransformStream::create(context, js::ScriptValue(), QueuingStrategy(), QueuingStrategy(), es);
}
}  // namespace

RefPtr<CompressionStream> CompressionStream::create(dom::ExecutionContext& context, const String& format,
                                                    ExceptionState& es) {
  auto stream = makeRef<CompressionStream>();
  createStream(context, format, es, "CompressionStream", stream->format_, stream->transform_);
  return es.hadException() ? nullptr : stream;
}

RefPtr<DecompressionStream> DecompressionStream::create(dom::ExecutionContext& context, const String& format,
                                                        ExceptionState& es) {
  auto stream = makeRef<DecompressionStream>();
  createStream(context, format, es, "DecompressionStream", stream->format_, stream->transform_);
  return es.hadException() ? nullptr : stream;
}

}  // namespace web::webapi
