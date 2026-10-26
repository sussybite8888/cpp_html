// js_unit (JS on): Runtime, Realm, classic scripts, microtasks, teardown,
// bootstrap globals and binding conversions (WORKPLAN w0-js-bindings
// acceptance). Every test runs on a 64 MB "engine thread", as the apps do
// (ARCHITECTURE.md §6.8).
#if CPP_HTML_ENABLE_JS

#include <pthread.h>

#include <algorithm>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "dom/execution_context.h"
#include "dom/timers.h"
#include "framework/test.h"
#include "js/binding_support.h"
#include "js/bootstrap/bootstrap.h"
#include "js/exceptions.h"
#include "js/promise_bridge.h"
#include "js/quickjs_interop.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/module_map.h"
#include "js/script/script_host.h"
#include "js/structured_clone.h"
#include "loader/resource_loader.h"
#include "url/url.h"

using namespace web;
using namespace web::js;

namespace {

void runOnEngineThread(const std::function<void()>& fn) {
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, 64u << 20);
  pthread_t thread;
  auto body = [](void* p) -> void* {
    (*static_cast<const std::function<void()>*>(p))();
    return nullptr;
  };
  pthread_create(&thread, &attr, body, const_cast<std::function<void()>*>(&fn));
  pthread_join(thread, nullptr);
  pthread_attr_destroy(&attr);
}

class TestGlobal final : public RefCounted<TestGlobal>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();
};

class TestContext final : public dom::ExecutionContext {
 public:
  explicit TestContext(EventLoop& loop)
      : loop_(loop), fetcher_(loop), url_(url::URL::parse(std::string_view("file:///test/page.html"))), timers_(*this) {}
  EventLoop& eventLoop() override { return loop_; }
  TaskGroup& taskGroup() override { return group_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  const url::URL& url() const override { return url_; }
  const url::URL& baseURL() const override { return url_; }
  const std::string& origin() const override { return origin_; }
  const std::string& storageKey() const override { return origin_; }
  bool isSecureContext() const override { return true; }
  bool isWindowContext() const override { return true; }
  dom::DOMTimerManager& timers() override { return timers_; }
  void reportException(const String& message, const url::URL&, int line, int) override {
    reports.push_back(message.toUtf8());
    lines.push_back(line);
  }
  dom::Document* responsibleDocument() override { return nullptr; }

  std::vector<std::string> reports;
  std::vector<int> lines;

 private:
  EventLoop& loop_;
  TaskGroup group_;
  loader::ResourceFetcher fetcher_;
  url::URL url_;
  std::string origin_ = "null";
  dom::DOMTimerManager timers_;
};

// A page-like fixture: loop, runtime, one Window realm.
struct Env {
  EventLoop loop;
  TestContext context{loop};
  RefPtr<TestGlobal> window = makeRef<TestGlobal>();
  Runtime runtime{loop};
  std::unique_ptr<Realm> realm =
      std::make_unique<Realm>(runtime, Realm::GlobalKind::Window, *window, static_cast<dom::ExecutionContext&>(context));

  ClassicScriptResult run(const char* source, int line = 1) {
    return evaluateClassicScript(*realm, String::fromUtf8(source), context.url(), line);
  }
  std::string runToString(const char* source) {
    ClassicScriptResult r = run(source);
    if (!r.ok) return "<exception>";
    return toUtf8ForDisplay(js::context(*realm), raw(r.value));
  }
  ~Env() {
    realm.reset();
    runtime.shutdown();  // CHECKs zero wrappers and zero QuickJS objects (Release too)
  }
};

std::vector<std::string> g_log;

JSValue recordFunction(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  g_log.push_back(argc > 0 ? toUtf8ForDisplay(ctx, argv[0]) : std::string());
  return JS_UNDEFINED;
}

EventLoop* g_loop = nullptr;
JSValue queueCppFunction(JSContext*, JSValueConst, int, JSValueConst*) {
  g_loop->queueMicrotask([] { g_log.push_back("c"); });
  return JS_UNDEFINED;
}

void defineFunction(Realm& realm, const char* name, JSCFunction* fn) {
  JSContext* ctx = context(realm);
  JS_DefinePropertyValueStr(ctx, global(realm), name, JS_NewCFunction(ctx, fn, name, 1), JS_PROP_C_W_E);
}

}  // namespace

