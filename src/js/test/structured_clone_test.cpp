// js_unit: structured serialization (HTML §2.7, docs/design/js.md §8):
// round trips of every supported type, identity and cycles, transfer,
// DataCloneError cases, platform objects, and a truncation / corruption
// sweep over hostile serialized data.
#if CPP_HTML_ENABLE_JS

#include <string>

#include "framework/test.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/structured_clone.h"
#include "test_bindings.h"

using namespace web;
using namespace web::js;
using jstest::DomEnv;
using jstest::runOnEngineThread;

namespace {

// structuredClone(value) as a global, through the free binding target.
JSValue cloneFn(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  BindingCallScope scope(ctx);
  ExceptionState es;
  StructuredSerializeOptions options;
  if (argc > 1 && JS_IsObject(argv[1])) {
    JSValue transfer = JS_GetPropertyStr(ctx, argv[1], "transfer");
    options.transfer = toSequence<ScriptValue>(
        ctx, transfer, [](JSContext* c, JSValueConst v, ExceptionState&) { return toScriptValue(c, v); }, es);
    JS_FreeValue(ctx, transfer);
  }
  ScriptValue result = structuredClone(*DomEnv::current->doc, copyValue(ctx, argc > 0 ? argv[0] : JS_UNDEFINED),
                                       options, es);
  if (throwIfException(ctx, es)) return JS_EXCEPTION;
  return toJS(ctx, result);
}

void installClone(DomEnv& env) {
  JS_SetPropertyStr(env.ctx(), global(*env.realm), "clone", JS_NewCFunction(env.ctx(), cloneFn, "clone", 2));
}

// A DOMException binding just big enough to test [Serializable].
ScriptWrappable* identity(void* p) { return static_cast<ScriptWrappable*>(p); }
JSValue exceptionGetter(JSContext* ctx, JSValueConst thisValue, int, JSValueConst*, int magic) {
  WrapperData* data = wrapperDataOf(thisValue);
  auto* e = data ? dynamic_cast<DOMException*>(data->object) : nullptr;
  if (!e) return JS_ThrowTypeError(ctx, "Illegal invocation");
  if (magic == 2) return JS_NewInt32(ctx, e->code());
  return newString(ctx, magic == 0 ? e->name() : e->message());
}
void installDOMException(Realm& realm, JSValue proto) {
  JSContext* ctx = context(realm);
  const char* names[] = {"name", "message", "code"};
  for (int i = 0; i < 3; ++i) {
    JSAtom atom = JS_NewAtom(ctx, names[i]);
    JS_DefinePropertyGetSet(ctx, proto, atom,
                            JS_NewCFunctionMagic(ctx, exceptionGetter, names[i], 0, JS_CFUNC_generic_magic, i),
                            JS_UNDEFINED, JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, atom);
  }
}
const WrapperTypeInfo kDOMExceptionType{.interfaceName = "DOMException",
                                        .installPrototype = installDOMException,
                                        .toNative = identity,
                                        .serializable = &DOMException::serializableOps()};

}  // namespace

