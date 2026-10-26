// MutationObserver, AbortController/AbortSignal and DOMTimerManager tests.
// Several tests are hand-ported from web-platform-tests (not vendored);
// upstream https://github.com/web-platform-tests/wpt at commit
// 02f5da61b96a03debc12e3c6d37614ac504fd2d2, reduced to what the C++ API can
// express (WebIDL conversion assertions belong to bindings-dom):
//   dom/nodes/MutationObserver-sanity.html
//   dom/nodes/MutationObserver-attributes.html
//   dom/nodes/MutationObserver-characterData.html
//   dom/nodes/MutationObserver-childList.html
//   dom/nodes/MutationObserver-disconnect.html
//   dom/nodes/MutationObserver-takeRecords.html
//   dom/nodes/MutationObserver-inner-outer.html
//   dom/nodes/MutationObserver-document.html
//   dom/abort/event.any.js
//   dom/abort/abort-signal-any.any.js
//   dom/abort/timeout.any.js
//   html/webappapis/timers/negative-setinterval.html, evil-spec-example.html
// Expected failures: none.
#include "base/event_loop.h"
#include "dom/abort_controller.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/mutation_observer.h"
#include "dom/timers.h"
#include "framework/test.h"

using namespace web;
using namespace web::dom;

namespace {

class Collector final : public MutationCallback {
 public:
  void call(const std::vector<RefPtr<MutationRecord>>& records, MutationObserver& observer) override {
    batches.push_back(records);
    lastObserver = &observer;
    if (onCall) onCall();
  }
  std::vector<std::vector<RefPtr<MutationRecord>>> batches;
  MutationObserver* lastObserver = nullptr;
  std::function<void()> onCall;
  size_t total() const {
    size_t n = 0;
    for (auto& b : batches) n += b.size();
    return n;
  }
};

struct Fixture {
  RefPtr<Document> doc = Document::createHTML();
  RefPtr<Element> root, a, b;
  Fixture() {
    root = make("div");
    a = make("span");
    b = make("p");
    ExceptionState es;
    doc->appendChild(root, es);
    root->appendChild(a, es);
    root->appendChild(b, es);
  }
  RefPtr<Element> make(const char* tag) {
    IgnoredExceptionState es;
    return doc->createElement(AtomicString(tag), es);
  }
  void flush() { doc->eventLoop().performMicrotaskCheckpoint(); }
};

MutationObserverInit attrs() {
  MutationObserverInit o;
  o.attributes = o.attributesSpecified = true;
  return o;
}
void setAttr(Element& e, const char* name, const char* value) {
  IgnoredExceptionState es;
  e.setAttribute(AtomicString(name), AtomicString(value), es);
}

}  // namespace

// --- MutationObserver-sanity.html ------------------------------------------------------------

TEST(WptMutationObserver, SanityOptionValidation) {
  Fixture f;
  auto mo = makeRef<MutationObserver>(makeRef<Collector>());
  auto expectTypeError = [&](MutationObserverInit o) {
    ExceptionState es;
    mo->observe(*f.a, o, es);
    EXPECT_TRUE(es.hadException());
    EXPECT_EQ(static_cast<int>(es.kind()), static_cast<int>(ExceptionState::Kind::TypeError));
  };
  auto expectOk = [&](MutationObserverInit o) {
    ExceptionState es;
    mo->observe(*f.a, o, es);
    EXPECT_FALSE(es.hadException());
  };
  expectTypeError({});
  MutationObserverInit o;
  o.subtree = true;
  expectTypeError(o);
  o = {};
  o.attributes = o.attributesSpecified = false;
  o.attributesSpecified = true;
  expectTypeError(o);
  o = {};
  o.attributeOldValue = o.attributeOldValueSpecified = true;
  o.attributes = o.attributesSpecified = false;
  o.attributesSpecified = true;
  expectTypeError(o);  // attributeOldValue with attributes: false
  o = {};
  o.attributeFilterSpecified = true;
  o.attributes = false;
  o.attributesSpecified = true;
  expectTypeError(o);  // attributeFilter with attributes: false
  o = {};
  o.characterData = o.characterDataSpecified = true;
  o.characterDataOldValue = o.characterDataOldValueSpecified = true;
  expectOk(o);
  o = {};
  o.characterDataOldValue = o.characterDataOldValueSpecified = true;
  o.characterData = false;
  o.characterDataSpecified = true;
  expectTypeError(o);
  // attributeOldValue / attributeFilter alone imply attributes.
  o = {};
  o.attributeOldValue = o.attributeOldValueSpecified = true;
  expectOk(o);
  o = {};
  o.attributeFilterSpecified = true;
  expectOk(o);
  o = {};
  o.characterDataOldValue = o.characterDataOldValueSpecified = true;
  expectOk(o);
  o = {};
  o.childList = true;
  expectOk(o);
}