TEST(JsRuntime, OnePlusOne) {
  runOnEngineThread([] {
    Env env;
    ClassicScriptResult r = env.run("1 + 1");
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.value.asNumber().value_or(0), 2.0);
    EXPECT_TRUE(env.realm->isAlive());
    std::fprintf(stderr, "[js_unit] realm creation: %.3f ms\n", env.runtime.lastRealmCreationSeconds() * 1000.0);
  });
}

// HTML §8.1.7.2-§8.1.7.4 and ARCHITECTURE.md §8.3: one FIFO queue for JS
// microtasks, promise jobs and C++ microtasks.
TEST(JsRuntime, MicrotaskOrder) {
  runOnEngineThread([] {
    Env env;
    g_log.clear();
    g_loop = &env.loop;
    defineFunction(*env.realm, "record", recordFunction);
    defineFunction(*env.realm, "queueCpp", queueCppFunction);
    ClassicScriptResult r = env.run(
        "queueMicrotask(() => record('b')); queueCpp(); Promise.resolve().then(() => record('a')); record('sync');");
    ASSERT_TRUE(r.ok);
    // The checkpoint runs when the execution-context stack empties.
    ASSERT_OR_RETURN(g_log.size() == 4u);
    EXPECT_EQ(g_log[0], std::string("sync"));
    EXPECT_EQ(g_log[1], std::string("b"));
    EXPECT_EQ(g_log[2], std::string("c"));
    EXPECT_EQ(g_log[3], std::string("a"));
    // A C++ microtask queued outside script runs at the next checkpoint.
    env.loop.queueMicrotask([] { g_log.push_back("later"); });
    env.loop.performMicrotaskCheckpoint();
    EXPECT_EQ(g_log.back(), std::string("later"));
    EXPECT_FALSE(env.runtime.hasPendingMicrotasks());
  });
}

TEST(JsRuntime, ExceptionsAreReported) {
  runOnEngineThread([] {
    Env env;
    ClassicScriptResult r = env.run("var x = 1;\nthrow new Error('boom');", 10);
    EXPECT_FALSE(r.ok);
    ASSERT_OR_RETURN(env.context.reports.size() == 1u);
    EXPECT_EQ(env.context.reports[0], std::string("Uncaught Error: boom"));
    EXPECT_EQ(env.context.lines[0], 11);  // JSEvalOptions.line_num = startLine
    EXPECT_FALSE(env.run("function (").ok);  // SyntaxError
    EXPECT_EQ(env.context.reports.size(), 2u);
    // A throwing microtask is reported and later ones still run.
    g_log.clear();
    defineFunction(*env.realm, "record", recordFunction);
    EXPECT_TRUE(env.run("queueMicrotask(() => { throw new TypeError('t'); }); queueMicrotask(() => record('ok'));").ok);
    EXPECT_EQ(env.context.reports.size(), 3u);
    ASSERT_OR_RETURN(g_log.size() == 1u);
    // Muted errors expose nothing (HTML §8.1.4.6).
    evaluateClassicScript(*env.realm, String("throw 1"), env.context.url(), 1, true);
    EXPECT_EQ(env.context.reports.back(), std::string("Script error."));
    // The realm still works.
    EXPECT_EQ(env.runToString("'still ' + 'alive'"), std::string("still alive"));
  });
}

