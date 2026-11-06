// Hand-written binding of XMLHttpRequest.response (XHR §4.5 "response"): the value depends on responseType and, for
// arraybuffer / blob / document / json, is the standard's cached "response object" (same object on every read until
// the next request). Declared by the generated XMLHttpRequest.cpp as web::bindings::custom::XMLHttpRequest_get_response.
// Owner: webapi-fetch-xhr.
#if CPP_HTML_ENABLE_JS

#include "dom/document.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"
#include "webapi/xhr/xml_http_request.h"

namespace web::bindings::custom {

JSValue XMLHttpRequest_get_response(JSContext* ctx, JSValueConst thisVal) {
  using webapi::XMLHttpRequest;
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* xhr = static_cast<XMLHttpRequest*>(
      js::thisObject(ctx, thisVal, static_cast<const js::WrapperTypeInfo*>(XMLHttpRequest::kWrapperTypeKey.info), es));
  if (!xhr) return js::throwException(ctx, es);
  XMLHttpRequest::ResponseValue value = xhr->response(es);
  if (es.hadException()) return js::throwException(ctx, es);
  using Kind = XMLHttpRequest::ResponseValue::Kind;
  if (value.kind == Kind::Null) return JS_NULL;
  if (value.kind == Kind::Text) return js::newString(ctx, value.text);
  js::ValueHandle& cache = xhr->responseObject();
  if (!cache.isEmpty()) return js::dupSlot(ctx, cache.slot());  // the cached response object
  js::Realm* realm = js::realmFor(ctx);
  JSValue result = JS_NULL;
  switch (value.kind) {
    case Kind::ArrayBuffer:
      result = js::toJSBytes(ctx, value.bytes);
      break;
    case Kind::Blob:
      if (realm) result = js::toJS(*realm, value.blob.get());
      break;
    case Kind::Document:
      if (realm) result = js::toJS(*realm, value.document.get());
      break;
    case Kind::Json: {  // JSON.parse semantics; a syntax error is null
      std::string utf8 = value.text.toUtf8();
      result = JS_ParseJSON(ctx, utf8.data(), utf8.size(), "<xhr>");
      if (JS_IsException(result)) {
        JS_FreeValue(ctx, JS_GetException(ctx));
        result = JS_NULL;
      }
      break;
    }
    default:
      break;
  }
  if (JS_IsException(result)) return result;
  js::setHandle(cache, *xhr, ctx, result);
  return result;
}

}  // namespace web::bindings::custom

#endif  // CPP_HTML_ENABLE_JS
