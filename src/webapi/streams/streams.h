// Streams Standard: ReadableStream (default and byte sources, default/BYOB readers, tee, pipeTo/pipeThrough,
// async iteration, from), WritableStream, TransformStream and the queuing strategies; plus the native producer
// and consumer interfaces of docs/design/webapi.md §1.1 (UnderlyingSource, UnderlyingSink) that fetch bodies and
// Blob.stream() implement. Owner after wave 0: webapi-streams.
//
// Wave 0: the classes and their members are declared; the stubs keep every stream empty (reads resolve done,
// writes and pipes resolve immediately).
#pragma once

#include "js/async_iterator.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

class ReadableStreamDefaultReader;
class ReadableStreamBYOBReader;
class WritableStreamDefaultWriter;
class WritableStreamDefaultController;

// Default or byte controller as seen by native sources (Streams §4.6 / §4.7).
class ReadableStreamController {
 public:
  virtual ~ReadableStreamController() = default;
  virtual void enqueue(const js::ScriptValue& chunk) = 0;
  virtual void enqueueBytes(Bytes bytes) = 0;  // byte sources (and Uint8Array chunks of default sources)
  virtual void close() = 0;
  virtual void error(const js::ScriptValue& reason) = 0;
  virtual std::optional<double> desiredSize() const = 0;
};

// webapi.md §1.1: a C++ producer for a ReadableStream (fetch bodies, Blob.stream(), TextDecoderStream output).
class UnderlyingSource : public RefCounted<UnderlyingSource> {
 public:
  ~UnderlyingSource() override = default;
  virtual void start(ReadableStreamController&) {}
  virtual RefPtr<Promise> pull(ReadableStreamController&) = 0;
  virtual RefPtr<Promise> cancel(const JSValueSlot& reason) = 0;
  virtual bool isByteSource() const { return false; }
};

// webapi.md §1.1: a C++ consumer for a WritableStream (CompressionStream input, TextEncoderStream).
class UnderlyingSink : public RefCounted<UnderlyingSink> {
 public:
  ~UnderlyingSink() override = default;
  virtual void start(WritableStreamDefaultController&) {}
  virtual RefPtr<Promise> write(const js::ScriptValue& chunk, WritableStreamDefaultController&) = 0;
  virtual RefPtr<Promise> close() = 0;
  virtual RefPtr<Promise> abort(const JSValueSlot& reason) = 0;
};

struct QueuingStrategy {
  std::optional<double> highWaterMark;
  js::ScriptValue size;  // a JS size function, or empty
};
struct StreamPipeOptions {
  bool preventClose = false, preventAbort = false, preventCancel = false;
  RefPtr<dom::AbortSignal> signal;
};
struct ReadableStreamGetReaderOptions {
  bool byob = false;  // mode: "byob"
};
struct ReadableStreamIteratorOptions {
  bool preventCancel = false;
};

class ReadableStreamDefaultController final : public RefCounted<ReadableStreamDefaultController>,
                                              public ScriptWrappable,
                                              public ReadableStreamController {
  DEFINE_WRAPPERTYPEINFO();

 public:
  void enqueue(const js::ScriptValue&) override {}
  void enqueueBytes(Bytes) override {}
  void close() override {}
  void error(const js::ScriptValue&) override {}
  std::optional<double> desiredSize() const override { return 0; }
};

class ReadableByteStreamController final : public RefCounted<ReadableByteStreamController>,
                                           public ScriptWrappable,
                                           public ReadableStreamController {
  DEFINE_WRAPPERTYPEINFO();

 public:
  void enqueue(const js::ScriptValue&) override {}
  void enqueueBytes(Bytes) override {}
  void close() override {}
  void error(const js::ScriptValue&) override {}
  std::optional<double> desiredSize() const override { return 0; }
  ScriptWrappable* byobRequest() const { return nullptr; }
};

class ReadableStream final : public RefCounted<ReadableStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // JS-defined source (`underlyingSource` object) with a strategy.
  static RefPtr<ReadableStream> create(dom::ExecutionContext&, const js::ScriptValue& underlyingSource,
                                       const QueuingStrategy&, ExceptionState&);
  // Native source (webapi.md §1.1).
  static RefPtr<ReadableStream> create(dom::ExecutionContext&, RefPtr<UnderlyingSource> source,
                                       double highWaterMark = 1);
  static RefPtr<ReadableStream> from(dom::ExecutionContext&, const js::ScriptValue& asyncIterable, ExceptionState&);
  ~ReadableStream() override;

  bool locked() const { return locked_; }
  RefPtr<Promise> cancel(const js::ScriptValue& reason);
  using Reader = std::variant<RefPtr<ReadableStreamDefaultReader>, RefPtr<ReadableStreamBYOBReader>>;
  Reader getReader(const ReadableStreamGetReaderOptions&, ExceptionState&);
  RefPtr<ReadableStream> pipeThrough(const js::ScriptValue& transform, const StreamPipeOptions&, ExceptionState&);
  RefPtr<Promise> pipeTo(WritableStream& destination, const StreamPipeOptions&);
  std::vector<RefPtr<ReadableStream>> tee(ExceptionState&);
  RefPtr<js::AsyncIteratorSource> createAsyncIterator(const ReadableStreamIteratorOptions&);

  // Native consumers (fetch, Response.text()): reads every chunk and resolves with the bytes.
  RefPtr<Promise> readAllBytes();
  void setLocked(bool locked) { locked_ = locked; }

 private:
  explicit ReadableStream(dom::ExecutionContext& context) : context_(&context) {}
  dom::ExecutionContext* context_;
  RefPtr<UnderlyingSource> nativeSource_;
  bool locked_ = false;
};

