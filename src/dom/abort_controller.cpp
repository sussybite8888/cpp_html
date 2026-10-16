// AbortController and AbortSignal (DOM §3).
// Owner: dom-observers-traversal (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include <algorithm>
#include "base/string_utils.h"
#include "dom/abort_controller.h"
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

RefPtr<AbortSignal> AbortSignal::create(Document& document) { return adoptRef(new AbortSignal(document)); }
RefPtr<AbortSignal> AbortSignal::abort(Document& document, void* reason) {
  auto s = create(document);
  s->aborted_ = true;
  s->reason_ = reason;
  return s;
}
RefPtr<AbortSignal> AbortSignal::timeout(Document& document, double milliseconds) {
  auto s = create(document);
  document.eventLoop()->postDelayedTask(TaskSource::Timer, milliseconds / 1000.0, [s] { s->signalAbort(nullptr); });
  return s;
}
RefPtr<AbortSignal> AbortSignal::any(Document& document, const std::vector<RefPtr<AbortSignal>>& signals) {
  auto s = create(document);
  s->dependent_ = true;
  for (auto& src : signals) {
    if (src->aborted()) {
      s->aborted_ = true;
      s->reason_ = src->reason_;
      return s;
    }
  }
  for (auto& src : signals) {
    s->sourceSignals_.push_back(src);
    src->dependentSignals_.push_back(s.get());
  }
  return s;
}
void AbortSignal::throwIfAborted(ExceptionState& es) const {
  if (aborted_) es.throwDOMException(DOMExceptionCode::AbortError, "signal is aborted without reason");
}
void AbortSignal::signalAbort(void* reason) {
  if (aborted_) return;
  aborted_ = true;
  reason_ = reason;
  auto algorithms = std::move(algorithms_);
  algorithms_.clear();
  for (auto& [h, alg] : algorithms) alg();
  dispatchSimpleEvent(AtomicString("abort"));
  for (AbortSignal* dep : dependentSignals_) dep->signalAbort(reason);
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
  if (reason_) tracer.trace(reason_);
}
RefPtr<AbortController> AbortController::create(Document& document) { return adoptRef(new AbortController(AbortSignal::create(document))); }
void AbortController::traceJS(JSTracer& tracer) const { tracer.traceWrapper(*signal_); }

}  // namespace web::dom
