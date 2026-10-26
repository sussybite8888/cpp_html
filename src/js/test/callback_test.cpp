// js_unit: callbacks, event listeners and event handlers (docs/design/js.md
// §5, WebIDL §3.11-§3.12, DOM §2.10, HTML §8.1.8.1), exception reporting
// into the global's ErrorEvent (HTML §8.1.4.6), realms of promise jobs and
// globals, and the reused about:blank realm.
#if CPP_HTML_ENABLE_JS

#include <memory>
#include <string>
#include <vector>

#include "dom/element.h"  // ui_events.h holds RefPtr<Element> members
#include "dom/event.h"
#include "dom/events/ui_events.h"
#include "framework/test.h"
#include "js/binding_support.h"
#include "js/callback.h"
#include "js/exceptions.h"
#include "js/script/script_host.h"
#include "test_bindings.h"

using namespace web;
using namespace web::js;
using jstest::DomEnv;
using jstest::runOnEngineThread;

namespace {

dom::EventTarget* targetOf(JSContext* ctx, JSValueConst value) {
  WrapperData* data = wrapperDataOf(value);
  if (data) return dynamic_cast<dom::EventTarget*>(data->object);
  // The global stands for the Window (ARCHITECTURE.md §6.3).
  return JS_IsObject(value) && JS_VALUE_GET_PTR(value) == JS_VALUE_GET_PTR(global(*realmFor(ctx)))
             ? DomEnv::current->window.get()
             : nullptr;
}

// addHandler(target, type, fn, kind): an event handler attribute's listener
// (kind 0 normal, 1 onerror, 2 onbeforeunload).
JSValue addHandlerFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  dom::EventTarget* target = argc >= 4 ? targetOf(ctx, argv[0]) : nullptr;
  if (!target) return JS_ThrowTypeError(ctx, "addHandler(target, type, fn, kind)");
  ExceptionState es;
  AtomicString type = toAtomicString(ctx, argv[1], es);
  int32_t kind = toLong(ctx, argv[3], IntegerConversion::Normal, es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  RefPtr<JSEventHandler> handler =
      JSEventHandler::create(*realmFor(ctx), ctx, argv[2], static_cast<JSEventHandler::Kind>(kind));
  if (handler) target->addEventListener(type, handler);
  return JS_UNDEFINED;
}

// fire(target, type): a cancelable C++ event; returns defaultPrevented.
JSValue fireFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  dom::EventTarget* target = argc >= 2 ? targetOf(ctx, argv[0]) : nullptr;
  if (!target) return JS_ThrowTypeError(ctx, "fire(target, type)");
  ExceptionState es;
  AtomicString type = toAtomicString(ctx, argv[1], es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  RefPtr<dom::Event> event = dom::Event::create(type, false, true);
  RefPtr<dom::EventTarget> keep(target);
  target->dispatchEvent(*event);
  return JS_NewBool(ctx, event->defaultPrevented());
}

// fireError(target, error): ErrorEvent("boom", "file.js", 3, 7, error).
JSValue fireErrorFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  dom::EventTarget* target = argc >= 2 ? targetOf(ctx, argv[0]) : nullptr;
  if (!target) return JS_ThrowTypeError(ctx, "fireError(target, error)");
  dom::ErrorEvent::Init init;
  init.cancelable = true;
  init.message = String("boom");
  init.filename = String("file.js");
  init.lineno = 3;
  init.colno = 7;
  setSlot(init.error, ctx, argv[1]);
  RefPtr<dom::ErrorEvent> event = makeRef<dom::ErrorEvent>(AtomicString("error"), init);
  RefPtr<dom::EventTarget> keep(target);
  target->dispatchEvent(*event);
  return JS_NewBool(ctx, event->defaultPrevented());
}

// fireBeforeUnload(target, preset): "<canceled>:<returnValue>".
JSValue fireBeforeUnloadFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  dom::EventTarget* target = argc >= 2 ? targetOf(ctx, argv[0]) : nullptr;
  if (!target) return JS_ThrowTypeError(ctx, "fireBeforeUnload(target, preset)");
  ExceptionState es;
  String preset = toDOMString(ctx, argv[1], es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  RefPtr<dom::BeforeUnloadEvent> event = makeRef<dom::BeforeUnloadEvent>(AtomicString("beforeunload"));
  event->setReturnValueString(preset);
  RefPtr<dom::EventTarget> keep(target);
  target->dispatchEvent(*event);
  std::string out = std::string(event->defaultPrevented() ? "true" : "false") + ":" + event->returnValueString().toUtf8();
  return JS_NewStringLen(ctx, out.data(), out.size());
}

