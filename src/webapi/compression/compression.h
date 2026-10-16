// Compression Standard: CompressionStream / DecompressionStream for "gzip", "deflate" and "deflate-raw" over
// codec's inflate/deflate. Owner after wave 0: webapi-streams. Wave 0: format validation is real, the transform
// pair is created empty.
#pragma once

#include "webapi/streams/streams.h"

namespace web::webapi {

enum class CompressionFormat : uint8_t { Gzip, Deflate, DeflateRaw };
// TypeError for anything else (Compression §5 step 1).
std::optional<CompressionFormat> parseCompressionFormat(const String& format);

class CompressionStream final : public RefCounted<CompressionStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<CompressionStream> create(dom::ExecutionContext&, const String& format, ExceptionState&);
  ReadableStream* readable() const { return transform_->readable(); }
  WritableStream* writable() const { return transform_->writable(); }
  CompressionFormat format() const { return format_; }

 private:
  CompressionFormat format_ = CompressionFormat::Gzip;
  RefPtr<TransformStream> transform_;
};

class DecompressionStream final : public RefCounted<DecompressionStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DecompressionStream> create(dom::ExecutionContext&, const String& format, ExceptionState&);
  ReadableStream* readable() const { return transform_->readable(); }
  WritableStream* writable() const { return transform_->writable(); }
  CompressionFormat format() const { return format_; }

 private:
  CompressionFormat format_ = CompressionFormat::Gzip;
  RefPtr<TransformStream> transform_;
};

}  // namespace web::webapi