TEST(JsRuntime, TeardownLeavesNothing) {
  runOnEngineThread([] {
    ScriptValue survivor;
    {
      EventLoop loop;
      TestContext context(loop);
      RefPtr<TestGlobal> window = makeRef<TestGlobal>();
      Runtime runtime(loop);
      auto realm = std::make_unique<Realm>(runtime, Realm::GlobalKind::Window, *window,
                                           static_cast<dom::ExecutionContext&>(context));
      // Cycles, closures, promises, pending jobs and values held by C++.
      ClassicScriptResult r = evaluateClassicScript(
          *realm,
          String("var a = {}; var b = {a}; a.b = b; var f = () => a; globalThis.keep = [a, b, f];"
                 "new Promise(() => {}); ({held: a})"),
          context.url(), 1);
      ASSERT_TRUE(r.ok);
      survivor = r.value;
      EXPECT_FALSE(survivor.isEmpty());
      EXPECT_GE(runtime.liveSlotCount(), 2u);
      enqueueCallbackJob(js::context(*realm), JS_UNDEFINED);  // a job left pending at teardown
      runtime.shutdown();  // CHECK-fails on any leftover wrapper or object
      EXPECT_TRUE(runtime.isShutdown());
      EXPECT_EQ(runtime.liveWrapperCount(), 0u);
      EXPECT_EQ(runtime.liveSlotCount(), 0u);
      EXPECT_TRUE(survivor.isEmpty());  // emptied by shutdown, its destructor is a no-op
      EXPECT_FALSE(realm->isAlive());
      ScriptValue copy = survivor;  // copying and destroying after shutdown are no-ops
      EXPECT_TRUE(copy.isEmpty());
    }
    EXPECT_TRUE(survivor.isEmpty());
  });
}

TEST(JsRuntime, RecursionDepth8000) {
  runOnEngineThread([] {
    Env env;
    EXPECT_EQ(env.runToString("function f(n) { return n === 0 ? 0 : 1 + f(n - 1); } f(8000)"), std::string("8000"));
    // Unbounded recursion throws RangeError instead of overflowing the stack.
    EXPECT_FALSE(env.run("function g() { return g() + 1; } g()").ok);
    ASSERT_FALSE(env.context.reports.empty());
    EXPECT_NE(env.context.reports.back().find("RangeError"), std::string::npos);
  });
}

// js.md §2 step 5: Date reads the EventLoop's virtual clock.
TEST(JsRuntime, DateFollowsVirtualTime) {
  runOnEngineThread([] {
    Env env;
    env.loop.setVirtualTime(true);
    std::string before = env.runToString("globalThis.t0 = Date.now(); t0");
    env.loop.advanceVirtualTime(5);
    EXPECT_EQ(env.runToString("Date.now() - t0"), std::string("5000"));
    EXPECT_EQ(env.runToString("new Date().getTime() - t0"), std::string("5000"));
    env.loop.advanceVirtualTime(1.5);
    EXPECT_EQ(env.runToString("Date.now() - t0"), std::string("6500"));
    EXPECT_EQ(env.runToString("new Date(0).getTime()"), std::string("0"));
    EXPECT_EQ(env.runToString("typeof Date()"), std::string("string"));
    EXPECT_EQ(env.runToString("Date.prototype.constructor === Date && new Date() instanceof Date"),
              std::string("true"));
    EXPECT_EQ(env.runToString("class D extends Date {}; new D(5).getTime() + (new D() instanceof D ? 1 : 0)"),
              std::string("6"));
    EXPECT_EQ(env.runToString("typeof Date.UTC === 'function' && typeof Date.parse === 'function'"),
              std::string("true"));
    EXPECT_FALSE(before.empty());
  });
}

