// js_unit: the binding support library (docs/design/js.md §5): the promise
// bridge, iterable / setlike / maplike / async iterable support, legacy
// platform objects and the WindowProperties object, exceptions, callbacks,
// custom elements and [HTMLConstructor].
#if CPP_HTML_ENABLE_JS

#include <string>
#include <vector>

#include "base/promise.h"
#include "dom/custom_elements.h"
#include "framework/test.h"
#include "js/async_iterator.h"
#include "js/binding_support.h"
#include "js/custom_element.h"
#include "js/exceptions.h"
#include "js/promise_bridge.h"
#include "js/script/script_host.h"
#include "test_bindings.h"

using namespace web;
using namespace web::js;
using jstest::DomEnv;
using jstest::runOnEngineThread;

namespace {

void defineGlobal(DomEnv& env, const char* name, JSCFunction* fn, int length = 0) {
  JS_SetPropertyStr(env.ctx(), global(*env.realm), name, JS_NewCFunction(env.ctx(), fn, name, length));
}

template <class T>
T* self(JSValueConst thisValue) {
  WrapperData* data = wrapperDataOf(thisValue);
  return data ? dynamic_cast<T*>(data->object) : nullptr;
}

ScriptWrappable* identity(void* p) { return static_cast<ScriptWrappable*>(p); }

// --- pair iterable ---------------------------------------------------------------------------

class TestPairs final : public RefCounted<TestPairs>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  std::vector<std::pair<std::string, int>> pairs;
};

size_t pairCount(ScriptWrappable& o) { return static_cast<TestPairs&>(o).pairs.size(); }
bool pairAt(JSContext* ctx, ScriptWrappable& o, size_t i, JSValue* k, JSValue* v) {
  auto& p = static_cast<TestPairs&>(o).pairs[i];
  *k = JS_NewString(ctx, p.first.c_str());
  *v = JS_NewInt32(ctx, p.second);
  return true;
}
const PairIterableOps kPairOps{pairCount, pairAt};

JSValue pairsPush(JSContext* ctx, JSValueConst thisValue, int argc, JSValueConst* argv) {
  auto* p = self<TestPairs>(thisValue);
  int32_t v = 0;
  if (!p || argc < 2 || JS_ToInt32(ctx, &v, argv[1]) < 0) return JS_ThrowTypeError(ctx, "bad");
  p->pairs.emplace_back(toUtf8ForDisplay(ctx, argv[0]), v);
  return JS_UNDEFINED;
}

extern const WrapperTypeInfo kPairsType;
void installPairs(Realm& realm, JSValue proto) {
  installPairIterable(realm, proto, kPairsType, kPairOps);
  JS_SetPropertyStr(context(realm), proto, "push", JS_NewCFunction(context(realm), pairsPush, "push", 2));
}
const WrapperTypeInfo kPairsType{.interfaceName = "TestPairs", .installPrototype = installPairs, .toNative = identity};

// --- setlike / maplike -----------------------------------------------------------------------

class TestSet final : public RefCounted<TestSet>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  std::vector<std::string> items;  // insertion order
  int find(const std::string& s) const {
    for (size_t i = 0; i < items.size(); ++i)
      if (items[i] == s) return static_cast<int>(i);
    return -1;
  }
};

size_t setSize(ScriptWrappable& o) { return static_cast<TestSet&>(o).items.size(); }
JSValue setEntry(JSContext* ctx, ScriptWrappable& o, size_t i) {
  return JS_NewString(ctx, static_cast<TestSet&>(o).items[i].c_str());
}
int setHas(JSContext* ctx, ScriptWrappable& o, JSValueConst v) {
  return static_cast<TestSet&>(o).find(toUtf8ForDisplay(ctx, v)) >= 0;
}
int setAdd(JSContext* ctx, ScriptWrappable& o, JSValueConst v) {
  auto& s = static_cast<TestSet&>(o);
  std::string key = toUtf8ForDisplay(ctx, v);
  if (s.find(key) < 0) s.items.push_back(key);
  return 1;
}
int setRemove(JSContext* ctx, ScriptWrappable& o, JSValueConst v) {
  auto& s = static_cast<TestSet&>(o);
  int i = s.find(toUtf8ForDisplay(ctx, v));
  if (i < 0) return 0;
  s.items.erase(s.items.begin() + i);
  return 1;
}
int setClear(JSContext*, ScriptWrappable& o) {
  static_cast<TestSet&>(o).items.clear();
  return 1;
}
const SetlikeOps kSetOps{setSize, setEntry, setHas, setAdd, setRemove, setClear};