// probeRealms(): records whether Realm::current() and Realm::entry() are
// the fixture's realm (as a binding would see them).
JSValue probeRealmsFn(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  Realm* realm = DomEnv::current->realm.get();
  DomEnv::current->log.push_back(std::string(Realm::current() == realm ? "current" : "no-current") + "," +
                                 (Realm::entry() == realm ? "entry" : "no-entry"));
  return JS_UNDEFINED;
}

void define(DomEnv& env) {
  JSContext* c = env.ctx();
  JSValueConst g = global(*env.realm);
  JS_SetPropertyStr(c, g, "addHandler", JS_NewCFunction(c, addHandlerFn, "addHandler", 4));
  JS_SetPropertyStr(c, g, "fire", JS_NewCFunction(c, fireFn, "fire", 2));
  JS_SetPropertyStr(c, g, "fireError", JS_NewCFunction(c, fireErrorFn, "fireError", 2));
  JS_SetPropertyStr(c, g, "fireBeforeUnload", JS_NewCFunction(c, fireBeforeUnloadFn, "fireBeforeUnload", 2));
  JS_SetPropertyStr(c, g, "probeRealms", JS_NewCFunction(c, probeRealmsFn, "probeRealms", 0));
}

}  // namespace

// HTML §8.1.8.1 "the event handler processing algorithm", step 5.
TEST(JsCallbacks, EventHandlerReturnValues) {
  runOnEngineThread([] {
    DomEnv env;
    define(env);
    // A normal handler: `false` (only false) cancels; `this` is the
    // current target and the event is the argument.
    EXPECT_TRUE(env.truthy("addHandler(root, 'a', function() { return false; }, 0); fire(root, 'a')"));
    EXPECT_TRUE(env.truthy("addHandler(root, 'b', function() { return true; }, 0); !fire(root, 'b')"));
    EXPECT_TRUE(env.truthy("addHandler(root, 'c', function() { return 0; }, 0); !fire(root, 'c')"));
    EXPECT_TRUE(env.truthy("var seen = false; addHandler(root, 'd', function(e) { seen = this === root &&"
                           " e.target === root; }, 0); fire(root, 'd'); seen"));
    // onerror: (message, source, lineno, colno, error); `true` cancels.
    EXPECT_EQ(env.eval("var args; addHandler(root, 'error', function(m, s, l, c, e) {"
                       " args = [m, s, l, c, e.message].join('|'); return true; }, 1);"
                       " fireError(root, new Error('inner')) + ' ' + args"),
              std::string("true boom|file.js|3|7|inner"));
    // onerror for a plain Event gets the event; `false` cancels as usual.
    EXPECT_TRUE(env.truthy("var u = createDiv('u'); var got; addHandler(u, 'error', function(e) { got = typeof e;"
                           " return false; }, 1); fire(u, 'error') && got === 'object'"));
    // onbeforeunload: a non-null value cancels and becomes returnValue
    // unless one is set already; null (and undefined) leave the event alone.
    EXPECT_EQ(env.eval("addHandler(root, 'beforeunload', function() { return 'stay'; }, 2);"
                       " fireBeforeUnload(root, '')"),
              std::string("true:stay"));
    EXPECT_EQ(env.eval("fireBeforeUnload(root, 'preset')"), std::string("true:preset"));
    EXPECT_EQ(env.eval("var v = createDiv('v'); addHandler(v, 'beforeunload', function() { return null; }, 2);"
                       " fireBeforeUnload(v, '')"),
              std::string("false:"));
    EXPECT_EQ(env.eval("var w = createDiv('w'); addHandler(w, 'beforeunload', function() { return 7; }, 2);"
                       " fireBeforeUnload(w, '')"),
              std::string("true:7"));
    EXPECT_TRUE(env.errors.empty());
  });
}

