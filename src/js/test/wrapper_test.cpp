// js_unit: wrapper identity, owner-set rooting, cycle collection, the
// active list and finalizer safety (WORKPLAN js-runtime-gc tests,
// ARCHITECTURE.md §6.2-§6.5), with hand-written wrapper classes over real
// dom nodes (test_bindings.h).
#if CPP_HTML_ENABLE_JS

#include <algorithm>

#include "dom/event.h"
#include "framework/test.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/script/script_host.h"
#include "test_bindings.h"

using namespace web;
using namespace web::js;
using jstest::DomEnv;
using jstest::runOnEngineThread;
using jstest::TestDivElement;

// ARCHITECTURE.md §6.3: a wrapper owned by a reachable tree keeps its
// expandos across collections although script holds no reference to it.
TEST(JsWrappers, ExpandosSurviveGCWhileTreeReachable) {
  runOnEngineThread([] {
    DomEnv env;
    ASSERT_TRUE(env.truthy("var c = createDiv('child'); root.appendChild(c); c.foo = 42; c = null; true"));
    size_t before = env.runtime->liveWrapperCount();
    env.gc();
    env.gc();
    EXPECT_EQ(env.runtime->liveWrapperCount(), before);
    EXPECT_EQ(env.eval("root.firstChild.foo"), std::string("42"));
    // A deeper node, owned by the document through the chain's root.
    ASSERT_TRUE(env.truthy("var g = createDiv('grand'); root.firstChild.appendChild(g); g.bar = 'x'; g = null; true"));
    env.gc();
    EXPECT_EQ(env.eval("root.firstChild.firstChild.bar"), std::string("x"));
    EXPECT_EQ(env.eval("root.firstChild.firstChild.parentNode === root.firstChild"), std::string("true"));
  });
}

// ARCHITECTURE.md §6.3: an unreachable DOM <-> closure cycle is freed by
// JS_RunGC, and the finalizers drop the C++ references.
TEST(JsWrappers, DomClosureCycleIsCollected) {
  runOnEngineThread([] {
    DomEnv env;
    int destroyed = TestDivElement::destroyed;
    size_t wrappers = env.runtime->liveWrapperCount();
    ASSERT_TRUE(env.truthy(
        "(function() { var d = createDiv('cycle'); var e = createDiv('inner'); d.appendChild(e);"
        " d.addEventListener('x', function() { return d.foo + e.foo; }); d.foo = 1; })(); true"));
    env.checkpoint();
    EXPECT_GT(env.runtime->liveWrapperCount(), wrappers);
    env.gc();
    EXPECT_EQ(env.runtime->liveWrapperCount(), wrappers);
    EXPECT_EQ(TestDivElement::destroyed, destroyed + 2);
    // The same cycle attached to the document stays alive.
    ASSERT_TRUE(env.truthy(
        "(function() { var d = createDiv('kept'); root.appendChild(d);"
        " d.addEventListener('x', function() { record('fired ' + d.tag); }); })(); true"));
    env.gc();
    EXPECT_EQ(TestDivElement::destroyed, destroyed + 2);
    env.eval("root.firstChild.dispatch('x')");
    ASSERT_OR_RETURN(env.log.size() == 1u);
    EXPECT_EQ(env.log[0], std::string("fired kept"));
  });
}

// Removal re-homes the subtree (its root becomes self-owned) and
// re-insertion moves it back; identity and expandos survive both.
TEST(JsWrappers, RemovedAndReinsertedNodeKeepsIdentity) {
  runOnEngineThread([] {
    DomEnv env;
    ASSERT_TRUE(env.truthy(
        "var c = createDiv('moved'); var k = createDiv('kid'); c.appendChild(k); root.appendChild(c);"
        " c.mark = 'c'; k.mark = 'k'; k = null; true"));
    env.gc();
    ASSERT_TRUE(env.truthy("root.removeChild(c); true"));
    env.gc();
    EXPECT_EQ(env.eval("c.firstChild.mark"), std::string("k"));  // owned by the detached root now
    ASSERT_TRUE(env.truthy("root.appendChild(c); var same = c; c = null; true"));
    env.gc();
    EXPECT_EQ(env.eval("root.firstChild === same && root.firstChild.mark === 'c'"), std::string("true"));
    ASSERT_TRUE(env.truthy("same = null; true"));
    env.gc();
    EXPECT_EQ(env.eval("root.firstChild.mark + root.firstChild.firstChild.mark"), std::string("ck"));
    EXPECT_EQ(env.runtime->pendingRehomingCount(), 0u);
  });
}