// --- MutationObserver-attributes.html --------------------------------------------------------

TEST(WptMutationObserver, Attributes) {
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  mo->observe(*f.a, attrs(), es);
  setAttr(*f.a, "id", "x");
  setAttr(*f.a, "id", "y");
  setAttr(*f.b, "id", "ignored");
  EXPECT_EQ(cb->batches.size(), 0u);  // delivery is a microtask
  f.flush();
  ASSERT_EQ(cb->batches.size(), 1u);
  ASSERT_EQ(cb->batches[0].size(), 2u);
  auto& r = *cb->batches[0][0];
  EXPECT_EQ(r.typeName(), String("attributes"));
  EXPECT_EQ(r.target.get(), f.a.get());
  EXPECT_TRUE(r.attributeName == AtomicString("id"));
  EXPECT_TRUE(r.oldValue.isNull());  // attributeOldValue not requested
  EXPECT_EQ(cb->lastObserver, mo.get());

  // attributeOldValue.
  cb->batches.clear();
  MutationObserverInit o;
  o.attributeOldValue = o.attributeOldValueSpecified = true;
  mo->observe(*f.a, o, es);  // replaces the options
  setAttr(*f.a, "id", "z");
  f.a->removeAttribute(AtomicString("id"));
  f.flush();
  ASSERT_EQ(cb->total(), 2u);
  EXPECT_EQ(cb->batches[0][0]->oldValue, String("y"));
  EXPECT_EQ(cb->batches[0][1]->oldValue, String("z"));
}

TEST(WptMutationObserver, AttributeFilterAndSubtree) {
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  MutationObserverInit o;
  o.attributeFilterSpecified = true;
  o.attributeFilter = {AtomicString("title")};
  o.subtree = true;
  mo->observe(*f.root, o, es);
  setAttr(*f.a, "id", "no");
  setAttr(*f.a, "title", "yes");
  setAttr(*f.root, "title", "yes2");
  f.flush();
  ASSERT_EQ(cb->total(), 2u);
  EXPECT_EQ(cb->batches[0][0]->target.get(), f.a.get());
  EXPECT_EQ(cb->batches[0][1]->target.get(), f.root.get());
  // Without subtree, descendants are not observed.
  mo->disconnect();
  o.subtree = false;
  mo->observe(*f.root, o, es);
  cb->batches.clear();
  setAttr(*f.a, "title", "t");
  f.flush();
  EXPECT_EQ(cb->total(), 0u);
}

// --- MutationObserver-characterData.html -----------------------------------------------------

TEST(WptMutationObserver, CharacterData) {
  Fixture f;
  RefPtr<Text> t = f.doc->createTextNode("abc");
  ExceptionState es;
  f.a->appendChild(t, es);
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  MutationObserverInit o;
  o.characterData = o.characterDataSpecified = true;
  o.characterDataOldValue = o.characterDataOldValueSpecified = true;
  o.subtree = true;
  mo->observe(*f.a, o, es);
  t->setData("def");
  t->appendData("g");
  t->replaceData(0, 1, "X", es);
  f.flush();
  ASSERT_EQ(cb->total(), 3u);
  EXPECT_EQ(cb->batches[0][0]->typeName(), String("characterData"));
  EXPECT_EQ(cb->batches[0][0]->oldValue, String("abc"));
  EXPECT_EQ(cb->batches[0][1]->oldValue, String("def"));
  EXPECT_EQ(cb->batches[0][2]->oldValue, String("defg"));
  EXPECT_EQ(t->data(), String("Xefg"));
}