// DOM §2.10 "inner invoke" / WebIDL §3.11: a listener object's handleEvent
// runs with `this` = the object; an exception is reported and the next
// listener still runs; an object without a callable handleEvent reports a
// TypeError. Rethrow leaves the exception pending as Kind::JSException.
TEST(JsCallbacks, ListenerObjectsAndExceptions) {
  runOnEngineThread([] {
    DomEnv env;
    EXPECT_EQ(env.eval("var calls = []; var obj = { handleEvent: function(e) { calls.push(this === obj); } };"
                       " root.addEventListener('x', obj);"
                       " root.addEventListener('x', function() { throw new Error('first'); });"
                       " root.addEventListener('x', function() { calls.push('after'); });"
                       " root.addEventListener('x', {});"
                       " root.dispatch('x'); calls.join()"),
              std::string("true,after"));
    ASSERT_OR_RETURN(env.errors.size() == 2u);
    EXPECT_EQ(env.errors[0], std::string("Uncaught Error: first"));
    EXPECT_EQ(env.errors[1].rfind("Uncaught TypeError", 0), 0u);

    JSContext* ctx = env.ctx();
    ScriptValue fn = env.value("(function() { throw new RangeError('rethrown'); })");
    RefPtr<JSEventListener> listener = JSEventListener::create(*env.realm, ctx, raw(fn));
    ASSERT_TRUE(listener);
    ExceptionState es;
    JSValue result = listener->invoke(JS_UNDEFINED, 0, nullptr, nullptr, es, CallbackBase::OnException::Rethrow);
    EXPECT_TRUE(JS_IsException(result));
    EXPECT_TRUE(es.isJSException());
    JSValue pending = JS_GetException(ctx);
    EXPECT_EQ(toUtf8ForDisplay(ctx, pending), std::string("RangeError: rethrown"));
    JS_FreeValue(ctx, pending);
    es.clear();
    EXPECT_EQ(env.errors.size(), 2u);  // not reported
  });
}

// HTML §8.1.4.6 "report an exception": the ErrorEvent fired at the global
// reaches the Window's onerror with `this` = the global (muted errors as
// "Script error."), and returning true cancels the event.
TEST(JsCallbacks, ReportedExceptionReachesTheGlobalsErrorEvent) {
  runOnEngineThread([] {
    DomEnv env;
    define(env);
    ScriptHostImpl host(env.runtime.get());
    env.doc->setScriptHost(&host);
    ASSERT_TRUE(env.truthy("addHandler(globalThis, 'error', function(m) {"
                           " record([m, this === globalThis].join('|')); return true; }, 1); true"));
    EXPECT_EQ(env.eval("throw new Error('x');"), std::string("<exception>"));
    ClassicScriptResult muted =
        evaluateClassicScript(*env.realm, String("throw new Error('secret')"), env.doc->url(), 1, true);
    EXPECT_FALSE(muted.ok);
    env.doc->setScriptHost(nullptr);  // before any ASSERT can return
    ASSERT_OR_RETURN(env.log.size() == 2u);
    EXPECT_EQ(env.log[0], std::string("Uncaught Error: x|true"));
    EXPECT_EQ(env.log[1], std::string("Script error.|true"));
  });
}

// The ErrorEvent's error is the thrown value (null for muted errors), read
// by ScriptHostImpl::reportException from js::reportedExceptionValue().
TEST(JsCallbacks, ReportedExceptionCarriesTheThrownValue) {
  TEST_SKIP_UNTIL("js-script-execution");
  runOnEngineThread([] {
    DomEnv env;
    define(env);
    ScriptHostImpl host(env.runtime.get());
    env.doc->setScriptHost(&host);
    ASSERT_TRUE(env.truthy("addHandler(globalThis, 'error', function(m, s, l, c, e) {"
                           " record([m, e === null ? 'null' : e.code].join('|')); return true; }, 1); true"));
    EXPECT_EQ(env.eval("var err = new Error('x'); err.code = 42; throw err;"), std::string("<exception>"));
    evaluateClassicScript(*env.realm, String("throw new Error('secret')"), env.doc->url(), 1, true);
    env.doc->setScriptHost(nullptr);
    ASSERT_OR_RETURN(env.log.size() == 2u);
    EXPECT_EQ(env.log[0], std::string("Uncaught Error: x|42"));
    EXPECT_EQ(env.log[1], std::string("Script error.|null"));
  });
}

