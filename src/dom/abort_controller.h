// AbortController / AbortSignal (DOM §3.1-§3.2).
#pragma once

#include <functional>
#include <vector>

#include "dom/event_target.h"

namespace web::dom {

class ExecutionContext;

// The reason is an arbitrary JS value held in a JSValueSlot. When a signal is
// aborted from C++ without a JS value (AbortSignal.timeout, abort() with no
// argument), the slot stays empty and defaultReasonCode() names the
// DOMException the bindings materialize (AbortError or TimeoutError).
class AbortSignal final : public EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<AbortSignal> create(ExecutionContext& context);
  static RefPtr<AbortSignal> abort(ExecutionContext& context, JSValueSlot reason);
  static RefPtr<AbortSignal> timeout(ExecutionContext& context, double milliseconds);
  static RefPtr<AbortSignal> any(ExecutionContext& context, const std::vector<RefPtr<AbortSignal>>& signals);
  ~AbortSignal() override;
  bool aborted() const { return aborted_; }
  const JSValueSlot& reason() const { return reason_; }
  DOMExceptionCode defaultReasonCode() const { return defaultReasonCode_; }
  void throwIfAborted(ExceptionState& es) const;
  // "signal abort": sets the flag, runs algorithms, fires abort, then
  // propagates to dependent signals.
  void signalAbort(JSValueSlot reason, DOMExceptionCode defaultReason = DOMExceptionCode::AbortError);
  // Abort algorithms (used by fetch, addEventListener's signal option...).
  using Algorithm = std::function<void()>;
  size_t addAlgorithm(Algorithm algorithm);
  void removeAlgorithm(size_t handle);
  ExecutionContext& executionContext() const { return *context_; }
  bool mayHavePendingActivity() const override { return true; }
  // DOM §3.2 GC note: a signal with a pending timeout or with dependent
  // signals stays alive while something can still observe its abort (an
  // abort listener, an abort algorithm, or a dependent that itself can).
  bool hasPendingActivity() const override;
  void traceJS(JSTracer& tracer) const override;

 private:
  explicit AbortSignal(ExecutionContext& context) : context_(&context) {}
  ExecutionContext* context_;
  bool aborted_ = false;
  JSValueSlot reason_;
  DOMExceptionCode defaultReasonCode_ = DOMExceptionCode::AbortError;
  std::vector<std::pair<size_t, Algorithm>> algorithms_;
  size_t nextHandle_ = 1;
  // Both sets are weak (DOM §3.2): each side unlinks itself in its destructor.
  std::vector<AbortSignal*> sourceSignals_;     // non-dependent sources of a dependent signal
  std::vector<AbortSignal*> dependentSignals_;  // signals that follow this one
  bool dependent_ = false;
  bool timeoutPending_ = false;                 // AbortSignal.timeout() not yet fired
  void runAbortSteps();
  void unlinkSources();
};

class AbortController final : public RefCounted<AbortController>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<AbortController> create(ExecutionContext& context);
  AbortSignal& signal() const { return *signal_; }
  void abort(JSValueSlot reason) { signal_->signalAbort(std::move(reason)); }

 private:
  explicit AbortController(RefPtr<AbortSignal> signal) : signal_(std::move(signal)) {}
  // [SameObject] signal: the binding caches its wrapper, so no WrapperRef.
  RefPtr<AbortSignal> signal_;
};

}  // namespace web::dom