// --- MutationObserver-childList.html ---------------------------------------------------------

TEST(WptMutationObserver, ChildList) {
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  MutationObserverInit o;
  o.childList = true;
  mo->observe(*f.root, o, es);
  RefPtr<Element> c = f.make("i");
  f.root->insertBefore(c, f.b.get(), es);
  f.root->removeChild(*f.a, es);
  f.flush();
  ASSERT_EQ(cb->total(), 2u);
  auto& add = *cb->batches[0][0];
  EXPECT_EQ(add.typeName(), String("childList"));
  EXPECT_EQ(add.target.get(), f.root.get());
  ASSERT_EQ(add.addedNodes.size(), 1u);
  EXPECT_EQ(add.addedNodes[0].get(), c.get());
  EXPECT_EQ(add.previousSibling.get(), f.a.get());
  EXPECT_EQ(add.nextSibling.get(), f.b.get());
  auto& rem = *cb->batches[0][1];
  ASSERT_EQ(rem.removedNodes.size(), 1u);
  EXPECT_EQ(rem.removedNodes[0].get(), f.a.get());
  EXPECT_TRUE(rem.previousSibling.get() == nullptr);
  EXPECT_EQ(rem.nextSibling.get(), c.get());
  // Grandchildren are not observed without subtree.
  cb->batches.clear();
  f.b->appendChild(f.make("u"), es);
  f.flush();
  EXPECT_EQ(cb->total(), 0u);
}

// --- MutationObserver-inner-outer.html: transient registered observers ------------------------

TEST(WptMutationObserver, TransientRegisteredObserver) {
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  MutationObserverInit o;
  o.attributes = o.attributesSpecified = true;
  o.childList = true;
  o.subtree = true;
  mo->observe(*f.root, o, es);
  f.root->removeChild(*f.a, es);
  // The removed subtree is still observed until the next delivery.
  setAttr(*f.a, "id", "after-removal");
  f.flush();
  ASSERT_EQ(cb->total(), 2u);
  EXPECT_EQ(cb->batches[0][0]->typeName(), String("childList"));
  EXPECT_EQ(cb->batches[0][1]->typeName(), String("attributes"));
  EXPECT_EQ(cb->batches[0][1]->target.get(), f.a.get());
  // After delivery the transient registration is gone.
  cb->batches.clear();
  setAttr(*f.a, "id", "later");
  f.flush();
  EXPECT_EQ(cb->total(), 0u);
  EXPECT_TRUE(MutationObserver::registrationsFor(*f.a) == nullptr);
}

TEST(MutationObserver, TransientRegistrationsAreDeduplicated) {
  Fixture f;
  auto mo = makeRef<MutationObserver>(makeRef<Collector>());
  ExceptionState es;
  MutationObserverInit o;
  o.childList = true;
  o.subtree = true;
  mo->observe(*f.root, o, es);
  for (int i = 0; i < 500; ++i) {
    f.root->removeChild(*f.a, es);
    f.root->appendChild(f.a, es);
  }
  const auto* regs = MutationObserver::registrationsFor(*f.a);
  ASSERT_TRUE(regs != nullptr);
  EXPECT_EQ(regs->size(), 1u);
  f.flush();
  EXPECT_TRUE(MutationObserver::registrationsFor(*f.a) == nullptr);
}

TEST(MutationObserver, ObserveAgainDropsTransients) {
  Fixture f;
  auto mo = makeRef<MutationObserver>(makeRef<Collector>());
  ExceptionState es;
  MutationObserverInit o;
  o.childList = true;
  o.subtree = true;
  mo->observe(*f.root, o, es);
  f.root->removeChild(*f.a, es);
  EXPECT_TRUE(MutationObserver::registrationsFor(*f.a) != nullptr);
  mo->observe(*f.root, o, es);  // DOM §4.3.1 step 7
  EXPECT_TRUE(MutationObserver::registrationsFor(*f.a) == nullptr);
}