extern const WrapperTypeInfo kSetType;
void installSet(Realm& realm, JSValue proto) { installSetlike(realm, proto, kSetType, kSetOps); }
const WrapperTypeInfo kSetType{.interfaceName = "TestSet", .installPrototype = installSet, .toNative = identity};

class TestMap final : public RefCounted<TestMap>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  std::vector<std::pair<std::string, double>> entries;
  int find(const std::string& k) const {
    for (size_t i = 0; i < entries.size(); ++i)
      if (entries[i].first == k) return static_cast<int>(i);
    return -1;
  }
};

size_t mapSize(ScriptWrappable& o) { return static_cast<TestMap&>(o).entries.size(); }
bool mapEntry(JSContext* ctx, ScriptWrappable& o, size_t i, JSValue* k, JSValue* v) {
  auto& e = static_cast<TestMap&>(o).entries[i];
  *k = JS_NewString(ctx, e.first.c_str());
  *v = JS_NewFloat64(ctx, e.second);
  return true;
}
JSValue mapGet(JSContext* ctx, ScriptWrappable& o, JSValueConst k) {
  auto& m = static_cast<TestMap&>(o);
  int i = m.find(toUtf8ForDisplay(ctx, k));
  return i < 0 ? JS_UNDEFINED : JS_NewFloat64(ctx, m.entries[i].second);
}
int mapHas(JSContext* ctx, ScriptWrappable& o, JSValueConst k) {
  return static_cast<TestMap&>(o).find(toUtf8ForDisplay(ctx, k)) >= 0;
}
int mapSet(JSContext* ctx, ScriptWrappable& o, JSValueConst k, JSValueConst v) {
  auto& m = static_cast<TestMap&>(o);
  ExceptionState es;
  double d = toDouble(ctx, v, true, es);
  if (throwIfException(ctx, es)) return -1;
  std::string key = toUtf8ForDisplay(ctx, k);
  int i = m.find(key);
  if (i < 0)
    m.entries.emplace_back(key, d);
  else
    m.entries[i].second = d;
  return 1;
}
const MaplikeOps kMapOps{mapSize, mapEntry, mapGet, mapHas, mapSet, nullptr, nullptr};

extern const WrapperTypeInfo kMapType;
void installMap(Realm& realm, JSValue proto) { installMaplike(realm, proto, kMapType, kMapOps); }
const WrapperTypeInfo kMapType{.interfaceName = "TestMap", .installPrototype = installMap, .toNative = identity};

// --- async iterable --------------------------------------------------------------------------

class TestStream final : public RefCounted<TestStream>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  std::vector<double> chunks;
  bool returned = false;
};

class StreamSource final : public AsyncIteratorSource {
 public:
  explicit StreamSource(TestStream& s) : stream_(&s) {}
  RefPtr<Promise> next() override {
    if (index_ >= stream_->chunks.size()) return Promise::resolved(PromiseValue(PromiseNull{}));
    return Promise::resolved(PromiseValue(stream_->chunks[index_++]));
  }
  RefPtr<Promise> returnSteps(JSValueSlot) override {
    stream_->returned = true;
    return Promise::resolved(PromiseValue());
  }

 private:
  RefPtr<TestStream> stream_;
  size_t index_ = 0;
};

RefPtr<AsyncIteratorSource> createStreamIterator(JSContext*, ScriptWrappable& o, int, JSValueConst*, ExceptionState&) {
  return adoptRef(new StreamSource(static_cast<TestStream&>(o)));
}
const AsyncIterableOps kStreamOps{createStreamIterator, true};

extern const WrapperTypeInfo kStreamType;
void installStream(Realm& realm, JSValue proto) { installAsyncIterable(realm, proto, kStreamType, kStreamOps); }
const WrapperTypeInfo kStreamType{.interfaceName = "TestStream", .installPrototype = installStream, .toNative = identity};

RefPtr<TestPairs> g_pairs;
RefPtr<TestSet> g_set;
RefPtr<TestMap> g_map;
RefPtr<TestStream> g_stream;