TEST(JsStructuredClone, RoundTripsEveryType) {
  runOnEngineThread([] {
    DomEnv env;
    installClone(env);
    const char* checks[] = {
        "clone(undefined) === undefined && clone(null) === null && clone(true) === true",
        "Object.is(clone(-0), -0) && Number.isNaN(clone(NaN)) && clone(1e308) === 1e308",
        "clone('a\\uD800b') === 'a\\uD800b'",  // lone surrogates survive
        "clone(2n ** 200n + 1n) === 2n ** 200n + 1n && clone(-5n) === -5n",
        "var w = clone([Object(false), Object(3), Object('s'), Object(7n)]);"
        " typeof w[0] === 'object' && w[0].valueOf() === false && w[1].valueOf() === 3 &&"
        " w[2].valueOf() === 's' && w[3].valueOf() === 7n",
        "var d = new Date(1234567); var dc = clone(d); dc instanceof Date && dc.getTime() === 1234567 && dc !== d",
        "var re = clone(/a+b/gimsuy); re.source === 'a+b' && re.flags === 'gimsuy' && re.lastIndex === 0",
        "var b = new Uint8Array([1, 2, 3]).buffer; var bc = clone(b); bc.byteLength === 3 && new Uint8Array(bc)[2] === 3",
        "var u = new Uint16Array([1, 2, 3, 4]); var v = new Float64Array(u.buffer, 0, 1);"
        " var pair = clone([u.subarray(1), v]); pair[0] instanceof Uint16Array && pair[0].length === 3 &&"
        " pair[0][0] === 2 && pair[0].buffer === pair[1].buffer && pair[0].byteOffset === 2",
        "var dv = clone(new DataView(new ArrayBuffer(8), 2, 4)); dv instanceof DataView && dv.byteOffset === 2 &&"
        " dv.byteLength === 4",
        "var k = {}; var m = clone(new Map([[k, 'v'], ['x', k]])); var keys = [...m.keys()];"
        " m instanceof Map && m.size === 2 && m.get(keys[0]) === 'v' && m.get('x') === keys[0]",
        "var s = clone(new Set([1, 'a', 1])); s instanceof Set && s.size === 2 && s.has('a')",
        "var a = [1, , 3]; a.extra = 'e'; var ac = clone(a); ac.length === 3 && !(1 in ac) && ac.extra === 'e'",
        "var o = {x: 1, y: {z: [1]}}; o.self = o; var oc = clone(o); oc.self === oc && oc.y.z[0] === 1",
        "var shared = {}; var sc = clone({p: shared, q: shared}); sc.p === sc.q",
        "var e = clone(new TypeError('bad')); e instanceof TypeError && e.message === 'bad' &&"
        " !Object.keys(e).includes('message')",
        "var custom = new RangeError('r'); custom.name = 'Weird'; clone(custom) instanceof Error",
        "var proto = {inherited: 1}; var child = Object.create(proto); child.own = 2; var cc = clone(child);"
        " cc.own === 2 && cc.inherited === undefined && Object.getPrototypeOf(cc) === Object.prototype",
        "var big = clone(JSON.parse('{\"__proto__\": 5}')); Object.getOwnPropertyNames(big).join() === '__proto__'",
        "var r = new ArrayBuffer(4, {maxByteLength: 16}); var rc = clone(r); rc.resizable && rc.maxByteLength === 16",
        // Step 13 reads the view's internal slots, not replaced getters.
        "var gs = ['buffer', 'byteOffset', 'byteLength'].map(n =>"
        " Object.getOwnPropertyDescriptor(DataView.prototype, n));"
        " Object.defineProperty(DataView.prototype, 'byteOffset', {get() { return 0; }, configurable: true});"
        " Object.defineProperty(DataView.prototype, 'byteLength', {get() { return 8; }, configurable: true});"
        " var hv = clone(new DataView(new ArrayBuffer(8), 2, 4));"
        " ['buffer', 'byteOffset', 'byteLength'].forEach((n, i) => Object.defineProperty(DataView.prototype, n, gs[i]));"
        " hv.byteOffset === 2 && hv.byteLength === 4",
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(check), std::string("true")) << check;
  });
}

TEST(JsStructuredClone, DataCloneErrors) {
  runOnEngineThread([] {
    DomEnv env;
    installClone(env);
    const char* values[] = {"Symbol()", "function() {}", "new WeakMap()", "new Proxy({}, {})", "[Symbol('x')]",
                            "Promise.resolve()", "root"};
    for (const char* v : values) {
      std::string script = std::string("var n; try { clone(") + v + "); n = 'none'; } catch (e) { n = e.name; } n";
      EXPECT_EQ(env.eval(script.c_str()), std::string("DataCloneError")) << v;
    }
    // Getters run in order and their exceptions propagate unchanged.
    EXPECT_EQ(env.eval("var order = []; var t; try { clone({get a() { order.push('a'); return 1; },"
                       " get b() { order.push('b'); throw 'stop'; }, get c() { order.push('c'); }}); }"
                       " catch (e) { t = e; } order.join() + ':' + t"),
              std::string("a,b:stop"));
    // Nesting deeper than the limit fails cleanly.
    EXPECT_EQ(env.eval("var deep = []; for (var i = 0; i < 20000; i++) deep = [deep];"
                       " var dn; try { clone(deep); } catch (e) { dn = e.name; } dn"),
              std::string("DataCloneError"));
    EXPECT_EQ(env.eval("var ok = []; for (var i = 0; i < 5000; i++) ok = [ok]; Array.isArray(clone(ok))"),
              std::string("true"));
  });
}

// HTML §2.7.5 / §2.7.6: transferring detaches the source.
TEST(JsStructuredClone, Transfer) {
  runOnEngineThread([] {
    DomEnv env;
    installClone(env);
    const char* checks[] = {
        "var buf = new Uint8Array([9, 8, 7]).buffer; var view = new Uint8Array(buf, 1);"
        " var got = clone({b: buf, v: view}, {transfer: [buf]});"
        " buf.byteLength === 0 && got.b.byteLength === 3 && got.v.buffer === got.b && got.v[0] === 8",
        "var b2 = new ArrayBuffer(1); var e1; try { clone(1, {transfer: [b2, b2]}); } catch (e) { e1 = e.name; }"
        " e1 === 'DataCloneError' && b2.byteLength === 1",
        "var e2; try { clone(1, {transfer: [{}]}); } catch (e) { e2 = e.name; } e2 === 'DataCloneError'",
        "var b3 = new ArrayBuffer(2); clone(0, {transfer: [b3]}); var e3; try { clone(b3); } catch (e) { e3 = e.name; }"
        " e3 === 'DataCloneError'",
        "var b4 = new ArrayBuffer(2); var e4; try { clone(1, {transfer: [b4]}); clone(1, {transfer: [b4]}); }"
        " catch (e) { e4 = e.name; } e4 === 'DataCloneError'",
    };
    for (const char* check : checks) EXPECT_EQ(env.eval(check), std::string("true")) << check;
  });
}

