// High Resolution Time, Performance Timeline, User Timing, Resource Timing, Navigation Timing and Paint Timing
// (docs/design/webapi.md §1.1). Times come from the EventLoop clock, which is virtual in headless mode.
// Owner: webapi-observers-perf.
#include "webapi/performance/performance.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "base/event_loop.h"
#include "base/time.h"
#include "dom/document.h"
#include "js/structured_clone.h"
#include "webapi/console/console.h"

namespace web::webapi {

namespace {

// HR Time §7 "Clock resolution": Chrome rounds the time origin to 100 microseconds. The clock itself (now(), entry times
// and the animation frame timestamps, which share it) is not coarsened: rounding it would put performance.now() below the
// timestamp of a frame that has already started, and the loop clock is virtual in headless mode anyway.
double coarsen(double ms) { return std::floor(ms * 10.0 + 1e-6) / 10.0; }

std::vector<RefPtr<PerformanceEntry>> filterEntries(const std::vector<RefPtr<PerformanceEntry>>& all,
                                                    const std::optional<String>& name, const std::optional<String>& type) {
  std::vector<RefPtr<PerformanceEntry>> out;
  for (const auto& e : all)
    if ((!name || e->name() == *name) && (!type || e->entryType() == *type)) out.push_back(e);
  return out;
}

// Performance Timeline §6.1 "filter buffer map by name and type": the result is sorted by startTime.
void sortByStartTime(std::vector<RefPtr<PerformanceEntry>>& entries) {
  std::stable_sort(entries.begin(), entries.end(),
                   [](const RefPtr<PerformanceEntry>& a, const RefPtr<PerformanceEntry>& b) { return a->startTime() < b->startTime(); });
}

const char kTimelineKey = 0;
// Contexts that are not documents (workers) keep their timeline here until the context is destroyed.
std::unordered_map<dom::ExecutionContext*, RefPtr<PerformanceTimeline>>& workerTimelines() {
  static auto* map = new std::unordered_map<dom::ExecutionContext*, RefPtr<PerformanceTimeline>>();
  return *map;
}

uint64_t nextNavigationId() {
  static uint64_t counter = 0;
  return ++counter;
}

// Performance Timeline §4.2: the entry types this implementation delivers, sorted.
const char* const kSupportedTypes[] = {"mark", "measure", "navigation", "paint", "resource"};

bool isSupportedType(const String& type) {
  for (const char* t : kSupportedTypes)
    if (type == t) return true;
  return false;
}

}  // namespace

// --- entries -----------------------------------------------------------------------------------------------------

// User Timing §3.2.1: the mark constructor.
RefPtr<PerformanceMark> PerformanceMark::create(dom::ExecutionContext& context, const String& markName,
                                                const PerformanceMarkOptions& options, ExceptionState& es) {
  // §3.1.1 step 1: a name of a PerformanceTiming attribute is a SyntaxError (Chrome's message names it).
  if (isPerformanceTimingAttribute(markName)) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String("'") + markName +
                             "' is part of the PerformanceTiming interface, and cannot be used as a mark name.");
    return nullptr;
  }
  double start = options.startTime ? *options.startTime : PerformanceTimeline::of(context).now();
  if (start < 0) {
    es.throwTypeError(String("'") + markName + "' cannot have a negative start time.");
    return nullptr;
  }
  RefPtr<PerformanceMark> mark = adoptRef(new PerformanceMark(markName, start));
  mark->navigationId_ = PerformanceTimeline::of(context).navigationId();
  // Step 4: detail is the structured clone of markOptions.detail (null when absent).
  if (!options.detail.isNullOrUndefined()) {
    js::StructuredSerializeOptions none;
    js::ScriptValue clone = js::structuredClone(context, options.detail, none, es);
    if (es.hadException()) return nullptr;
    mark->setDetail(clone);
  }
  return mark;
}

void PerformanceNavigationTiming::update(const ResourceTimingInfo& info, const NavigationMilestones& milestones) {
  const String initiator = info_.initiatorType;
  info_ = info;
  info_.initiatorType = initiator;
  milestones_ = milestones;
  duration_ = milestones.loadEventEnd;
}