// ARCHITECTURE.md §6.2: toJS dispatches on the dynamic type, so every path
// yields the same most-derived wrapper, whichever comes first.
TEST(JsWrappers, SameMostDerivedWrapperWhicheverPathComesFirst) {
  runOnEngineThread([] {
    DomEnv env;
    // Three divs, each with a child, created in C++ (no wrappers yet).
    ExceptionState es;
    for (const char* tag : {"a", "b", "c"}) {
      RefPtr<TestDivElement> div = adoptRef(new TestDivElement(*env.doc));
      div->tag = tag;
      RefPtr<TestDivElement> kid = adoptRef(new TestDivElement(*env.doc));
      kid->tag = std::string(tag) + "-kid";
      div->appendChild(kid, es);
      env.root->appendChild(div, es);
    }
    auto* a = static_cast<dom::Node*>(env.root->firstChild());
    auto* b = a->nextSibling();
    EXPECT_FALSE(a->hasWrapper());
    // a: first reached as a child's parentNode; b: first as event.target;
    // c: first through children[2] (indexed exotic getter).
    ASSERT_TRUE(env.truthy(
        "var viaParent = root.children[0].firstChild.parentNode; var viaTarget = null;"
        " root.addEventListener('ping', function(e) { viaTarget = e.target; }); true"));
    ASSERT_TRUE(b->firstChild());
    ASSERT_FALSE(b->hasWrapper());
    b->dispatchSimpleEvent(AtomicString("ping"), true);
    ASSERT_TRUE(b->hasWrapper());
    const char* checks[] = {
        "viaParent === root.children[0] && viaParent === root.firstChild",
        "viaTarget === root.children[1] && viaTarget.tag === 'b'",
        "var viaIndex = root.children[2]; viaIndex.tag === 'c' && viaIndex.firstChild.parentNode === viaIndex",
        "[viaParent, viaTarget, viaIndex].every((x) => Object.getPrototypeOf(x)[Symbol.toStringTag] === 'HTMLDivElement')",
        "root.children === root.children && root.children.length === 3 && root.children[3] === undefined",
        "Object.keys(root.children).join() === '0,1,2' && !('3' in root.children) && (1 in root.children)",
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(check), std::string("true")) << check;
    EXPECT_EQ(env.eval("typeof root.children.length"), std::string("number"));  // prototype-first lookup
    // Wrappers created for nodes already in the tree join the owner set at
    // creation: their expandos outlive every script reference.
    env.eval("viaParent.e = 'a'; viaTarget.e = 'b'; viaIndex.firstChild.e = 'c'; viaParent = viaTarget = viaIndex = null");
    env.gc();
    EXPECT_EQ(env.eval("root.children[0].e + root.children[1].e + root.children[2].firstChild.e"), std::string("abc"));
  });
}

// ARCHITECTURE.md §6.4: a Range keeps a detached node's wrapper alive through
// a reported WrapperRef; no traceWrapper over-report, so the trial-deletion
// collector never frees the live node.
TEST(JsWrappers, RangeKeepsDetachedNodeAliveAcrossGC) {
  runOnEngineThread([] {
    DomEnv env;
    int destroyed = TestDivElement::destroyed;
    ASSERT_TRUE(env.truthy(
        "var r = createRange(); (function() { var n = createDiv('held'); n.foo = 7; r.setStart(n); })(); true"));
    env.checkpoint();
    env.gc();
    env.gc();
    EXPECT_EQ(TestDivElement::destroyed, destroyed);
    EXPECT_EQ(env.eval("r.startContainer.foo + ':' + r.startContainer.tag"), std::string("7:held"));
    int rangesBefore = jstest::TestRange::destroyed;
    ASSERT_TRUE(env.truthy("r = null; true"));
    env.gc();
    EXPECT_EQ(jstest::TestRange::destroyed, rangesBefore + 1);
    EXPECT_EQ(TestDivElement::destroyed, destroyed + 1);
  });
}

