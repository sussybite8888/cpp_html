// High Resolution Time, Performance Timeline, User Timing, Navigation/Resource/Paint Timing: Performance, the
// PerformanceEntry family, PerformanceObserver and the per-context PerformanceTimeline of docs/design/webapi.md §1.1.
// Times come from the EventLoop clock (virtual in headless mode). Owner: webapi-observers-perf.
//
// Deliberate deviations from the specs (also in the report): the time origin is the moment the document is installed
// (browser::Frame's timeline origin, shared with requestAnimationFrame timestamps), so a navigation entry's network
// phases that happened before it read 0; Event Timing, LCP, layout shift and long tasks are not delivered and
// PerformanceObserver.supportedEntryTypes lists only what is.
#pragma once

#include <map>

#include "dom/execution_context.h"
#include "html/event_handlers.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

class Performance;
class PerformanceObserver;
class PerformanceTimeline;

// Performance Timeline §4.1 PerformanceEntry (the interface is abstract to script: subclasses carry the data).
class PerformanceEntry : public RefCounted<PerformanceEntry>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceEntry(String name, String entryType, double startTime, double duration)
      : name_(std::move(name)), entryType_(std::move(entryType)), startTime_(startTime), duration_(duration) {}
  const String& name() const { return name_; }
  const String& entryType() const { return entryType_; }
  double startTime() const { return startTime_; }
  double duration() const { return duration_; }
  uint64_t navigationId() const { return navigationId_; }
  void setNavigationId(uint64_t id) { navigationId_ = id; }

 protected:
  String name_, entryType_;
  double startTime_, duration_;
  uint64_t navigationId_ = 0;
};

// User Timing §3.2 PerformanceMark. `detail` is the structured clone of markOptions.detail (null when absent).
struct PerformanceMarkOptions {
  js::ScriptValue detail;
  std::optional<double> startTime;
};
class PerformanceMark final : public PerformanceEntry {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceMark(String name, double startTime) : PerformanceEntry(std::move(name), "mark", startTime, 0) {}
  void setDetail(const js::ScriptValue& detail) { detail_.set(*this, detail); }  // after adoptRef: needs the wrapper
  // Constructor of the interface (User Timing §3.2.1): a PerformanceTiming attribute name is a SyntaxError and a negative
  // start time a TypeError.
  static RefPtr<PerformanceMark> create(dom::ExecutionContext&, const String& markName, const PerformanceMarkOptions&,
                                        ExceptionState&);
  js::ScriptValue detail() const { return detail_.isEmpty() ? js::ScriptValue::null() : detail_.get(); }
  void traceJS(JSTracer& tracer) const override {
    detail_.trace(tracer);
    ScriptWrappable::traceJS(tracer);
  }

 private:
  js::ValueHandle detail_;
};

class PerformanceMeasure final : public PerformanceEntry {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceMeasure(String name, double startTime, double duration)
      : PerformanceEntry(std::move(name), "measure", startTime, duration) {}
  void setDetail(const js::ScriptValue& detail) { detail_.set(*this, detail); }
  js::ScriptValue detail() const { return detail_.isEmpty() ? js::ScriptValue::null() : detail_.get(); }
  void traceJS(JSTracer& tracer) const override {
    detail_.trace(tracer);
    ScriptWrappable::traceJS(tracer);
  }

 private:
  js::ValueHandle detail_;
};

enum class RenderBlockingStatusType : uint8_t { Blocking, NonBlocking };
enum class NavigationTimingType : uint8_t { Navigate, Reload, BackForward };

// The fields of a Resource Timing 2 §4.1 entry, all in ms relative to the time origin (0 = not available).
struct ResourceTimingInfo {
  String initiatorType = "other", nextHopProtocol, contentType, contentEncoding, deliveryType;
  double redirectStart = 0, redirectEnd = 0, fetchStart = 0, domainLookupStart = 0, domainLookupEnd = 0, connectStart = 0,
         connectEnd = 0, secureConnectionStart = 0, requestStart = 0, responseStart = 0, responseEnd = 0;
  uint64_t transferSize = 0, encodedBodySize = 0, decodedBodySize = 0;
  uint16_t responseStatus = 0;
  RenderBlockingStatusType renderBlockingStatus = RenderBlockingStatusType::NonBlocking;
};