PerformanceObserverEntryList::PerformanceObserverEntryList(std::vector<RefPtr<PerformanceEntry>> entries)
    : entries_(std::move(entries)) {
  sortByStartTime(entries_);
}
std::vector<RefPtr<PerformanceEntry>> PerformanceObserverEntryList::getEntriesByType(const String& type) const {
  return filterEntries(entries_, std::nullopt, type);
}
std::vector<RefPtr<PerformanceEntry>> PerformanceObserverEntryList::getEntriesByName(
    const String& name, const std::optional<String>& type) const {
  return filterEntries(entries_, name, type);
}

// Navigation Timing 1 §5.1: the attribute names a mark may not use (User Timing §3.1.1 step 1).
bool isPerformanceTimingAttribute(const String& name) {
  static const char* const kNames[] = {
      "navigationStart", "unloadEventStart", "unloadEventEnd", "redirectStart", "redirectEnd", "fetchStart",
      "domainLookupStart", "domainLookupEnd", "connectStart", "connectEnd", "secureConnectionStart", "requestStart",
      "responseStart", "responseEnd", "domLoading", "domInteractive", "domContentLoadedEventStart",
      "domContentLoadedEventEnd", "domComplete", "loadEventStart", "loadEventEnd"};
  for (const char* n : kNames)
    if (name == n) return true;
  return false;
}

// --- PerformanceTiming (Navigation Timing 1) ---------------------------------------------------------------------

namespace {
// Legacy attributes are whole milliseconds since the Unix epoch; 0 for a milestone that has not happened. A relative
// time of 0 is the time origin itself, which the legacy fetch phases (fetchStart ... responseEnd) report when the
// document was fetched at all.
uint64_t epochMs(PerformanceTimeline& t, double relative, bool available) {
  if (!available) return 0;
  return static_cast<uint64_t>(std::floor(t.timeOrigin() + relative));
}
}  // namespace

#define WEBAPI_TIMING_PHASE(name, field)                                                                    \
  uint64_t PerformanceTiming::name() const {                                                                \
    PerformanceTimeline& t = *timeline_;                                            \
    return epochMs(t, t.navigationInfo().field, t.navigationFetched());                                     \
  }
#define WEBAPI_TIMING_MILESTONE(name, field)                                                                \
  uint64_t PerformanceTiming::name() const {                                                                \
    PerformanceTimeline& t = *timeline_;                                            \
    return epochMs(t, t.milestones().field, t.milestones().field > 0);                                      \
  }
uint64_t PerformanceTiming::navigationStart() const { return static_cast<uint64_t>(std::floor(timeline_->timeOrigin())); }
WEBAPI_TIMING_MILESTONE(unloadEventStart, unloadEventStart)
WEBAPI_TIMING_MILESTONE(unloadEventEnd, unloadEventEnd)
WEBAPI_TIMING_PHASE(redirectStart, redirectStart)
WEBAPI_TIMING_PHASE(redirectEnd, redirectEnd)
WEBAPI_TIMING_PHASE(fetchStart, fetchStart)
WEBAPI_TIMING_PHASE(domainLookupStart, domainLookupStart)
WEBAPI_TIMING_PHASE(domainLookupEnd, domainLookupEnd)
WEBAPI_TIMING_PHASE(connectStart, connectStart)
WEBAPI_TIMING_PHASE(connectEnd, connectEnd)
uint64_t PerformanceTiming::secureConnectionStart() const { return 0; }
WEBAPI_TIMING_PHASE(requestStart, requestStart)
WEBAPI_TIMING_PHASE(responseStart, responseStart)
WEBAPI_TIMING_PHASE(responseEnd, responseEnd)
// domLoading: the document started parsing, which is when its first byte arrived, the time origin here.
uint64_t PerformanceTiming::domLoading() const { return epochMs(*timeline_, 0, true); }
WEBAPI_TIMING_MILESTONE(domInteractive, domInteractive)
WEBAPI_TIMING_MILESTONE(domContentLoadedEventStart, domContentLoadedEventStart)
WEBAPI_TIMING_MILESTONE(domContentLoadedEventEnd, domContentLoadedEventEnd)
WEBAPI_TIMING_MILESTONE(domComplete, domComplete)
WEBAPI_TIMING_MILESTONE(loadEventStart, loadEventStart)
WEBAPI_TIMING_MILESTONE(loadEventEnd, loadEventEnd)
#undef WEBAPI_TIMING_PHASE
#undef WEBAPI_TIMING_MILESTONE

