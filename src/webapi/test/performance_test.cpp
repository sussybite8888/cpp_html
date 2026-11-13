// High Resolution Time, User Timing, Performance Timeline observers, Resource Timing, Navigation Timing and Paint Timing
// (docs/design/webapi.md §1). Expected error texts are Chrome's (tests/probes/webapi-observers-perf/perf.js).
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/event_target.h"
#include "framework/test.h"
#include "loader/fetcher.h"
#include "webapi/console/console.h"
#include "webapi/performance/performance.h"
#include "webapi/performance/resource_timing.h"

using namespace web;
using namespace web::webapi;

namespace {

struct Env {
  RefPtr<dom::Document> doc = dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/dir/page.html")));
  RefPtr<Performance> perf;
  Env() {
    doc->eventLoop().setVirtualTime(true);
    perf = Performance::create(*doc);
  }
  void advance(double ms) { doc->eventLoop().advanceVirtualTime(ms / 1000.0); }
  void runTasks() { doc->eventLoop().runReadyTasks(); }
};

// Records the entries of every callback and the dropped count.
class Recorder final : public PerformanceObserverCallback {
 public:
  void call(PerformanceObserverEntryList& list, PerformanceObserver&, const PerformanceObserverCallbackOptions& options) override {
    std::vector<std::string> names;
    for (const auto& e : list.getEntries()) names.push_back(e->entryType().toUtf8() + ":" + e->name().toUtf8());
    batches.push_back(names);
    if (options.droppedEntriesCount) dropped = *options.droppedEntriesCount;
  }
  std::vector<std::vector<std::string>> batches;
  uint64_t dropped = 0;
};

std::string message(ExceptionState& es) { return es.message().toUtf8(); }

RefPtr<loader::Resource> dataResource(loader::ResourceFetcher& fetcher, const char* url, loader::ResourceType type) {
  loader::ResourceRequest r;
  r.url = url::URL::parse(std::string_view(url));
  r.type = type;
  return fetcher.fetchSync(r);
}

}  // namespace

TEST(UserTiming, MarkOptionsAndErrors) {
  Env e;
  ExceptionState es;
  e.advance(30);
  PerformanceMarkOptions options;
  options.startTime = 12.5;
  RefPtr<PerformanceMark> m = e.perf->mark("m", options, es);
  ASSERT_TRUE(m);
  EXPECT_NEAR(m->startTime(), 12.5, 1e-9);
  EXPECT_NEAR(m->duration(), 0, 1e-9);
  EXPECT_TRUE(m->detail().isNullOrUndefined());  // no detail: null
  EXPECT_EQ(m->entryType(), String("mark"));
  ExceptionState negative;
  PerformanceMarkOptions bad;
  bad.startTime = -1;
  EXPECT_FALSE(e.perf->mark("neg", bad, negative));
  EXPECT_TRUE(negative.kind() == ExceptionState::Kind::TypeError);
  EXPECT_EQ(message(negative), std::string("'neg' cannot have a negative start time."));
  ExceptionState timing;
  EXPECT_FALSE(e.perf->mark("navigationStart", PerformanceMarkOptions(), timing));
  EXPECT_TRUE(timing.code() == DOMExceptionCode::SyntaxError);
  EXPECT_EQ(message(timing), std::string("'navigationStart' is part of the PerformanceTiming interface, and cannot be used as a mark name."));
  EXPECT_NEAR(e.perf->mark("now", PerformanceMarkOptions(), es)->startTime(), 30.0, 1e-6);  // default: the current time
}