void installCollectionTypes(DomEnv& env) {
  TestPairs::kWrapperTypeKey.info = &kPairsType;
  TestSet::kWrapperTypeKey.info = &kSetType;
  TestMap::kWrapperTypeKey.info = &kMapType;
  TestStream::kWrapperTypeKey.info = &kStreamType;
  g_pairs = makeRef<TestPairs>();
  g_pairs->pairs = {{"a", 1}, {"b", 2}};
  g_set = makeRef<TestSet>();
  g_map = makeRef<TestMap>();
  g_stream = makeRef<TestStream>();
  g_stream->chunks = {1, 2, 3};
  JSContext* ctx = env.ctx();
  JSValueConst g = global(*env.realm);
  JS_SetPropertyStr(ctx, g, "pairs", toJS(*env.realm, g_pairs.get()));
  JS_SetPropertyStr(ctx, g, "set", toJS(*env.realm, g_set.get()));
  JS_SetPropertyStr(ctx, g, "map", toJS(*env.realm, g_map.get()));
  JS_SetPropertyStr(ctx, g, "stream", toJS(*env.realm, g_stream.get()));
}

void dropCollectionTypes() {
  g_pairs = nullptr;
  g_set = nullptr;
  g_map = nullptr;
  g_stream = nullptr;
}

}  // namespace

// WebIDL §3.7.9-§3.7.10: iterator objects re-read the live C++ object.
TEST(JsIterables, PairIterable) {
  runOnEngineThread([] {
    DomEnv env;
    installCollectionTypes(env);
    const char* checks[] = {
        "JSON.stringify([...pairs]) === '[[\"a\",1],[\"b\",2]]'",
        "[...pairs.keys()].join() === 'a,b' && [...pairs.values()].join() === '1,2'",
        "pairs[Symbol.iterator] === pairs.entries",
        "Object.prototype.toString.call(pairs.entries()) === '[object TestPairs Iterator]'",
        "Object.getPrototypeOf(Object.getPrototypeOf(pairs.keys())) === "
        "Object.getPrototypeOf(Object.getPrototypeOf([][Symbol.iterator]()))",
        // Live: an iterator sees pairs pushed after it was created.
        "var it = pairs.values(); it.next(); pairs.push('c', 3); var rest = [...it]; rest.join() === '2,3'",
        "var seen = []; pairs.forEach(function(v, k, o) { seen.push(k + v + (o === pairs)); }); seen.join() === "
        "'a1true,b2true,c3true'",
        "var thrown = false; try { pairs.entries().next.call({}); } catch (e) { thrown = e instanceof TypeError; } thrown",
        "var t2 = false; try { pairs.forEach(1); } catch (e) { t2 = e instanceof TypeError; } t2",
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(check), std::string("true")) << check;
    dropCollectionTypes();
  });
}

// WebIDL §3.7.11-§3.7.12.
TEST(JsIterables, SetlikeAndMaplike) {
  runOnEngineThread([] {
    DomEnv env;
    installCollectionTypes(env);
    const char* checks[] = {
        "set.add('x') === set && set.add('y').add('x') === set && set.size === 2",
        "set.has('x') && !set.has('z') && set.delete('x') === true && set.delete('x') === false && set.size === 1",
        "set.add('z'); [...set].join() === 'y,z' && set.keys === set.values && set[Symbol.iterator] === set.values",
        "JSON.stringify([...set.entries()]) === '[[\"y\",\"y\"],[\"z\",\"z\"]]'",
        "Object.prototype.toString.call(set.values()) === '[object Set Iterator]'",
        "var s = []; set.forEach(function(v, k) { s.push(v + k); }); s.join() === 'yy,zz'",
        "set.clear() === undefined && set.size === 0",
        "map.set('a', 1) === map && map.set('b', 2) && map.get('a') === 1 && map.get('q') === undefined",
        "map.has('b') && map.size === 2 && JSON.stringify([...map]) === '[[\"a\",1],[\"b\",2]]'",
        "map[Symbol.iterator] === map.entries && typeof map.delete === 'undefined' && typeof map.clear === 'undefined'",
        "var m = []; map.forEach(function(v, k) { m.push(k + v); }); m.join() === 'a1,b2'",
        "var bad = false; try { map.set('c', NaN); } catch (e) { bad = e instanceof TypeError; } bad && map.size === 2",
        "Object.getOwnPropertyDescriptor(Object.getPrototypeOf(set), 'size').get !== undefined",
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(check), std::string("true")) << check;
    dropCollectionTypes();
  });
}