TEST(JsBootstrap, GlobalsAndConsole) {
  runOnEngineThread([] {
    Env env;
    EXPECT_EQ(env.runToString("window === globalThis && self === globalThis && window.window === window"),
              std::string("true"));
    EXPECT_EQ(env.runToString("typeof SharedArrayBuffer"), std::string("undefined"));
    EXPECT_EQ(env.runToString("typeof performance"), std::string("undefined"));
    EXPECT_EQ(env.runToString("Object.getPrototypeOf(Object.getPrototypeOf(globalThis))[Symbol.toStringTag]"),
              std::string("Window"));
    const char* methods[] = {"log",   "info",   "debug",          "warn",     "error",   "dir",
                             "dirxml", "table", "trace",          "assert",   "clear",   "count",
                             "countReset", "group", "groupCollapsed", "groupEnd", "time", "timeLog",
                             "timeEnd", "profile", "profileEnd", "timeStamp"};
    for (const char* m : methods) {
      std::string script = std::string("typeof console.") + m;
      EXPECT_EQ(env.runToString(script.c_str()), std::string("function")) << m;
    }
    static std::vector<std::string> lines;
    lines.clear();
    bootstrap::setConsoleSink([](int, const std::string& text, void*) { lines.push_back(text); }, nullptr);
    env.run(
        "console.log('a %s=%d', 'x', 42.9, {y: 1}); console.count(); console.count(); console.assert(false, 'no');"
        "console.group('g'); console.warn('in'); console.groupEnd(); console.error(new Error('e').message);");
    bootstrap::setConsoleSink(nullptr, nullptr);
    ASSERT_OR_RETURN(lines.size() == 7u);
    EXPECT_EQ(lines[0], std::string("a x=42 {\"y\":1}"));
    EXPECT_EQ(lines[1], std::string("default: 1"));
    EXPECT_EQ(lines[2], std::string("default: 2"));
    EXPECT_EQ(lines[3], std::string("Assertion failed: no"));
    EXPECT_EQ(lines[4], std::string("g"));
    EXPECT_EQ(lines[5], std::string("  in"));
    EXPECT_EQ(lines[6], std::string("e"));
  });
}

TEST(JsBootstrap, Timers) {
  runOnEngineThread([] {
    Env env;
    env.loop.setVirtualTime(true);
    g_log.clear();
    defineFunction(*env.realm, "record", recordFunction);
    ASSERT_TRUE(env.run("setTimeout((x) => record('t' + x), 20, 1);"
                        "var id = setTimeout(() => record('never'), 5); clearTimeout(id);"
                        "var n = 0; var iv = setInterval(() => { record('i'); if (++n === 3) clearInterval(iv); }, 10);"
                        "setTimeout('record(\"string\")', 40);")
                    .ok);
    env.loop.runUntilIdle(10);
    ASSERT_OR_RETURN(g_log.size() == 5u);
    EXPECT_EQ(g_log[0], std::string("i"));  // t=10
    EXPECT_EQ(std::count(g_log.begin(), g_log.end(), std::string("i")), 3);
    EXPECT_EQ(std::count(g_log.begin(), g_log.end(), std::string("t1")), 1);
    EXPECT_EQ(g_log[4], std::string("string"));  // t=40, a string handler
    EXPECT_EQ(env.context.timers().activeTimerCount(), 0u);
  });
}

TEST(JsRuntime, ExecutionTimeLimit) {
  runOnEngineThread([] {
    Env env;
    env.runtime.setExecutionTimeLimit(0.2);
    EXPECT_FALSE(env.run("while (true) {}").ok);  // interrupted, reported, not hung
    env.runtime.setExecutionTimeLimit(0);
    EXPECT_EQ(env.runToString("2 * 21"), std::string("42"));
  });
}