class PerformanceResourceTiming : public PerformanceEntry {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceResourceTiming(String name, String entryType, double startTime, double duration, ResourceTimingInfo info)
      : PerformanceEntry(std::move(name), std::move(entryType), startTime, duration), info_(std::move(info)) {}
  const String& initiatorType() const { return info_.initiatorType; }
  const String& deliveryType() const { return info_.deliveryType; }
  std::string nextHopProtocol() const { return info_.nextHopProtocol.toUtf8(); }
  double workerStart() const { return 0; }
  double redirectStart() const { return info_.redirectStart; }
  double redirectEnd() const { return info_.redirectEnd; }
  double fetchStart() const { return info_.fetchStart; }
  double domainLookupStart() const { return info_.domainLookupStart; }
  double domainLookupEnd() const { return info_.domainLookupEnd; }
  double connectStart() const { return info_.connectStart; }
  double connectEnd() const { return info_.connectEnd; }
  double secureConnectionStart() const { return info_.secureConnectionStart; }
  double requestStart() const { return info_.requestStart; }
  double finalResponseHeadersStart() const { return 0; }
  double firstInterimResponseStart() const { return 0; }
  double responseStart() const { return info_.responseStart; }
  double responseEnd() const { return info_.responseEnd; }
  double workerRouterEvaluationStart() const { return 0; }
  double workerCacheLookupStart() const { return 0; }
  uint64_t transferSize() const { return info_.transferSize; }
  uint64_t encodedBodySize() const { return info_.encodedBodySize; }
  uint64_t decodedBodySize() const { return info_.decodedBodySize; }
  uint16_t responseStatus() const { return info_.responseStatus; }
  RenderBlockingStatusType renderBlockingStatus() const { return info_.renderBlockingStatus; }
  const String& contentType() const { return info_.contentType; }
  const String& contentEncoding() const { return info_.contentEncoding; }
  ResourceTimingInfo& info() { return info_; }

 protected:
  ResourceTimingInfo info_;
};

// Navigation Timing 2 §4.1 milestones, ms relative to the time origin.
struct NavigationMilestones {
  double unloadEventStart = 0, unloadEventEnd = 0, domInteractive = 0, domContentLoadedEventStart = 0,
         domContentLoadedEventEnd = 0, domComplete = 0, loadEventStart = 0, loadEventEnd = 0;
  NavigationTimingType type = NavigationTimingType::Navigate;
  uint16_t redirectCount = 0;
};

class PerformanceNavigationTiming final : public PerformanceResourceTiming {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceNavigationTiming(String url, ResourceTimingInfo info, NavigationMilestones milestones)
      : PerformanceResourceTiming(std::move(url), "navigation", 0, milestones.loadEventEnd, std::move(info)),
        milestones_(milestones) {
    info_.initiatorType = "navigation";
  }
  double unloadEventStart() const { return milestones_.unloadEventStart; }
  double unloadEventEnd() const { return milestones_.unloadEventEnd; }
  double domInteractive() const { return milestones_.domInteractive; }
  double domContentLoadedEventStart() const { return milestones_.domContentLoadedEventStart; }
  double domContentLoadedEventEnd() const { return milestones_.domContentLoadedEventEnd; }
  double domComplete() const { return milestones_.domComplete; }
  double loadEventStart() const { return milestones_.loadEventStart; }
  double loadEventEnd() const { return milestones_.loadEventEnd; }
  double criticalCHRestart() const { return 0; }
  NavigationTimingType type() const { return milestones_.type; }
  uint16_t redirectCount() const { return milestones_.redirectCount; }
  // The entry reflects the live milestones: it is created at the start and filled in as the document loads.
  void update(const ResourceTimingInfo& info, const NavigationMilestones& milestones);