TEST(UserTiming, MeasureForms) {
  Env e;
  ExceptionState es;
  e.perf->mark("a", PerformanceMarkOptions(), es);
  e.advance(40);
  e.perf->mark("b", PerformanceMarkOptions(), es);
  e.advance(10);
  // measure(name, startMark, endMark)
  RefPtr<PerformanceMeasure> m = e.perf->measure("ab", String("a"), String("b"), es);
  ASSERT_TRUE(m);
  EXPECT_NEAR(m->startTime(), 0, 1e-6);
  EXPECT_NEAR(m->duration(), 40, 1e-6);
  // measure(name, startMark): to now
  m = e.perf->measure("a-now", String("a"), std::nullopt, es);
  EXPECT_NEAR(m->duration(), 50, 1e-6);
  // measure(name): from the time origin to now
  m = e.perf->measure("all", PerformanceMeasureOptions(), std::nullopt, es);
  ASSERT_TRUE(m);
  EXPECT_NEAR(m->startTime(), 0, 1e-6);
  EXPECT_NEAR(m->duration(), 50, 1e-6);
  // options: start + duration, end - duration, numbers and mark names
  PerformanceMeasureOptions o;
  o.start = std::variant<String, double>(5.0);
  o.duration = 20.0;
  m = e.perf->measure("sd", o, std::nullopt, es);
  EXPECT_NEAR(m->startTime(), 5, 1e-6);
  EXPECT_NEAR(m->duration(), 20, 1e-6);
  PerformanceMeasureOptions ed;
  ed.end = std::variant<String, double>(String("b"));
  ed.duration = 15.0;
  m = e.perf->measure("ed", ed, std::nullopt, es);
  EXPECT_NEAR(m->startTime(), 25, 1e-6);
  EXPECT_NEAR(m->duration(), 15, 1e-6);
  EXPECT_FALSE(es.hadException());
}

TEST(UserTiming, MeasureErrorsAreChromes) {
  Env e;
  auto run = [&](const String& name, const std::variant<String, PerformanceMeasureOptions>& arg, const std::optional<String>& end) {
    ExceptionState es;
    EXPECT_FALSE(e.perf->measure(name, arg, end, es));
    return std::make_pair(es.kind(), message(es));
  };
  PerformanceMeasureOptions duration;
  duration.duration = 5.0;
  auto r = run("d", duration, std::nullopt);
  EXPECT_TRUE(r.first == ExceptionState::Kind::TypeError);
  EXPECT_EQ(r.second, std::string("If a non-empty PerformanceMeasureOptions object was passed, at least one of its 'start' or 'end' properties must be present."));
  PerformanceMeasureOptions startOnly;
  startOnly.start = std::variant<String, double>(1.0);
  r = run("d", startOnly, String("mark"));
  EXPECT_EQ(r.second, std::string("If a non-empty PerformanceMeasureOptions object was passed, |end_mark| must not be passed."));
  PerformanceMeasureOptions all;
  all.start = std::variant<String, double>(1.0);
  all.end = std::variant<String, double>(2.0);
  all.duration = 3.0;
  r = run("d", all, std::nullopt);
  EXPECT_EQ(r.second, std::string("If a non-empty PerformanceMeasureOptions object was passed, it must not have all of its 'start', 'duration', and 'end' properties defined"));
  PerformanceMeasureOptions negative;
  negative.start = std::variant<String, double>(-1.0);
  r = run("d6", negative, std::nullopt);
  EXPECT_EQ(r.second, std::string("'d6' cannot have a negative time stamp."));
  r = run("d", String("nomark"), std::nullopt);
  EXPECT_TRUE(r.first == ExceptionState::Kind::DOMException);
  EXPECT_EQ(r.second, std::string("The mark 'nomark' does not exist."));
  // A PerformanceTiming attribute is a mark name for measure(): navigationStart is the time origin.
  ExceptionState es;
  RefPtr<PerformanceMeasure> m = e.perf->measure("nav", String("navigationStart"), std::nullopt, es);
  EXPECT_TRUE(m != nullptr);
  ExceptionState empty;
  EXPECT_FALSE(e.perf->measure("x", String("loadEventEnd"), std::nullopt, empty));  // not happened yet
  EXPECT_TRUE(empty.code() == DOMExceptionCode::InvalidAccessError);
}

TEST(PerformanceTimeline, EntriesAreSortedAndFiltered) {
  Env e;
  ExceptionState es;
  e.advance(5);
  e.perf->mark("late", PerformanceMarkOptions(), es);
  e.perf->measure("whole", PerformanceMeasureOptions(), std::nullopt, es);
  PerformanceMarkOptions early;
  early.startTime = 1.0;
  e.perf->mark("early", early, es);
  e.perf->mark("late", PerformanceMarkOptions(), es);
  std::vector<std::string> names;
  for (const auto& entry : e.perf->getEntries()) names.push_back(entry->entryType().toUtf8() + ":" + entry->name().toUtf8());
  // The navigation entry (start 0) first; then by startTime, ties in arrival order (marks before measures).
  ASSERT_EQ(names.size(), 5u);
  EXPECT_EQ(names[0], std::string("navigation:https://example.com/dir/page.html"));
  EXPECT_EQ(names[1], std::string("measure:whole"));
  EXPECT_EQ(names[2], std::string("mark:early"));
  EXPECT_EQ(e.perf->getEntriesByName("late", std::nullopt).size(), 2u);
  EXPECT_EQ(e.perf->getEntriesByName("late", String("measure")).size(), 0u);
  EXPECT_EQ(e.perf->getEntriesByType("zzz").size(), 0u);
  e.perf->clearMarks(String("late"));
  EXPECT_EQ(e.perf->getEntriesByType("mark").size(), 1u);
  e.perf->clearMarks(std::nullopt);
  e.perf->clearMeasures(std::nullopt);
  EXPECT_EQ(e.perf->getEntries().size(), 1u);  // only the navigation entry remains
}