TEST(JsBindings, Conversions) {
  runOnEngineThread([] {
    Env env;
    JSContext* ctx = js::context(*env.realm);
    auto value = [&](const char* source) { return env.run(source).value; };
    ExceptionState es;
    EXPECT_EQ(toLong(ctx, raw(value("4294967297")), IntegerConversion::Normal, es), 1);
    EXPECT_EQ(toLong(ctx, raw(value("-2.7")), IntegerConversion::Normal, es), -2);
    EXPECT_EQ(toOctet(ctx, raw(value("300")), IntegerConversion::Clamp, es), 255);
    EXPECT_EQ(toOctet(ctx, raw(value("2.5")), IntegerConversion::Clamp, es), 2);  // ties to even
    EXPECT_EQ(toUnsignedLong(ctx, raw(value("-1")), IntegerConversion::Normal, es), 4294967295u);
    EXPECT_EQ(toLongLong(ctx, raw(value("-9007199254740991")), IntegerConversion::Normal, es), -9007199254740991LL);
    EXPECT_EQ(toLongLong(ctx, raw(value("2 ** 63")), IntegerConversion::Normal, es), INT64_MIN);  // wraps
    EXPECT_EQ(toUnsignedLongLong(ctx, raw(value("-1")), IntegerConversion::Normal, es), UINT64_MAX);
    EXPECT_EQ(toLongLong(ctx, raw(value("2 ** 64 + 2 ** 12")), IntegerConversion::Normal, es), 4096);
    EXPECT_FALSE(es.hadException());
    toLong(ctx, raw(value("2147483648")), IntegerConversion::EnforceRange, es);
    EXPECT_EQ(es.kind(), ExceptionState::Kind::TypeError);
    es.clear();
    toDouble(ctx, raw(value("NaN")), true, es);
    EXPECT_TRUE(es.hadException());
    es.clear();
    EXPECT_EQ(toDOMString(ctx, JS_NULL, es, NullHandling::LegacyNullToEmptyString), String(""));
    EXPECT_EQ(toDOMString(ctx, JS_NULL, es), String("null"));
    EXPECT_EQ(toUSVString(ctx, raw(value("'a\\uD800'")), es), String(u"a�"));
    toByteString(ctx, raw(value("'\\u0100'")), es);
    EXPECT_EQ(es.kind(), ExceptionState::Kind::TypeError);
    es.clear();
    toDOMString(ctx, raw(value("({toString() { throw 1; }})")), es);
    EXPECT_TRUE(es.isJSException());
    JS_FreeValue(ctx, JS_GetException(ctx));
    es.clear();
    std::vector<int32_t> seq = toSequence<int32_t>(
        ctx, raw(value("new Set([3, 1, 2])")),
        [](JSContext* c, JSValueConst v, ExceptionState& e) { return toLong(c, v, IntegerConversion::Normal, e); }, es);
    ASSERT_OR_RETURN(seq.size() == 3u);
    EXPECT_EQ(seq[0], 3);
    auto rec = toRecord<String>(
        ctx, raw(value("({b: 'x', a: 'y'})")),
        [](JSContext* c, JSValueConst v, ExceptionState& e) { return toDOMString(c, v, e); }, es);
    ASSERT_OR_RETURN(rec.size() == 2u);
    EXPECT_EQ(rec[0].first, String("b"));
    Bytes bytes = toBytes(ctx, raw(value("new Uint8Array([1, 2, 3]).subarray(1)")), es);
    ASSERT_OR_RETURN(bytes.size() == 2u);
    EXPECT_EQ(bytes[1], 3);
    // ExceptionState -> JS throw: a DOMException-shaped error.
    es.throwDOMException(DOMExceptionCode::NotFoundError, "gone");
    EXPECT_TRUE(throwIfException(ctx, es));
    JSValue exc = JS_GetException(ctx);
    EXPECT_EQ(toUtf8ForDisplay(ctx, exc), std::string("NotFoundError: gone"));
    JS_FreeValue(ctx, exc);
  });
}