 private:
  NavigationMilestones milestones_;
};

// Paint Timing §3 ("first-paint", "first-contentful-paint").
class PerformancePaintTiming final : public PerformanceEntry {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformancePaintTiming(String name, double startTime) : PerformanceEntry(std::move(name), "paint", startTime, 0) {}
  double paintTime() const { return startTime_; }
  std::optional<double> presentationTime() const { return startTime_; }
};

// Navigation Timing 1 (legacy, epoch milliseconds) and the PerformanceNavigation counters.
class PerformanceTiming final : public RefCounted<PerformanceTiming>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit PerformanceTiming(RefPtr<PerformanceTimeline> timeline) : timeline_(std::move(timeline)) {}
#define WEBAPI_TIMING(name) uint64_t name() const;
  WEBAPI_TIMING(navigationStart) WEBAPI_TIMING(unloadEventStart) WEBAPI_TIMING(unloadEventEnd) WEBAPI_TIMING(redirectStart)
  WEBAPI_TIMING(redirectEnd) WEBAPI_TIMING(fetchStart) WEBAPI_TIMING(domainLookupStart) WEBAPI_TIMING(domainLookupEnd)
  WEBAPI_TIMING(connectStart) WEBAPI_TIMING(connectEnd) WEBAPI_TIMING(secureConnectionStart) WEBAPI_TIMING(requestStart)
  WEBAPI_TIMING(responseStart) WEBAPI_TIMING(responseEnd) WEBAPI_TIMING(domLoading) WEBAPI_TIMING(domInteractive)
  WEBAPI_TIMING(domContentLoadedEventStart) WEBAPI_TIMING(domContentLoadedEventEnd) WEBAPI_TIMING(domComplete)
  WEBAPI_TIMING(loadEventStart) WEBAPI_TIMING(loadEventEnd)
#undef WEBAPI_TIMING

 private:
  RefPtr<PerformanceTimeline> timeline_;
};

class PerformanceNavigation final : public RefCounted<PerformanceNavigation>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit PerformanceNavigation(RefPtr<PerformanceTimeline> timeline) : timeline_(std::move(timeline)) {}
  uint16_t type() const;
  uint16_t redirectCount() const;

 private:
  RefPtr<PerformanceTimeline> timeline_;
};

// --- PerformanceObserver ------------------------------------------------------------------------------------------

class PerformanceObserverEntryList final : public RefCounted<PerformanceObserverEntryList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit PerformanceObserverEntryList(std::vector<RefPtr<PerformanceEntry>> entries);
  std::vector<RefPtr<PerformanceEntry>> getEntries() const { return entries_; }
  std::vector<RefPtr<PerformanceEntry>> getEntriesByType(const String& type) const;
  std::vector<RefPtr<PerformanceEntry>> getEntriesByName(const String& name, const std::optional<String>& type) const;

 private:
  std::vector<RefPtr<PerformanceEntry>> entries_;  // sorted by startTime (Performance Timeline §6.1 "filter buffer map")
};

struct PerformanceObserverCallbackOptions {
  std::optional<uint64_t> droppedEntriesCount;
};
class PerformanceObserverCallback : public RefCounted<PerformanceObserverCallback> {
 public:
  ~PerformanceObserverCallback() override = default;
  virtual void call(PerformanceObserverEntryList& entries, PerformanceObserver& observer,
                    const PerformanceObserverCallbackOptions& options) = 0;
  virtual void traceJS(JSTracer&) const {}
};
struct PerformanceObserverInit {
  std::optional<std::vector<String>> entryTypes;
  std::optional<String> type;
  std::optional<bool> buffered;
  std::optional<double> durationThreshold;  // Event Timing's member: accepted, no event entries are delivered
};