TEST(PerformanceObserver, DeliveryBufferingAndModes) {
  Env e;
  ExceptionState es;
  e.perf->mark("before", PerformanceMarkOptions(), es);
  auto recorder = makeRef<Recorder>();
  RefPtr<PerformanceObserver> observer = PerformanceObserver::create(*e.doc, recorder, es);
  PerformanceObserverInit init;
  init.type = String("mark");
  init.buffered = true;
  observer->observe(init, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(recorder->batches.empty());  // delivered by a task, never synchronously
  e.perf->mark("after", PerformanceMarkOptions(), es);
  e.runTasks();
  ASSERT_EQ(recorder->batches.size(), 1u);
  ASSERT_EQ(recorder->batches[0].size(), 2u);  // one task, buffered entry and the new one together
  EXPECT_EQ(recorder->batches[0][0], std::string("mark:before"));
  EXPECT_EQ(recorder->batches[0][1], std::string("mark:after"));
  // Entry types the observer does not watch are not delivered.
  e.perf->measure("m", PerformanceMeasureOptions(), std::nullopt, es);
  e.runTasks();
  EXPECT_EQ(recorder->batches.size(), 1u);
  // takeRecords() empties the buffer so the task has nothing to deliver.
  e.perf->mark("taken", PerformanceMarkOptions(), es);
  EXPECT_EQ(observer->takeRecords().size(), 1u);
  e.runTasks();
  EXPECT_EQ(recorder->batches.size(), 1u);
  // Single and multiple mode cannot be mixed (Chrome's InvalidModificationError).
  ExceptionState mixed;
  PerformanceObserverInit types;
  types.entryTypes = std::vector<String>{String("mark")};
  observer->observe(types, mixed);
  EXPECT_TRUE(mixed.code() == DOMExceptionCode::InvalidModificationError);
  ExceptionState both;
  PerformanceObserverInit twice;
  twice.type = String("mark");
  twice.entryTypes = std::vector<String>{String("mark")};
  observer->observe(twice, both);
  EXPECT_EQ(message(both), std::string("An observe() call must not include both entryTypes and type arguments."));
  ExceptionState none;
  observer->observe(PerformanceObserverInit(), none);
  EXPECT_EQ(message(none), std::string("An observe() call must include either entryTypes or type arguments."));
  observer->disconnect();
  e.perf->mark("gone", PerformanceMarkOptions(), es);
  e.runTasks();
  EXPECT_EQ(recorder->batches.size(), 1u);
}

TEST(PerformanceObserver, UnsupportedTypesWarnAndAreIgnored) {
  Env e;
  std::vector<ConsoleMessage> messages;
  Console::setCapture(&messages);
  Console::setSink([](const ConsoleMessage&) {});
  ExceptionState es;
  auto recorder = makeRef<Recorder>();
  RefPtr<PerformanceObserver> observer = PerformanceObserver::create(*e.doc, recorder, es);
  PerformanceObserverInit init;
  init.entryTypes = std::vector<String>{String("bogus"), String("measure"), String("longtask")};
  observer->observe(init, es);
  EXPECT_FALSE(es.hadException());
  EXPECT_EQ(observer->observedTypes().size(), 1u);  // only "measure" is delivered by this engine
  PerformanceObserverInit nothing;
  nothing.entryTypes = std::vector<String>{String("bogus")};
  RefPtr<PerformanceObserver> second = PerformanceObserver::create(*e.doc, recorder, es);
  second->observe(nothing, es);
  ASSERT_EQ(messages.size(), 1u);
  EXPECT_TRUE(messages[0].level == ConsoleLevel::Warn);
  PerformanceObserverInit single;
  single.type = String("event");
  RefPtr<PerformanceObserver> third = PerformanceObserver::create(*e.doc, recorder, es);
  third->observe(single, es);
  ASSERT_EQ(messages.size(), 2u);
  EXPECT_EQ(messages[1].text, String("The entry type 'event' does not exist or isn't supported."));
  Console::setCapture(nullptr);
  Console::setSink(nullptr);
  EXPECT_TRUE(PerformanceObserver::supportedEntryTypes() ==
              (std::vector<String>{String("mark"), String("measure"), String("navigation"), String("paint"), String("resource")}));
}

TEST(PerformanceObserver, OutlivesItsDocument) {
  RefPtr<PerformanceObserver> observer;
  RefPtr<Performance> perf;
  {
    Env e;
    ExceptionState es;
    observer = PerformanceObserver::create(*e.doc, makeRef<Recorder>(), es);
    PerformanceObserverInit init;
    init.type = String("mark");
    observer->observe(init, es);
    perf = e.perf;
    e.advance(20);
    e.doc->notifyContextDestroyed();
  }
  // The document is gone: nothing dangles, the clock stays where it was and calls stay harmless.
  ExceptionState es;
  EXPECT_NEAR(perf->now(), 20.0, 1e-6);
  EXPECT_TRUE(perf->mark("late", PerformanceMarkOptions(), es) != nullptr);
  observer->disconnect();
  observer->takeRecords();
  EXPECT_TRUE(perf->getEntries().size() >= 1u);
}

TEST(ResourceTiming, BufferLimitFiresTheFullEventAndDropsTheRest) {
  Env e;
  loader::ResourceFetcher fetcher(e.doc->eventLoop());
  RefPtr<loader::Resource> data = dataResource(fetcher, "data:text/plain,hello", loader::ResourceType::Fetch);
  PerformanceTimeline& timeline = PerformanceTimeline::of(*e.doc);
  auto add = [&](const char* name) {
    loader::ResourceTimingEvent event{data, 0, 0, 0, false};
    RefPtr<PerformanceResourceTiming> entry = makeResourceTimingEntry(timeline, event, "https://example.com");
    (void)name;
    timeline.queueEntry(entry);
  };
  e.perf->setResourceTimingBufferSize(2);
  int fired = 0;
  e.perf->addEventListener(AtomicString("resourcetimingbufferfull"), makeRef<dom::NativeEventListener>([&](dom::Event&) { ++fired; }));
  auto recorder = makeRef<Recorder>();
  ExceptionState es;
  RefPtr<PerformanceObserver> observer = PerformanceObserver::create(*e.doc, recorder, es);
  PerformanceObserverInit init;
  init.type = String("resource");
  observer->observe(init, es);
  for (int i = 0; i < 4; ++i) add("r");
  e.runTasks();
  EXPECT_EQ(fired, 1);
  EXPECT_EQ(e.perf->getEntriesByType("resource").size(), 2u);  // the two that did not fit were dropped (the handler did not grow the buffer)
  // Observers still saw all four.
  size_t seen = 0;
  for (const auto& batch : recorder->batches) seen += batch.size();
  EXPECT_EQ(seen, 4u);
  e.perf->clearResourceTimings();
  EXPECT_EQ(e.perf->getEntriesByType("resource").size(), 0u);
  // A handler that raises the limit lets the waiting entries in.
  Env grow;
  PerformanceTimeline& growTimeline = PerformanceTimeline::of(*grow.doc);
  Performance* growPerf = grow.perf.get();
  growPerf->setResourceTimingBufferSize(1);
  growPerf->addEventListener(AtomicString("resourcetimingbufferfull"),
                             makeRef<dom::NativeEventListener>([growPerf](dom::Event&) { growPerf->setResourceTimingBufferSize(10); }));
  for (int i = 0; i < 3; ++i) {
    loader::ResourceTimingEvent event{data, 0, 0, 0, false};
    growTimeline.queueEntry(makeResourceTimingEntry(growTimeline, event, "https://example.com"));
  }
  grow.runTasks();
  EXPECT_EQ(growPerf->getEntriesByType("resource").size(), 3u);
}

TEST(ResourceTiming, FieldsAndTheCrossOriginRestriction) {
  Env e;
  loader::ResourceFetcher fetcher(e.doc->eventLoop());
  const auto path = std::filesystem::temp_directory_path() / "cpp_html_resource_timing_test.txt";
  {
    std::ofstream out(path);
    out << "0123456789";
  }
  loader::ResourceRequest request;
  request.url = url::URL::parse(std::string_view("file://" + path.string()));
  request.type = loader::ResourceType::Script;
  RefPtr<loader::Resource> file = fetcher.fetchSync(request);
  std::filesystem::remove(path);
  ASSERT_TRUE(file->isLoaded());
  PerformanceTimeline& timeline = PerformanceTimeline::of(*e.doc);
  e.advance(10);
  const double now = e.doc->eventLoop().now();
  loader::ResourceTimingEvent event{file, now - 0.004, now - 0.002, now, false};
  RefPtr<PerformanceResourceTiming> same = makeResourceTimingEntry(timeline, event, "null");  // a file: origin is opaque
  EXPECT_EQ(same->name().toUtf8(), request.url.serialize());
  EXPECT_EQ(same->initiatorType(), String("script"));
  EXPECT_NEAR(same->startTime(), 6.0, 0.11);
  EXPECT_NEAR(same->duration(), 4.0, 0.21);
  EXPECT_EQ(same->decodedBodySize(), 10u);
  EXPECT_EQ(same->encodedBodySize(), 10u);
  EXPECT_NEAR(same->responseEnd(), 10.0, 0.11);
  EXPECT_TRUE(same->responseStart() >= same->fetchStart());
  // Another origin without Timing-Allow-Origin: only the times a page could measure itself stay (Resource Timing 2 §4.5).
  RefPtr<PerformanceResourceTiming> cross = makeResourceTimingEntry(timeline, event, "https://other.example");
  EXPECT_EQ(cross->initiatorType(), String("script"));
  EXPECT_NEAR(cross->responseEnd(), 10.0, 0.11);
  EXPECT_EQ(cross->encodedBodySize(), 0u);
  EXPECT_EQ(cross->decodedBodySize(), 0u);
  EXPECT_EQ(cross->transferSize(), 0u);
  EXPECT_EQ(cross->requestStart(), 0.0);
  EXPECT_EQ(cross->responseStart(), 0.0);
  EXPECT_EQ(cross->responseStatus(), 0);
  EXPECT_TRUE(cross->contentType().isEmpty());
}

TEST(ResourceTiming, WhichFetchesAreReported) {
  Env e;
  loader::ResourceFetcher fetcher(e.doc->eventLoop());
  // Chrome reports http(s) fetches only (a refused connection too: the entry has no response).
  EXPECT_FALSE(reportsResourceTiming(*dataResource(fetcher, "data:text/plain,x", loader::ResourceType::Fetch)));
  EXPECT_FALSE(reportsResourceTiming(*dataResource(fetcher, "about:blank", loader::ResourceType::Frame)));
  EXPECT_FALSE(reportsResourceTiming(*dataResource(fetcher, "file:///no/such/file.png", loader::ResourceType::Image)));
  EXPECT_FALSE(reportsResourceTiming(*dataResource(fetcher, "http://127.0.0.1:9/a.png", loader::ResourceType::MainDocument)));  // a navigation
  RefPtr<loader::Resource> refused = dataResource(fetcher, "http://127.0.0.1:9/a.png", loader::ResourceType::Image);
  EXPECT_TRUE(reportsResourceTiming(*refused));
}

TEST(ResourceTiming, TheFetcherCallsTheSinkOncePerFetch) {
  Env e;
  loader::ResourceFetcher fetcher(e.doc->eventLoop());
  std::vector<std::string> urls;
  loader::setResourceTimingSink(fetcher, [&](const loader::ResourceTimingEvent& ev) {
    urls.push_back(ev.resource->request().url.serialize());
    EXPECT_TRUE(ev.endTime >= ev.startTime);
  });
  dataResource(fetcher, "data:text/plain,one", loader::ResourceType::Fetch);
  dataResource(fetcher, "file:///no/such/file.png", loader::ResourceType::Image);
  EXPECT_EQ(urls.size(), 2u);
  loader::setResourceTimingSink(fetcher, nullptr);
  dataResource(fetcher, "data:text/plain,two", loader::ResourceType::Fetch);
  EXPECT_EQ(urls.size(), 2u);
}

TEST(NavigationTiming, EntryLegacyTimingAndPaint) {
  Env e;
  PerformanceTimeline& timeline = PerformanceTimeline::of(*e.doc);
  // A document that was never fetched (about:blank): the entry exists, the legacy fetch phases read 0.
  PerformanceNavigationTiming& placeholder = timeline.navigationEntry();
  EXPECT_EQ(placeholder.entryType(), String("navigation"));
  EXPECT_EQ(placeholder.initiatorType(), String("navigation"));
  EXPECT_EQ(e.perf->timing().fetchStart(), 0u);
  EXPECT_EQ(e.perf->timing().responseEnd(), 0u);
  EXPECT_EQ(e.perf->timing().loadEventEnd(), 0u);
  EXPECT_EQ(e.perf->timing().navigationStart(), static_cast<uint64_t>(e.perf->timeOrigin()));
  // The document is fetched and loads.
  ResourceTimingInfo info;
  info.fetchStart = 0;
  info.responseStart = 0;
  info.responseEnd = 3;
  info.encodedBodySize = 100;
  info.responseStatus = 200;
  timeline.setNavigationInfo(info, NavigationTimingType::Reload, 1);
  e.advance(4);
  timeline.recordMilestone(PerformanceTimeline::Milestone::DOMInteractive, e.doc->eventLoop().now());
  e.advance(1);
  timeline.recordMilestone(PerformanceTimeline::Milestone::DOMContentLoadedStart, e.doc->eventLoop().now());
  timeline.recordMilestone(PerformanceTimeline::Milestone::DOMContentLoadedEnd, e.doc->eventLoop().now());
  e.advance(5);
  timeline.recordMilestone(PerformanceTimeline::Milestone::DOMComplete, e.doc->eventLoop().now());
  timeline.recordMilestone(PerformanceTimeline::Milestone::LoadStart, e.doc->eventLoop().now());
  e.advance(1);
  timeline.recordMilestone(PerformanceTimeline::Milestone::LoadEnd, e.doc->eventLoop().now());
  PerformanceNavigationTiming& entry = timeline.navigationEntry();
  EXPECT_EQ(&entry, &placeholder);  // one live entry
  EXPECT_NEAR(entry.domInteractive(), 4, 0.11);
  EXPECT_NEAR(entry.domContentLoadedEventStart(), 5, 0.11);
  EXPECT_NEAR(entry.domComplete(), 10, 0.11);
  EXPECT_NEAR(entry.loadEventStart(), 10, 0.11);
  EXPECT_NEAR(entry.loadEventEnd(), 11, 0.11);
  EXPECT_NEAR(entry.duration(), 11, 0.11);  // duration is loadEventEnd
  EXPECT_TRUE(entry.type() == NavigationTimingType::Reload);
  EXPECT_EQ(entry.redirectCount(), 1u);
  EXPECT_EQ(entry.responseStatus(), 200u);
  EXPECT_EQ(e.perf->navigation().type(), 1u);
  EXPECT_EQ(e.perf->navigation().redirectCount(), 1u);
  EXPECT_NEAR(static_cast<double>(e.perf->timing().loadEventEnd()), static_cast<double>(e.perf->timing().navigationStart() + 11), 1.0);
  EXPECT_TRUE(e.perf->timing().fetchStart() >= e.perf->timing().navigationStart());
  EXPECT_EQ(e.perf->getEntriesByType("navigation").size(), 1u);
  // Paint Timing §3.1: each paint entry once.
  timeline.recordPaint(false, e.doc->eventLoop().now());
  timeline.recordPaint(true, e.doc->eventLoop().now());
  timeline.recordPaint(true, e.doc->eventLoop().now());
  ASSERT_EQ(e.perf->getEntriesByType("paint").size(), 2u);
  EXPECT_EQ(e.perf->getEntriesByName("first-paint", String("paint")).size(), 1u);
  EXPECT_EQ(e.perf->getEntriesByName("first-contentful-paint", std::nullopt).size(), 1u);
}

TEST(HighResolutionTime, ClockFollowsTheLoopAndTheOriginIsCoarse) {
  Env e;
  const double t0 = e.perf->now();
  e.advance(0.0777);  // 77.7 microseconds
  EXPECT_NEAR(e.perf->now() - t0, 0.0777, 1e-6);
  e.advance(12.3456);
  EXPECT_NEAR(e.perf->now() - t0, 12.4233, 1e-6);
  const double origin = e.perf->timeOrigin() * 10.0;
  EXPECT_NEAR(origin, std::floor(origin + 0.5), 1e-3);  // a multiple of 0.1 ms
  EXPECT_TRUE(e.perf->timeOrigin() > 1.0e12);           // epoch milliseconds
}