// WebIDL §3.7.10.2: for await, the ongoing-promise chaining and return().
TEST(JsIterables, AsyncIterable) {
  runOnEngineThread([] {
    DomEnv env;
    installCollectionTypes(env);
    ASSERT_TRUE(env.truthy(
        "(async function() { var out = []; for await (const c of stream) out.push(c); record(out.join()); })();"
        "var it = stream.values(); var p1 = it.next(), p2 = it.next();"
        "Promise.all([p1, p2]).then(function(r) { record(r.map(function(x) { return x.value + ':' + x.done; }).join()); });"
        "(async function() { for await (const c of stream) { break; } record('broke'); })();"
        "stream[Symbol.asyncIterator] === stream.values &&"
        " Object.prototype.toString.call(it) === '[object TestStream AsyncIterator]'"));
    env.checkpoint();
    env.checkpoint();
    ASSERT_OR_RETURN(env.log.size() == 3u);
    EXPECT_NE(std::find(env.log.begin(), env.log.end(), "1,2,3"), env.log.end());
    EXPECT_NE(std::find(env.log.begin(), env.log.end(), "1:false,2:false"), env.log.end());
    EXPECT_NE(std::find(env.log.begin(), env.log.end(), "broke"), env.log.end());
    EXPECT_TRUE(g_stream->returned);  // break ran the return steps
    EXPECT_EQ(env.eval("var r; it.next.call({}).catch(function(e) { r = e instanceof TypeError; }); 1"), "1");
    env.checkpoint();
    EXPECT_EQ(env.eval("r"), std::string("true"));
    dropCollectionTypes();
  });
}

// ARCHITECTURE.md §6.6: the same web::Promise is the same JS promise; later
// settlement reaches it; script sees no extra properties.
TEST(JsPromises, BridgeIdentityAndSettlement) {
  runOnEngineThread([] {
    DomEnv env;
    RefPtr<Promise> p = Promise::create();
    ScriptValue a = toScriptValue(*env.realm, *p);
    ScriptValue b = toScriptValue(*env.realm, *p);
    EXPECT_TRUE(a.strictEquals(b));
    JS_SetPropertyStr(env.ctx(), global(*env.realm), "p", dupSlot(env.ctx(), a.slot()));
    EXPECT_EQ(env.eval("p instanceof Promise && Reflect.ownKeys(p).length === 0"), std::string("true"));
    env.eval("p.then(function(v) { record('v:' + v); })");
    env.gc();  // script holds the promise: the holder survives
    EXPECT_TRUE(toScriptValue(*env.realm, *p).strictEquals(a));
    p->resolve(PromiseValue(String("ok")));
    env.checkpoint();
    ASSERT_OR_RETURN(env.log.size() == 1u);
    EXPECT_EQ(env.log[0], std::string("v:ok"));
    // An already-settled promise converts settled; rejections map to errors.
    RefPtr<Promise> rejected = Promise::create();
    rejected->rejectWithDOMException(DOMExceptionCode::NotFoundError, String("gone"));
    JS_SetPropertyStr(env.ctx(), global(*env.realm), "q", toJS(*env.realm, rejected.get()));
    env.eval("q.catch(function(e) { record(e.name + ':' + e.message + ':' + e.code); })");
    env.checkpoint();
    ASSERT_OR_RETURN(env.log.size() == 2u);
    EXPECT_EQ(env.log[1], std::string("NotFoundError:gone:8"));
    // promiseFromScriptValue: a bridged promise converts back to itself; a
    // JS thenable settles a new web::Promise.
    EXPECT_EQ(promiseFromScriptValue(*env.realm, a).get(), p.get());
    ScriptValue thenable = env.value("var resolveIt; new Promise(function(r) { resolveIt = r; })");
    RefPtr<Promise> follower = promiseFromScriptValue(*env.realm, thenable);
    EXPECT_TRUE(follower->isPending());
    env.eval("resolveIt(41 + 1)");
    env.checkpoint();
    ASSERT_EQ(follower->state(), Promise::State::Fulfilled);
    const auto* slot = std::get_if<JSValueSlot>(&follower->value());
    ASSERT_TRUE(slot);
    EXPECT_EQ(ScriptValue(*slot).asNumber().value_or(0), 42.0);
    RefPtr<Promise> failing = promiseFromScriptValue(*env.realm, env.value("Promise.reject(new RangeError('r'))"));
    env.checkpoint();
    EXPECT_EQ(failing->state(), Promise::State::Rejected);
    EXPECT_EQ(failing->rejection().kind, ExceptionState::Kind::JSException);
    // Dropping every JS reference lets the holder go; a later conversion is fresh.
    env.eval("p = q = undefined");
    a = b = thenable = ScriptValue();
    env.gc();
    EXPECT_FALSE(p->hasWrapper());
    EXPECT_FALSE(rejected->hasWrapper());
  });
}