// ARCHITECTURE.md §6.3: the Window converts to the realm's global (it is
// never a wrapper), whose relevant realm is the realm itself.
TEST(JsCallbacks, GlobalConvertsToTheRealmsGlobal) {
  runOnEngineThread([] {
    DomEnv env;
    JSContext* ctx = env.ctx();
    JSValue window = toJS(*env.realm, env.window.get());
    EXPECT_TRUE(JS_IsObject(window) && JS_VALUE_GET_PTR(window) == JS_VALUE_GET_PTR(global(*env.realm)));
    EXPECT_EQ(relevantRealmOf(window), env.realm.get());
    EXPECT_FALSE(env.window->hasWrapper());
    JS_FreeValue(ctx, window);
    ScriptValue fn = env.value("(function() {})");
    ValueHandle handle;
    handle.set(*env.window, fn);  // a global's values are realm roots: no wrapper, no hold
    EXPECT_FALSE(env.window->hasWrapper());
    EXPECT_EQ(env.runtime->temporaryRootCount(), 0u);
  });
}

// HTML HostEnqueuePromiseJob: promise reactions run with their realm as
// the current and entry realm; C++ microtasks run without one.
TEST(JsCallbacks, PromiseJobsRunInTheirRealm) {
  runOnEngineThread([] {
    DomEnv env;
    define(env);
    ASSERT_TRUE(env.truthy("Promise.resolve().then(probeRealms); queueMicrotask(probeRealms); true"));
    env.checkpoint();
    ASSERT_OR_RETURN(env.log.size() == 2u);
    EXPECT_EQ(env.log[0], std::string("current,entry"));
    EXPECT_EQ(env.log[1], std::string("current,entry"));
    bool sawRealm = true;
    env.loop.queueMicrotask([&sawRealm] { sawRealm = Realm::entry() != nullptr; });
    env.checkpoint();
    EXPECT_FALSE(sawRealm);
    EXPECT_EQ(Realm::executionContextDepth(), 0u);
  });
}

// HTML "create and initialize a Document object": the initial about:blank
// Window (and realm) is reused for the next document.
TEST(JsCallbacks, ReusedRealmFollowsItsNewDocument) {
  runOnEngineThread([] {
    DomEnv env;
    RefPtr<dom::Document> next = dom::Document::createHTML();
    env.realm->setDocument(*next);
    EXPECT_EQ(Realm::forDocument(*next), env.realm.get());
    EXPECT_EQ(Realm::forDocument(*env.doc), nullptr);
    EXPECT_EQ(Realm::forExecutionContext(*next), env.realm.get());
    EXPECT_EQ(env.realm->document(), next.get());
    EXPECT_EQ(&env.realm->executionContext(), static_cast<dom::ExecutionContext*>(next.get()));
    EXPECT_EQ(env.eval("typeof root.tag"), std::string("string"));  // the realm's objects stay
    env.realm->setDocument(*env.doc);
    EXPECT_EQ(Realm::forDocument(*env.doc), env.realm.get());
    EXPECT_EQ(Realm::forDocument(*next), nullptr);
  });
}

// A realm destroyed while it is on the execution-context stack (an iframe
// removed by its own script) leaves a null entry: each scope still pops its
// own entry and the outer realm is current again.
TEST(JsCallbacks, RealmDestroyedWhileOnTheStack) {
  runOnEngineThread([] {
    DomEnv env;
    RefPtr<dom::Document> doc2 = dom::Document::createHTML();
    RefPtr<jstest::TestWindow> window2 = makeRef<jstest::TestWindow>();
    auto other = std::make_unique<Realm>(*env.runtime, Realm::GlobalKind::Window, *window2,
                                         static_cast<dom::ExecutionContext&>(*doc2));
    {
      Realm::Scope outer(*env.realm);
      {
        Realm::Scope inner(*other);
        EXPECT_EQ(Realm::current(), other.get());
        other.reset();
        EXPECT_EQ(Realm::current(), nullptr);
        EXPECT_EQ(Realm::executionContextDepth(), 2u);
      }
      EXPECT_EQ(Realm::current(), env.realm.get());
      EXPECT_EQ(Realm::entry(), env.realm.get());
    }
    EXPECT_EQ(Realm::executionContextDepth(), 0u);
    EXPECT_EQ(Realm::forDocument(*doc2), nullptr);
  });
}

#endif  // CPP_HTML_ENABLE_JS