uint16_t PerformanceNavigation::type() const {
  return static_cast<uint16_t>(timeline_->milestones().type);
}
uint16_t PerformanceNavigation::redirectCount() const { return timeline_->milestones().redirectCount; }

// --- PerformanceObserver -----------------------------------------------------------------------------------------

RefPtr<PerformanceObserver> PerformanceObserver::create(dom::ExecutionContext& context,
                                                        RefPtr<PerformanceObserverCallback> callback, ExceptionState&) {
  RefPtr<PerformanceObserver> observer = adoptRef(new PerformanceObserver());
  observer->timeline_ = &PerformanceTimeline::of(context);
  observer->callback_ = std::move(callback);
  return observer;
}

PerformanceObserver::~PerformanceObserver() {
  if (timeline_) timeline_->unregisterObserver(*this);
}

void PerformanceObserver::traceJS(JSTracer& tracer) const {
  if (callback_) callback_->traceJS(tracer);
  ScriptWrappable::traceJS(tracer);
}

// Performance Timeline §4.2 supportedEntryTypes: the types this engine delivers, in alphabetical order.
std::vector<String> PerformanceObserver::supportedEntryTypes() {
  std::vector<String> types;
  for (const char* t : kSupportedTypes) types.push_back(String(t));
  return types;
}

// Performance Timeline §6.2 observe(). The error texts are Chrome's.
void PerformanceObserver::observe(const PerformanceObserverInit& init, ExceptionState& es) {
  const char* prefix = "";
  if (!timeline_) return;
  // Step 3: exactly one of entryTypes and type.
  if (init.entryTypes && init.type) {
    es.throwTypeError(String(prefix) + "An observe() call must not include both entryTypes and type arguments.");
    return;
  }
  if (!init.entryTypes && !init.type) {
    es.throwTypeError(String(prefix) + "An observe() call must include either entryTypes or type arguments.");
    return;
  }
  PerformanceTimeline& timeline = *timeline_;
  auto warn = [&](const String& text) {
    if (dom::ExecutionContext* context = timeline.context()) Console::of(*context).log(ConsoleLevel::Warn, {text});
  };
  if (init.entryTypes) {
    // Steps 5-6: "multiple" mode; a mode already "single" is an InvalidModificationError. `buffered` is ignored.
    if (mode_ == Mode::Single) {
      es.throwDOMException(DOMExceptionCode::InvalidModificationError,
                           String(prefix) + "This PerformanceObserver has performed observe({type:...}, therefore it cannot perform observe({entryTypes:...})");
      return;
    }
    mode_ = Mode::Multiple;
    std::vector<String> valid;
    for (const String& type : *init.entryTypes) {
      if (isSupportedType(type)) {
        if (std::find(valid.begin(), valid.end(), type) == valid.end()) valid.push_back(type);
      }
    }
    if (valid.empty()) {
      warn("No valid entryTypes were provided to the PerformanceObserver.observe() call.");
      return;
    }
    types_ = std::move(valid);  // the observer's options list is replaced
    timeline.registerObserver(*this);
    return;
  }
  // Single mode (§6.2 step 7).
  if (mode_ == Mode::Multiple) {
    es.throwDOMException(DOMExceptionCode::InvalidModificationError,
                         String(prefix) + "This PerformanceObserver has performed observe({entryTypes:...}, therefore it cannot perform observe({type:...})");
    return;
  }
  mode_ = Mode::Single;
  if (!isSupportedType(*init.type)) {
    warn(String("The entry type '") + *init.type + "' does not exist or isn't supported.");
    return;
  }
  if (std::find(types_.begin(), types_.end(), *init.type) == types_.end()) types_.push_back(*init.type);
  timeline.registerObserver(*this);
  // Step 7.6: `buffered` queues the entries of the type that were recorded before.
  if (init.buffered && *init.buffered) timeline.queueBufferedFor(*this, *init.type);
}

void PerformanceObserver::disconnect() {
  // §6.2 disconnect(): the observer is removed from the registered list and its buffer emptied.
  if (timeline_) timeline_->unregisterObserver(*this);
  types_.clear();
  buffer_.clear();
  dropped_ = 0;
  mode_ = Mode::Undefined;
}

