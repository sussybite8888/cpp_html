// Wave-0 webapi contracts (docs/design/webapi.md §1.1): the parts that are real in wave 0 (storage areas, the
// performance timeline, message port channels, the injectable crypto source) and the observer controllers' neutral
// behaviour.
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "dom/document.h"
#include "framework/test.h"
#include "webapi/crypto/crypto.h"
#include "webapi/messaging/messaging.h"
#include "webapi/observers/observers.h"
#include "webapi/performance/performance.h"
#include "webapi/storage/storage.h"
#include "webapi/streams/streams.h"

using namespace web;
using namespace web::webapi;

namespace {
RefPtr<dom::Document> makeDocument(const char* u = "https://example.com/dir/page.html") {
  return dom::Document::createHTML(url::URL::parse(std::string_view(u)));
}
}  // namespace

TEST(StorageArea, OrderQuotaAndRemoval) {
  StorageArea area;
  IgnoredExceptionState es;
  EXPECT_TRUE(area.setItem("b", "1", es));
  EXPECT_TRUE(area.setItem("a", "2", es));
  EXPECT_TRUE(area.setItem("b", "3", es));
  ASSERT_EQ(area.length(), 2u);
  EXPECT_EQ(area.key(0), String("b"));  // insertion order
  EXPECT_EQ(area.getItem("b"), String("3"));
  EXPECT_TRUE(area.getItem("missing").isNull());
  EXPECT_TRUE(area.key(5).isNull());
  // HTML §12.2.1: QuotaExceededError at 5 MB (UTF-16 code units * 2), the area unchanged.
  std::u16string big(StorageArea::kQuotaBytes / 2, u'x');
  ExceptionState quota;
  EXPECT_FALSE(area.setItem("big", String(StringView(big)), quota));
  EXPECT_TRUE(quota.hadException());
  EXPECT_EQ(area.length(), 2u);
  area.removeItem("b");
  EXPECT_EQ(area.length(), 1u);
  area.clear();
  EXPECT_EQ(area.length(), 0u);
}

TEST(StorageNamespace, AreasPerStorageKey) {
  StorageNamespace ns;
  RefPtr<StorageArea> a = ns.localArea("file://");
  RefPtr<StorageArea> b = ns.localArea("file://");
  RefPtr<StorageArea> c = ns.localArea("https://example.com");
  EXPECT_EQ(a.get(), b.get());  // every file: document shares "file://" (ARCHITECTURE.md §12)
  EXPECT_NE(a.get(), c.get());
  EXPECT_NE(ns.sessionArea("file://", 1).get(), ns.sessionArea("file://", 2).get());
  EXPECT_NE(ns.sessionArea("file://", 1).get(), a.get());
}

TEST(Crypto, RandomUUIDAndDeterministicSource) {
  Crypto::setRandomSource(Crypto::deterministicSource(42));
  auto crypto = makeRef<Crypto>();
  String a = crypto->randomUUID();
  ASSERT_EQ(a.length(), 36u);
  EXPECT_EQ(a[14], u'4');
  EXPECT_TRUE(a[19] == u'8' || a[19] == u'9' || a[19] == u'a' || a[19] == u'b');
  Crypto::setRandomSource(Crypto::deterministicSource(42));
  EXPECT_EQ(crypto->randomUUID(), a);
  std::vector<uint8_t> big(65537);
  ExceptionState quota;
  crypto->getRandomValues(big, quota);
  EXPECT_TRUE(quota.hadException());
  Crypto::setRandomSource(nullptr);
}

