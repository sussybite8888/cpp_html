// HR Time, Performance Timeline and User Timing. Wave-0 subset (w0-webapi-browser); owner: webapi-observers-perf.
#include "webapi/performance/performance.h"

#include <algorithm>
#include <memory>
#include <unordered_map>

#include "base/event_loop.h"
#include "base/time.h"

namespace web::webapi {

JsonValue PerformanceEntry::toJSON() const {
  JsonValue o = JsonValue::object();
  o.set("name", name_.toUtf8());
  o.set("entryType", entryType_.toUtf8());
  o.set("startTime", startTime_);
  o.set("duration", duration_);
  return o;
}

void PerformanceNavigationTiming::setMilestones(double interactive, double dclStart, double dclEnd, double complete,
                                                double loadStart, double loadEnd) {
  domInteractive_ = interactive, dclStart_ = dclStart, dclEnd_ = dclEnd, domComplete_ = complete;
  loadStart_ = loadStart, loadEnd_ = loadEnd;
  duration_ = loadEnd;
}

namespace {
std::vector<RefPtr<PerformanceEntry>> filter(const std::vector<RefPtr<PerformanceEntry>>& all,
                                             const std::optional<String>& name, const std::optional<String>& type) {
  std::vector<RefPtr<PerformanceEntry>> out;
  for (const auto& e : all)
    if ((!name || e->name() == *name) && (!type || e->entryType() == *type)) out.push_back(e);
  // Performance Timeline §3.1: sorted by startTime (stable, so insertion order breaks ties).
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a->startTime() < b->startTime(); });
  return out;
}
}  // namespace

std::vector<RefPtr<PerformanceEntry>> PerformanceObserverEntryList::getEntriesByType(const String& type) const {
  return filter(entries_, std::nullopt, type);
}
std::vector<RefPtr<PerformanceEntry>> PerformanceObserverEntryList::getEntriesByName(
    const String& name, const std::optional<String>& type) const {
  return filter(entries_, name, type);
}

RefPtr<PerformanceObserver> PerformanceObserver::create(dom::ExecutionContext&, RefPtr<PerformanceObserverCallback> cb,
                                                        ExceptionState&) {
  auto observer = makeRef<PerformanceObserver>();
  observer->callback_ = std::move(cb);
  return observer;
}

std::vector<String> PerformanceObserver::supportedEntryTypes() {
  return {"mark", "measure", "navigation", "paint", "resource"};
}

// Performance Timeline §3.3.1 observe(): entryTypes and type are mutually exclusive (TypeError).
void PerformanceObserver::observe(const PerformanceObserverInit& init, ExceptionState& es) {
  if (init.entryTypes.empty() && !init.type) {
    es.throwTypeError(String("Failed to execute 'observe' on 'PerformanceObserver': An observe() call must include either entryTypes or type arguments."));
    return;
  }
  if (!init.entryTypes.empty() && init.type) {
    es.throwTypeError(String("Failed to execute 'observe' on 'PerformanceObserver': An observe() call must not include both entryTypes and type arguments."));
    return;
  }
  if (init.type)
    types_.push_back(*init.type);
  else
    types_ = init.entryTypes;
}

std::vector<RefPtr<PerformanceEntry>> PerformanceObserver::takeRecords() {
  std::vector<RefPtr<PerformanceEntry>> out;
  out.swap(buffer_);
  return out;
}

// --- PerformanceTimeline ----------------------------------------------------------------------------------

namespace {
std::unordered_map<dom::ExecutionContext*, std::unique_ptr<PerformanceTimeline>>& timelines() {
  static auto* map = new std::unordered_map<dom::ExecutionContext*, std::unique_ptr<PerformanceTimeline>>();
  return *map;
}
}  // namespace

PerformanceTimeline::PerformanceTimeline(dom::ExecutionContext& context)
    : context_(&context), originLoopSeconds_(context.eventLoop().now()), originWallMs_(wallClockNow()) {}

PerformanceTimeline& PerformanceTimeline::of(dom::ExecutionContext& context) {
  auto& map = timelines();
  auto it = map.find(&context);
  if (it != map.end()) return *it->second;
  std::unique_ptr<PerformanceTimeline> timeline(new PerformanceTimeline(context));
  PerformanceTimeline& result = *timeline;
  map.emplace(&context, std::move(timeline));
  context.addContextDestroyedObserver(&result);
  return result;
}