class ReadableStreamDefaultReader final : public RefCounted<ReadableStreamDefaultReader>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ReadableStreamDefaultReader> create(dom::ExecutionContext&, ReadableStream&, ExceptionState&);
  RefPtr<Promise> read();  // resolves with {value, done}
  void releaseLock();
  RefPtr<Promise> closed();  // [SameObject]
  RefPtr<Promise> cancel(const js::ScriptValue& reason);

 private:
  RefPtr<ReadableStream> stream_;
  RefPtr<Promise> closed_;
};

class ReadableStreamBYOBReader final : public RefCounted<ReadableStreamBYOBReader>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ReadableStreamBYOBReader> create(dom::ExecutionContext&, ReadableStream&, ExceptionState&);
  // `view` is transferred (bufferMode "transfer", js.md §5).
  RefPtr<Promise> read(const js::ScriptValue& view, ExceptionState&);
  void releaseLock();
  RefPtr<Promise> closed();
  RefPtr<Promise> cancel(const js::ScriptValue& reason);

 private:
  RefPtr<ReadableStream> stream_;
  RefPtr<Promise> closed_;
};

class WritableStreamDefaultController final : public RefCounted<WritableStreamDefaultController>,
                                              public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  dom::AbortSignal* signal() const { return nullptr; }
  void error(const js::ScriptValue&) {}
};

class WritableStream final : public RefCounted<WritableStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<WritableStream> create(dom::ExecutionContext&, const js::ScriptValue& underlyingSink,
                                       const QueuingStrategy&, ExceptionState&);
  static RefPtr<WritableStream> create(dom::ExecutionContext&, RefPtr<UnderlyingSink> sink, double highWaterMark = 1);
  bool locked() const { return locked_; }
  RefPtr<Promise> abort(const js::ScriptValue& reason);
  RefPtr<Promise> close();
  RefPtr<WritableStreamDefaultWriter> getWriter(ExceptionState&);
  void setLocked(bool locked) { locked_ = locked; }

 private:
  explicit WritableStream(dom::ExecutionContext& context) : context_(&context) {}
  dom::ExecutionContext* context_;
  RefPtr<UnderlyingSink> nativeSink_;
  bool locked_ = false;
};

class WritableStreamDefaultWriter final : public RefCounted<WritableStreamDefaultWriter>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<WritableStreamDefaultWriter> create(dom::ExecutionContext&, WritableStream&, ExceptionState&);
  RefPtr<Promise> closed();
  std::optional<double> desiredSize() const { return 1; }
  RefPtr<Promise> ready();
  RefPtr<Promise> abort(const js::ScriptValue& reason);
  RefPtr<Promise> close();
  void releaseLock();
  RefPtr<Promise> write(const js::ScriptValue& chunk);

 private:
  RefPtr<WritableStream> stream_;
};

class TransformStreamDefaultController final : public RefCounted<TransformStreamDefaultController>,
                                               public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  std::optional<double> desiredSize() const { return 0; }
  void enqueue(const js::ScriptValue&, ExceptionState&) {}
  void error(const js::ScriptValue&) {}
  void terminate() {}
};

class TransformStream final : public RefCounted<TransformStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<TransformStream> create(dom::ExecutionContext&, const js::ScriptValue& transformer,
                                        const QueuingStrategy& writableStrategy,
                                        const QueuingStrategy& readableStrategy, ExceptionState&);
  // Native transform: a source/sink pair wired by the caller (TextDecoderStream, CompressionStream).
  static RefPtr<TransformStream> create(RefPtr<ReadableStream> readable, RefPtr<WritableStream> writable);
  ReadableStream* readable() const { return readable_.get(); }
  WritableStream* writable() const { return writable_.get(); }

 private:
  RefPtr<ReadableStream> readable_;
  RefPtr<WritableStream> writable_;
};

class ByteLengthQueuingStrategy final : public RefCounted<ByteLengthQueuingStrategy>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ByteLengthQueuingStrategy> create(dom::ExecutionContext&, double highWaterMark, ExceptionState&);
  double highWaterMark() const { return highWaterMark_; }

 private:
  double highWaterMark_ = 0;
};

class CountQueuingStrategy final : public RefCounted<CountQueuingStrategy>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<CountQueuingStrategy> create(dom::ExecutionContext&, double highWaterMark, ExceptionState&);
  double highWaterMark() const { return highWaterMark_; }

 private:
  double highWaterMark_ = 0;
};

}  // namespace web::webapi