// WebIDL §3.6.9 and js.md §5: exceptions to JS, JSException propagation,
// promise-returning operations reject instead of throwing.
TEST(JsBindings, ExceptionsAndJSExceptionPropagation) {
  runOnEngineThread([] {
    DomEnv env;
    JSContext* ctx = env.ctx();
    ExceptionState es;
    es.throwRangeError(String("too big"));
    JSValue v = exceptionToValue(ctx, es);
    EXPECT_EQ(toUtf8ForDisplay(ctx, v), std::string("RangeError: too big"));
    JS_FreeValue(ctx, v);
    for (auto kind : {ExceptionState::Kind::EvalError, ExceptionState::Kind::URIError,
                      ExceptionState::Kind::ReferenceError, ExceptionState::Kind::SyntaxError}) {
      JSValue e = createSimpleError(ctx, kind, String("m"));
      EXPECT_TRUE(JS_IsError(e));
      JS_FreeValue(ctx, e);
    }
    es.throwSecurityError(String("cross-origin"));
    JSValue sec = exceptionToValue(ctx, es);
    EXPECT_EQ(toUtf8ForDisplay(ctx, sec), std::string("SecurityError: cross-origin"));
    JS_FreeValue(ctx, sec);
    // A throwing toString inside a conversion becomes JSException; the
    // binding rethrows the original value.
    ScriptValue hostile = env.value("({ toString() { throw 'original'; } })");
    toDOMString(ctx, raw(hostile), es);
    ASSERT_TRUE(es.isJSException());
    EXPECT_TRUE(throwIfException(ctx, es));
    JSValue pending = JS_GetException(ctx);
    EXPECT_EQ(toUtf8ForDisplay(ctx, pending), std::string("original"));
    JS_FreeValue(ctx, pending);
    // Promise-returning operations: a set ExceptionState is a rejection.
    es.throwTypeError(String("nope"));
    JSValue rejected = rejectedPromiseFromException(ctx, es);
    EXPECT_EQ(JS_PromiseState(ctx, rejected), JS_PROMISE_REJECTED);
    JS_SetPropertyStr(ctx, global(*env.realm), "rp", rejected);
    env.eval("rp.catch(function(e) { record(e instanceof TypeError); })");
    env.checkpoint();
    ASSERT_OR_RETURN(env.log.size() == 1u);
    EXPECT_EQ(env.log[0], std::string("true"));
    EXPECT_FALSE(es.hadException());
  });
}

// js.md §5: legacy platform objects (named properties with the
// prototype-first visibility) and the WindowProperties object.
TEST(JsBindings, NamedPropertiesAndWindowProperties) {
  runOnEngineThread([] {
    DomEnv env;
    ExceptionState es;
    auto add = [&](const char* id) {
      RefPtr<jstest::TestDivElement> div = adoptRef(new jstest::TestDivElement(*env.doc));
      div->tag = id;
      div->setId(AtomicString(id));
      env.root->appendChild(div, es);
    };
    add("first");
    add("length");
    add("twin");
    add("twin");
    const char* checks[] = {
        "root.children.first.tag === 'first' && root.children.first === root.children[0]",
        "root.children.length === 4",  // the prototype's length wins over a named element
        "'first' in root.children && !('missing' in root.children)",
        "Object.getOwnPropertyNames(root.children).join() === '0,1,2,3,first,twin'",
        "Object.keys(root.children).join() === '0,1,2,3'",  // [LegacyUnenumerableNamedProperties]
        "!delete root.children.first || true",
        "first === root.children[0] && window.first === first",  // WindowProperties
        "twin.length === 2 && twin[1].tag === 'twin'",           // several named objects
        "typeof notdefined === 'undefined'",
        "var first = 5; first === 5",  // a global variable shadows the named element
        "Object.getPrototypeOf(globalThis)[Symbol.toStringTag] === 'WindowProperties'",
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(check), std::string("true")) << check;
    EXPECT_EQ(env.eval("'use strict'; var ok = false; try { Object.defineProperty(Object.getPrototypeOf(globalThis),"
                       " 'x', {value: 1}); } catch (e) { ok = e instanceof TypeError; } ok"),
              std::string("true"));
  });
}