std::vector<RefPtr<PerformanceEntry>> PerformanceObserver::takeRecords() {
  std::vector<RefPtr<PerformanceEntry>> out;
  out.swap(buffer_);
  return out;
}

void PerformanceObserver::timelineGone() {
  types_.clear();
  buffer_.clear();
  mode_ = Mode::Undefined;
}

// §6.1 "notify observers", per observer: the buffer is emptied before the callback runs.
void PerformanceObserver::deliver() {
  if (buffer_.empty() || !callback_) {
    buffer_.clear();
    return;
  }
  RefPtr<PerformanceObserver> keep(this);
  std::vector<RefPtr<PerformanceEntry>> entries;
  entries.swap(buffer_);
  RefPtr<PerformanceObserverEntryList> list = makeRef<PerformanceObserverEntryList>(std::move(entries));
  PerformanceObserverCallbackOptions options;
  if (dropped_ > 0) options.droppedEntriesCount = dropped_;
  dropped_ = 0;
  RefPtr<PerformanceObserverCallback> callback = callback_;
  callback->call(*list, *this, options);
}

// --- PerformanceTimeline -----------------------------------------------------------------------------------------

PerformanceTimeline::PerformanceTimeline(dom::ExecutionContext& context)
    : context_(&context),
      originLoopSeconds_(context.eventLoop().now()),
      originWallMs_(coarsen(wallClockNow())),
      navigationId_(nextNavigationId()) {}

PerformanceTimeline::~PerformanceTimeline() {
  for (PerformanceObserver* o : observers_) o->timelineGone();
}

PerformanceTimeline& PerformanceTimeline::of(dom::ExecutionContext& context) {
  if (dom::Document* document = context.responsibleDocument()) {
    if (RefCountedBase* data = document->supplement(&kTimelineKey)) return static_cast<PerformanceTimeline&>(*data);
    RefPtr<PerformanceTimeline> timeline = adoptRef(new PerformanceTimeline(context));
    PerformanceTimeline& result = *timeline;
    if (!context.isContextDestroyed()) context.addContextDestroyedObserver(&result);
    document->setSupplement(&kTimelineKey, std::move(timeline));
    return result;
  }
  auto& map = workerTimelines();
  auto it = map.find(&context);
  if (it != map.end()) return *it->second;
  RefPtr<PerformanceTimeline> timeline = adoptRef(new PerformanceTimeline(context));
  PerformanceTimeline& result = *timeline;
  context.addContextDestroyedObserver(&result);
  map.emplace(&context, std::move(timeline));
  return result;
}

std::string PerformanceTimeline::currentURL() {
  if (context_) lastURL_ = String::fromUtf8(context_->url().serialize(true));
  return lastURL_.toUtf8();
}

void PerformanceTimeline::contextDestroyed(dom::ExecutionContext& context) {
  frozenNow_ = now();
  currentURL();
  for (PerformanceObserver* o : observers_) o->timelineGone();
  observers_.clear();
  performance_ = nullptr;
  context_ = nullptr;
  if (!context.responsibleDocument()) {
    RefPtr<PerformanceTimeline> keep(this);
    workerTimelines().erase(&context);
  }
}

// HR Time §5.1 "current high resolution time": ms since the time origin on the loop clock (virtual headless).
double PerformanceTimeline::now() const {
  return context_ ? (context_->eventLoop().now() - originLoopSeconds_) * 1000.0 : frozenNow_;
}
double PerformanceTimeline::timeOrigin() const { return originWallMs_; }
double PerformanceTimeline::toRelativeMs(double loopSeconds) const {
  return std::max(0.0, (loopSeconds - originLoopSeconds_) * 1000.0);
}

void PerformanceTimeline::registerObserver(PerformanceObserver& observer) {
  if (std::find(observers_.begin(), observers_.end(), &observer) == observers_.end()) observers_.push_back(&observer);
}
void PerformanceTimeline::unregisterObserver(PerformanceObserver& observer) {
  observers_.erase(std::remove(observers_.begin(), observers_.end(), &observer), observers_.end());
}