// ARCHITECTURE.md §6.5: an active object that script dropped (onload set
// after send(), inside a function) is not collected while active; when it
// ends its callbacks are released, not dangling.
TEST(JsWrappers, ActiveObjectWithoutReferenceStaysUntilDone) {
  runOnEngineThread([] {
    DomEnv env;
    int destroyed = jstest::TestXHR::destroyed;
    ASSERT_TRUE(env.truthy(
        "(function() { var x = XHR(); x.send(); x.onload = function() { record('loaded ' + typeof x); }; })(); true"));
    env.checkpoint();
    env.gc();
    env.gc();
    ASSERT_TRUE(jstest::TestXHR::inFlight);
    jstest::TestXHR* xhr = jstest::TestXHR::inFlight.get();
    EXPECT_TRUE(xhr->hasWrapper());
    EXPECT_FALSE(xhr->onload.isEmpty());
    RefPtr<jstest::TestXHR> keep(xhr);  // the test outlives the "loader"
    xhr->finish();
    ASSERT_OR_RETURN(env.log.size() == 1u);
    EXPECT_EQ(env.log[0], std::string("loaded object"));
    env.checkpoint();  // the post-task poll releases the hold
    env.gc();
    EXPECT_FALSE(xhr->hasWrapper());
    EXPECT_TRUE(xhr->onload.isEmpty());  // released by the finalizer, not dangling
    keep = nullptr;
    EXPECT_EQ(jstest::TestXHR::destroyed, destroyed + 1);
    // Without send() the object is ordinary garbage after the first poll.
    ASSERT_TRUE(env.truthy("(function() { var y = XHR(); y.onload = function() {}; })(); true"));
    env.checkpoint();
    env.gc();
    EXPECT_EQ(jstest::TestXHR::destroyed, destroyed + 2);
    EXPECT_EQ(env.runtime->activeWrapperCount(), 0u);
  });
}

// ARCHITECTURE.md §6.3 "finalizer order": inside a collected owner <-> owned
// cycle the finalizers run in either order; each reaches the other only
// through its own counted references, so neither touches freed memory.
TEST(JsWrappers, OwnerOwnedCycleFinalizesInBothOrders) {
  runOnEngineThread([] {
    std::vector<std::string> order, finalized;
    TestDivElement::order = &order;
    TestDivElement::finalized = &finalized;
    {
      DomEnv env;
      // Owner first: the root's wrapper exists before the child's.
      ASSERT_TRUE(env.truthy(
          "(function() { var o = createDiv('owner1'); var c = createDiv('owned1'); o.appendChild(c);"
          " c.back = o; o.fwd = c; })(); true"));
      env.checkpoint();
      env.gc();
      ASSERT_OR_RETURN(order.size() == 2u);
      ASSERT_OR_RETURN(finalized.size() == 2u);
      std::string firstOrder = finalized[0];
      // Owned first: the child's wrapper is created while it is a root, then
      // re-homed under an owner created later.
      order.clear();
      finalized.clear();
      ASSERT_TRUE(env.truthy(
          "(function() { var c = createDiv('owned2'); c.x = 1; var o = createDiv('owner2'); o.appendChild(c);"
          " c.back = o; })(); true"));
      env.checkpoint();
      env.gc();
      ASSERT_OR_RETURN(order.size() == 2u);
      ASSERT_OR_RETURN(finalized.size() == 2u);
      // QuickJS frees a cycle in creation order: the owner was finalized
      // first above, the owned wrapper first here.
      EXPECT_EQ(firstOrder, std::string("owner1"));
      EXPECT_EQ(finalized[0], std::string("owned2"));
      // A three-level chain with listeners on every node.
      order.clear();
      ASSERT_TRUE(env.truthy(
          "(function() { var a = createDiv('l1'), b = createDiv('l2'), c = createDiv('l3');"
          " c.addEventListener('e', function() { return a; }); b.appendChild(c); a.appendChild(b);"
          " a.addEventListener('e', function() { return c; }); })(); true"));
      env.checkpoint();
      env.gc();
      EXPECT_EQ(order.size(), 3u);
    }
    TestDivElement::order = nullptr;
    TestDivElement::finalized = nullptr;
  });
}

// ARCHITECTURE.md §6.9: teardown frees every wrapper, slot and object even
// with live C++ objects, values held by C++, pending moves and active holds.
TEST(JsWrappers, ZeroLiveWrappersAfterTeardown) {
  runOnEngineThread([] {
    RefPtr<dom::Document> survivorDoc;
    RefPtr<TestDivElement> survivor;
    {
      DomEnv env;
      ASSERT_TRUE(env.truthy(
          "var keep = []; for (var i = 0; i < 50; i++) { var d = createDiv('n' + i); d.self = d; keep.push(d);"
          " if (i % 2) root.appendChild(d); }"
          " var x = XHR(); x.send(); x.onload = function() { return keep; };"
          " var r = createRange(); r.setStart(keep[3]); root.children.foo = keep; true"));
      survivor = static_cast<TestDivElement*>(env.root->firstChild());
      survivorDoc = env.doc;
      ExceptionState es;
      env.root->removeChild(*survivor, es);  // a pending re-homing move at teardown
      EXPECT_GT(env.runtime->liveWrapperCount(), 50u);
      env.realm.reset();
      env.runtime->shutdown();
      EXPECT_EQ(env.runtime->liveWrapperCount(), 0u);
      EXPECT_EQ(env.runtime->liveSlotCount(), 0u);
      EXPECT_FALSE(survivor->hasWrapper());
    }
    EXPECT_FALSE(survivor->hasWrapper());
    survivor = nullptr;
    survivorDoc = nullptr;
  });
}

