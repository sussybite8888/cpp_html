// Streams Standard. Wave-0 stubs (w0-webapi-browser); owner: webapi-streams.
#include "webapi/streams/streams.h"

namespace web::webapi {

namespace {
RefPtr<Promise> resolvedUndefined() { return Promise::resolved(PromiseValue()); }
}  // namespace

RefPtr<ReadableStream> ReadableStream::create(dom::ExecutionContext& context, const js::ScriptValue&,
                                              const QueuingStrategy&, ExceptionState&) {
  return adoptRef(new ReadableStream(context));
}
RefPtr<ReadableStream> ReadableStream::create(dom::ExecutionContext& context, RefPtr<UnderlyingSource> source, double) {
  RefPtr<ReadableStream> stream = adoptRef(new ReadableStream(context));
  stream->nativeSource_ = std::move(source);
  return stream;
}
RefPtr<ReadableStream> ReadableStream::from(dom::ExecutionContext& context, const js::ScriptValue&, ExceptionState&) {
  return adoptRef(new ReadableStream(context));
}
ReadableStream::~ReadableStream() = default;
RefPtr<Promise> ReadableStream::cancel(const js::ScriptValue&) { return resolvedUndefined(); }
ReadableStream::Reader ReadableStream::getReader(const ReadableStreamGetReaderOptions& options, ExceptionState& es) {
  if (options.byob) return ReadableStreamBYOBReader::create(*context_, *this, es);
  return ReadableStreamDefaultReader::create(*context_, *this, es);
}
RefPtr<ReadableStream> ReadableStream::pipeThrough(const js::ScriptValue&, const StreamPipeOptions&, ExceptionState&) {
  return adoptRef(new ReadableStream(*context_));
}
RefPtr<Promise> ReadableStream::pipeTo(WritableStream&, const StreamPipeOptions&) { return resolvedUndefined(); }
std::vector<RefPtr<ReadableStream>> ReadableStream::tee(ExceptionState&) {
  return {adoptRef(new ReadableStream(*context_)), adoptRef(new ReadableStream(*context_))};
}
RefPtr<js::AsyncIteratorSource> ReadableStream::createAsyncIterator(const ReadableStreamIteratorOptions&) {
  return nullptr;
}
RefPtr<Promise> ReadableStream::readAllBytes() { return Promise::resolved(PromiseValue(Bytes())); }

// A reader locks its stream (Streams §4.3.3 "set up ReadableStreamDefaultReader": TypeError when locked).
RefPtr<ReadableStreamDefaultReader> ReadableStreamDefaultReader::create(dom::ExecutionContext&, ReadableStream& stream,
                                                                        ExceptionState& es) {
  if (stream.locked()) {
    es.throwTypeError("ReadableStreamDefaultReader constructor can only accept readable streams that are not yet locked to a reader");
    return nullptr;
  }
  auto reader = makeRef<ReadableStreamDefaultReader>();
  reader->stream_ = &stream;
  stream.setLocked(true);
  return reader;
}
RefPtr<Promise> ReadableStreamDefaultReader::read() { return resolvedUndefined(); }
void ReadableStreamDefaultReader::releaseLock() {
  if (stream_) stream_->setLocked(false);
  stream_ = nullptr;
}
RefPtr<Promise> ReadableStreamDefaultReader::closed() {
  if (!closed_) closed_ = resolvedUndefined();
  return closed_;
}
RefPtr<Promise> ReadableStreamDefaultReader::cancel(const js::ScriptValue&) { return resolvedUndefined(); }

RefPtr<ReadableStreamBYOBReader> ReadableStreamBYOBReader::create(dom::ExecutionContext&, ReadableStream& stream,
                                                                  ExceptionState& es) {
  if (stream.locked()) {
    es.throwTypeError("ReadableStreamBYOBReader constructor can only accept readable streams that are not yet locked to a reader");
    return nullptr;
  }
  auto reader = makeRef<ReadableStreamBYOBReader>();
  reader->stream_ = &stream;
  stream.setLocked(true);
  return reader;
}
RefPtr<Promise> ReadableStreamBYOBReader::read(const js::ScriptValue&, ExceptionState&) { return resolvedUndefined(); }
void ReadableStreamBYOBReader::releaseLock() {
  if (stream_) stream_->setLocked(false);
  stream_ = nullptr;
}
RefPtr<Promise> ReadableStreamBYOBReader::closed() {
  if (!closed_) closed_ = resolvedUndefined();
  return closed_;
}
RefPtr<Promise> ReadableStreamBYOBReader::cancel(const js::ScriptValue&) { return resolvedUndefined(); }

RefPtr<WritableStream> WritableStream::create(dom::ExecutionContext& context, const js::ScriptValue&,
                                              const QueuingStrategy&, ExceptionState&) {
  return adoptRef(new WritableStream(context));
}
RefPtr<WritableStream> WritableStream::create(dom::ExecutionContext& context, RefPtr<UnderlyingSink> sink, double) {
  RefPtr<WritableStream> stream = adoptRef(new WritableStream(context));
  stream->nativeSink_ = std::move(sink);
  return stream;
}
RefPtr<Promise> WritableStream::abort(const js::ScriptValue&) { return resolvedUndefined(); }
RefPtr<Promise> WritableStream::close() { return resolvedUndefined(); }
RefPtr<WritableStreamDefaultWriter> WritableStream::getWriter(ExceptionState& es) {
  return WritableStreamDefaultWriter::create(*context_, *this, es);
}

RefPtr<WritableStreamDefaultWriter> WritableStreamDefaultWriter::create(dom::ExecutionContext&, WritableStream& stream,
                                                                        ExceptionState& es) {
  if (stream.locked()) {
    es.throwTypeError("Cannot create writer when WritableStream is locked");
    return nullptr;
  }
  // Streams §5.2.4 "acquire a writable stream default writer": the writer locks its stream.
  auto writer = makeRef<WritableStreamDefaultWriter>();
  writer->stream_ = &stream;
  stream.setLocked(true);
  return writer;
}
RefPtr<Promise> WritableStreamDefaultWriter::closed() { return resolvedUndefined(); }
RefPtr<Promise> WritableStreamDefaultWriter::ready() { return resolvedUndefined(); }
RefPtr<Promise> WritableStreamDefaultWriter::abort(const js::ScriptValue&) { return resolvedUndefined(); }
RefPtr<Promise> WritableStreamDefaultWriter::close() { return resolvedUndefined(); }
void WritableStreamDefaultWriter::releaseLock() {
  if (stream_) stream_->setLocked(false);
  stream_ = nullptr;
}
RefPtr<Promise> WritableStreamDefaultWriter::write(const js::ScriptValue&) { return resolvedUndefined(); }

RefPtr<TransformStream> TransformStream::create(dom::ExecutionContext& context, const js::ScriptValue&,
                                                const QueuingStrategy&, const QueuingStrategy&, ExceptionState& es) {
  return create(ReadableStream::create(context, js::ScriptValue(), QueuingStrategy(), es),
                WritableStream::create(context, js::ScriptValue(), QueuingStrategy(), es));
}
RefPtr<TransformStream> TransformStream::create(RefPtr<ReadableStream> readable, RefPtr<WritableStream> writable) {
  auto stream = makeRef<TransformStream>();
  stream->readable_ = std::move(readable);
  stream->writable_ = std::move(writable);
  return stream;
}

RefPtr<ByteLengthQueuingStrategy> ByteLengthQueuingStrategy::create(dom::ExecutionContext&, double highWaterMark,
                                                                    ExceptionState&) {
  auto s = makeRef<ByteLengthQueuingStrategy>();
  s->highWaterMark_ = highWaterMark;
  return s;
}
RefPtr<CountQueuingStrategy> CountQueuingStrategy::create(dom::ExecutionContext&, double highWaterMark,
                                                          ExceptionState&) {
  auto s = makeRef<CountQueuingStrategy>();
  s->highWaterMark_ = highWaterMark;
  return s;
}

}  // namespace web::webapi