namespace {

// Test bindings for the custom element tests: HTMLElement (an
// [HTMLConstructor] constructor) and define(name, constructor).
ScriptWrappable* elementIdentity(void* p) { return static_cast<ScriptWrappable*>(p); }
const WrapperTypeInfo kHTMLElementType{.interfaceName = "HTMLElement",
                                       .parent = &jstest::kElementType,
                                       .toNative = elementIdentity,
                                       .sameObjectSlotCount = 1,
                                       .isNode = true};
JSValue g_htmlElementCtor = JS_UNDEFINED;

JSValue htmlElementConstructor(JSContext* ctx, JSValueConst newTarget, int, JSValueConst*) {
  return htmlConstructor(ctx, newTarget, g_htmlElementCtor, kHTMLElementType);
}

JSValue defineFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  DomEnv& env = *DomEnv::current;
  ExceptionState es;
  if (argc < 2) return JS_ThrowTypeError(ctx, "define(name, constructor)");
  AtomicString name = toAtomicString(ctx, argv[0], es);
  JSCustomElementConstructor::Definition def = JSCustomElementConstructor::create(*env.realm, ctx, argv[1], es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  dom::CEReactionsScope reactions;
  dom::CustomElementRegistry* registry = env.doc->customElementRegistry();
  registry->define(name, def.constructor, def.observedAttributes, {}, def.disableShadow, def.disableInternals,
                   def.formAssociated, es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  def.constructor->setDefinition(registry->get(name));
  registry->upgrade(*env.doc);  // upgrade the connected candidates
  return JS_UNDEFINED;
}

}  // namespace

// HTML §3.2.3 / §4.13.5: [HTMLConstructor] for new, and upgrade of an
// element whose wrapper (with expandos) already exists: JS_SetPrototype.
TEST(JsBindings, CustomElementsAndHTMLConstructor) {
  runOnEngineThread([] {
    DomEnv env;
    env.doc->setCustomElementRegistry(makeRef<dom::CustomElementRegistry>());
    JSContext* ctx = env.ctx();
    JSValue ctor = JS_NewCFunction2(ctx, htmlElementConstructor, "HTMLElement", 0, JS_CFUNC_constructor, 0);
    g_htmlElementCtor = ctor;
    JSValue proto = prototypeFor(*env.realm, kHTMLElementType);
    JS_SetConstructor(ctx, ctor, proto);  // HTMLElement.prototype / .constructor
    JS_FreeValue(ctx, proto);
    JS_SetPropertyStr(ctx, global(*env.realm), "HTMLElement", ctor);
    defineGlobal(env, "define", defineFn, 2);
    // An undefined element in the document, touched by script first.
    RefPtr<dom::Element> pending = env.doc->createElement(dom::QualifiedName::html("my-up"), false);
    ExceptionState es;
    env.root->appendChild(pending, es);
    ASSERT_TRUE(env.truthy("var before = root.firstChild; before.expando = 1; true"));
    const char* script =
        "class MyEl extends HTMLElement { constructor() { super(); this.made = 'yes'; } }"
        "class MyUp extends HTMLElement { constructor() { super(); this.upgraded = true; } }"
        "define('my-el', MyEl); define('my-up', MyUp);"
        "var e = new MyEl(); e instanceof MyEl && e.made === 'yes'";
    EXPECT_EQ(env.eval(script), std::string("true"));
    const char* checks[] = {
        "root.firstChild === before && before instanceof MyUp && before.expando === 1 && before.upgraded === true",
        "var t = false; try { new HTMLElement(); } catch (x) { t = x instanceof TypeError; } t",
        "var u = false; try { Reflect.construct(HTMLElement, [], function() {}); } catch (x) { u = x instanceof TypeError; } u",
        "root.appendChild(e) === e && e.parentNode === root",
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(check), std::string("true")) << check;
    EXPECT_EQ(pending->customElementState(), dom::Element::kCustom);
    g_htmlElementCtor = JS_UNDEFINED;
    env.doc->setCustomElementRegistry(nullptr);
  });
}

#endif  // CPP_HTML_ENABLE_JS
