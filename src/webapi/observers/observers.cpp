// Intersection Observer and Resize Observer. Wave-0 subset (w0-webapi-browser); owner: webapi-observers-perf.
#include "webapi/observers/observers.h"

#include <algorithm>
#include <limits>

#include "dom/document.h"
#include "dom/execution_context.h"

namespace web::webapi {

namespace {
const char kIntersectionControllerKey = 0;
const char kResizeControllerKey = 0;

template <class Controller>
Controller& controllerFor(dom::Document& document, const void* key) {
  if (RefCountedBase* data = document.supplement(key)) return static_cast<Controller&>(*data);
  RefPtr<Controller> controller = makeRef<Controller>();
  Controller& result = *controller;
  document.setSupplement(key, std::move(controller));
  return result;
}
}  // namespace

// --- IntersectionObserver -----------------------------------------------------------------------------------

IntersectionObserverEntry::IntersectionObserverEntry(dom::Element& target, const Data& data)
    : target_(&target), data_(data) {}

void IntersectionObserverEntry::traceJS(JSTracer& tracer) const {
  tracer.trace(target_);
  ScriptWrappable::traceJS(tracer);
}

// Intersection Observer §2.2 constructor: thresholds in [0, 1] (RangeError), sorted.
RefPtr<IntersectionObserver> IntersectionObserver::create(dom::ExecutionContext& context,
                                                          RefPtr<IntersectionObserverCallback> callback,
                                                          const IntersectionObserverInit& init, ExceptionState& es) {
  RefPtr<IntersectionObserver> observer = adoptRef(new IntersectionObserver());
  for (double t : init.threshold)
    if (!(t >= 0 && t <= 1)) {
      es.throwRangeError(String("Failed to construct 'IntersectionObserver': Threshold values must be numbers between 0 and 1"));
      return nullptr;
    }
  observer->thresholds_ = init.threshold.empty() ? std::vector<double>{0} : init.threshold;
  std::sort(observer->thresholds_.begin(), observer->thresholds_.end());
  observer->callback_ = std::move(callback);
  observer->root_ = init.root;
  observer->document_ = context.responsibleDocument();
  return observer;
}

// The targets (still referenced here) keep the document alive, so the controller entry can be removed.
IntersectionObserver::~IntersectionObserver() {
  if (!targets_.empty() && document_) IntersectionObserverController::of(*document_).removeObserver(*this);
}

void IntersectionObserver::observe(dom::Element& target) {
  if (std::find(targets_.begin(), targets_.end(), &target) != targets_.end()) return;
  targets_.push_back(&target);
  if (document_) IntersectionObserverController::of(*document_).addObserver(*this);
}

void IntersectionObserver::unobserve(dom::Element& target) {
  targets_.erase(std::remove(targets_.begin(), targets_.end(), &target), targets_.end());
  if (targets_.empty() && document_) IntersectionObserverController::of(*document_).removeObserver(*this);
}

void IntersectionObserver::disconnect() {
  targets_.clear();
  if (document_) IntersectionObserverController::of(*document_).removeObserver(*this);
}

std::vector<RefPtr<IntersectionObserverEntry>> IntersectionObserver::takeRecords() {
  std::vector<RefPtr<IntersectionObserverEntry>> out;
  out.swap(queued_);
  return out;
}

IntersectionObserverController& IntersectionObserverController::of(dom::Document& document) {
  return controllerFor<IntersectionObserverController>(document, &kIntersectionControllerKey);
}

// Wave 0: no geometry is computed, so no thresholds are crossed and no entries are queued.
void IntersectionObserverController::updateObservations(dom::Document&, double) {}

void IntersectionObserverController::addObserver(IntersectionObserver& o) {
  if (std::find(observers_.begin(), observers_.end(), &o) == observers_.end()) observers_.push_back(&o);
}
void IntersectionObserverController::removeObserver(IntersectionObserver& o) {
  observers_.erase(std::remove(observers_.begin(), observers_.end(), &o), observers_.end());
}

// --- ResizeObserver -----------------------------------------------------------------------------------------

ResizeObserverEntry::ResizeObserverEntry(dom::Element& target) : target_(&target) {}

void ResizeObserverEntry::traceJS(JSTracer& tracer) const {
  tracer.trace(target_);
  ScriptWrappable::traceJS(tracer);
}

RefPtr<ResizeObserver> ResizeObserver::create(dom::ExecutionContext& context, RefPtr<ResizeObserverCallback> callback,
                                              ExceptionState&) {
  RefPtr<ResizeObserver> observer = adoptRef(new ResizeObserver());
  observer->callback_ = std::move(callback);
  observer->document_ = context.responsibleDocument();
  return observer;
}

ResizeObserver::~ResizeObserver() {
  if (!observations_.empty() && document_) ResizeObserverController::of(*document_).removeObserver(*this);
}

// Resize Observer §3.2 observe(): re-observing replaces the box option.
void ResizeObserver::observe(dom::Element& target, const ResizeObserverOptions& options) {
  unobserve(target);
  observations_.push_back({&target, options.box, -1, -1});
  if (document_) ResizeObserverController::of(*document_).addObserver(*this);
}

void ResizeObserver::unobserve(dom::Element& target) {
  observations_.erase(std::remove_if(observations_.begin(), observations_.end(),
                                     [&](const Observation& o) { return o.target.get() == &target; }),
                      observations_.end());
  if (observations_.empty() && document_) ResizeObserverController::of(*document_).removeObserver(*this);
}

void ResizeObserver::disconnect() {
  observations_.clear();
  if (document_) ResizeObserverController::of(*document_).removeObserver(*this);
}

ResizeObserverController& ResizeObserverController::of(dom::Document& document) {
  ResizeObserverController& c = controllerFor<ResizeObserverController>(document, &kResizeControllerKey);
  c.document_ = &document;
  return c;
}

// Resize Observer §3.4.2 "gather active observations at depth": wave 0 has no box sizes, so nothing is active.
void ResizeObserverController::gatherActiveObservationsAtDepth(size_t) {
  activeCount_ = 0;
  skippedCount_ = 0;
}

// §3.4.4 "broadcast active observations": returns the shallowest depth (infinity when nothing was broadcast).
size_t ResizeObserverController::broadcastActiveObservations() {
  activeCount_ = 0;
  return std::numeric_limits<size_t>::max();
}

// §3.4.6 "deliver resize loop error notification": an ErrorEvent at the window, as Chrome reports it.
void ResizeObserverController::deliverLoopLimitError() {
  if (document_) document_->reportException(loopLimitErrorMessage(), document_->url(), 0, 0);
  skippedCount_ = 0;
}

void ResizeObserverController::addObserver(ResizeObserver& o) {
  if (std::find(observers_.begin(), observers_.end(), &o) == observers_.end()) observers_.push_back(&o);
}
void ResizeObserverController::removeObserver(ResizeObserver& o) {
  observers_.erase(std::remove(observers_.begin(), observers_.end(), &o), observers_.end());
}

}  // namespace web::webapi