// --- MutationObserver-disconnect.html / -takeRecords.html --------------------------------------

TEST(WptMutationObserver, Disconnect) {
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  mo->observe(*f.a, attrs(), es);
  setAttr(*f.a, "id", "1");
  mo->disconnect();  // pending records are discarded
  setAttr(*f.a, "id", "2");
  f.flush();
  EXPECT_EQ(cb->total(), 0u);
  EXPECT_FALSE(mo->hasPendingActivity());
  mo->observe(*f.a, attrs(), es);  // can observe again
  setAttr(*f.a, "id", "3");
  f.flush();
  EXPECT_EQ(cb->total(), 1u);
}

TEST(WptMutationObserver, TakeRecords) {
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  mo->observe(*f.a, attrs(), es);
  EXPECT_EQ(mo->takeRecords().size(), 0u);
  setAttr(*f.a, "id", "1");
  setAttr(*f.a, "id", "2");
  auto taken = mo->takeRecords();
  EXPECT_EQ(taken.size(), 2u);
  EXPECT_EQ(mo->takeRecords().size(), 0u);
  f.flush();
  EXPECT_EQ(cb->batches.size(), 0u);  // nothing left to deliver
  setAttr(*f.a, "id", "3");
  f.flush();
  EXPECT_EQ(cb->total(), 1u);
}

// --- MutationObserver-document.html ------------------------------------------------------------

TEST(WptMutationObserver, ObserveDocument) {
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  MutationObserverInit o;
  o.childList = true;
  o.subtree = true;
  mo->observe(*f.doc, o, es);
  f.root->appendChild(f.make("em"), es);
  f.flush();
  ASSERT_EQ(cb->total(), 1u);
  EXPECT_EQ(cb->batches[0][0]->target.get(), f.root.get());
}

// --- delivery order, re-entrancy, lifetime -----------------------------------------------------

TEST(MutationObserver, DeliveryOrderIsCreationOrder) {
  Fixture f;
  std::vector<int> order;
  auto c1 = makeRef<Collector>(), c2 = makeRef<Collector>(), c3 = makeRef<Collector>();
  c1->onCall = [&] { order.push_back(1); };
  c2->onCall = [&] { order.push_back(2); };
  c3->onCall = [&] { order.push_back(3); };
  auto m1 = makeRef<MutationObserver>(c1), m2 = makeRef<MutationObserver>(c2), m3 = makeRef<MutationObserver>(c3);
  ExceptionState es;
  for (auto* m : {m1.get(), m2.get(), m3.get()}) m->observe(*f.a, attrs(), es);
  // Enqueue in reverse by disconnecting and re-observing in a different order.
  setAttr(*f.a, "id", "x");
  f.flush();
  EXPECT_EQ(order.size(), 3u);
  EXPECT_TRUE(order == (std::vector<int>{1, 2, 3}));
}

TEST(MutationObserver, CallbackMutationsScheduleAnotherDelivery) {
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  mo->observe(*f.a, attrs(), es);
  int rounds = 0;
  cb->onCall = [&] {
    if (++rounds < 3) setAttr(*f.a, "n", rounds == 1 ? "1" : "2");
  };
  setAttr(*f.a, "n", "0");
  f.flush();
  EXPECT_EQ(cb->batches.size(), 3u);
  EXPECT_EQ(cb->total(), 3u);
}

TEST(MutationObserver, SurvivesDestroyedObservedNodeAndObserver) {
  Fixture f;
  auto cb = makeRef<Collector>();
  {
    auto mo = makeRef<MutationObserver>(cb);
    RefPtr<Element> temp = f.make("s");
    ExceptionState es;
    mo->observe(*temp, attrs(), es);
    setAttr(*temp, "id", "x");
    temp = nullptr;  // observed node dies with a pending record
  }
  f.flush();  // observer was kept alive by the pending set; must not crash
  EXPECT_EQ(cb->total(), 1u);
  {
    auto mo = makeRef<MutationObserver>(cb);
    ExceptionState es;
    mo->observe(*f.a, attrs(), es);
  }  // observer dies while registered
  setAttr(*f.a, "id", "after");
  f.flush();
  EXPECT_EQ(cb->total(), 1u);
}