TEST(Performance, TimelineOnTheLoopClock) {
  RefPtr<dom::Document> doc = makeDocument();
  doc->eventLoop().setVirtualTime(true);
  RefPtr<Performance> perf = Performance::create(*doc);
  IgnoredExceptionState es;
  double t0 = perf->now();
  perf->mark("start", PerformanceMarkOptions(), es);
  doc->eventLoop().advanceVirtualTime(0.25);
  EXPECT_NEAR(perf->now() - t0, 250.0, 1e-6);
  perf->mark("end", PerformanceMarkOptions(), es);
  EXPECT_EQ(perf->getEntriesByType("mark").size(), 2u);
  EXPECT_NEAR(perf->getEntriesByName("end", std::nullopt)[0]->startTime() - t0, 250.0, 1e-6);
  perf->clearMarks(std::nullopt);
  EXPECT_EQ(perf->getEntriesByType("mark").size(), 0u);
}

TEST(MessagePort, MessagesQueueUntilStartAndArriveAsTasks) {
  RefPtr<dom::Document> doc = makeDocument();
  IgnoredExceptionState es;
  RefPtr<MessageChannel> channel = MessageChannel::create(*doc, es);
  int received = 0;
  channel->port2()->addEventListener(AtomicString("message"),
                                     makeRef<dom::NativeEventListener>([&](dom::Event&) { ++received; }));
  channel->port1()->postMessage(js::ScriptValue(), {}, es);
  doc->eventLoop().runReadyTasks();
  EXPECT_EQ(received, 0);  // the port message queue is disabled until start()
  channel->port2()->start();
  EXPECT_EQ(received, 0);  // delivered as a task, not synchronously
  doc->eventLoop().runReadyTasks();
  EXPECT_EQ(received, 1);
  channel->port2()->close();
  channel->port1()->postMessage(js::ScriptValue(), {}, es);
  doc->eventLoop().runReadyTasks();
  EXPECT_EQ(received, 1);
}

TEST(ObserverControllers, DocumentsWithoutLayout) {
  RefPtr<dom::Document> doc = makeDocument();
  ResizeObserverController& ro = ResizeObserverController::of(*doc);
  EXPECT_EQ(&ro, &ResizeObserverController::of(*doc));
  ro.gatherActiveObservationsAtDepth(0);
  EXPECT_FALSE(ro.hasActiveObservations());
  EXPECT_FALSE(ro.hasSkippedObservations());
  IntersectionObserverController& io = IntersectionObserverController::of(*doc);
  EXPECT_FALSE(io.needsUpdate());
  IgnoredExceptionState es;
  RefPtr<IntersectionObserver> observer = IntersectionObserver::create(*doc, nullptr, IntersectionObserverInit(), es);
  RefPtr<dom::Element> target = doc->createElement(AtomicString("div"), es);
  observer->observe(*target);
  EXPECT_TRUE(io.needsUpdate());
  io.updateObservations(*doc, 0);
  // A target with no layout box is reported once as not intersecting (Intersection Observer §3.2.9; the geometry itself is
  // tested in observers_test.cpp).
  std::vector<RefPtr<IntersectionObserverEntry>> records = observer->takeRecords();
  ASSERT_EQ(records.size(), 1u);
  EXPECT_FALSE(records[0]->isIntersecting());
  observer->disconnect();
  EXPECT_FALSE(io.needsUpdate());
}

// Streams §5.2.4 "acquire a writable stream default writer": a second writer throws until the first releases.
TEST(WritableStream, WriterLocksTheStream) {
  RefPtr<dom::Document> doc = makeDocument();
  IgnoredExceptionState ignored;
  RefPtr<WritableStream> stream = WritableStream::create(*doc, js::ScriptValue(), QueuingStrategy(), ignored);
  ExceptionState first;
  RefPtr<WritableStreamDefaultWriter> writer = stream->getWriter(first);
  ASSERT_TRUE(writer);
  EXPECT_TRUE(stream->locked());
  ExceptionState second;
  EXPECT_FALSE(stream->getWriter(second));
  EXPECT_TRUE(second.hadException());
  writer->releaseLock();
  EXPECT_FALSE(stream->locked());
  ExceptionState third;
  EXPECT_TRUE(stream->getWriter(third));
  EXPECT_FALSE(third.hadException());
}
