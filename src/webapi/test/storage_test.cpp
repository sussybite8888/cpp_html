// Web Storage (HTML §12.2) and StorageManager (Storage Standard §6): the Chrome quota, order and accounting, the
// per-key and per-session areas, and the storage event broadcast to the other Windows of a Page. Expected values marked
// "Chrome" come from tests/probes/webapi-storage-idb/storage.js and storage_quota.js (Chrome 157).
#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "framework/test.h"
#include "loader/resource_loader.h"
#include "webapi/storage/storage.h"

using namespace web;
using namespace web::webapi;

namespace {

// A Window stand-in: an EventTarget that records the storage events it receives.
class FakeWindow final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  FakeWindow() {
    addEventListener(AtomicString("storage"), makeRef<dom::NativeEventListener>([this](dom::Event& e) {
      events.push_back(static_cast<dom::StorageEvent*>(&e));
    }));
  }
  std::vector<RefPtr<dom::StorageEvent>> events;
};

class FakeHost final : public dom::DocumentHost {
 public:
  explicit FakeHost(EventLoop& loop) : loop_(loop), fetcher_(loop) {}
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return window.get(); }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 1; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return String("test"); }
  RefPtr<FakeWindow> window = makeRef<FakeWindow>();

 private:
  EventLoop& loop_;
  loader::ResourceFetcher fetcher_;
};

StorageNamespace* g_namespace = nullptr;
StorageNamespace* resolve(dom::ExecutionContext&) { return g_namespace; }

// Two documents of one Page.
struct Pair {
  StorageNamespace ns;
  EventLoop loop;
  FakeHost hostA{loop}, hostB{loop};
  RefPtr<dom::Document> a, b;
  explicit Pair(const char* urlA = "file:///tmp/a.html", const char* urlB = "file:///tmp/b.html") {
    g_namespace = &ns;
    setStorageNamespaceResolver(&resolve);
    a = dom::Document::createHTML(url::URL::parse(std::string_view(urlA)));
    b = dom::Document::createHTML(url::URL::parse(std::string_view(urlB)));
    a->setHost(&hostA);
    b->setHost(&hostB);
  }
  ~Pair() {
    a->setHost(nullptr);
    b->setHost(nullptr);
    setStorageNamespaceResolver(nullptr);
    g_namespace = nullptr;
  }
};

}  // namespace

TEST(StorageArea, ChromeQuotaBoundary) {
  // Chrome 157: key 'k' plus a value of 5,242,879 code units fits, one more does not (5 Mi code units in all).
  StorageArea area;
  std::u16string value(StorageArea::kQuotaBytes / 2 - 1, u'x');
  ExceptionState ok;
  EXPECT_TRUE(area.setItem("k", String(StringView(value)), ok));
  EXPECT_FALSE(ok.hadException());
  value.push_back(u'x');
  ExceptionState over;
  EXPECT_FALSE(area.setItem("k", String(StringView(value)), over));
  EXPECT_TRUE(over.hadException());
  EXPECT_EQ(over.code(), DOMExceptionCode::QuotaExceededError);
  EXPECT_EQ(area.getItem("k").length(), StorageArea::kQuotaBytes / 2 - 1);  // unchanged by the failed write
  // Replacing a value counts the old one out (Chrome: replace of a full value with an equally long one works).
  std::u16string same(StorageArea::kQuotaBytes / 2 - 1, u'y');
  ExceptionState replace;
  EXPECT_TRUE(area.setItem("k", String(StringView(same)), replace));
  // A second key does not fit in the full area.
  ExceptionState second;
  EXPECT_FALSE(area.setItem("b", "yy", second));
  EXPECT_EQ(area.usedBytes(), StorageArea::kQuotaBytes);  // key 'k' + the replaced value fill the area exactly
}

