// Hand-written bindings (js.md §6 "custom") for the members of fetch.idl whose IDL types name ReadableStream, which has
// no manifest until webapi-streams lands: the Request and Response constructors, Response.json(), the Body `body`
// getter, fetch() and navigator.sendBeacon(). Until a ReadableStream interface exists no script value can be one, so
// the BodyInit conversion below is exact for every value script can produce (Blob, BufferSource, FormData,
// URLSearchParams, USVString). Owner: webapi-fetch-xhr.
//
// Declared by the generated Request.cpp / Response.cpp / Window.cpp / Navigator.cpp as web::bindings::custom::*.
#if CPP_HTML_ENABLE_JS

#include "dom/abort_controller.h"
#include "dom/execution_context.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/promise_bridge.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"
#include "webapi/fetch/fetch.h"

namespace web::bindings::custom {

namespace {

using namespace web::webapi;

const js::WrapperTypeInfo* infoOf(const WrapperTypeKey& key) { return static_cast<const js::WrapperTypeInfo*>(key.info); }

// The native object when `v` is a wrapper of T (or a subtype); null otherwise (no exception recorded).
template <class T>
T* tryFrom(JSContext* ctx, JSValueConst v) {
  if (!JS_IsObject(v) || !infoOf(T::kWrapperTypeKey)) return nullptr;
  ExceptionState scratch;
  return js::fromJS<T>(ctx, v, scratch);
}

bool isBufferSource(JSValueConst v) { return JS_IsArrayBuffer(v) || JS_IsDataView(v) || JS_GetTypedArrayType(v) >= 0; }

dom::ExecutionContext* contextFor(JSContext* ctx) {
  js::Realm* realm = js::realmFor(ctx);
  return realm ? &realm->executionContext() : nullptr;
}

// --- WebIDL conversions -----------------------------------------------------------------------------------------

// BodyInit (ReadableStream or Blob or BufferSource or FormData or URLSearchParams or USVString), WebIDL §3.2.24.
bool toBodyInit(JSContext* ctx, JSValueConst v, BodyInit& out, ExceptionState& es) {
  if (JS_IsObject(v)) {
    if (Blob* blob = tryFrom<Blob>(ctx, v)) { out = RefPtr<Blob>(blob); return true; }
    if (FormData* form = tryFrom<FormData>(ctx, v)) { out = RefPtr<FormData>(form); return true; }
    if (URLSearchParams* params = tryFrom<URLSearchParams>(ctx, v)) { out = RefPtr<URLSearchParams>(params); return true; }
    if (isBufferSource(v)) {
      Bytes bytes = js::toBytes(ctx, v, es);
      if (es.hadException()) return false;
      out = std::move(bytes);
      return true;
    }
  }
  String text = js::toUSVString(ctx, v, es);
  if (es.hadException()) return false;
  out = std::move(text);
  return true;
}

// HeadersInit (sequence<sequence<ByteString>> or record<ByteString, ByteString>), WebIDL §3.2.24 step 9.
bool toHeadersInit(JSContext* ctx, JSValueConst v, HeadersInit& out, ExceptionState& es) {
  if (!JS_IsObject(v)) {
    es.throwTypeError(String("The provided value is not of type '(sequence<sequence<ByteString>> or record<ByteString, ByteString>)'."));
    return false;
  }
  JSAtom iteratorAtom = js::wellKnownSymbol(ctx, "iterator");
  JSValue method = JS_GetProperty(ctx, v, iteratorAtom);
  JS_FreeAtom(ctx, iteratorAtom);
  if (JS_IsException(method)) {
    es.rethrowJSException();
    return false;
  }
  const bool iterable = JS_IsFunction(ctx, method);
  JS_FreeValue(ctx, method);
  if (iterable) {
    auto inner = [](JSContext* c, JSValueConst x, ExceptionState& e) { return js::toSequence<std::string>(c, x, &js::toByteString, e); };
    auto sequence = js::toSequence<std::vector<std::string>>(ctx, v, +inner, es);
    if (es.hadException()) return false;
    out = std::move(sequence);
    return true;
  }
  auto record = js::toRecord<std::string>(ctx, v, &js::toByteString, es);
  if (es.hadException()) return false;
  for (const auto& entry : record)
    for (char16_t c : entry.first.view())
      if (c > 0xFF) {
        es.throwTypeError(String("Value is not a valid ByteString."));
        return false;
      }
  out = std::move(record);
  return true;
}

// A property of a dictionary object: undefined means "not present" (WebIDL §3.2.17). Returns a new reference.
JSValue member(JSContext* ctx, JSValueConst object, const char* name) { return JS_GetPropertyStr(ctx, object, name); }

// Enumeration values (WebIDL §3.2.18): TypeError for a string outside the table.
template <class E, size_t N>
bool toEnum(JSContext* ctx, JSValueConst v, const std::pair<const char*, E> (&table)[N], const char* typeName, E& out, ExceptionState& es) {
  String s = js::toDOMString(ctx, v, es);
  if (es.hadException()) return false;
  std::string utf8 = s.toUtf8();
  for (const auto& [name, value] : table)
    if (utf8 == name) {
      out = value;
      return true;
    }
  es.throwTypeError(String::fromUtf8("The provided value '" + utf8 + "' is not a valid enum value of type " + typeName + "."));
  return false;
}

constexpr std::pair<const char*, loader::RequestMode> kModes[] = {
    {"navigate", loader::RequestMode::Navigate}, {"same-origin", loader::RequestMode::SameOrigin},
    {"no-cors", loader::RequestMode::NoCors}, {"cors", loader::RequestMode::Cors}};
constexpr std::pair<const char*, loader::CredentialsMode> kCredentials[] = {
    {"omit", loader::CredentialsMode::Omit}, {"same-origin", loader::CredentialsMode::SameOrigin}, {"include", loader::CredentialsMode::Include}};
constexpr std::pair<const char*, loader::CacheMode> kCaches[] = {
    {"default", loader::CacheMode::Default}, {"no-store", loader::CacheMode::NoStore}, {"reload", loader::CacheMode::Reload},
    {"no-cache", loader::CacheMode::NoCache}, {"force-cache", loader::CacheMode::ForceCache}, {"only-if-cached", loader::CacheMode::OnlyIfCached}};
constexpr std::pair<const char*, loader::RedirectMode> kRedirects[] = {
    {"follow", loader::RedirectMode::Follow}, {"error", loader::RedirectMode::Error}, {"manual", loader::RedirectMode::Manual}};
constexpr std::pair<const char*, loader::ReferrerPolicy> kReferrerPolicies[] = {
    {"", loader::ReferrerPolicy::Default}, {"no-referrer", loader::ReferrerPolicy::NoReferrer},
    {"no-referrer-when-downgrade", loader::ReferrerPolicy::NoReferrerWhenDowngrade}, {"same-origin", loader::ReferrerPolicy::SameOrigin},
    {"origin", loader::ReferrerPolicy::Origin}, {"strict-origin", loader::ReferrerPolicy::StrictOrigin},
    {"origin-when-cross-origin", loader::ReferrerPolicy::OriginWhenCrossOrigin},
    {"strict-origin-when-cross-origin", loader::ReferrerPolicy::StrictOriginWhenCrossOrigin}, {"unsafe-url", loader::ReferrerPolicy::UnsafeUrl}};
constexpr std::pair<const char*, RequestDuplex> kDuplex[] = {{"half", RequestDuplex::Half}};
constexpr std::pair<const char*, RequestPriority> kPriorities[] = {
    {"high", RequestPriority::High}, {"low", RequestPriority::Low}, {"auto", RequestPriority::Auto}};

// RequestInit (fetch.idl), members converted in lexicographic order (WebIDL §3.2.17).
bool toRequestInit(JSContext* ctx, JSValueConst v, RequestInit& init, ExceptionState& es) {
  if (JS_IsUndefined(v) || JS_IsNull(v)) return true;
  if (!JS_IsObject(v)) {
    es.throwTypeError(String("The provided value is not of type 'RequestInit'."));
    return false;
  }
  struct Guard {  // frees the property value at scope exit
    JSContext* ctx;
    JSValue v;
    ~Guard() { JS_FreeValue(ctx, v); }
  };
  auto get = [&](const char* name) { return Guard{ctx, member(ctx, v, name)}; };
  auto present = [&](const Guard& g) { return !JS_IsUndefined(g.v) && !JS_IsException(g.v); };
  auto failed = [&](const Guard& g) {
    if (!JS_IsException(g.v)) return false;
    es.rethrowJSException();
    return true;
  };
  {
    Guard g = get("body");
    if (failed(g)) return false;
    if (present(g)) {
      if (JS_IsNull(g.v)) {
        init.body = BodyInit(std::monostate());
      } else {
        BodyInit body;
        if (!toBodyInit(ctx, g.v, body, es)) return false;
        init.body = std::move(body);
      }
    }
  }
  {
    Guard g = get("cache");
    if (failed(g)) return false;
    if (present(g)) { loader::CacheMode m; if (!toEnum(ctx, g.v, kCaches, "RequestCache", m, es)) return false; init.cache = m; }
  }
  {
    Guard g = get("credentials");
    if (failed(g)) return false;
    if (present(g)) { loader::CredentialsMode m; if (!toEnum(ctx, g.v, kCredentials, "RequestCredentials", m, es)) return false; init.credentials = m; }
  }
  {
    Guard g = get("duplex");
    if (failed(g)) return false;
    if (present(g)) { RequestDuplex m; if (!toEnum(ctx, g.v, kDuplex, "RequestDuplex", m, es)) return false; init.duplex = m; }
  }
  {
    Guard g = get("headers");
    if (failed(g)) return false;
    if (present(g)) { HeadersInit h; if (!toHeadersInit(ctx, g.v, h, es)) return false; init.headers = std::move(h); }
  }
  {
    Guard g = get("integrity");
    if (failed(g)) return false;
    if (present(g)) { String s = js::toDOMString(ctx, g.v, es); if (es.hadException()) return false; init.integrity = s; }
  }
  {
    Guard g = get("keepalive");
    if (failed(g)) return false;
    if (present(g)) init.keepalive = js::toBoolean(ctx, g.v, es);
  }
  {
    Guard g = get("method");
    if (failed(g)) return false;
    if (present(g)) { std::string s = js::toByteString(ctx, g.v, es); if (es.hadException()) return false; init.method = s; }
  }
  {
    Guard g = get("mode");
    if (failed(g)) return false;
    if (present(g)) { loader::RequestMode m; if (!toEnum(ctx, g.v, kModes, "RequestMode", m, es)) return false; init.mode = m; }
  }
  {
    Guard g = get("priority");
    if (failed(g)) return false;
    if (present(g)) { RequestPriority m; if (!toEnum(ctx, g.v, kPriorities, "RequestPriority", m, es)) return false; init.priority = m; }
  }
  {
    Guard g = get("redirect");
    if (failed(g)) return false;
    if (present(g)) { loader::RedirectMode m; if (!toEnum(ctx, g.v, kRedirects, "RequestRedirect", m, es)) return false; init.redirect = m; }
  }
  {
    Guard g = get("referrer");
    if (failed(g)) return false;
    if (present(g)) { String s = js::toUSVString(ctx, g.v, es); if (es.hadException()) return false; init.referrer = s; }
  }
  {
    Guard g = get("referrerPolicy");
    if (failed(g)) return false;
    if (present(g)) { loader::ReferrerPolicy m; if (!toEnum(ctx, g.v, kReferrerPolicies, "ReferrerPolicy", m, es)) return false; init.referrerPolicy = m; }
  }
  {
    Guard g = get("signal");
    if (failed(g)) return false;
    if (present(g)) {
      if (JS_IsNull(g.v)) {
        init.signal = RefPtr<dom::AbortSignal>();
      } else {
        dom::AbortSignal* signal = js::fromJS<dom::AbortSignal>(ctx, g.v, es);
        if (!signal) return false;
        init.signal = RefPtr<dom::AbortSignal>(signal);
      }
    }
  }
  {
    Guard g = get("window");
    if (failed(g)) return false;
    if (present(g)) {  // `any window; // can only be set to null`
      init.windowGiven = true;
      init.windowNonNull = !JS_IsNull(g.v);
    }
  }
  return true;
}

// RequestInfo (Request or USVString).
bool toRequestInfo(JSContext* ctx, JSValueConst v, RequestInfo& out, ExceptionState& es) {
  if (Request* request = tryFrom<Request>(ctx, v)) {
    out = RefPtr<Request>(request);
    return true;
  }
  String s = js::toUSVString(ctx, v, es);
  if (es.hadException()) return false;
  out = std::move(s);
  return true;
}

// ResponseInit: members headers, status, statusText.
bool toResponseInit(JSContext* ctx, JSValueConst v, ResponseInit& init, ExceptionState& es) {
  if (JS_IsUndefined(v) || JS_IsNull(v)) return true;
  if (!JS_IsObject(v)) {
    es.throwTypeError(String("The provided value is not of type 'ResponseInit'."));
    return false;
  }
  JSValue headers = member(ctx, v, "headers");
  bool ok = !JS_IsException(headers);
  if (!ok) es.rethrowJSException();
  if (ok && !JS_IsUndefined(headers)) {
    HeadersInit h;
    ok = toHeadersInit(ctx, headers, h, es);
    if (ok) init.headers = std::move(h);
  }
  JS_FreeValue(ctx, headers);
  if (!ok) return false;
  JSValue status = member(ctx, v, "status");
  if (JS_IsException(status)) { es.rethrowJSException(); return false; }
  if (!JS_IsUndefined(status)) init.status = js::toUnsignedShort(ctx, status, js::IntegerConversion::Normal, es);
  JS_FreeValue(ctx, status);
  if (es.hadException()) return false;
  JSValue text = member(ctx, v, "statusText");
  if (JS_IsException(text)) { es.rethrowJSException(); return false; }
  if (!JS_IsUndefined(text)) init.statusText = js::toByteString(ctx, text, es);
  JS_FreeValue(ctx, text);
  return !es.hadException();
}

// Wraps `object` with the prototype of newTarget (GetPrototypeFromConstructor), as the generated constructors do.
template <class T>
JSValue wrapWithNewTarget(JSContext* ctx, js::Realm& realm, JSValueConst newTarget, T& object) {
  JSValue proto = JS_GetPropertyStr(ctx, newTarget, "prototype");
  if (JS_IsException(proto)) return proto;
  if (!JS_IsObject(proto)) {
    JS_FreeValue(ctx, proto);
    proto = js::prototypeFor(realm, *infoOf(T::kWrapperTypeKey));
  }
  JSValue wrapper = js::toJSWithPrototype(realm, object, proto);
  JS_FreeValue(ctx, proto);
  return wrapper;
}

JSValue throwNotConstructor(JSContext* ctx, const char* name) {
  return JS_ThrowTypeError(ctx, "Failed to construct '%s': Please use the 'new' operator, this DOM object constructor cannot be called as a function.", name);
}

JSValue notEnoughArguments(JSContext* ctx, const char* interfaceName, const char* operation, int required, int given) {
  ExceptionState es;
  es.throwTypeError(String::fromUtf8(std::string("Failed to execute '") + operation + "' on '" + interfaceName + "': " + std::to_string(required) +
                                     " argument" + (required == 1 ? "" : "s") + " required, but only " + std::to_string(given) + " present."));
  return js::throwException(ctx, es);
}

}  // namespace

// --- Response ---------------------------------------------------------------------------------------------------

JSValue Response_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return throwNotConstructor(ctx, "Response");
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  js::Realm* realm = js::realmFor(ctx);
  std::optional<BodyInit> body;
  ResponseInit init;
  if (argc > 0 && !JS_IsUndefined(argv[0])) {
    if (JS_IsNull(argv[0])) {
      body = BodyInit(std::monostate());
    } else {
      BodyInit value;
      if (toBodyInit(ctx, argv[0], value, es)) body = std::move(value);
    }
  }
  if (!es.hadException() && argc > 1) toResponseInit(ctx, argv[1], init, es);
  RefPtr<Response> response;
  if (!es.hadException() && realm) response = Response::create(realm->executionContext(), body, init, es);
  if (es.hadException() || !response) {
    js::throwIfException(ctx, es);
    return JS_EXCEPTION;
  }
  return wrapWithNewTarget(ctx, *realm, newTarget, *response);
}