// Performance Timeline §6.1 "queue the PerformanceObserver task": one task per timeline at a time.
void PerformanceTimeline::scheduleObserverTask() {
  if (observerTaskQueued_ || !context_ || context_->isContextDestroyed()) return;
  observerTaskQueued_ = true;
  RefPtr<PerformanceTimeline> self(this);
  context_->eventLoop().postTask(
      TaskSource::DOMManipulation, [self] { self->notifyObservers(); }, &context_->taskGroup());
}

void PerformanceTimeline::notifyObservers() {
  observerTaskQueued_ = false;
  std::vector<PerformanceObserver*> observers = observers_;
  // An observer disconnected or destroyed by an earlier callback must not be called: re-check membership.
  for (PerformanceObserver* observer : observers) {
    if (std::find(observers_.begin(), observers_.end(), observer) == observers_.end()) continue;
    observer->deliver();
  }
}

// §5.2 "queue a PerformanceEntry": every registered observer interested in the entry's type gets it, and the
// observer task is queued.
void PerformanceTimeline::observersAdd(const RefPtr<PerformanceEntry>& entry) {
  bool any = false;
  for (PerformanceObserver* observer : observers_) {
    const std::vector<String>& types = observer->observedTypes();
    if (std::find(types.begin(), types.end(), entry->entryType()) == types.end()) continue;
    observer->append(entry);
    any = true;
  }
  if (any) scheduleObserverTask();
}

void PerformanceTimeline::queueBufferedFor(PerformanceObserver& observer, const String& type) {
  std::vector<RefPtr<PerformanceEntry>> source = entriesOfType(type);
  if (source.empty()) return;
  for (RefPtr<PerformanceEntry>& e : source) observer.append(std::move(e));
  scheduleObserverTask();
}

void PerformanceTimeline::queueEntry(RefPtr<PerformanceEntry> entry) {
  if (!entry) return;
  observersAdd(entry);
  addToBuffer(entry);
}

// §5.3 "add to the performance entry buffer" and Resource Timing §4.3 "add a PerformanceResourceTiming entry".
void PerformanceTimeline::addToBuffer(const RefPtr<PerformanceEntry>& entry) {
  const String& type = entry->entryType();
  if (type == "mark") {
    marks_.push_back(entry);
  } else if (type == "measure") {
    measures_.push_back(entry);
  } else if (type == "paint") {
    paints_.push_back(entry);
  } else if (type == "resource") {
    if (resources_.size() < resourceLimit_ && secondary_.empty()) {
      resources_.push_back(entry);
      return;
    }
    secondary_.push_back(entry);
    if (!bufferFullQueued_ && context_ && !context_->isContextDestroyed()) {
      bufferFullQueued_ = true;
      RefPtr<PerformanceTimeline> self(this);
      context_->eventLoop().postTask(
          TaskSource::DOMManipulation, [self] { self->fireBufferFull(); }, &context_->taskGroup());
    }
  }
}

// Resource Timing §4.3 "fire a buffer full event".
void PerformanceTimeline::fireBufferFull() {
  uint64_t dropped = 0;
  while (!secondary_.empty()) {
    const size_t before = secondary_.size();
    if (resources_.size() >= resourceLimit_ && performance_) {
      RefPtr<Performance> performance(performance_);
      performance->dispatchSimpleEvent(AtomicString("resourcetimingbufferfull"));
    }
    // "Copy secondary buffer": as many entries as the (possibly raised) limit allows move to the primary buffer.
    size_t moved = 0;
    while (moved < secondary_.size() && resources_.size() < resourceLimit_) resources_.push_back(secondary_[moved++]);
    secondary_.erase(secondary_.begin(), secondary_.begin() + moved);
    if (before <= secondary_.size()) {  // no progress: the rest is dropped
      dropped += secondary_.size();
      secondary_.clear();
      break;
    }
  }
  bufferFullQueued_ = false;
  droppedResources_ += dropped;
}

void PerformanceTimeline::setResourceTimingBufferSize(unsigned maxSize) {
  resourceLimit_ = maxSize;
  // A larger limit lets entries that waited in the secondary buffer in (the event handler path does the same).
  while (!secondary_.empty() && resources_.size() < resourceLimit_) {
    resources_.push_back(secondary_.front());
    secondary_.erase(secondary_.begin());
  }
}

