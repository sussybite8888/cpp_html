// web::Promise, JSValueSlot, WrapperRef and wrapper-type-key tests
// (ARCHITECTURE.md §6.2-§6.6).
#include "base/event_loop.h"
#include "base/promise.h"
#include "base/script_wrappable.h"
#include "framework/test.h"

using namespace web;

TEST(Promise, ResolveThenOrdering) {
  EventLoop loop;
  std::vector<std::string> order;
  RefPtr<Promise> p = Promise::create();
  EXPECT_EQ(p->state(), Promise::State::Pending);
  loop.postTask(TaskSource::DOMManipulation, [&] {
    p->then([&](Promise& settled) {
      order.push_back("then1:" + std::to_string(static_cast<int>(std::get<double>(settled.value()))));
    });
    p->then([&](Promise&) { order.push_back("then2"); });
    p->resolve(7.0);
    p->resolve(8.0);  // ignored: already settled
    order.push_back("sync");
  });
  loop.runReadyTasks();
  std::vector<std::string> expected = {"sync", "then1:7", "then2"};
  EXPECT_EQ(order, expected);
  EXPECT_EQ(p->state(), Promise::State::Fulfilled);
  EXPECT_EQ(std::get<double>(p->value()), 7.0);

  // then() on an already settled promise still runs as a microtask.
  bool late = false;
  loop.postTask(TaskSource::DOMManipulation, [&] {
    p->then([&](Promise&) { late = true; });
    EXPECT_FALSE(late);
  });
  loop.runReadyTasks();
  EXPECT_TRUE(late);
}

TEST(Promise, RejectionAndObserver) {
  EventLoop loop;
  struct Recorder : Promise::Observer {
    int calls = 0;
    void promiseSettled(Promise&) override { ++calls; }
  } recorder;
  RefPtr<Promise> p = Promise::create();
  p->setObserver(&recorder);
  p->rejectWithDOMException(DOMExceptionCode::AbortError);
  EXPECT_EQ(recorder.calls, 1);
  EXPECT_EQ(p->state(), Promise::State::Rejected);
  EXPECT_EQ(p->rejection().code, DOMExceptionCode::AbortError);
  EXPECT_TRUE(p->rejection().kind == ExceptionState::Kind::DOMException);
  p->resolve(true);  // ignored
  EXPECT_EQ(p->state(), Promise::State::Rejected);

  ExceptionState es;
  es.throwTypeError("bad");
  RefPtr<Promise> q = Promise::rejected(PromiseRejection::from(es));
  EXPECT_FALSE(es.hadException());
  EXPECT_TRUE(q->rejection().kind == ExceptionState::Kind::TypeError);
  EXPECT_EQ(q->rejection().message, String("bad"));

  RefPtr<Promise> n = Promise::resolved(PromiseNull{});
  EXPECT_TRUE(std::holds_alternative<PromiseNull>(n->value()));
  EXPECT_EQ(n->wrapperTypeKey(), &Promise::kWrapperTypeKey);
  EXPECT_EQ(std::string(Promise::kWrapperTypeKey.cppName), std::string("Promise"));
}

TEST(ScriptWrappable, JSValueSlotIsInertWithoutHooks) {
  JSValueSlot a;
  EXPECT_TRUE(a.isEmpty());
  JSValueSlot b = a;
  JSValueSlot c = std::move(b);
  c.clear();
  EXPECT_TRUE(c.isEmpty());
  struct CountingTracer : JSTracer {
    int slots = 0, refs = 0;
    void trace(const JSValueSlot&) override { ++slots; }
    void trace(const WrapperRefBase&) override { ++refs; }
  } tracer;
  a.trace(tracer);
  EXPECT_EQ(tracer.slots, 1);
  RefPtr<Promise> p = Promise::resolved(JSValueSlot());
  p->traceJS(tracer);
  EXPECT_EQ(tracer.slots, 2);
  // No hooks were installed, so nothing ever became non-empty and the
  // owner-changed notification is a no-op.
  notifyWrapperOwnerChanged(*p);
  notifyPendingActivity(*p);
}