// "json" names two members of Response: the static Response.json(data, init) (fetch.idl) and the Body mixin's
// json(). A manifest override applies to both, so one function serves both: called on the constructor it is the
// static, called on a Response it is the Body method (whose failures reject), called on anything else (an unbound
// `var j = Response.json`, a subclass constructor, undefined) it is the static, which ignores `this`.
JSValue Response_json(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState thisState;
  auto* self = JS_IsObject(thisVal) && !JS_IsFunction(ctx, thisVal)
                   ? static_cast<Response*>(js::thisObject(ctx, thisVal, infoOf(Response::kWrapperTypeKey), thisState))
                   : nullptr;
  thisState.clear();
  if (self) {  // Body.json(): Promise<any>
    js::Realm* realm = js::realmFor(ctx);
    RefPtr<Promise> promise = self->json();
    return realm ? js::toJSPromise(*realm, *promise) : JS_UNDEFINED;
  }
  // Response.json(data, init): data is serialized with JSON.stringify; undefined is a TypeError.
  if (argc < 1) return notEnoughArguments(ctx, "Response", "json", 1, argc);
  ExceptionState es;
  js::Realm* realm = js::realmFor(ctx);
  ResponseInit init;
  String serialized;  // null: JSON.stringify returned undefined
  JSValue text = JS_JSONStringify(ctx, argv[0], JS_UNDEFINED, JS_UNDEFINED);
  if (JS_IsException(text)) return text;
  if (!JS_IsUndefined(text)) {
    if (auto s = js::toStringValue(ctx, text)) serialized = *s;
    else { JS_FreeValue(ctx, text); return JS_EXCEPTION; }
  }
  JS_FreeValue(ctx, text);
  if (argc > 1) toResponseInit(ctx, argv[1], init, es);
  RefPtr<Response> response;
  if (!es.hadException() && realm) response = Response::json(realm->executionContext(), serialized, init, es);
  if (es.hadException() || !response) {
    js::throwIfException(ctx, es);
    return JS_EXCEPTION;
  }
  return js::toJS(*realm, response.get());
}