void PerformanceTimeline::clearResourceTimings() { resources_.clear(); }

std::vector<RefPtr<PerformanceEntry>> PerformanceTimeline::entries() const {
  std::vector<RefPtr<PerformanceEntry>> out;
  out.push_back(RefPtr<PerformanceEntry>(&const_cast<PerformanceTimeline*>(this)->navigationEntry()));
  out.insert(out.end(), resources_.begin(), resources_.end());
  out.insert(out.end(), paints_.begin(), paints_.end());
  out.insert(out.end(), marks_.begin(), marks_.end());
  out.insert(out.end(), measures_.begin(), measures_.end());
  sortByStartTime(out);
  return out;
}

std::vector<RefPtr<PerformanceEntry>> PerformanceTimeline::entriesOfType(const String& type) const {
  std::vector<RefPtr<PerformanceEntry>> out;
  if (type == "navigation") out.push_back(RefPtr<PerformanceEntry>(&const_cast<PerformanceTimeline*>(this)->navigationEntry()));
  else if (type == "resource") out = resources_;
  else if (type == "paint") out = paints_;
  else if (type == "mark") out = marks_;
  else if (type == "measure") out = measures_;
  sortByStartTime(out);
  return out;
}

void PerformanceTimeline::clearEntries(const String& entryType, const std::optional<String>& name) {
  std::vector<RefPtr<PerformanceEntry>>& list = entryType == "mark" ? marks_ : measures_;
  list.erase(std::remove_if(list.begin(), list.end(), [&](const auto& e) { return !name || e->name() == *name; }), list.end());
}

// --- navigation and paint ---------------------------------------------------------------------------------------

PerformanceNavigationTiming& PerformanceTimeline::navigationEntry() {
  if (!navigation_) {
    navigation_ = adoptRef(new PerformanceNavigationTiming(String::fromUtf8(currentURL()), navigationInfo_, milestones_));
    navigation_->setNavigationId(navigationId_);
  }
  return *navigation_;
}

void PerformanceTimeline::refreshNavigationEntry() {
  if (navigation_) navigation_->update(navigationInfo_, milestones_);
}

void PerformanceTimeline::setNavigationInfo(const ResourceTimingInfo& info, NavigationTimingType type, unsigned redirectCount) {
  navigationInfo_ = info;
  navigationFetched_ = true;
  milestones_.type = type;
  milestones_.redirectCount = static_cast<uint16_t>(std::min(redirectCount, 65535u));
  navigationEntry();
  refreshNavigationEntry();
}

void PerformanceTimeline::recordMilestone(Milestone milestone, double loopSeconds) {
  const double t = toRelativeMs(loopSeconds);
  switch (milestone) {
    case Milestone::DOMInteractive: milestones_.domInteractive = t; break;
    case Milestone::DOMContentLoadedStart: milestones_.domContentLoadedEventStart = t; break;
    case Milestone::DOMContentLoadedEnd: milestones_.domContentLoadedEventEnd = t; break;
    case Milestone::DOMComplete: milestones_.domComplete = t; break;
    case Milestone::LoadStart: milestones_.loadEventStart = t; break;
    case Milestone::LoadEnd: milestones_.loadEventEnd = t; break;
  }
  refreshNavigationEntry();
  if (milestone == Milestone::LoadEnd && !navigationQueued_) {
    navigationQueued_ = true;
    observersAdd(RefPtr<PerformanceEntry>(&navigationEntry()));
  }
}

void PerformanceTimeline::recordPaint(bool contentful, double loopSeconds) {
  bool& seen = contentful ? hasFCP_ : hasFP_;
  if (seen) return;
  seen = true;
  RefPtr<PerformancePaintTiming> entry =
      adoptRef(new PerformancePaintTiming(contentful ? "first-contentful-paint" : "first-paint", toRelativeMs(loopSeconds)));
  entry->setNavigationId(navigationId_);
  queueEntry(entry);
}

// --- Performance --------------------------------------------------------------------------------------------------

RefPtr<Performance> Performance::create(dom::ExecutionContext& context) { return adoptRef(new Performance(context)); }

Performance::Performance(dom::ExecutionContext& context) : timeline_(&PerformanceTimeline::of(context)) {
  timeline_->setPerformance(this);
}