// js.md §5 buffer sources: "inPlace" views write through to the caller's
// array (crypto.getRandomValues), "transfer" detaches, a detached buffer holds
// no bytes, and a DataView is read through its internal slots, so replaced
// prototype getters can neither redirect nor overrun it.
TEST(JsBindings, BufferSources) {
  runOnEngineThread([] {
    Env env;
    JSContext* ctx = js::context(*env.realm);
    ExceptionState es;
    ScriptValue array = env.run("var a = new Uint16Array(4); a").value;
    std::optional<ArrayBufferViewRef> view = toArrayBufferViewRef(ctx, raw(array), es);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->bytes.size(), 8u);
    EXPECT_EQ(view->elementType, static_cast<int>(JS_TYPED_ARRAY_UINT16));
    view->bytes[2] = 7;  // a[1] = 7 on little-endian hosts
    EXPECT_EQ(env.runToString("a[1]"), std::string("7"));
    ScriptValue buffer = env.run("var b = new ArrayBuffer(3); new Uint8Array(b).set([9, 8, 7]); b").value;
    Bytes moved = transferArrayBuffer(ctx, raw(buffer), es);
    ASSERT_OR_RETURN(moved.size() == 3u);
    EXPECT_EQ(moved[0], 9);
    EXPECT_EQ(env.runToString("b.byteLength"), std::string("0"));
    EXPECT_TRUE(toBytes(ctx, raw(buffer), es).empty());
    EXPECT_FALSE(es.hadException());
    ScriptValue dv = env.run(
                            "var d = new DataView(new ArrayBuffer(8), 2, 4);"
                            " Object.defineProperty(DataView.prototype, 'byteOffset', {get() { return 1e300; }});"
                            " Object.defineProperty(DataView.prototype, 'byteLength', {get() { return -5; }});"
                            " Object.defineProperty(DataView.prototype, 'buffer', {get() { return new ArrayBuffer(64); }});"
                            " d")
                         .value;
    view = toArrayBufferViewRef(ctx, raw(dv), es);
    ASSERT_TRUE(view.has_value());
    EXPECT_EQ(view->bytes.size(), 4u);
    EXPECT_EQ(view->elementType, -1);
    toBytes(ctx, raw(env.run("1").value), es);
    EXPECT_EQ(es.kind(), ExceptionState::Kind::TypeError);
    es.clear();
  });
}

// Bindings use the intrinsic well-known symbols and error constructors:
// replacing globalThis.Symbol or URIError changes nothing they produce.
TEST(JsBindings, IntrinsicsSurviveReplacedGlobals) {
  runOnEngineThread([] {
    Env env;
    JSContext* ctx = js::context(*env.realm);
    ScriptValue list = env.run("var list = [4, 5]; Symbol = {iterator: 'x'}; URIError = function() {}; list").value;
    ExceptionState es;
    std::vector<int32_t> seq = toSequence<int32_t>(
        ctx, raw(list),
        [](JSContext* c, JSValueConst v, ExceptionState& e) { return toLong(c, v, IntegerConversion::Normal, e); }, es);
    ASSERT_OR_RETURN(seq.size() == 2u);
    EXPECT_EQ(seq[1], 5);
    JSValue error = createSimpleError(ctx, ExceptionState::Kind::URIError, String("u"));
    EXPECT_EQ(toUtf8ForDisplay(ctx, error), std::string("URIError: u"));
    JS_FreeValue(ctx, error);
    JSAtom tag = wellKnownSymbol(ctx, "toStringTag");
    JSValue tagValue = JS_AtomToValue(ctx, tag);
    EXPECT_TRUE(JS_IsSymbol(tagValue));
    JS_FreeValue(ctx, tagValue);
    JS_FreeAtom(ctx, tag);
  });
}

TEST(JsBindings, PromiseResolverAndStructuredClone) {
  runOnEngineThread([] {
    Env env;
    g_log.clear();
    defineFunction(*env.realm, "record", recordFunction);
    JSContext* ctx = js::context(*env.realm);
    RefPtr<ScriptPromiseResolver> resolver = ScriptPromiseResolver::create(*env.realm);
    JS_SetPropertyStr(ctx, global(*env.realm), "p", dupSlot(ctx, resolver->promise().slot()));
    env.run("p.then((v) => record(v.a))");
    resolver->resolveWithJSON(String("{\"a\": \"json\"}"));
    env.loop.performMicrotaskCheckpoint();
    ASSERT_OR_RETURN(g_log.size() == 1u);
    EXPECT_EQ(g_log[0], std::string("json"));
    ExceptionState es;
    ScriptValue s = env.run("'clone \\u00e9'").value;
    RefPtr<SerializedScriptValue> data = StructuredSerializer::serialize(*env.realm, s, {}, es);
    ASSERT_TRUE(data);
    ScriptValue back = StructuredSerializer::deserialize(*env.realm, *data, es);
    EXPECT_EQ(back.asString().value_or(String()), String(u"clone é"));
    StructuredSerializer::serialize(*env.realm, env.run("Symbol()").value, {}, es);
    EXPECT_EQ(es.code(), DOMExceptionCode::DataCloneError);
    es.clear();
    Bytes corrupt{5, 1, 0, 0};  // a string tag with a truncated length
    EXPECT_TRUE(StructuredSerializer::deserialize(*env.realm, *SerializedScriptValue::create(corrupt), es).isEmpty());
    EXPECT_TRUE(es.hadException());
  });
}