// Body.body: null until webapi-streams provides ReadableStream (kBodyStreamsAvailable); then the stream wrapper.
JSValue Response_get_body(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = static_cast<Response*>(js::thisObject(ctx, thisVal, infoOf(Response::kWrapperTypeKey), es));
  if (!self) return js::throwException(ctx, es);
  if (kBodyStreamsAvailable)
    if (RefPtr<ReadableStream> stream = self->body())
      if (js::Realm* realm = js::realmFor(ctx)) return js::toJS(*realm, stream.get());
  return JS_NULL;
}

// --- Request ----------------------------------------------------------------------------------------------------

JSValue Request_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return throwNotConstructor(ctx, "Request");
  js::BindingCallScope scope(ctx);
  if (argc < 1) return notEnoughArguments(ctx, "Request", "constructor", 1, argc);
  ExceptionState es;
  js::Realm* realm = js::realmFor(ctx);
  RequestInfo info;
  RequestInit init;
  toRequestInfo(ctx, argv[0], info, es);
  if (!es.hadException() && argc > 1) toRequestInit(ctx, argv[1], init, es);
  RefPtr<Request> request;
  if (!es.hadException() && realm) request = Request::create(realm->executionContext(), info, init, es);
  if (es.hadException() || !request) {
    js::throwIfException(ctx, es);
    return JS_EXCEPTION;
  }
  return wrapWithNewTarget(ctx, *realm, newTarget, *request);
}