TEST(StorageArea, OrderIndexAndAccounting) {
  StorageArea area;
  IgnoredExceptionState es;
  for (const char* k : {"b", "a", "c", "d"}) area.setItem(k, "1", es);
  EXPECT_EQ(area.usedBytes(), 4u * 4);
  EXPECT_TRUE(area.removeItem("a"));
  EXPECT_FALSE(area.removeItem("a"));
  EXPECT_EQ(area.key(0), String("b"));
  EXPECT_EQ(area.key(1), String("c"));  // later keys moved up, and still resolve
  EXPECT_EQ(area.getItem("d"), String("1"));
  area.setItem("c", "longer", es);
  EXPECT_EQ(area.usedBytes(), 3u * 4 + (1 + 6) * 2 - 4);
  EXPECT_TRUE(area.clear());
  EXPECT_FALSE(area.clear());
  EXPECT_EQ(area.usedBytes(), 0u);
  EXPECT_TRUE(area.getItem("b").isNull());
  // Strings with lone surrogates and NUL are keys like any other.
  std::u16string odd = u"a\0b\xD800";
  odd.resize(4);
  area.setItem(String(StringView(odd)), "v", es);
  EXPECT_EQ(area.getItem(String(StringView(odd))), String("v"));
  EXPECT_TRUE(area.getItem("a").isNull());
}

TEST(Storage, OpaqueOriginsAreDenied) {
  Pair pair;
  auto data = dom::Document::createHTML(url::URL::parse(std::string_view("data:text/html,x")));
  ExceptionState es;
  EXPECT_TRUE(localStorage(*data, es) == nullptr);
  EXPECT_TRUE(es.hadException());
  EXPECT_EQ(es.kind(), ExceptionState::Kind::SecurityError);
  ExceptionState blank;
  auto about = dom::Document::createHTML(url::URL::parse(std::string_view("about:blank")));
  EXPECT_TRUE(sessionStorage(*about, blank) == nullptr);
  EXPECT_TRUE(blank.hadException());
}

TEST(Storage, FileDocumentsShareOneAreaAndTheObjectIsStable) {
  Pair pair;
  ExceptionState es;
  RefPtr<Storage> sa = localStorage(*pair.a, es);
  RefPtr<Storage> sb = localStorage(*pair.b, es);
  ASSERT_TRUE(sa && sb);
  EXPECT_TRUE(localStorage(*pair.a, es) == sa);  // [SameObject]
  EXPECT_TRUE(sa != sb);                         // one Storage object per Window
  EXPECT_TRUE(&sa->area() == &sb->area());       // sharing the "file://" area
  sa->setItem("k", "v", es);
  EXPECT_EQ(sb->getItem("k"), String("v"));
  EXPECT_TRUE(&localStorage(*pair.a, es)->area() != &sessionStorage(*pair.a, es)->area());
  // A web origin has its own area.
  auto web = dom::Document::createHTML(url::URL::parse(std::string_view("https://example.com/")));
  EXPECT_TRUE(localStorage(*web, es)->getItem("k").isNull());
}

TEST(Storage, EventsReachTheOtherWindowsOnly) {
  Pair pair;
  ExceptionState es;
  RefPtr<Storage> sa = localStorage(*pair.a, es);
  RefPtr<Storage> sb = localStorage(*pair.b, es);
  sa->setItem("ev", "1", es);
  sa->setItem("ev", "1", es);  // unchanged: no event (Chrome)
  sa->setItem("ev", "2", es);
  sa->removeItem("ev");
  sa->removeItem("ev");  // absent: no event
  sa->clear();           // empty: no event
  sa->setItem("x", "y", es);
  sa->clear();
  pair.loop.runReadyTasks();
  EXPECT_EQ(pair.hostA.window->events.size(), 0u);  // the source window gets none
  ASSERT_EQ(pair.hostB.window->events.size(), 5u);
  auto& e = pair.hostB.window->events;
  EXPECT_EQ(e[0]->key(), String("ev"));
  EXPECT_TRUE(e[0]->oldValue().isNull());
  EXPECT_EQ(e[0]->newValue(), String("1"));
  EXPECT_EQ(e[0]->url(), String("file:///tmp/a.html"));
  EXPECT_TRUE(e[0]->storageArea() == sb.get());  // the receiver's own Storage object
  EXPECT_EQ(e[1]->oldValue(), String("1"));
  EXPECT_EQ(e[1]->newValue(), String("2"));
  EXPECT_TRUE(e[2]->newValue().isNull());
  EXPECT_EQ(e[2]->oldValue(), String("2"));
  EXPECT_TRUE(e[4]->key().isNull());  // clear(): key null
  EXPECT_FALSE(e[0]->bubbles());
  EXPECT_FALSE(e[0]->cancelable());
}