TEST(JsScript, ModuleMapResolve) {
  runOnEngineThread([] {
    Env env;
    ModuleMap& m = env.realm->moduleMap();
    url::URL base = url::URL::parse(std::string_view("https://example.com/app/main.js"));
    EXPECT_EQ(m.resolve("./x.js", base).value_or(""), std::string("https://example.com/app/x.js"));
    EXPECT_EQ(m.resolve("/y.js", base).value_or(""), std::string("https://example.com/y.js"));
    EXPECT_FALSE(m.resolve("lodash", base).has_value());
    ImportMap im;
    im.imports.push_back({"lodash", "https://cdn.example/lodash.js"});
    im.imports.push_back({"lib/", "https://cdn.example/lib/"});
    m.mergeImportMap(im);
    EXPECT_EQ(m.resolve("lodash", base).value_or(""), std::string("https://cdn.example/lodash.js"));
    EXPECT_EQ(m.resolve("lib/a.js", base).value_or(""), std::string("https://cdn.example/lib/a.js"));
    m.setSource("https://example.com/app/x.js", "javascript-or-wasm", String("export {}"));
    EXPECT_TRUE(m.contains("https://example.com/app/x.js", "javascript-or-wasm"));
    EXPECT_FALSE(m.contains("https://example.com/app/x.js", "json"));
  });
}

#endif  // CPP_HTML_ENABLE_JS

#if CPP_HTML_ENABLE_JS

// ARCHITECTURE.md §6.8: the time limit bounds a whole microtask checkpoint,
// so endless promise chains and looping microtasks cannot hang the tool.
TEST(JsRuntime, TimeLimitCoversMicrotaskCheckpoint) {
  runOnEngineThread([] {
    Env env;
    // Runtime::consumeInterrupted() reports (and clears) a hit of the limit
    // by the script or by the checkpoint that ran after it.
    env.runtime.setExecutionTimeLimit(0.2);
    EXPECT_FALSE(env.runtime.consumeInterrupted());
    ClassicScriptResult chain = env.run("function f() { Promise.resolve().then(f); } f(); 1");
    EXPECT_TRUE(chain.ok);  // the script itself completed
    EXPECT_TRUE(env.runtime.consumeInterrupted());
    EXPECT_FALSE(env.runtime.hasPendingMicrotasks());
    env.run("queueMicrotask(() => { while (true) {} }); 2");
    EXPECT_TRUE(env.runtime.consumeInterrupted());
    ClassicScriptResult loop = env.run("while (true) {}");
    EXPECT_FALSE(loop.ok);
    EXPECT_TRUE(env.runtime.consumeInterrupted());
    EXPECT_FALSE(env.runtime.consumeInterrupted());  // consumed
    env.runtime.setExecutionTimeLimit(0);
    ClassicScriptResult fine = env.run("Promise.resolve().then(() => 1); 3");
    EXPECT_TRUE(fine.ok);
    EXPECT_FALSE(env.runtime.consumeInterrupted());
    EXPECT_EQ(env.runToString("'alive'"), std::string("alive"));
  });
}