// Performance Timeline §6 PerformanceObserver.
class PerformanceObserver final : public RefCounted<PerformanceObserver>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<PerformanceObserver> create(dom::ExecutionContext&, RefPtr<PerformanceObserverCallback>,
                                            ExceptionState&);
  ~PerformanceObserver() override;
  static std::vector<String> supportedEntryTypes();  // FrozenArray, sorted
  void observe(const PerformanceObserverInit&, ExceptionState&);
  void disconnect();
  std::vector<RefPtr<PerformanceEntry>> takeRecords();
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return !types_.empty(); }
  void traceJS(JSTracer& tracer) const override;

  // The timeline's side.
  const std::vector<String>& observedTypes() const { return types_; }
  void append(RefPtr<PerformanceEntry> entry) { buffer_.push_back(std::move(entry)); }
  bool hasQueuedEntries() const { return !buffer_.empty(); }
  void deliver();  // "notify" step of the PerformanceObserver task
  void timelineGone();

 private:
  PerformanceObserver() = default;
  enum class Mode : uint8_t { Undefined, Single, Multiple };
  RefPtr<PerformanceTimeline> timeline_;
  RefPtr<PerformanceObserverCallback> callback_;
  Mode mode_ = Mode::Undefined;
  std::vector<String> types_;
  std::vector<RefPtr<PerformanceEntry>> buffer_;
  uint64_t dropped_ = 0;
};

// --- the per-context timeline -----------------------------------------------------------------------------------

// docs/design/webapi.md §1.1: one per ExecutionContext (a Document keeps it as a supplement); buffers entries and
// notifies observers (as a task).
class PerformanceTimeline final : public RefCounted<PerformanceTimeline>, public dom::ContextDestroyedObserver {
 public:
  static PerformanceTimeline& of(dom::ExecutionContext&);
  ~PerformanceTimeline() override;
  // The context while it is alive; null once it is destroyed (the timeline then keeps its entries and a frozen clock).
  dom::ExecutionContext* context() const { return context_; }
  // Performance Timeline §5.2 "queue a PerformanceEntry" followed by "add to the performance entry buffer" for the types
  // that are buffered (mark, measure, resource, navigation, paint).
  void queueEntry(RefPtr<PerformanceEntry> entry);
  double now() const;         // ms since timeOrigin, on the EventLoop clock (the clock Frame timestamps share)
  double timeOrigin() const;  // ms since the Unix epoch of the clock origin
  // Loop-clock seconds -> milliseconds since the time origin (never negative).
  double toRelativeMs(double loopSeconds) const;
  uint64_t navigationId() const { return navigationId_; }
  // The buffered entries sorted by startTime (stable: navigation, resources, paints, marks, measures).
  std::vector<RefPtr<PerformanceEntry>> entries() const;
  std::vector<RefPtr<PerformanceEntry>> entriesOfType(const String& type) const;
  void clearEntries(const String& entryType, const std::optional<String>& name);
  void contextDestroyed(dom::ExecutionContext&) override;

  // Observers register while they observe at least one type.
  void registerObserver(PerformanceObserver&);
  void unregisterObserver(PerformanceObserver&);
  void queueBufferedFor(PerformanceObserver&, const String& type);  // observe({buffered: true})
  void scheduleObserverTask();

  // Resource Timing §4.3: the buffer size limit (default 250), the "buffer full" event.
  void setResourceTimingBufferSize(unsigned maxSize);
  void clearResourceTimings();
  void setPerformance(Performance* performance) { performance_ = performance; }
  void clearPerformance(const Performance* performance) {
    if (performance_ == performance) performance_ = nullptr;
  }