Performance::~Performance() { timeline_->clearPerformance(this); }

void Performance::traceJS(JSTracer& tracer) const {
  handlers_.trace(tracer);
  EventTarget::traceJS(tracer);
}

double Performance::now() const { return timeline_->now(); }
double Performance::timeOrigin() const { return timeline_->timeOrigin(); }

std::vector<RefPtr<PerformanceEntry>> Performance::getEntries() const { return timeline_->entries(); }
std::vector<RefPtr<PerformanceEntry>> Performance::getEntriesByType(const String& type) const {
  return timeline_->entriesOfType(type);
}
std::vector<RefPtr<PerformanceEntry>> Performance::getEntriesByName(const String& name, const std::optional<String>& type) const {
  if (type) return filterEntries(timeline_->entriesOfType(*type), name, std::nullopt);
  return filterEntries(timeline_->entries(), name, std::nullopt);
}

// User Timing §3.1.2 mark(): construct, queue, return.
RefPtr<PerformanceMark> Performance::mark(const String& name, const PerformanceMarkOptions& options, ExceptionState& es) {
  dom::ExecutionContext* context = timeline_->context();
  if (!context) {
    // The context is gone: the mark is recorded without a structured clone of its detail.
    if (isPerformanceTimingAttribute(name) || (options.startTime && *options.startTime < 0)) return nullptr;
    RefPtr<PerformanceMark> detached = adoptRef(new PerformanceMark(name, options.startTime.value_or(timeline_->now())));
    timeline_->queueEntry(detached);
    return detached;
  }
  RefPtr<PerformanceMark> entry = PerformanceMark::create(*context, name, options, es);
  if (es.hadException() || !entry) return nullptr;
  timeline_->queueEntry(entry);
  return entry;
}

void Performance::clearMarks(const std::optional<String>& name) { timeline_->clearEntries("mark", name); }
void Performance::clearMeasures(const std::optional<String>& name) { timeline_->clearEntries("measure", name); }
void Performance::clearResourceTimings() { timeline_->clearResourceTimings(); }
void Performance::setResourceTimingBufferSize(unsigned maxSize) { timeline_->setResourceTimingBufferSize(maxSize); }

PerformanceTiming& Performance::timing() {
  if (!timing_) timing_ = adoptRef(new PerformanceTiming(timeline_));
  return *timing_;
}
PerformanceNavigation& Performance::navigation() {
  if (!navigation_) navigation_ = adoptRef(new PerformanceNavigation(timeline_));
  return *navigation_;
}

// User Timing §3.1.3 "convert a mark to a timestamp": a PerformanceTiming attribute name gives its time relative to
// navigationStart (InvalidAccessError while the milestone has not happened); any other name the latest mark's startTime.
double Performance::markTime(const String& name, ExceptionState& es) const {
  PerformanceTimeline& timeline = *timeline_;
  if (isPerformanceTimingAttribute(name)) {
    if (name == "navigationStart") return 0;
    PerformanceTiming& t = const_cast<Performance*>(this)->timing();
    uint64_t value = 0;
#define WEBAPI_ATTR(n) if (name == #n) value = t.n();
    WEBAPI_ATTR(unloadEventStart) WEBAPI_ATTR(unloadEventEnd) WEBAPI_ATTR(redirectStart) WEBAPI_ATTR(redirectEnd)
    WEBAPI_ATTR(fetchStart) WEBAPI_ATTR(domainLookupStart) WEBAPI_ATTR(domainLookupEnd) WEBAPI_ATTR(connectStart)
    WEBAPI_ATTR(connectEnd) WEBAPI_ATTR(secureConnectionStart) WEBAPI_ATTR(requestStart) WEBAPI_ATTR(responseStart)
    WEBAPI_ATTR(responseEnd) WEBAPI_ATTR(domLoading) WEBAPI_ATTR(domInteractive) WEBAPI_ATTR(domContentLoadedEventStart)
    WEBAPI_ATTR(domContentLoadedEventEnd) WEBAPI_ATTR(domComplete) WEBAPI_ATTR(loadEventStart) WEBAPI_ATTR(loadEventEnd)
#undef WEBAPI_ATTR
    if (value == 0) {
      es.throwDOMException(DOMExceptionCode::InvalidAccessError,
                           String("The mark '") + name +
                               "' is empty: either the event(s) defining this attribute have not yet occurred, or there is no such event.");
      return 0;
    }
    return static_cast<double>(value) - std::floor(timeline.timeOrigin());
  }
  const std::vector<RefPtr<PerformanceEntry>> marks = timeline.entriesOfType("mark");
  for (auto it = marks.rbegin(); it != marks.rend(); ++it)
    if ((*it)->name() == name) return (*it)->startTime();
  es.throwDOMException(DOMExceptionCode::SyntaxError,
                       String("The mark '") + name + "' does not exist.");
  return 0;
}

