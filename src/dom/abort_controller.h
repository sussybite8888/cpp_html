// AbortController / AbortSignal (DOM §3.1-§3.2).
#pragma once

#include <functional>
#include <vector>

#include "dom/event_target.h"

namespace web::dom {

class Document;

class AbortSignal final : public EventTarget {
 public:
  static RefPtr<AbortSignal> create(Document& document);
  static RefPtr<AbortSignal> abort(Document& document, void* reasonHandle);
  static RefPtr<AbortSignal> timeout(Document& document, double milliseconds);
  static RefPtr<AbortSignal> any(Document& document, const std::vector<RefPtr<AbortSignal>>& signals);
  bool aborted() const { return aborted_; }
  // The reason is an arbitrary JS value (opaque handle owned via traceJS).
  void* reasonHandle() const { return reason_; }
  void throwIfAborted(ExceptionState& es) const;
  // "signal abort": sets the flag, runs algorithms, fires abort, then
  // propagates to dependent signals.
  void signalAbort(void* reasonHandle);
  // Abort algorithms (used by fetch, addEventListener's signal option...).
  using Algorithm = std::function<void()>;
  size_t addAlgorithm(Algorithm algorithm);
  void removeAlgorithm(size_t handle);
  Document& document() const { return *document_; }
  bool hasPendingActivity() const override { return !aborted_ && (hasEventListeners(AtomicString("abort")) || !algorithms_.empty()); }
  void traceJS(JSTracer& tracer) const override;

 private:
  explicit AbortSignal(Document& document) : document_(&document) {}
  Document* document_;
  bool aborted_ = false;
  void* reason_ = nullptr;
  std::vector<std::pair<size_t, Algorithm>> algorithms_;
  size_t nextHandle_ = 1;
  std::vector<RefPtr<AbortSignal>> sourceSignals_;
  std::vector<AbortSignal*> dependentSignals_;
  bool dependent_ = false;
};

class AbortController final : public RefCounted<AbortController>, public ScriptWrappable {
 public:
  static RefPtr<AbortController> create(Document& document);
  AbortSignal& signal() const { return *signal_; }
  void abort(void* reasonHandle) { signal_->signalAbort(reasonHandle); }
  void traceJS(JSTracer& tracer) const override;

 private:
  explicit AbortController(RefPtr<AbortSignal> signal) : signal_(std::move(signal)) {}
  RefPtr<AbortSignal> signal_;
};

}  // namespace web::dom