  // Navigation Timing 2: the navigation entry is created by the first call and updated by the later ones. `info` is
  // relative to the time origin; milestones are set one by one as the document reaches them.
  void setNavigationInfo(const ResourceTimingInfo& info, NavigationTimingType type, unsigned redirectCount);
  enum class Milestone : uint8_t { DOMInteractive, DOMContentLoadedStart, DOMContentLoadedEnd, DOMComplete, LoadStart, LoadEnd };
  void recordMilestone(Milestone, double loopSeconds);
  // Paint Timing §3.1: "first-paint" and "first-contentful-paint" are queued once each.
  void recordPaint(bool contentful, double loopSeconds);
  bool hasPaint(bool contentful) const { return contentful ? hasFCP_ : hasFP_; }
  // The navigation entry, created (for a document that was not fetched, such as about:blank) when first needed.
  PerformanceNavigationTiming& navigationEntry();
  const NavigationMilestones& milestones() const { return milestones_; }
  const ResourceTimingInfo& navigationInfo() const { return navigationInfo_; }
  bool navigationFetched() const { return navigationFetched_; }

 private:
  explicit PerformanceTimeline(dom::ExecutionContext& context);
  void addToBuffer(const RefPtr<PerformanceEntry>& entry);
  void fireBufferFull();
  void notifyObservers();
  void refreshNavigationEntry();
  std::string currentURL();
  void observersAdd(const RefPtr<PerformanceEntry>& entry);
  dom::ExecutionContext* context_;
  double originLoopSeconds_;  // EventLoop::now() at creation
  double originWallMs_;
  double frozenNow_ = 0;      // now() after the context is gone
  String lastURL_;            // the document URL while the context was alive
  std::vector<RefPtr<PerformanceEntry>> marks_, measures_, resources_, secondary_, paints_;
  RefPtr<PerformanceNavigationTiming> navigation_;
  NavigationMilestones milestones_;
  ResourceTimingInfo navigationInfo_;
  std::vector<PerformanceObserver*> observers_;
  Performance* performance_ = nullptr;
  size_t resourceLimit_ = 250;
  uint64_t droppedResources_ = 0;
  bool observerTaskQueued_ = false, bufferFullQueued_ = false, hasFP_ = false, hasFCP_ = false, navigationQueued_ = false,
       navigationFetched_ = false;
  uint64_t navigationId_;
};

// HR Time §4 Performance (window.performance, self.performance in workers).
struct PerformanceMeasureOptions {
  js::ScriptValue detail;
  std::optional<std::variant<String, double>> start;
  std::optional<double> duration;
  std::optional<std::variant<String, double>> end;
};

class Performance final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Performance> create(dom::ExecutionContext& context);
  ~Performance() override;
  double now() const;
  double timeOrigin() const;
  std::vector<RefPtr<PerformanceEntry>> getEntries() const;
  std::vector<RefPtr<PerformanceEntry>> getEntriesByType(const String& type) const;
  std::vector<RefPtr<PerformanceEntry>> getEntriesByName(const String& name, const std::optional<String>& type) const;
  RefPtr<PerformanceMark> mark(const String& name, const PerformanceMarkOptions&, ExceptionState&);
  void clearMarks(const std::optional<String>& name);
  // User Timing §3.1.3 measure().
  RefPtr<PerformanceMeasure> measure(const String& name, const std::variant<String, PerformanceMeasureOptions>& startOrOptions,
                                     const std::optional<String>& endMark, ExceptionState&);
  void clearMeasures(const std::optional<String>& name);
  void clearResourceTimings();
  void setResourceTimingBufferSize(unsigned maxSize);
  PerformanceTiming& timing();
  PerformanceNavigation& navigation();

  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(resourcetimingbufferfull)
  void traceJS(JSTracer& tracer) const override;

 private:
  explicit Performance(dom::ExecutionContext& context);
  double timestampFor(const std::variant<String, double>& value, const String& measureName, ExceptionState&) const;
  double markTime(const String& name, ExceptionState&) const;
  RefPtr<PerformanceTimeline> timeline_;
  html::EventHandlerMap handlers_;
  RefPtr<PerformanceTiming> timing_;
  RefPtr<PerformanceNavigation> navigation_;
};

// Resource Timing: the name of the legacy PerformanceTiming attributes, which a mark may not take (User Timing §3.1.1).
bool isPerformanceTimingAttribute(const String& name);

}  // namespace web::webapi