// js.md §2 step 5: --deterministic Math.random repeats across runs.
TEST(JsRuntime, DeterministicMathRandom) {
  runOnEngineThread([] {
    std::string first, second;
    for (std::string* out : {&first, &second}) {
      EventLoop loop;
      TestContext context(loop);
      RefPtr<TestGlobal> window = makeRef<TestGlobal>();
      Runtime runtime(loop);
      runtime.setDeterministic(true);
      auto realm = std::make_unique<Realm>(runtime, Realm::GlobalKind::Window, *window,
                                           static_cast<dom::ExecutionContext&>(context));
      ClassicScriptResult r = evaluateClassicScript(
          *realm, String("var a = []; for (var i = 0; i < 5; i++) { var x = Math.random(); if (!(x >= 0 && x < 1)) "
                         "throw 1; a.push(x); } a.join()"),
          context.url(), 1);
      ASSERT_TRUE(r.ok);
      *out = toUtf8ForDisplay(js::context(*realm), raw(r.value));
      realm.reset();
      runtime.shutdown();
    }
    EXPECT_EQ(first, second);
    EXPECT_FALSE(first.empty());
  });
}

// Class ids are process-wide: a second runtime registers the same types
// without colliding (the wave-0 per-runtime cache returned 0 here).
TEST(JsRuntime, SecondRuntimeRegistersClasses) {
  runOnEngineThread([] {
    static const WrapperTypeInfo kA{.interfaceName = "TypeA"};
    static const WrapperTypeInfo kB{.interfaceName = "TypeB"};
    EventLoop loop1, loop2;
    Runtime one(loop1);
    ClassId a1 = one.classIdFor(kA);
    Runtime two(loop2);
    ClassId b2 = two.classIdFor(kB);
    ClassId a2 = two.classIdFor(kA);
    EXPECT_NE(a1, 0u);
    EXPECT_NE(b2, 0u);
    EXPECT_EQ(a1, a2);
    EXPECT_NE(a2, b2);
    EXPECT_TRUE(isWrapperClassId(a1));
    EXPECT_TRUE(isWrapperClassId(b2));
    two.shutdown();
    one.shutdown();
  });
}

namespace {
Realm* g_seenRealm = nullptr;
JSValue currentRealmFn(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  BindingCallScope scope(ctx);
  g_seenRealm = Realm::current();
  return JS_UNDEFINED;
}
}  // namespace

// js.md §2: Realm::current() is the realm of the running C function, also
// inside a microtask, where the execution-context stack is empty.
TEST(JsRuntime, CurrentRealmInsideBindingCalls) {
  runOnEngineThread([] {
    Env env;
    defineFunction(*env.realm, "probe", currentRealmFn);
    g_seenRealm = nullptr;
    ASSERT_TRUE(env.run("Promise.resolve().then(() => probe()); 1").ok);
    EXPECT_EQ(g_seenRealm, env.realm.get());
    EXPECT_EQ(Realm::current(), nullptr);
    EXPECT_EQ(Realm::forExecutionContext(env.context), env.realm.get());
    EXPECT_EQ(env.realm->serial() == 0, false);
  });
}

// js.md §3: ScriptValue and ValueHandle through the hooks; copies after
// shutdown are inert.
TEST(JsRuntime, ValueHandlesFollowTheHooks) {
  runOnEngineThread([] {
    Env env;
    size_t base = env.runtime.liveSlotCount();
    ScriptValue v = env.run("({k: 1})").value;
    ScriptValue copy = v;
    EXPECT_TRUE(copy.strictEquals(v));
    EXPECT_EQ(env.runtime.liveSlotCount(), base + 2);
    ScriptValue moved = std::move(copy);
    EXPECT_EQ(env.runtime.liveSlotCount(), base + 2);
    moved = ScriptValue();
    EXPECT_EQ(env.runtime.liveSlotCount(), base + 1);
    EXPECT_TRUE(ScriptValue::null().isNull());
    EXPECT_EQ(env.run("'s'").value.asString().value_or(String()), String("s"));
  });
}

#endif  // CPP_HTML_ENABLE_JS
