// HR Time and the Performance Timeline. Wave 0 (w0-webapi-browser): PerformanceTimeline (webapi.md §1.1) is real
// on the EventLoop clock; marks are buffered; measures, observers and the entry-type filters are stubs.
// Owner: webapi-observers-perf.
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
  return out;
}
std::unordered_map<dom::ExecutionContext*, std::unique_ptr<PerformanceTimeline>>& timelines() {
  static auto* map = new std::unordered_map<dom::ExecutionContext*, std::unique_ptr<PerformanceTimeline>>();
  return *map;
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
std::vector<String> PerformanceObserver::supportedEntryTypes() { return {"mark", "measure", "navigation", "paint", "resource"}; }
void PerformanceObserver::observe(const PerformanceObserverInit& init, ExceptionState&) {
  types_ = init.type ? std::vector<String>{*init.type} : init.entryTypes;
}
std::vector<RefPtr<PerformanceEntry>> PerformanceObserver::takeRecords() {
  std::vector<RefPtr<PerformanceEntry>> out;
  out.swap(buffer_);
  return out;
}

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
// HR Time §5.1 "current high resolution time": ms since the time origin on the loop clock (virtual headless).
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

double Performance::now() const { return PerformanceTimeline::of(*context_).now(); }
double Performance::timeOrigin() const { return PerformanceTimeline::of(*context_).timeOrigin(); }
JsonValue Performance::toJSON() const {
  JsonValue o = JsonValue::object();
  o.set("timeOrigin", timeOrigin());
  return o;
}
std::vector<RefPtr<PerformanceEntry>> Performance::getEntries() const { return PerformanceTimeline::of(*context_).entries(); }
std::vector<RefPtr<PerformanceEntry>> Performance::getEntriesByType(const String& type) const {
  return filter(PerformanceTimeline::of(*context_).entries(), std::nullopt, type);
}
std::vector<RefPtr<PerformanceEntry>> Performance::getEntriesByName(const String& name,
                                                                    const std::optional<String>& type) const {
  return filter(PerformanceTimeline::of(*context_).entries(), name, type);
}
RefPtr<PerformanceMark> Performance::mark(const String& name, const PerformanceMarkOptions& options, ExceptionState&) {
  auto entry = makeRef<PerformanceMark>(name, options.startTime.value_or(now()), options.detail);
  PerformanceTimeline::of(*context_).queueEntry(entry);
  return entry;
}
void Performance::clearMarks(const std::optional<String>& name) { PerformanceTimeline::of(*context_).clearEntries("mark", name); }
void Performance::clearMeasures(const std::optional<String>& name) {
  PerformanceTimeline::of(*context_).clearEntries("measure", name);
}
std::optional<double> Performance::markTime(const String&) const { return std::nullopt; }
RefPtr<PerformanceMeasure> Performance::measure(const String& name, const std::optional<String>&,
                                                const std::optional<String>&, ExceptionState&) {
  auto entry = makeRef<PerformanceMeasure>(name, 0, now(), js::ScriptValue::null());
  PerformanceTimeline::of(*context_).queueEntry(entry);
  return entry;
}

}  // namespace web::webapi
