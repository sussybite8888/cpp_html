// High Resolution Time, Performance Timeline, User Timing, Navigation/Resource/Paint Timing (subset):
// Performance, the PerformanceEntry family, PerformanceObserver and the per-context PerformanceTimeline of
// docs/design/webapi.md §1.1. Times come from the EventLoop clock (virtual in headless mode).
// Owner after wave 0: webapi-observers-perf. Wave 0: now()/timeOrigin, mark/measure and the entry buffer are real;
// PerformanceObserver records its options but is never notified.
#pragma once

#include <map>

#include "dom/execution_context.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

class PerformanceEntry : public RefCounted<PerformanceEntry>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceEntry(String name, String entryType, double startTime, double duration)
      : name_(std::move(name)), entryType_(std::move(entryType)), startTime_(startTime), duration_(duration) {}
  const String& name() const { return name_; }
  const String& entryType() const { return entryType_; }
  double startTime() const { return startTime_; }
  double duration() const { return duration_; }
  JsonValue toJSON() const;  // [Default] toJSON (js.md §5)

 protected:
  String name_, entryType_;
  double startTime_, duration_;
};

class PerformanceMark final : public PerformanceEntry {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceMark(String name, double startTime, js::ScriptValue detail)
      : PerformanceEntry(std::move(name), "mark", startTime, 0), detail_(std::move(detail)) {}
  const js::ScriptValue& detail() const { return detail_; }
  void traceJS(JSTracer& tracer) const override { tracer.trace(detail_.slot()); }

 private:
  js::ScriptValue detail_;  // structured clone of markOptions.detail (null when absent); reported by traceJS
};

class PerformanceMeasure final : public PerformanceEntry {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceMeasure(String name, double startTime, double duration, js::ScriptValue detail)
      : PerformanceEntry(std::move(name), "measure", startTime, duration), detail_(std::move(detail)) {}
  const js::ScriptValue& detail() const { return detail_; }
  void traceJS(JSTracer& tracer) const override { tracer.trace(detail_.slot()); }

 private:
  js::ScriptValue detail_;
};

class PerformanceResourceTiming : public PerformanceEntry {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformanceResourceTiming(String name, String entryType, double startTime, double duration)
      : PerformanceEntry(std::move(name), std::move(entryType), startTime, duration) {}
  String initiatorType() const { return initiatorType_; }
  double responseEnd() const { return startTime_ + duration_; }
  uint64_t transferSize() const { return 0; }
  uint64_t encodedBodySize() const { return encodedBodySize_; }
  uint64_t decodedBodySize() const { return decodedBodySize_; }
  void setSizes(uint64_t encoded, uint64_t decoded) { encodedBodySize_ = encoded, decodedBodySize_ = decoded; }
  void setInitiatorType(String t) { initiatorType_ = std::move(t); }

 protected:
  String initiatorType_ = "other";
  uint64_t encodedBodySize_ = 0, decodedBodySize_ = 0;
};

class PerformanceNavigationTiming final : public PerformanceResourceTiming {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit PerformanceNavigationTiming(String url) : PerformanceResourceTiming(std::move(url), "navigation", 0, 0) {
    initiatorType_ = "navigation";
  }
  double domInteractive() const { return domInteractive_; }
  double domContentLoadedEventStart() const { return dclStart_; }
  double domContentLoadedEventEnd() const { return dclEnd_; }
  double domComplete() const { return domComplete_; }
  double loadEventStart() const { return loadStart_; }
  double loadEventEnd() const { return loadEnd_; }
  String type() const { return "navigate"; }
  unsigned short redirectCount() const { return 0; }
  void setMilestones(double interactive, double dclStart, double dclEnd, double complete, double loadStart,
                     double loadEnd);

 private:
  double domInteractive_ = 0, dclStart_ = 0, dclEnd_ = 0, domComplete_ = 0, loadStart_ = 0, loadEnd_ = 0;
};

class PerformancePaintTiming final : public PerformanceEntry {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PerformancePaintTiming(String name, double startTime) : PerformanceEntry(std::move(name), "paint", startTime, 0) {}
};