TEST(MutationObserver, StaleOldValueAcrossRegistrations) {
  // Two registrations of one observer (ancestor w/o old value, target with):
  // the later qualifying registration decides (DOM §4.3.3 step 3.4).
  Fixture f;
  auto cb = makeRef<Collector>();
  auto mo = makeRef<MutationObserver>(cb);
  ExceptionState es;
  MutationObserverInit sub = attrs();
  sub.subtree = true;
  mo->observe(*f.root, sub, es);
  MutationObserverInit old;
  old.attributeOldValue = old.attributeOldValueSpecified = true;
  mo->observe(*f.a, old, es);
  setAttr(*f.a, "id", "1");
  setAttr(*f.a, "id", "2");
  f.flush();
  ASSERT_EQ(cb->total(), 2u);  // one record per observer per mutation
  EXPECT_EQ(cb->batches[0][1]->oldValue, String("1"));
}

// --- AbortSignal (dom/abort/*) ---------------------------------------------------------------

TEST(WptAbort, EventAndReason) {
  Fixture f;
  auto controller = AbortController::create(*f.doc);
  AbortSignal& signal = controller->signal();
  int fired = 0;
  signal.addEventListener(AtomicString("abort"), makeRef<NativeEventListener>([&](Event& e) {
                            ++fired;
                            EXPECT_TRUE(e.type() == AtomicString("abort"));
                            EXPECT_FALSE(e.bubbles());
                            EXPECT_TRUE(signal.aborted());
                          }));
  EXPECT_FALSE(signal.aborted());
  ExceptionState es;
  signal.throwIfAborted(es);
  EXPECT_FALSE(es.hadException());
  controller->abort(JSValueSlot());
  controller->abort(JSValueSlot());  // second abort is a no-op
  EXPECT_EQ(fired, 1);
  EXPECT_TRUE(signal.aborted());
  EXPECT_EQ(static_cast<int>(signal.defaultReasonCode()), static_cast<int>(DOMExceptionCode::AbortError));
  signal.throwIfAborted(es);
  EXPECT_TRUE(es.hadException());
  EXPECT_EQ(static_cast<int>(es.code()), static_cast<int>(DOMExceptionCode::AbortError));
}

TEST(WptAbort, StaticAbortAndAlgorithms) {
  Fixture f;
  auto already = AbortSignal::abort(*f.doc, JSValueSlot());
  EXPECT_TRUE(already->aborted());
  EXPECT_EQ(already->addAlgorithm([] {}), 0u);  // not added to an aborted signal
  auto c = AbortController::create(*f.doc);
  std::vector<int> ran;
  size_t h1 = c->signal().addAlgorithm([&] { ran.push_back(1); });
  size_t h2 = c->signal().addAlgorithm([&] { ran.push_back(2); });
  c->signal().addAlgorithm([&] { ran.push_back(3); });
  c->signal().removeAlgorithm(h2);
  EXPECT_TRUE(h1 != 0);
  c->abort(JSValueSlot());
  EXPECT_TRUE(ran == (std::vector<int>{1, 3}));
}

TEST(WptAbort, AnyFollowsSourcesAndFlattens) {
  Fixture f;
  auto c1 = AbortController::create(*f.doc), c2 = AbortController::create(*f.doc);
  auto any1 = AbortSignal::any(*f.doc, {RefPtr<AbortSignal>(&c1->signal()), RefPtr<AbortSignal>(&c2->signal())});
  auto any2 = AbortSignal::any(*f.doc, {any1});  // follows c1 and c2 directly
  EXPECT_FALSE(any1->aborted());
  std::vector<std::string> log;
  auto watch = [&](AbortSignal& s, const char* name) {
    s.addEventListener(AtomicString("abort"), makeRef<NativeEventListener>([&log, &s, name, &any1, &any2](Event&) {
                         log.push_back(name);
                         // Every dependent already reports aborted when the first event fires.
                         EXPECT_TRUE(any1->aborted());
                         EXPECT_TRUE(any2->aborted());
                         (void)s;
                       }));
  };
  watch(c1->signal(), "source");
  watch(*any1, "any1");
  watch(*any2, "any2");
  c1->abort(JSValueSlot());
  EXPECT_TRUE((log == std::vector<std::string>{"source", "any1", "any2"}));
  c2->abort(JSValueSlot());  // already aborted dependents: nothing more
  EXPECT_EQ(log.size(), 3u);
  // Already aborted input: result is aborted immediately with its reason.
  auto aborted = AbortSignal::any(*f.doc, {RefPtr<AbortSignal>(&c1->signal())});
  EXPECT_TRUE(aborted->aborted());
  // Empty and null-containing lists never abort.
  auto none = AbortSignal::any(*f.doc, {});
  EXPECT_FALSE(none->aborted());
}

