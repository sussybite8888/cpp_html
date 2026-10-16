// AbortController and AbortSignal (DOM §3).
// Owner: dom-observers-traversal (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include <algorithm>
#include "base/string_utils.h"
#include "dom/abort_controller.h"
#include "dom/execution_context.h"
#include "dom/timers.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/events/ui_events.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/traversal_api.h"
#include "generated/dom/attribute_names.h"

namespace web::dom {

// --- AbortController / AbortSignal --------------------------------------------------------------------

RefPtr<AbortSignal> AbortSignal::create(ExecutionContext& context) { return adoptRef(new AbortSignal(context)); }
RefPtr<AbortSignal> AbortSignal::abort(ExecutionContext& context, JSValueSlot reason) {
  auto s = create(context);
  s->aborted_ = true;
  s->reason_ = std::move(reason);
  return s;
}
RefPtr<AbortSignal> AbortSignal::timeout(ExecutionContext& context, double milliseconds) {
  // DOM §3.2: "timeout(milliseconds)" runs on the global's timer task source.
  auto s = create(context);
  int ms = milliseconds > 2147483647.0 ? 2147483647 : static_cast<int>(milliseconds < 0 ? 0 : milliseconds);
  context.timers().setTimeout(NativeTimerHandler::create([s] { s->signalAbort(JSValueSlot(), DOMExceptionCode::TimeoutError); }), ms);
  return s;
}
RefPtr<AbortSignal> AbortSignal::any(ExecutionContext& context, const std::vector<RefPtr<AbortSignal>>& signals) {
  auto s = create(context);
  s->dependent_ = true;
  for (auto& src : signals) {
    if (src->aborted()) {
      s->aborted_ = true;
      s->reason_ = src->reason_;
      s->defaultReasonCode_ = src->defaultReasonCode_;
      return s;
    }
  }
  for (auto& src : signals) {
    s->sourceSignals_.push_back(src);
    src->dependentSignals_.push_back(s.get());
  }
  return s;
}
AbortSignal::~AbortSignal() {
  for (auto& src : sourceSignals_)
    src->dependentSignals_.erase(std::remove(src->dependentSignals_.begin(), src->dependentSignals_.end(), this),
                                 src->dependentSignals_.end());
}
void AbortSignal::throwIfAborted(ExceptionState& es) const {
  if (!aborted_) return;
  if (!reason_.isEmpty())
    es.rethrowJSException();  // the bindings throw reason_
  else
    es.throwDOMException(defaultReasonCode_, defaultReasonCode_ == DOMExceptionCode::TimeoutError ? "signal timed out"
                                                                                                    : "signal is aborted without reason");
}
void AbortSignal::signalAbort(JSValueSlot reason, DOMExceptionCode defaultReason) {
  if (aborted_) return;
  RefPtr<AbortSignal> keep(this);
  aborted_ = true;
  reason_ = std::move(reason);
  defaultReasonCode_ = defaultReason;
  auto algorithms = std::move(algorithms_);
  algorithms_.clear();
  for (auto& [h, alg] : algorithms) alg();
  dispatchSimpleEvent(AtomicString("abort"));
  std::vector<RefPtr<AbortSignal>> dependents(dependentSignals_.begin(), dependentSignals_.end());
  for (auto& dep : dependents) dep->signalAbort(reason_, defaultReasonCode_);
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