// [Serializable] platform objects go through WrapperTypeInfo::serializable.
TEST(JsStructuredClone, SerializablePlatformObject) {
  runOnEngineThread([] {
    DOMException::kWrapperTypeKey.info = &kDOMExceptionType;
    registerWrapperTypeInfo(kDOMExceptionType);
    {
      DomEnv env;
      installClone(env);
      JSContext* ctx = env.ctx();
      JS_SetPropertyStr(ctx, global(*env.realm), "ex",
                        createDOMException(ctx, DOMExceptionCode::NotFoundError, String("lost")));
      EXPECT_EQ(env.eval("var c = clone(ex); c !== ex && c.name === 'NotFoundError' && c.message === 'lost' &&"
                         " c.code === 8 && Object.getPrototypeOf(c) === Object.getPrototypeOf(ex)"),
                std::string("true"));
      EXPECT_EQ(env.eval("var pair = clone([ex, ex]); pair[0] === pair[1]"), std::string("true"));
    }
    DOMException::kWrapperTypeKey.info = nullptr;
  });
}

// Deserialization treats its input as hostile: every prefix and many
// single-byte corruptions of a rich value either deserialize or fail with
// DataCloneError, never crash, hang or allocate without bound.
TEST(JsStructuredClone, TruncationAndCorruptionSweep) {
  runOnEngineThread([] {
    DOMException::kWrapperTypeKey.info = &kDOMExceptionType;
    registerWrapperTypeInfo(kDOMExceptionType);
    {
      DomEnv env;
      JSContext* ctx = env.ctx();
      JS_SetPropertyStr(ctx, global(*env.realm), "ex",
                        createDOMException(ctx, DOMExceptionCode::DataCloneError, String("d")));
      ScriptValue rich = env.value(
          "var o = {s: 'str\\u00e9', n: -0, big: 123456789012345678901234567890n, d: new Date(5), re: /x/g,"
          " m: new Map([[1, {a: [1, 2, 3]}]]), set: new Set(['q']), err: new SyntaxError('se'), ex: ex,"
          " u8: new Uint8Array([1, 2, 3, 4]), dv: new DataView(new ArrayBuffer(8), 4), arr: [1, , 'x'],"
          " w: [Object(1), Object('w'), Object(true), Object(2n)]}; o.self = o; o.u8b = o.u8.subarray(2); o");
      ExceptionState es;
      RefPtr<SerializedScriptValue> data = StructuredSerializer::serialize(*env.realm, rich, {}, es);
      ASSERT_TRUE(data);
      ASSERT_FALSE(es.hadException());
      const Bytes& bytes = data->data();
      ASSERT_GT(bytes.size(), 100u);
      ScriptValue back = StructuredSerializer::deserialize(*env.realm, *data, es);
      ASSERT_FALSE(es.hadException());
      JS_SetPropertyStr(ctx, global(*env.realm), "back", toJS(ctx, back));
      EXPECT_EQ(env.eval("back.self === back && back.big === o.big && back.u8b.buffer === back.u8.buffer &&"
                         " back.ex.message === 'd' && back.m.get(1).a[2] === 3 && back.err instanceof SyntaxError"),
                std::string("true"));
      size_t failures = 0, successes = 0;
      auto attempt = [&](Bytes mutated) {
        ExceptionState e;
        RefPtr<SerializedScriptValue> v = SerializedScriptValue::create(std::move(mutated));
        ScriptValue r = StructuredSerializer::deserialize(*env.realm, *v, e);
        if (e.hadException()) {
          EXPECT_EQ(e.code(), DOMExceptionCode::DataCloneError);
          ++failures;
        } else {
          ++successes;
        }
        EXPECT_FALSE(JS_HasException(ctx));
      };
      for (size_t n = 0; n < bytes.size(); ++n) attempt(Bytes(bytes.begin(), bytes.begin() + static_cast<long>(n)));
      for (size_t i = 0; i < bytes.size(); ++i) {
        for (uint8_t x : {0x01, 0x80, 0xff, 0x7f}) {
          Bytes mutated = bytes;
          mutated[i] ^= x;
          attempt(std::move(mutated));
        }
      }
      EXPECT_GT(failures, bytes.size());  // every truncation fails
      EXPECT_GT(successes, 0u);           // some corruptions only change values
      env.gc();
    }
    DOMException::kWrapperTypeKey.info = nullptr;
  });
}

#endif  // CPP_HTML_ENABLE_JS