// js.md §3: JSValueSlots destroyed by destructors that a finalizer
// triggers are unlinked and freed (no dangling live-list link, no leak).
TEST(JsWrappers, SlotsDestroyedDuringGCAreUnlinked) {
  runOnEngineThread([] {
    DomEnv env;
    size_t slots = env.runtime->liveSlotCount();
    // An unreported slot (a C++ member that traceJS does not report) of an
    // object destroyed by a finalizer inside a collected cycle.
    int destroyed = TestDivElement::destroyed;
    ASSERT_TRUE(env.truthy(
        "(function() { var d = createDiv('owner'); var e = createDiv('e'); d.appendChild(e); e.back = d;"
        " d.stash({payload: 'x'.repeat(100)}); e.stash(d.tag); d.addEventListener('t', function() {}); })(); true"));
    env.checkpoint();
    EXPECT_EQ(env.runtime->liveSlotCount(), slots + 3);
    env.gc();
    EXPECT_EQ(TestDivElement::destroyed, destroyed + 2);
    EXPECT_EQ(env.runtime->liveSlotCount(), slots);
    env.gc();  // the object freed during cycle removal is reclaimed by the next pass
  });
}

#endif  // CPP_HTML_ENABLE_JS

#if CPP_HTML_ENABLE_JS

// ARCHITECTURE.md §6.3: a C++ mutation only queues the move (and suspends
// QuickJS's automatic GC); the next safe point applies it.
TEST(JsWrappers, RehomingIsDeferredToSafePoints) {
  runOnEngineThread([] {
    DomEnv env;
    ASSERT_TRUE(env.truthy("var d = createDiv('d'); d.k = 'kept'; root.appendChild(d); d = null; true"));
    auto* d = env.root->firstChild();
    ASSERT_TRUE(d && d->hasWrapper());
    ExceptionState es;
    RefPtr<dom::Node> keep(d);
    env.root->removeChild(*d, es);  // from C++: no binding call returns
    EXPECT_EQ(env.runtime->pendingRehomingCount(), 1u);
    env.root->appendChild(keep, es);
    EXPECT_GE(env.runtime->pendingRehomingCount(), 1u);
    env.checkpoint();  // a safe point
    EXPECT_EQ(env.runtime->pendingRehomingCount(), 0u);
    keep = nullptr;
    env.gc();
    EXPECT_EQ(env.eval("root.firstChild.k"), std::string("kept"));
  });
}

// js.md §3 / ARCHITECTURE.md §6.4: ValueHandle::set on an object without a
// wrapper creates one, held until the next depth-0 checkpoint; after that an
// unreachable object's values are released (left empty, never dangling).
TEST(JsWrappers, EnsureWrapperHoldsUntilCheckpoint) {
  runOnEngineThread([] {
    DomEnv env;
    RefPtr<jstest::TestXHR> xhr = adoptRef(new jstest::TestXHR());
    ScriptValue fn = env.value("(function() { return 1; })");
    xhr->onload.set(*xhr, fn);
    EXPECT_TRUE(xhr->hasWrapper());
    EXPECT_EQ(env.runtime->temporaryRootCount(), 1u);
    env.gc();
    EXPECT_FALSE(xhr->onload.isEmpty());
    fn = ScriptValue();
    env.checkpoint();  // temporary root and the first active-list poll released
    EXPECT_EQ(env.runtime->temporaryRootCount(), 0u);
    env.gc();
    EXPECT_FALSE(xhr->hasWrapper());
    EXPECT_TRUE(xhr->onload.isEmpty());
  });
}

// js.md §2 step 4: [Global] `this`: undefined is the current realm's global;
// a destroyed realm's global is stale and throws TypeError.
TEST(JsWrappers, GlobalThisConversion) {
  runOnEngineThread([] {
    DomEnv env;
    JSContext* ctx = env.ctx();
    ExceptionState es;
    const WrapperTypeInfo* windowType = &env.realm->globalType();
    EXPECT_EQ(thisObject(ctx, JS_UNDEFINED, windowType, es), env.window.get());
    EXPECT_EQ(thisObject(ctx, global(*env.realm), windowType, es), env.window.get());
    EXPECT_FALSE(es.hadException());
    EXPECT_EQ(Realm::relevantFor(env.value("globalThis")), env.realm.get());
    ScriptValue div = env.value("root");
    EXPECT_EQ(thisObject(ctx, raw(div), windowType, es), nullptr);
    EXPECT_EQ(es.kind(), ExceptionState::Kind::TypeError);
    es.clear();
    EXPECT_EQ(Realm::relevantFor(div), env.realm.get());
  });
}

#endif  // CPP_HTML_ENABLE_JS