TEST(Storage, SessionStorageEventsStayInTheSessionAndAreSeparateFromLocal) {
  Pair pair;
  ExceptionState es;
  RefPtr<Storage> la = localStorage(*pair.a, es);
  RefPtr<Storage> sa = sessionStorage(*pair.a, es);
  RefPtr<Storage> lb = localStorage(*pair.b, es);
  RefPtr<Storage> sb = sessionStorage(*pair.b, es);
  sa->setItem("s", "1", es);
  pair.loop.runReadyTasks();
  ASSERT_EQ(pair.hostB.window->events.size(), 1u);
  EXPECT_TRUE(pair.hostB.window->events[0]->storageArea() == sb.get());
  EXPECT_TRUE(lb->getItem("s").isNull());
  la->setItem("l", "1", es);
  pair.loop.runReadyTasks();
  ASSERT_EQ(pair.hostB.window->events.size(), 2u);
  EXPECT_TRUE(pair.hostB.window->events[1]->storageArea() == lb.get());
}

TEST(Storage, QuotaFailureFiresNoEventAndAWindowThatWentAwayIsSkipped) {
  Pair pair;
  ExceptionState es;
  RefPtr<Storage> sa = localStorage(*pair.a, es);
  RefPtr<Storage> sb = localStorage(*pair.b, es);
  std::u16string big(StorageArea::kQuotaBytes, u'x');
  ExceptionState quota;
  sa->setItem("k", String(StringView(big)), quota);
  EXPECT_TRUE(quota.hadException());
  pair.loop.runReadyTasks();
  EXPECT_EQ(pair.hostB.window->events.size(), 0u);
  // The target's document goes away while the task is queued: nothing is delivered, nothing crashes.
  sa->setItem("a", "1", es);
  pair.b->setHost(nullptr);
  pair.loop.runReadyTasks();
  EXPECT_EQ(pair.hostB.window->events.size(), 0u);
  pair.b->setHost(&pair.hostB);
}

TEST(StorageNamespace, ReleasedStorageObjectsAreForgotten) {
  Pair pair;
  {
    auto doc = dom::Document::createHTML(url::URL::parse(std::string_view("file:///tmp/c.html")));
    FakeHost host(pair.loop);
    doc->setHost(&host);
    ExceptionState es;
    localStorage(*doc, es)->setItem("k", "v", es);
    doc->setHost(nullptr);
  }  // the document and its Storage die; a later broadcast must not touch them
  ExceptionState es;
  localStorage(*pair.a, es)->setItem("k2", "v", es);
  pair.loop.runReadyTasks();
  SUCCEED();
}

TEST(StorageManager, FixedAnswersAndUsage) {
  Pair pair;
  ExceptionState es;
  RefPtr<StorageManager> manager = StorageManager::create(*pair.a);
  EXPECT_TRUE(std::get<bool>(manager->persisted()->value()) == false);
  EXPECT_TRUE(std::get<bool>(manager->persist()->value()) == false);
  localStorage(*pair.a, es)->setItem("abc", "defg", es);
  StorageEstimate e = manager->estimateNow();
  EXPECT_EQ(e.usage, 14u);  // (3 + 4) code units * 2
  EXPECT_EQ(e.quota, StorageManager::kQuotaBytes);
  RefPtr<Promise> p = manager->estimate();
  ASSERT_TRUE(p->state() == Promise::State::Fulfilled);
  const JsonValue& json = std::get<JsonValue>(p->value());
  EXPECT_EQ(json["usage"].asNumber(), 14.0);
  EXPECT_EQ(json["quota"].asNumber(), static_cast<double>(StorageManager::kQuotaBytes));
}