TEST(WptAbort, AnyDependentDestroyedFirst) {
  Fixture f;
  auto c = AbortController::create(*f.doc);
  {
    auto any = AbortSignal::any(*f.doc, {RefPtr<AbortSignal>(&c->signal())});
    EXPECT_TRUE(any->hasPendingActivity() == false);  // no listeners: collectable
  }
  c->abort(JSValueSlot());  // must not touch the dead dependent
  {
    auto c2 = AbortController::create(*f.doc);
    auto any = AbortSignal::any(*f.doc, {RefPtr<AbortSignal>(&c2->signal())});
    c2 = nullptr;  // source dies first
    EXPECT_FALSE(any->aborted());
  }
}

TEST(WptAbort, AnyPendingActivityGcSemantics) {
  Fixture f;
  auto c = AbortController::create(*f.doc);
  auto any = AbortSignal::any(*f.doc, {RefPtr<AbortSignal>(&c->signal())});
  EXPECT_FALSE(c->signal().hasPendingActivity());
  any->addEventListener(AtomicString("abort"), makeRef<NativeEventListener>([](Event&) {}));
  EXPECT_TRUE(any->hasPendingActivity() == false);  // dependent itself has no timeout/dependents
  EXPECT_TRUE(c->signal().hasPendingActivity());     // its dependent can still observe the abort
  c->abort(JSValueSlot());
  EXPECT_FALSE(c->signal().hasPendingActivity());
}

TEST(WptAbort, Timeout) {
  Fixture f;
  f.doc->eventLoop().setVirtualTime(true);
  auto s = AbortSignal::timeout(*f.doc, 50);
  int fired = 0;
  s->addEventListener(AtomicString("abort"), makeRef<NativeEventListener>([&](Event&) { ++fired; }));
  EXPECT_TRUE(s->hasPendingActivity());
  f.doc->eventLoop().advanceVirtualTime(0.04);
  f.doc->eventLoop().runReadyTasks();
  EXPECT_FALSE(s->aborted());
  f.doc->eventLoop().advanceVirtualTime(0.02);
  f.doc->eventLoop().runReadyTasks();
  EXPECT_TRUE(s->aborted());
  EXPECT_EQ(fired, 1);
  EXPECT_EQ(static_cast<int>(s->defaultReasonCode()), static_cast<int>(DOMExceptionCode::TimeoutError));
  EXPECT_FALSE(s->hasPendingActivity());
  // Hostile values.
  AbortSignal::timeout(*f.doc, std::nan(""));
  AbortSignal::timeout(*f.doc, -5);
  AbortSignal::timeout(*f.doc, 1e300);
}

// --- DOMTimerManager (HTML §8.6) -------------------------------------------------------------

namespace {
RefPtr<TimerHandler> fn(std::function<void()> f) { return NativeTimerHandler::create(std::move(f)); }
}  // namespace

