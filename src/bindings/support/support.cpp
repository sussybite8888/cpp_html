// Shared helpers of the generated bindings (support.h; WebIDL §3.2, §3.6-§3.7, §3.13).
#include "bindings/support/support.h"

#include <cstring>
#include <unordered_map>

#include "base/assert.h"
#include "html/elements/sections/aria_reflection.h"
#include "js/script/script_internal.h"
#include "js/state.h"

namespace web::bindings::support {

namespace {

// Per-realm interface objects, keyed by (realm, type). The values are not counted: they are read only
// while installing the realm (parent [[Prototype]] links) and compared by identity ([HTMLConstructor]
// step 2, whose active function object is alive while it runs). beginRealm() drops a dead realm's
// entries when a new realm reuses its address.
struct Key {
  const js::Realm* realm;
  const js::WrapperTypeInfo* type;
  bool operator==(const Key& o) const { return realm == o.realm && type == o.type; }
};
struct KeyHash {
  size_t operator()(const Key& k) const {
    return std::hash<const void*>()(k.realm) * 31 ^ std::hash<const void*>()(k.type);
  }
};
std::unordered_map<Key, JSValue, KeyHash>& interfaceObjects() {
  static std::unordered_map<Key, JSValue, KeyHash> table;
  return table;
}

}  // namespace

js::Realm& currentRealm(JSContext* ctx) {
  js::Realm* realm = js::realmFor(ctx);
  if (realm && realm->isAlive()) return *realm;
  // A function of a retired realm (a removed iframe's own prototype chain) runs
  // in a context whose Realm is gone (HTML section 8.1.4.1: the function's realm
  // stays reachable through the object). Chrome keeps running such functions in
  // the detached context; this engine has no realm state left to run in, so it
  // falls back to the running script's realm, else any live realm of the same
  // runtime. The result is never null for a script that is executing.
  if (js::Realm* running = js::Realm::current(); running && running->isAlive()) return *running;
  if (js::Runtime* runtime = js::runtimeFor(ctx)) {
    for (js::Realm* candidate : runtime->realms())
      if (candidate && candidate->isAlive()) return *candidate;
  }
  CHECK_MSG(realm, "a binding ran in a context without a js::Realm");
  return *realm;
}

js::Realm& relevantRealm(JSContext* ctx, JSValueConst thisValue) {
  if (js::Realm* realm = js::relevantRealmOf(thisValue)) return *realm;
  return currentRealm(ctx);
}

dom::ExecutionContext& executionContext(JSContext* ctx) { return currentRealm(ctx).executionContext(); }

bool exposedIn(js::Realm& realm, uint32_t exposureMask, bool secureContext) {
  uint32_t bit = realm.globalKind() == js::Realm::GlobalKind::Window ? js::kExposedWindow : js::kExposedDedicatedWorker;
  if (!(exposureMask & bit)) return false;
  return !secureContext || realm.executionContext().isSecureContext();
}

void prefixException(ExceptionState& es, const char* prefix) {
  if (!es.hadException() || es.isJSException() || !prefix) return;
  String message = String::fromUtf8(prefix) + es.message();
  ExceptionState::Kind kind = es.kind();
  DOMExceptionCode code = es.code();
  es.clear();
  switch (kind) {
    case ExceptionState::Kind::TypeError: es.throwTypeError(message); break;
    case ExceptionState::Kind::RangeError: es.throwRangeError(message); break;
    case ExceptionState::Kind::SecurityError: es.throwSecurityError(message); break;
    case ExceptionState::Kind::SyntaxError: es.throwSyntaxError(message); break;
    case ExceptionState::Kind::ReferenceError: es.throwReferenceError(message); break;
    case ExceptionState::Kind::EvalError: es.throwEvalError(message); break;
    case ExceptionState::Kind::URIError: es.throwURIError(message); break;
    default: es.throwDOMException(code, message); break;
  }
}

void notEnoughArguments(ExceptionState& es, const char* prefix, int required, int given) {
  es.throwTypeError(String::fromUtf8(std::string(prefix) + std::to_string(required) +
                                     (required == 1 ? " argument" : " arguments") + " required, but only " +
                                     std::to_string(given) + " present."));
}

JSValue throwNotEnoughArguments(JSContext* ctx, const char* prefix, int required, int given) {
  ExceptionState es;
  notEnoughArguments(es, prefix, required, given);
  return js::throwException(ctx, es);
}

JSValue throwNotSupported(JSContext* ctx, const char* what) {
  return js::throwDOMException(ctx, DOMExceptionCode::NotSupportedError,
                               String::fromUtf8(std::string(what) + " is not supported."));
}

// --- interface values ---------------------------------------------------------------------------------------

ScriptWrappable* unwrapInterface(JSContext* ctx, JSValueConst value, const js::WrapperTypeInfo* type) {
  if (!JS_IsObject(value)) return nullptr;
  if (js::WrapperData* data = js::wrapperDataOf(value)) {
    if (js::inheritsFrom(data->type, type)) return data->object;
    return nullptr;
  }
  // The global object is a plain object (js.md §2 step 2): found through the global -> Realm map.
  if (js::Runtime* runtime = js::runtimeFor(ctx)) {
    if (js::Realm* realm = runtime->realmForGlobal(JS_VALUE_GET_PTR(value))) {
      if (realm->isAlive() && js::inheritsFrom(&realm->globalType(), type)) return &realm->globalObject();
    }
  }
  return nullptr;
}

bool isPlatformObject(JSValueConst v) { return js::wrapperDataOf(v) != nullptr; }

bool implementsInterface(JSContext* ctx, JSValueConst v, const js::WrapperTypeInfo* type) {
  return unwrapInterface(ctx, v, type) != nullptr;
}

js::ScriptValue toObject(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  if (!JS_IsObject(v)) {  // WebIDL §3.2.14
    es.throwTypeError("The provided value is not of type 'object'.");
    return js::ScriptValue();
  }
  return js::copyValue(ctx, v);
}

js::ScriptValue toSymbol(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  if (!JS_IsSymbol(v)) {  // §3.2.15
    es.throwTypeError("The provided value is not of type 'symbol'.");
    return js::ScriptValue();
  }
  return js::copyValue(ctx, v);
}

js::ScriptValue toBigInt(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  if (JS_IsBigInt(v)) return js::copyValue(ctx, v);  // §3.2.3: ToBigInt(V)
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue ctor = JS_GetPropertyStr(ctx, global, "BigInt");
  JS_FreeValue(ctx, global);
  JSValue result = JS_Call(ctx, ctor, JS_UNDEFINED, 1, &v);
  JS_FreeValue(ctx, ctor);
  if (JS_IsException(result)) {
    js::capturePendingException(ctx, es);
    return js::ScriptValue();
  }
  return js::adopt(ctx, result);
}

RefPtr<Promise> toPromise(JSContext* ctx, JSValueConst v, ExceptionState&) {
  // §3.2.23: PromiseResolve(%Promise%, V); the bridge settles the web::Promise with it.
  return js::promiseFromScriptValue(currentRealm(ctx), js::copyValue(ctx, v));
}

bool isBufferSource(JSValueConst v, uint32_t kinds, int typedArrayType) {
  if (!JS_IsObject(v)) return false;
  if ((kinds & kArrayBuffer) && JS_IsArrayBuffer(v)) return true;
  if ((kinds & kDataView) && JS_IsDataView(v)) return true;
  if (kinds & kTypedArray) {
    int t = JS_GetTypedArrayType(v);
    if (t >= 0 && (typedArrayType < 0 || t == typedArrayType)) return true;
  }
  return false;
}

js::ArrayBufferViewRef toBufferRef(JSContext* ctx, JSValueConst v, uint32_t kinds, int typedArrayType,
                                   const char* typeName, ExceptionState& es) {
  if (!isBufferSource(v, kinds, typedArrayType)) {  // §3.2.25-§3.2.27: TypeError for any other value
    es.throwTypeError(String::fromUtf8(std::string("The provided value is not of type '") + typeName + "'."));
    return js::ArrayBufferViewRef();
  }
  std::optional<js::ArrayBufferViewRef> ref = js::toArrayBufferViewRef(ctx, v, es);
  return ref ? *ref : js::ArrayBufferViewRef();
}

Bytes toBufferBytes(JSContext* ctx, JSValueConst v, uint32_t kinds, int typedArrayType, const char* typeName,
                    ExceptionState& es) {
  js::ArrayBufferViewRef ref = toBufferRef(ctx, v, kinds, typedArrayType, typeName, es);
  if (es.hadException()) return {};
  return Bytes(ref.bytes.begin(), ref.bytes.end());
}

Bytes transferBuffer(JSContext* ctx, JSValueConst v, ExceptionState& es) { return js::transferArrayBuffer(ctx, v, es); }

bool checkCallable(JSContext* ctx, JSValueConst v, bool treatNonObjectAsNull, ExceptionState& es) {
  if (treatNonObjectAsNull) return JS_IsObject(v);  // §3.3.21 [LegacyTreatNonObjectAsNull]
  if (!JS_IsFunction(ctx, v)) {                       // §3.2.20 step 1
    es.throwTypeError("The provided value is not a function.");
    return false;
  }
  return true;
}

bool checkCallbackInterface(JSContext*, JSValueConst v, ExceptionState& es) {
  if (!JS_IsObject(v)) {  // §3.2.16
    es.throwTypeError("The provided value is not an object.");
    return false;
  }
  return true;
}

int hasIteratorMethod(JSContext* ctx, JSValueConst v, ExceptionState& es) {
  if (!JS_IsObject(v)) return 0;
  JSAtom atom = js::wellKnownSymbol(ctx, "iterator");
  JSValue method = JS_GetProperty(ctx, v, atom);
  JS_FreeAtom(ctx, atom);
  if (JS_IsException(method)) {
    js::capturePendingException(ctx, es);
    return -1;
  }
  bool callable = JS_IsFunction(ctx, method);
  bool present = !JS_IsUndefined(method) && !JS_IsNull(method);
  JS_FreeValue(ctx, method);
  if (present && !callable) {  // GetMethod step 3: a non-callable, non-undefined method throws
    es.throwTypeError("The object's @@iterator property is not callable.");
    return -1;
  }
  return callable ? 1 : 0;
}

JSValue byteStringToJS(JSContext* ctx, const std::string& s) { return js::newString(ctx, String::fromLatin1(s)); }

JSValue bytesToJS(JSContext* ctx, ByteSpan bytes, const char* typeName) {
  JSValue buffer = js::toJSBytes(ctx, bytes);
  if (JS_IsException(buffer) || !typeName || std::strcmp(typeName, "ArrayBuffer") == 0) return buffer;
  // A typed-array result (e.g. Uint8Array): new %TypedArray%(buffer).
  JSValue global = JS_GetGlobalObject(ctx);
  JSValue ctor = JS_GetPropertyStr(ctx, global, std::strcmp(typeName, "ArrayBufferView") == 0 ? "Uint8Array" : typeName);
  JS_FreeValue(ctx, global);
  if (!JS_IsConstructor(ctx, ctor)) {
    JS_FreeValue(ctx, ctor);
    return buffer;
  }
  JSValue view = JS_CallConstructor(ctx, ctor, 1, &buffer);
  JS_FreeValue(ctx, ctor);
  JS_FreeValue(ctx, buffer);
  return view;
}

// --- attributes and operations -------------------------------------------------------------------------------

JSValue replaceableSetter(JSContext* ctx, JSValueConst thisValue, const char* name, JSValueConst value) {
  if (!JS_IsObject(thisValue)) return JS_ThrowTypeError(ctx, "Illegal invocation");
  // CreateDataProperty(this, name, V): writable, enumerable, configurable.
  if (JS_DefinePropertyValueStr(ctx, thisValue, name, JS_DupValue(ctx, value), JS_PROP_C_W_E) < 0) return JS_EXCEPTION;
  return JS_UNDEFINED;
}

JSValue putForwards(JSContext* ctx, JSValueConst thisValue, const char* name, const char* forwardTo,
                    JSValueConst value) {
  JSValue target = JS_GetPropertyStr(ctx, thisValue, name);
  if (JS_IsException(target)) return target;
  if (!JS_IsObject(target)) {
    JS_FreeValue(ctx, target);
    return JS_ThrowTypeError(ctx, "Failed to set the '%s' property: the forwarded object is not an object.", name);
  }
  int ok = JS_SetPropertyStr(ctx, target, forwardTo, JS_DupValue(ctx, value));
  JS_FreeValue(ctx, target);
  return ok < 0 ? JS_EXCEPTION : JS_UNDEFINED;
}

void defineUnscopables(JSContext* ctx, JSValueConst prototype, const char* const* names, int count) {
  JSValue object = JS_NewObjectProto(ctx, JS_NULL);
  for (int i = 0; i < count; ++i) JS_DefinePropertyValueStr(ctx, object, names[i], JS_TRUE, JS_PROP_C_W_E);
  JSAtom atom = js::wellKnownSymbol(ctx, "unscopables");
  JS_DefinePropertyValue(ctx, prototype, atom, object, JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, atom);
}

void defineSymbolFunction(JSContext* ctx, JSValueConst object, const char* symbol, const char* name, JSCFunction* fn,
                          int length) {
  JSAtom atom = js::wellKnownSymbol(ctx, symbol);
  JS_DefinePropertyValue(ctx, object, atom, JS_NewCFunction(ctx, fn, name, length),
                         JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, atom);
}

void installUnforgeableCached(js::Realm& realm, JSValueConst instance, const void* key,
                              void (*install)(js::Realm&, JSValue)) {
  JSContext* ctx = js::context(realm);
  // The template lives in the realm's internal-object table (counted, freed with the realm).
  auto& table = realm.state().internalPrototypes;
  auto it = table.find(key);
  if (it == table.end()) {
    JSValue object = JS_NewObjectProto(ctx, JS_NULL);
    if (JS_IsException(object)) return;
    install(realm, object);
    it = table.emplace(key, object).first;
  }
  JSValueConst templ = it->second;
  JSPropertyEnum* props = nullptr;
  uint32_t count = 0;
  if (JS_GetOwnPropertyNames(ctx, &props, &count, templ, JS_GPN_STRING_MASK | JS_GPN_SYMBOL_MASK) < 0) return;
  for (uint32_t i = 0; i < count; ++i) {
    JSPropertyDescriptor desc;
    int found = JS_GetOwnProperty(ctx, &desc, templ, props[i].atom);
    if (found <= 0) continue;
    int flags = JS_PROP_HAS_CONFIGURABLE | JS_PROP_HAS_ENUMERABLE | (desc.flags & (JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE));
    if (desc.flags & JS_PROP_GETSET) {
      flags |= JS_PROP_HAS_GET | JS_PROP_HAS_SET;
    } else {
      flags |= JS_PROP_HAS_VALUE | JS_PROP_HAS_WRITABLE | (desc.flags & JS_PROP_WRITABLE);
    }
    JS_DefineProperty(ctx, instance, props[i].atom, desc.value, desc.getter, desc.setter, flags);
    JS_FreeValue(ctx, desc.value);
    JS_FreeValue(ctx, desc.getter);
    JS_FreeValue(ctx, desc.setter);
  }
  JS_FreePropertyEnum(ctx, props, count);
}

// --- interface objects ------------------------------------------------------------------------------------

void beginRealm(js::Realm& realm) {
  auto& table = interfaceObjects();
  for (auto it = table.begin(); it != table.end();) it = it->first.realm == &realm ? table.erase(it) : std::next(it);
}

JSValueConst interfaceObject(js::Realm& realm, const js::WrapperTypeInfo* type) {
  auto& table = interfaceObjects();
  auto it = table.find(Key{&realm, type});
  return it == table.end() ? JS_UNDEFINED : it->second;
}

JSValue createInterfaceObject(js::Realm& realm, const js::WrapperTypeInfo& type, const char* name, int length,
                              JSCFunction* call) {
  JSContext* ctx = js::context(realm);
  // §3.7.1: the [[Prototype]] of an interface object is the interface object of the inherited interface,
  // else %Function.prototype%.
  JSValue parent = JS_UNDEFINED;
  for (const js::WrapperTypeInfo* p = type.parent; p && JS_IsUndefined(parent); p = p->parent) {
    JSValueConst found = interfaceObject(realm, p);
    if (JS_IsObject(found)) parent = JS_DupValue(ctx, found);
  }
  if (JS_IsUndefined(parent)) {
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue functionCtor = JS_GetPropertyStr(ctx, global, "Function");
    parent = JS_GetPropertyStr(ctx, functionCtor, "prototype");
    JS_FreeValue(ctx, functionCtor);
    JS_FreeValue(ctx, global);
  }
  JSValue fn = JS_NewCFunction3(ctx, call, name, length, JS_CFUNC_constructor_or_func, 0, parent, 0);
  JS_FreeValue(ctx, parent);
  if (JS_IsException(fn)) return fn;
  JSValue proto = js::prototypeFor(realm, type);
  // §3.7.1: "prototype" { [[Writable]]: false, [[Enumerable]]: false, [[Configurable]]: false };
  // §3.7.3: prototype.constructor { writable, non-enumerable, configurable }.
  JS_DefinePropertyValueStr(ctx, fn, "prototype", JS_DupValue(ctx, proto), 0);
  JS_DefinePropertyValueStr(ctx, proto, "constructor", JS_DupValue(ctx, fn), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeValue(ctx, proto);
  interfaceObjects()[Key{&realm, &type}] = fn;
  return fn;
}

void defineHidden(JSContext* ctx, JSValueConst object, const char* name, JSValue value) {
  JS_DefinePropertyValueStr(ctx, object, name, value, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
}

JSValue createNamespaceObject(js::Realm& realm, const char* name) {
  JSContext* ctx = js::context(realm);
  JSValue object = JS_NewObject(ctx);  // §3.13.1: [[Prototype]] %Object.prototype%
  js::defineToStringTag(ctx, object, name);
  defineHidden(ctx, js::global(realm), name, JS_DupValue(ctx, object));
  return object;
}

JSValue namespaceObject(js::Realm& realm, const char* ns) {
  JSContext* ctx = js::context(realm);
  JSValue object = JS_GetPropertyStr(ctx, js::global(realm), ns);
  if (!JS_IsObject(object)) {  // the namespace is not exposed here: create a plain holder
    JS_FreeValue(ctx, object);
    object = createNamespaceObject(realm, ns);
  }
  return object;
}

JSValue createFactoryFunction(js::Realm& realm, const js::WrapperTypeInfo& type, const char* name, int length,
                              JSCFunction* call) {
  JSContext* ctx = js::context(realm);
  JSValue fn = JS_NewCFunction2(ctx, call, name, length, JS_CFUNC_constructor_or_func, 0);
  if (JS_IsException(fn)) return fn;
  JSValue proto = js::prototypeFor(realm, type);
  JS_DefinePropertyValueStr(ctx, fn, "prototype", proto, 0);  // §3.7.2 step 7: not writable/enumerable/configurable
  return fn;
}

JSValue throwConstructWithoutNew(JSContext* ctx, const char* interfaceName) {
  return JS_ThrowTypeError(ctx,
                           "Failed to construct '%s': Please use the 'new' operator, this DOM object constructor "
                           "cannot be called as a function.",
                           interfaceName);
}

JSValue throwIllegalConstructor(JSContext* ctx) { return JS_ThrowTypeError(ctx, "Illegal constructor"); }

JSValue prototypeFromNewTarget(JSContext* ctx, JSValueConst newTarget, const js::WrapperTypeInfo& type) {
  JSValue proto = JS_GetPropertyStr(ctx, newTarget, "prototype");
  if (JS_IsException(proto)) return proto;
  if (JS_IsObject(proto)) return proto;
  JS_FreeValue(ctx, proto);
  // Step 3.b: the interface prototype object in GetFunctionRealm(newTarget). Deliberate deviation: QuickJS
  // exposes no GetFunctionRealm, so the current realm is used; only a cross-realm Reflect.construct whose
  // newTarget.prototype is not an object observes the difference.
  return js::prototypeFor(currentRealm(ctx), type);
}

// --- event handlers ---------------------------------------------------------------------------------------

JSValue eventHandlerToJS(JSContext* ctx, dom::EventListener* listener) {
  // HTML §8.1.8.1 "getting the current value of the event handler": a lazy content-attribute handler is compiled
  // first (so el.onclick reads back after setAttribute('onclick', ...)); the function, or null.
  return js::eventHandlerValue(ctx, listener);
}

RefPtr<dom::EventListener> toEventHandler(JSContext* ctx, JSValueConst value, js::JSEventHandler::Kind kind) {
  if (!JS_IsObject(value)) return nullptr;  // [LegacyTreatNonObjectAsNull] EventHandlerNonNull
  return js::JSEventHandler::create(currentRealm(ctx), ctx, value, kind);
}

// --- reflection ---------------------------------------------------------------------------------------------

namespace {
bool isHTMLSpace(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }
}  // namespace

std::optional<int64_t> parseHTMLInteger(const String& s) {
  // HTML §2.3.4.1 "rules for parsing integers": skip ASCII whitespace, optional sign, ASCII digits.
  StringView v = s.view();
  size_t i = 0;
  while (i < v.size() && isHTMLSpace(v[i])) ++i;
  bool negative = false;
  if (i < v.size() && (v[i] == '-' || v[i] == '+')) negative = v[i++] == '-';
  if (i >= v.size() || v[i] < '0' || v[i] > '9') return std::nullopt;
  int64_t value = 0;
  for (; i < v.size() && v[i] >= '0' && v[i] <= '9'; ++i) {
    value = value * 10 + (v[i] - '0');
    if (value > (int64_t(1) << 40)) return std::nullopt;  // far outside every reflected range
  }
  return negative ? -value : value;
}

std::optional<double> parseHTMLFloat(const String& s) {
  std::string text = s.toUtf8();
  size_t i = 0;
  while (i < text.size() && isHTMLSpace(static_cast<char16_t>(text[i]))) ++i;
  const char* begin = text.c_str() + i;
  char* end = nullptr;
  double v = std::strtod(begin, &end);
  if (end == begin || !std::isfinite(v)) return std::nullopt;
  return v;
}

void installArrayIterator(js::Realm& realm, JSValueConst proto) {
  JSContext* ctx = js::context(realm);
  JSAtom key = js::wellKnownSymbol(ctx, "iterator");
  JS_DefinePropertyValue(ctx, proto, key, JS_DupValue(ctx, realm.state().intrinsic(js::Intrinsic::ArrayValues)),
                         JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
  JS_FreeAtom(ctx, key);
}

dom::Element* reflectedElement(dom::Element& host, const char* attribute) {
  return html::ariaReferencedElement(host, attribute);
}
void setReflectedElement(dom::Element& host, const char* attribute, dom::Element* value) {
  html::setAriaReferencedElement(host, attribute, value);
}

void addJSONProperty(JSContext* ctx, JSValueConst object, const char* name, JSValue value) {
  JS_DefinePropertyValueStr(ctx, object, name, value, JS_PROP_C_W_E);
}

}  // namespace web::bindings::support