JSValue Request_get_body(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* self = static_cast<Request*>(js::thisObject(ctx, thisVal, infoOf(Request::kWrapperTypeKey), es));
  if (!self) return js::throwException(ctx, es);
  if (kBodyStreamsAvailable)
    if (RefPtr<ReadableStream> stream = self->body())
      if (js::Realm* realm = js::realmFor(ctx)) return js::toJS(*realm, stream.get());
  return JS_NULL;
}

// --- WindowOrWorkerGlobalScope.fetch ------------------------------------------------------------------------------

// fetch(input, init): conversion failures reject (WebIDL §3.6.9) instead of throwing.
JSValue Window_fetch(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  js::Realm* realm = js::realmFor(ctx);
  if (!realm) return JS_UNDEFINED;
  if (argc < 1) {
    es.throwTypeError(String("Failed to execute 'fetch' on 'Window': 1 argument required, but only 0 present."));
    return js::rejectedPromiseFromException(ctx, es);
  }
  RequestInfo info;
  RequestInit init;
  toRequestInfo(ctx, argv[0], info, es);
  if (!es.hadException() && argc > 1) toRequestInit(ctx, argv[1], init, es);
  if (es.hadException()) return js::rejectedPromiseFromException(ctx, es);
  // The pin roots the bridged JS promise until the response promise settles (see PromisePinner).
  RefPtr<Promise> promise = fetch(realm->executionContext(), info, init, es,
                                  [realm](Promise& p) { return js::toScriptValue(*realm, p).slot(); });
  if (es.hadException() || !promise) return js::rejectedPromiseFromException(ctx, es);
  return js::toJSPromise(*realm, *promise);
}

// --- Navigator.sendBeacon -----------------------------------------------------------------------------------------

// sendBeacon(url, data = null) (beacon.idl): a boolean; invalid URLs and non-HTTP(S) schemes throw TypeError.
JSValue Navigator_sendBeacon(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  if (argc < 1) return notEnoughArguments(ctx, "Navigator", "sendBeacon", 1, argc);
  ExceptionState es;
  dom::ExecutionContext* context = contextFor(ctx);
  String url = js::toUSVString(ctx, argv[0], es);
  std::optional<BodyInit> data;
  if (!es.hadException() && argc > 1 && !JS_IsUndefined(argv[1]) && !JS_IsNull(argv[1])) {
    BodyInit value;
    if (toBodyInit(ctx, argv[1], value, es)) data = std::move(value);
  }
  bool queued = false;
  if (!es.hadException() && context) queued = sendBeacon(*context, url, data, es);
  if (es.hadException()) {
    js::throwIfException(ctx, es);
    return JS_EXCEPTION;
  }
  return JS_NewBool(ctx, queued);
}

}  // namespace web::bindings::custom

#endif  // CPP_HTML_ENABLE_JS