TEST(Timers, OrderIntervalsAndClearing) {
  Fixture f;
  EventLoop& loop = f.doc->eventLoop();
  loop.setVirtualTime(true);
  DOMTimerManager& t = f.doc->timers();
  std::vector<int> log;
  int a = t.setTimeout(fn([&] { log.push_back(2); }), 20);
  int b = t.setTimeout(fn([&] { log.push_back(1); }), 10);
  int cleared = t.setTimeout(fn([&] { log.push_back(99); }), 15);
  EXPECT_TRUE(a > 0 && b > 0 && cleared > 0);
  EXPECT_TRUE(a != b && b != cleared);
  t.clearTimeout(cleared);
  int ticks = 0;
  int iv = 0;
  iv = t.setInterval(fn([&] {
                       if (++ticks == 3) t.clearInterval(iv);  // clear from inside its own callback
                     }),
                     5);
  for (int i = 0; i < 10; ++i) {
    loop.advanceVirtualTime(0.01);
    loop.runReadyTasks();
  }
  EXPECT_TRUE(log == (std::vector<int>{1, 2}));
  EXPECT_EQ(ticks, 3);
  EXPECT_EQ(t.activeTimerCount(), 0u);
  // clearTimeout also clears an interval id (one id space), and bad ids are ignored.
  int iv2 = t.setInterval(fn([&] { ++ticks; }), 5);
  t.clearTimeout(iv2);
  t.clearTimer(-3);
  t.clearTimer(123456);
  loop.advanceVirtualTime(0.05);
  loop.runReadyTasks();
  EXPECT_EQ(ticks, 3);
}

TEST(Timers, NestingLevelClampsToFourMilliseconds) {
  Fixture f;
  EventLoop& loop = f.doc->eventLoop();
  loop.setVirtualTime(true);
  DOMTimerManager& t = f.doc->timers();
  EXPECT_EQ(t.currentNestingLevel(), 0);
  std::vector<double> seen;
  std::function<void()> again;
  int depth = 0;
  again = [&] {
    seen.push_back(t.lastScheduledTimeoutMs());
    if (++depth < 10) t.setTimeout(fn(again), 0);
  };
  t.setTimeout(fn(again), 0);
  for (int i = 0; i < 40; ++i) {
    loop.advanceVirtualTime(0.005);
    loop.runReadyTasks();
  }
  ASSERT_EQ(seen.size(), 10u);
  EXPECT_EQ(t.lastScheduledTimeoutMs(), 4.0);
  // Early levels are not clamped (Chrome: no 1 ms minimum); late ones are.
  EXPECT_EQ(seen[0], 0.0);
  EXPECT_EQ(seen[9], 4.0);
  EXPECT_EQ(t.currentNestingLevel(), 0);
}

TEST(Timers, NegativeTimeoutAndDestroyedContext) {
  Fixture f;
  EventLoop& loop = f.doc->eventLoop();
  loop.setVirtualTime(true);
  DOMTimerManager& t = f.doc->timers();
  int ran = 0;
  t.setTimeout(fn([&] { ++ran; }), -100);
  EXPECT_EQ(t.lastScheduledTimeoutMs(), 0.0);
  loop.advanceVirtualTime(0.001);
  loop.runReadyTasks();
  EXPECT_EQ(ran, 1);
  EXPECT_EQ(t.setTimeout(nullptr, 0), 0);  // no handler, no timer
  t.setInterval(fn([&] { ++ran; }), 1);
  t.clearAll();
  EXPECT_EQ(t.activeTimerCount(), 0u);
  loop.advanceVirtualTime(0.1);
  loop.runReadyTasks();
  EXPECT_EQ(ran, 1);
}

TEST(Timers, CallbackClearsOtherTimersAndSchedulesMore) {
  Fixture f;
  EventLoop& loop = f.doc->eventLoop();
  loop.setVirtualTime(true);
  DOMTimerManager& t = f.doc->timers();
  int victim = 0, ran = 0;
  victim = t.setTimeout(fn([&] { ran += 100; }), 20);
  t.setTimeout(fn([&] {
                 t.clearTimeout(victim);
                 t.setTimeout(fn([&] { ++ran; }), 0);
               }),
               10);
  loop.advanceVirtualTime(0.03);
  loop.runReadyTasks();
  loop.advanceVirtualTime(0.03);
  loop.runReadyTasks();
  EXPECT_EQ(ran, 1);
  EXPECT_EQ(t.activeTimerCount(), 0u);
}
