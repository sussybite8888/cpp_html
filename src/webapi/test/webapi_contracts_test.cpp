// Wave-0 webapi contracts (docs/design/webapi.md §1, §1.1): the real parts of the area headers (storage areas,
// URL objects, encoding, Headers, Blob, the event-stream parser, crypto, performance, message ports) and the
// observer controllers' neutral behaviour.
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "dom/document.h"
#include "framework/test.h"
#include "webapi/crypto/crypto.h"
#include "webapi/encoding/text_encoding.h"
#include "webapi/eventsource/event_source.h"
#include "webapi/fetch/fetch.h"
#include "webapi/file/blob.h"
#include "webapi/formdata/form_data.h"
#include "webapi/messaging/messaging.h"
#include "webapi/observers/observers.h"
#include "webapi/performance/performance.h"
#include "webapi/storage/storage.h"
#include "webapi/url/dom_url.h"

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

TEST(DOMURL, ParseSettersAndSearchParams) {
  RefPtr<dom::Document> doc = makeDocument();
  IgnoredExceptionState es;
  RefPtr<DOMURL> u = DOMURL::create(*doc, "b?x=1&y=2#f", String("https://example.com/a/"), es);
  ASSERT_TRUE(u);
  EXPECT_EQ(u->href(), String("https://example.com/a/b?x=1&y=2#f"));
  EXPECT_EQ(u->searchParams().get("y"), String("2"));
  u->searchParams().append("z", "a b");
  EXPECT_EQ(u->search(), String("?x=1&y=2&z=a+b"));
  u->setSearch("q=7");
  EXPECT_EQ(u->searchParams().get("q"), String("7"));
  EXPECT_FALSE(DOMURL::canParse(*doc, "not a url", std::nullopt));
  ExceptionState bad;
  EXPECT_FALSE(DOMURL::create(*doc, "::", std::nullopt, bad));
  EXPECT_TRUE(bad.hadException());
  RefPtr<DOMURL> file = DOMURL::create(*doc, "file:///tmp/x.html", std::nullopt, es);
  EXPECT_EQ(file->origin(), String("file://"));  // Chrome (ARCHITECTURE.md §12)
}

TEST(URLSearchParams, SetSortAndDelete) {
  RefPtr<dom::Document> doc = makeDocument();
  IgnoredExceptionState es;
  RefPtr<URLSearchParams> p = URLSearchParams::create(*doc, String("?c=3&a=1&c=4&b=2"), es);
  p->set("c", "5");
  EXPECT_EQ(p->toString(), String("c=5&a=1&b=2"));
  p->sort();
  EXPECT_EQ(p->toString(), String("a=1&b=2&c=5"));
  p->remove("b", std::nullopt);
  EXPECT_FALSE(p->has("b", std::nullopt));
  EXPECT_EQ(p->size(), 2u);
}

TEST(TextEncoding, EncodeIntoAndStreamingDecode) {
  RefPtr<dom::Document> doc = makeDocument();
  IgnoredExceptionState es;
  RefPtr<TextEncoder> encoder = TextEncoder::create(*doc, es);
  Bytes bytes = encoder->encode(u"hé\U0001F600");
  EXPECT_EQ(bytes.size(), 1u + 2u + 4u);
  uint8_t small[4];
  TextEncoderEncodeIntoResult r = encoder->encodeInto(u"é\U0001F600", std::span<uint8_t>(small, 4));
  EXPECT_EQ(r.read, 1u);  // the emoji does not fit after the 2-byte character
  EXPECT_EQ(r.written, 2u);
  RefPtr<TextDecoder> decoder = TextDecoder::create(*doc, "utf-8", TextDecoderOptions(), es);
  ASSERT_TRUE(decoder);
  EXPECT_EQ(decoder->encoding(), String("utf-8"));
  Bytes first(bytes.begin(), bytes.begin() + 4), rest(bytes.begin() + 4, bytes.end());
  String a = decoder->decode(first, TextDecodeOptions{true}, es);
  String b = decoder->decode(rest, TextDecodeOptions{false}, es);
  EXPECT_EQ(a + b, String(u"hé\U0001F600"));
  ExceptionState badLabel;
  EXPECT_FALSE(TextDecoder::create(*doc, "no-such-encoding", TextDecoderOptions(), badLabel));
  EXPECT_TRUE(badLabel.hadException());
}

