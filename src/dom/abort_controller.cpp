// AbortController and AbortSignal (DOM §3).
// Owner: dom-observers-traversal (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include "dom/abort_controller.h"

#include <algorithm>
#include <cmath>

#include "dom/execution_context.h"
#include "dom/timers.h"

namespace web::dom {

// --- AbortController / AbortSignal --------------------------------------------------------------------

RefPtr<AbortSignal> AbortSignal::create(ExecutionContext& context) { return adoptRef(new AbortSignal(context)); }

// DOM §3.2 AbortSignal.abort(reason): an already aborted signal. An empty
// slot is "undefined": the bindings materialize the AbortError DOMException.
RefPtr<AbortSignal> AbortSignal::abort(ExecutionContext& context, JSValueSlot reason) {
  auto s = create(context);
  s->aborted_ = true;
  s->reason_ = std::move(reason);
  return s;
}

// DOM §3.2 AbortSignal.timeout(milliseconds): aborts with a TimeoutError on
// the timer task source after the delay. The pending timer owns the signal
// until it fires or the context is destroyed (timers are cleared).
RefPtr<AbortSignal> AbortSignal::timeout(ExecutionContext& context, double milliseconds) {
  auto s = create(context);
  int ms = 0;
  if (!std::isnan(milliseconds) && milliseconds > 0) ms = milliseconds >= 2147483647.0 ? 2147483647 : static_cast<int>(milliseconds);
  s->timeoutPending_ = true;
  context.timers().setTimeout(NativeTimerHandler::create([s] {
                                s->timeoutPending_ = false;
                                s->signalAbort(JSValueSlot(), DOMExceptionCode::TimeoutError);
                              }),
                              ms);
  return s;
}

// DOM §3.2 AbortSignal.any(signals).
RefPtr<AbortSignal> AbortSignal::any(ExecutionContext& context, const std::vector<RefPtr<AbortSignal>>& signals) {
  auto s = create(context);
  s->dependent_ = true;
  // Step 2: if any input is already aborted the result is aborted with its reason.
  for (auto& src : signals) {
    if (src && src->aborted()) {
      s->aborted_ = true;
      s->reason_ = src->reason_;
      s->defaultReasonCode_ = src->defaultReasonCode_;
      return s;
    }
  }
  // Step 3: follow the non-dependent sources (a dependent input contributes
  // its own sources), so dependents never chain.
  auto follow = [&](AbortSignal* source) {
    if (std::find(s->sourceSignals_.begin(), s->sourceSignals_.end(), source) != s->sourceSignals_.end()) return;
    s->sourceSignals_.push_back(source);
    source->dependentSignals_.push_back(s.get());
  };
  for (auto& src : signals) {
    if (!src) continue;
    if (!src->dependent_)
      follow(src.get());
    else
      for (AbortSignal* inner : std::vector<AbortSignal*>(src->sourceSignals_)) follow(inner);
  }
  return s;
}

void AbortSignal::unlinkSources() {
  for (AbortSignal* src : sourceSignals_)
    src->dependentSignals_.erase(std::remove(src->dependentSignals_.begin(), src->dependentSignals_.end(), this),
                                 src->dependentSignals_.end());
  sourceSignals_.clear();
}

AbortSignal::~AbortSignal() {
  unlinkSources();
  for (AbortSignal* dep : dependentSignals_)
    dep->sourceSignals_.erase(std::remove(dep->sourceSignals_.begin(), dep->sourceSignals_.end(), this), dep->sourceSignals_.end());
}

bool AbortSignal::hasPendingActivity() const {
  if (aborted_) return false;
  if (!timeoutPending_ && dependentSignals_.empty()) return false;
  if (hasEventListeners(AtomicString("abort")) || !algorithms_.empty()) return true;
  for (const AbortSignal* dep : dependentSignals_)
    if (dep->hasEventListeners(AtomicString("abort")) || !dep->algorithms_.empty() || dep->hasPendingActivity()) return true;
  return false;
}

// DOM §3.2 throwIfAborted().
void AbortSignal::throwIfAborted(ExceptionState& es) const {
  if (!aborted_) return;
  if (!reason_.isEmpty())
    es.rethrowJSException();  // the bindings throw reason_
  else
    es.throwDOMException(defaultReasonCode_, defaultReasonCode_ == DOMExceptionCode::TimeoutError ? "signal timed out"
                                                                                                    : "signal is aborted without reason");
}

// DOM §3.2 "run the abort steps": algorithms first, then the abort event.
void AbortSignal::runAbortSteps() {
  RefPtr<AbortSignal> keep(this);
  auto algorithms = std::move(algorithms_);
  algorithms_.clear();
  for (auto& [handle, algorithm] : algorithms)
    if (algorithm) algorithm();
  dispatchSimpleEvent(AtomicString("abort"));
}

// DOM §3.2 "signal abort". Every dependent signal gets its aborted flag and
// reason before any abort event fires, so listeners see a consistent state.
void AbortSignal::signalAbort(JSValueSlot reason, DOMExceptionCode defaultReason) {
  if (aborted_) return;
  RefPtr<AbortSignal> keep(this);
  aborted_ = true;
  reason_ = std::move(reason);
  defaultReasonCode_ = defaultReason;
  std::vector<RefPtr<AbortSignal>> toAbort;
  for (AbortSignal* dep : std::vector<AbortSignal*>(dependentSignals_)) {
    if (dep->aborted_) continue;
    dep->aborted_ = true;
    dep->reason_ = reason_;
    dep->defaultReasonCode_ = defaultReasonCode_;
    toAbort.push_back(dep);
  }
  // An aborted dependent no longer needs its source links.
  for (auto& dep : toAbort) dep->unlinkSources();
  runAbortSteps();
  for (auto& dep : toAbort) dep->runAbortSteps();
}

size_t AbortSignal::addAlgorithm(Algorithm algorithm) {
  if (aborted_) return 0;
  size_t h = nextHandle_++;
  algorithms_.emplace_back(h, std::move(algorithm));
  return h;
}
void AbortSignal::removeAlgorithm(size_t handle) {
  algorithms_.erase(std::remove_if(algorithms_.begin(), algorithms_.end(), [&](auto& p) { return p.first == handle; }), algorithms_.end());
}
void AbortSignal::traceJS(JSTracer& tracer) const {
  EventTarget::traceJS(tracer);
  tracer.trace(reason_);
}
RefPtr<AbortController> AbortController::create(ExecutionContext& context) {
  return adoptRef(new AbortController(AbortSignal::create(context)));
}

}  // namespace web::dom