void PerformanceTimeline::contextDestroyed(dom::ExecutionContext& context) { timelines().erase(&context); }

// HR Time §5.1 "current high resolution time" relative to the time origin.
double PerformanceTimeline::now() const { return (context_->eventLoop().now() - originLoopSeconds_) * 1000.0; }
double PerformanceTimeline::timeOrigin() const { return originWallMs_; }

void PerformanceTimeline::queueEntry(RefPtr<PerformanceEntry> entry) {
  if (entry) entries_.push_back(std::move(entry));
}

void PerformanceTimeline::clearEntries(const String& entryType, const std::optional<String>& name) {
  entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                [&](const auto& e) { return e->entryType() == entryType && (!name || e->name() == *name); }),
                 entries_.end());
}

// --- Performance --------------------------------------------------------------------------------------------

double Performance::now() const { return PerformanceTimeline::of(*context_).now(); }
double Performance::timeOrigin() const { return PerformanceTimeline::of(*context_).timeOrigin(); }

JsonValue Performance::toJSON() const {
  JsonValue o = JsonValue::object();
  o.set("timeOrigin", timeOrigin());
  return o;
}

std::vector<RefPtr<PerformanceEntry>> Performance::getEntries() const {
  return filter(PerformanceTimeline::of(*context_).entries(), std::nullopt, std::nullopt);
}
std::vector<RefPtr<PerformanceEntry>> Performance::getEntriesByType(const String& type) const {
  return filter(PerformanceTimeline::of(*context_).entries(), std::nullopt, type);
}
std::vector<RefPtr<PerformanceEntry>> Performance::getEntriesByName(const String& name,
                                                                    const std::optional<String>& type) const {
  return filter(PerformanceTimeline::of(*context_).entries(), name, type);
}

// User Timing §3.1.1 mark(): a negative startTime is a TypeError.
RefPtr<PerformanceMark> Performance::mark(const String& name, const PerformanceMarkOptions& options, ExceptionState& es) {
  if (options.startTime && *options.startTime < 0) {
    es.throwTypeError(String("Failed to execute 'mark' on 'Performance': '") + name + "' cannot have a negative start time.");
    return nullptr;
  }
  auto entry = makeRef<PerformanceMark>(name, options.startTime ? *options.startTime : now(), options.detail);
  PerformanceTimeline::of(*context_).queueEntry(entry);
  return entry;
}

void Performance::clearMarks(const std::optional<String>& name) { PerformanceTimeline::of(*context_).clearEntries("mark", name); }
void Performance::clearMeasures(const std::optional<String>& name) {
  PerformanceTimeline::of(*context_).clearEntries("measure", name);
}

std::optional<double> Performance::markTime(const String& name) const {
  std::optional<double> t;
  for (const auto& e : PerformanceTimeline::of(*context_).entries())
    if (e->entryType() == "mark" && e->name() == name) t = e->startTime();  // the most recent mark wins
  return t;
}

// User Timing §3.1.3 "convert a mark to a timestamp": an unknown mark is a SyntaxError DOMException.
RefPtr<PerformanceMeasure> Performance::measure(const String& name, const std::optional<String>& startMark,
                                                const std::optional<String>& endMark, ExceptionState& es) {
  double start = 0, end = now();
  if (startMark) {
    std::optional<double> t = markTime(*startMark);
    if (!t) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, String("The mark '") + *startMark + "' does not exist.");
      return nullptr;
    }
    start = *t;
  }
  if (endMark) {
    std::optional<double> t = markTime(*endMark);
    if (!t) {
      es.throwDOMException(DOMExceptionCode::SyntaxError, String("The mark '") + *endMark + "' does not exist.");
      return nullptr;
    }
    end = *t;
  }
  auto entry = makeRef<PerformanceMeasure>(name, start, end - start, js::ScriptValue::null());
  PerformanceTimeline::of(*context_).queueEntry(entry);
  return entry;
}

}  // namespace web::webapi