TEST(Headers, GuardsAndSortedCombinedIteration) {
  RefPtr<dom::Document> doc = makeDocument();
  IgnoredExceptionState es;
  RefPtr<Headers> h = Headers::create(*doc, std::nullopt, es);
  h->append("X-B", " 2 ", es);
  h->append("x-a", "1", es);
  h->append("X-B", "3", es);
  ASSERT_EQ(h->pairCount(), 2u);
  EXPECT_EQ(h->pairAt(0).first, std::string("x-a"));
  EXPECT_EQ(h->pairAt(1).second, std::string("2, 3"));
  ExceptionState invalid;
  h->append("bad name", "v", invalid);
  EXPECT_TRUE(invalid.hadException());
  h->setGuard(Headers::Guard::Request);
  h->append("Cookie", "a=b", es);  // forbidden request header: dropped silently
  EXPECT_FALSE(h->has("cookie", es));
}

TEST(Blob, SliceAndType) {
  RefPtr<dom::Document> doc = makeDocument();
  IgnoredExceptionState es;
  BlobPropertyBag bag;
  bag.type = "Text/Plain";
  RefPtr<Blob> blob = Blob::create(*doc, {String("hello "), Bytes{'w', 'o'}, String("rld")}, bag, es);
  EXPECT_EQ(blob->size(), 11u);
  EXPECT_EQ(blob->type(), String("text/plain"));
  RefPtr<Blob> tail = blob->slice(-5, std::nullopt, std::nullopt);
  ASSERT_TRUE(tail->data());
  EXPECT_EQ(std::string(tail->data()->bytes().begin(), tail->data()->bytes().end()), std::string("world"));
  EXPECT_EQ(tail->type(), String(""));
}

TEST(FormData, EntriesAndMultipart) {
  RefPtr<FormData> form = FormData::create();
  form->append("a", "1");
  form->append("a", "2");
  form->set("b", "x\ny");
  EXPECT_EQ(form->getAll("a").size(), 2u);
  form->set("a", "3");
  EXPECT_EQ(form->getAll("a").size(), 1u);
  std::string type;
  Bytes body = encodeMultipart(form->entries(), type, "BOUNDARY");
  EXPECT_EQ(type, std::string("multipart/form-data; boundary=BOUNDARY"));
  std::string text(body.begin(), body.end());
  EXPECT_TRUE(text.find("name=\"b\"\r\n\r\nx\r\ny\r\n") != std::string::npos);
  EXPECT_EQ(encodeUrlEncoded(form->entries()), std::string("a=3&b=x%0Ay"));
}

TEST(EventStreamParser, FieldsAndDispatch) {
  EventStreamParser parser;
  std::vector<EventStreamParser::Event> events = parser.feed("data: one\r\ndata: two\n\n: comment\nevent: ping\nid: 7\ndata");
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].type, String("message"));
  EXPECT_EQ(events[0].data, String("one\ntwo"));
  events = parser.feed("\nretry: 1500\n\n");
  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events[0].type, String("ping"));
  EXPECT_EQ(events[0].data, String(""));
  EXPECT_EQ(events[0].lastEventId, String("7"));
  EXPECT_EQ(parser.retryMs().value_or(0), 1500u);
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

TEST(Performance, MarksMeasuresOnTheLoopClock) {
  RefPtr<dom::Document> doc = makeDocument();
  doc->eventLoop().setVirtualTime(true);
  RefPtr<Performance> perf = Performance::create(*doc);
  IgnoredExceptionState es;
  double t0 = perf->now();
  perf->mark("start", PerformanceMarkOptions(), es);
  doc->eventLoop().advanceVirtualTime(0.25);
  EXPECT_NEAR(perf->now() - t0, 250.0, 1e-6);
  perf->mark("end", PerformanceMarkOptions(), es);
  RefPtr<PerformanceMeasure> m = perf->measure("span", String("start"), String("end"), es);
  ASSERT_TRUE(m);
  EXPECT_NEAR(m->duration(), 250.0, 1e-6);
  EXPECT_EQ(perf->getEntriesByType("mark").size(), 2u);
  ExceptionState missing;
  EXPECT_FALSE(perf->measure("x", String("nope"), std::nullopt, missing));
  EXPECT_TRUE(missing.hadException());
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

TEST(ObserverControllers, NeutralWithoutGeometry) {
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
  EXPECT_TRUE(observer->takeRecords().empty());
  observer->disconnect();
  EXPECT_FALSE(io.needsUpdate());
  ExceptionState badThreshold;
  IntersectionObserverInit init;
  init.threshold = {1.5};
  EXPECT_FALSE(IntersectionObserver::create(*doc, nullptr, init, badThreshold));
  EXPECT_TRUE(badThreshold.hadException());
}