// The callback of a PerformanceObserver.
class PerformanceObserver;
class PerformanceObserverEntryList final : public RefCounted<PerformanceObserverEntryList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit PerformanceObserverEntryList(std::vector<RefPtr<PerformanceEntry>> entries) : entries_(std::move(entries)) {}
  std::vector<RefPtr<PerformanceEntry>> getEntries() const { return entries_; }
  std::vector<RefPtr<PerformanceEntry>> getEntriesByType(const String& type) const;
  std::vector<RefPtr<PerformanceEntry>> getEntriesByName(const String& name, const std::optional<String>& type) const;

 private:
  std::vector<RefPtr<PerformanceEntry>> entries_;
};
class PerformanceObserverCallback : public RefCounted<PerformanceObserverCallback> {
 public:
  ~PerformanceObserverCallback() override = default;
  virtual void call(PerformanceObserverEntryList& entries, PerformanceObserver& observer) = 0;
};
struct PerformanceObserverInit {
  std::vector<String> entryTypes;
  std::optional<String> type;
  bool buffered = false;
};

class PerformanceObserver final : public RefCounted<PerformanceObserver>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<PerformanceObserver> create(dom::ExecutionContext&, RefPtr<PerformanceObserverCallback>,
                                            ExceptionState&);
  static std::vector<String> supportedEntryTypes();  // FrozenArray, sorted
  void observe(const PerformanceObserverInit&, ExceptionState&);
  void disconnect() { types_.clear(); }
  std::vector<RefPtr<PerformanceEntry>> takeRecords();
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return !types_.empty(); }

 private:
  RefPtr<PerformanceObserverCallback> callback_;
  std::vector<String> types_;
  std::vector<RefPtr<PerformanceEntry>> buffer_;
};

// docs/design/webapi.md §1.1: one per ExecutionContext; buffers entries and notifies observers (as a task).
class PerformanceTimeline final : public dom::ContextDestroyedObserver {
 public:
  static PerformanceTimeline& of(dom::ExecutionContext&);
  void queueEntry(RefPtr<PerformanceEntry> entry);
  double now() const;         // ms since timeOrigin, on the EventLoop clock
  double timeOrigin() const;  // ms since the Unix epoch of the clock origin
  const std::vector<RefPtr<PerformanceEntry>>& entries() const { return entries_; }
  void clearEntries(const String& entryType, const std::optional<String>& name);
  void contextDestroyed(dom::ExecutionContext&) override;

 private:
  explicit PerformanceTimeline(dom::ExecutionContext& context);
  dom::ExecutionContext* context_;
  double originLoopSeconds_;  // EventLoop::now() at creation
  double originWallMs_;
  std::vector<RefPtr<PerformanceEntry>> entries_;
};

struct PerformanceMarkOptions {
  js::ScriptValue detail;
  std::optional<double> startTime;
};

// HR Time §4 Performance (window.performance, self.performance in workers).
class Performance final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Performance> create(dom::ExecutionContext& context) { return adoptRef(new Performance(context)); }
  double now() const;
  double timeOrigin() const;
  JsonValue toJSON() const;
  std::vector<RefPtr<PerformanceEntry>> getEntries() const;
  std::vector<RefPtr<PerformanceEntry>> getEntriesByType(const String& type) const;
  std::vector<RefPtr<PerformanceEntry>> getEntriesByName(const String& name, const std::optional<String>& type) const;
  RefPtr<PerformanceMark> mark(const String& name, const PerformanceMarkOptions&, ExceptionState&);
  void clearMarks(const std::optional<String>& name);
  // User Timing §3.1.3 measure(name, startOrMeasureOptions, endMark) with string marks (the common form).
  RefPtr<PerformanceMeasure> measure(const String& name, const std::optional<String>& startMark,
                                     const std::optional<String>& endMark, ExceptionState&);
  void clearMeasures(const std::optional<String>& name);
  void clearResourceTimings() {}
  void setResourceTimingBufferSize(unsigned) {}

 private:
  explicit Performance(dom::ExecutionContext& context) : context_(&context) {}
  std::optional<double> markTime(const String& name) const;
  dom::ExecutionContext* context_;
};

}  // namespace web::webapi