namespace {
struct RecordingHooks : ScriptHooks {
  int copies = 0, frees = 0, dups = 0, refFrees = 0, ownerChanges = 0;
  void copySlot(JSValueSlot& to, const JSValueSlot& from) override {
    ++copies;
    to.setRuntime(from.runtime());
  }
  void freeSlot(JSValueSlot&) override { ++frees; }
  void dupWrapperRef(WrapperRefBase& ref) override {
    ++dups;
    ref.setHeldWrapper(ref.targetWrappable()->wrapperObject());
  }
  void freeWrapperRef(WrapperRefBase&) override { ++refFrees; }
  void wrapperOwnerChanged(ScriptWrappable&) override { ++ownerChanges; }
};
}  // namespace

TEST(ScriptWrappable, HooksDriveSlotsAndWrapperRefs) {
  RecordingHooks hooks;
  setScriptHooks(&hooks);
  {
    int fakeRuntime = 0;
    JSValueSlot a;
    a.setRuntime(&fakeRuntime);  // as js would after storing a value
    JSValueSlot b = a;
    EXPECT_EQ(hooks.copies, 1);
    JSValueSlot c = std::move(b);  // default move: no dup, no free
    EXPECT_TRUE(b.isEmpty());
    EXPECT_FALSE(c.isEmpty());
    EXPECT_EQ(hooks.frees, 0);
  }
  EXPECT_EQ(hooks.frees, 2);

  RefPtr<Promise> target = Promise::create();
  int fakeWrapper = 0;
  {
    WrapperRef<Promise> noWrapper(target);
    EXPECT_EQ(hooks.dups, 0);  // target has no wrapper yet
    target->setWrapperObject(&fakeWrapper);
    EXPECT_TRUE(anyWrappersExist());
    WrapperRef<Promise> ref(target);
    EXPECT_EQ(hooks.dups, 1);
    EXPECT_EQ(ref.heldWrapper(), static_cast<void*>(&fakeWrapper));
    WrapperRef<Promise> copy = ref;
    EXPECT_EQ(hooks.dups, 2);
    copy = nullptr;
    EXPECT_EQ(hooks.refFrees, 1);
    EXPECT_EQ(ref.get(), target.get());
  }
  EXPECT_EQ(hooks.refFrees, 2);
  notifyWrapperOwnerChanged(*target);
  EXPECT_EQ(hooks.ownerChanges, 1);
  target->setWrapperObject(nullptr);
  setScriptHooks(nullptr);
}

namespace {
class KeyBase : public RefCounted<KeyBase>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();
};
class KeyDerived final : public KeyBase {
  DEFINE_WRAPPERTYPEINFO_AS(KeyBase);
};
}  // namespace

TEST(ScriptWrappable, WrapperTypeKeys) {
  RefPtr<KeyBase> base = makeRef<KeyBase>();
  RefPtr<KeyBase> derived = makeRef<KeyDerived>();
  EXPECT_EQ(base->wrapperTypeKey(), &KeyBase::kWrapperTypeKey);
  EXPECT_EQ(derived->wrapperTypeKey(), &KeyDerived::kWrapperTypeKey);
  EXPECT_EQ(KeyDerived::kWrapperTypeKey.fallback, &KeyBase::kWrapperTypeKey);
  EXPECT_TRUE(KeyBase::kWrapperTypeKey.fallback == nullptr);
  EXPECT_TRUE(KeyBase::kWrapperTypeKey.info == nullptr);
  EXPECT_NE(std::string(KeyDerived::kWrapperTypeKey.cppName).find("KeyDerived"), std::string::npos);
}

TEST(ExceptionState, JSKinds) {
  ExceptionState es;
  es.rethrowJSException();
  EXPECT_TRUE(es.isJSException());
  EXPECT_TRUE(es.hadException());
  es.clear();
  es.throwSyntaxError("x");
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::SyntaxError);
  es.throwURIError("y");
  EXPECT_TRUE(es.kind() == ExceptionState::Kind::URIError);
  EXPECT_FALSE(es.isJSException());
}