double Performance::timestampFor(const std::variant<String, double>& value, const String& measureName, ExceptionState& es) const {
  if (const String* mark = std::get_if<String>(&value)) return markTime(*mark, es);
  double t = std::get<double>(value);
  if (t < 0) {
    es.throwTypeError(String("'") + measureName + "' cannot have a negative time stamp.");
    return 0;
  }
  return t;
}

// User Timing §3.1.3 measure(): the start and end times from the arguments, the entry queued at the current time.
RefPtr<PerformanceMeasure> Performance::measure(const String& name,
                                                const std::variant<String, PerformanceMeasureOptions>& startOrOptions,
                                                const std::optional<String>& endMark, ExceptionState& es) {
  const char* prefix = "";
  PerformanceTimeline& timeline = *timeline_;
  const PerformanceMeasureOptions* options = std::get_if<PerformanceMeasureOptions>(&startOrOptions);
  const bool hasDictionary =
      options && (options->start || options->end || options->duration || !options->detail.isUndefined());
  double start = 0, end = 0;
  js::ScriptValue detail;
  if (hasDictionary) {
    // Step 1 (Chrome's order and texts).
    if (endMark) {
      es.throwTypeError(String(prefix) + "If a non-empty PerformanceMeasureOptions object was passed, |end_mark| must not be passed.");
      return nullptr;
    }
    if (!options->start && !options->end) {
      es.throwTypeError(String(prefix) + "If a non-empty PerformanceMeasureOptions object was passed, at least one of its 'start' or 'end' properties must be present.");
      return nullptr;
    }
    if (options->start && options->end && options->duration) {
      es.throwTypeError(String(prefix) + "If a non-empty PerformanceMeasureOptions object was passed, it must not have all of its 'start', 'duration', and 'end' properties defined");
      return nullptr;
    }
    // Steps 2-4: end first, then start.
    if (options->end) {
      end = timestampFor(*options->end, name, es);
    } else if (options->start && options->duration) {
      double s = timestampFor(*options->start, name, es);
      if (es.hadException()) return nullptr;
      if (*options->duration < 0) {
        es.throwTypeError(String(prefix) + "'" + name + "' cannot have a negative time stamp.");
        return nullptr;
      }
      end = s + *options->duration;
    } else {
      end = timeline.now();
    }
    if (es.hadException()) return nullptr;
    if (options->start) {
      start = timestampFor(*options->start, name, es);
    } else if (options->duration) {
      if (*options->duration < 0) {
        es.throwTypeError(String(prefix) + "'" + name + "' cannot have a negative time stamp.");
        return nullptr;
      }
      start = end - *options->duration;
    }
    if (es.hadException()) return nullptr;
    detail = options->detail;
  } else {
    // Legacy form: measure(name, startMark, endMark).
    end = endMark ? markTime(*endMark, es) : timeline.now();
    if (es.hadException()) return nullptr;
    const String* startName = std::get_if<String>(&startOrOptions);
    if (startName) start = markTime(*startName, es);
    if (es.hadException()) return nullptr;
  }
  RefPtr<PerformanceMeasure> entry = adoptRef(new PerformanceMeasure(name, start, end - start));
  entry->setNavigationId(timeline.navigationId());
  if (!detail.isNullOrUndefined()) {
    js::StructuredSerializeOptions none;
    if (dom::ExecutionContext* context = timeline.context()) {
      js::ScriptValue clone = js::structuredClone(*context, detail, none, es);
      if (es.hadException()) return nullptr;
      entry->setDetail(clone);
    }
  }
  timeline.queueEntry(entry);
  return entry;
}

}  // namespace web::webapi
