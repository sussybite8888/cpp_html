// Hand-written binding of URL.createObjectURL (File API §8.3.1): its IDL parameter type is `(Blob or MediaSource)` and
// MediaSource has no manifest, so the generator cannot convert it; the Blob form is the only one this engine has.
// Declared by the generated URL.cpp as web::bindings::custom::URL_createObjectURL. Owner: webapi-url-encoding-file.
#if CPP_HTML_ENABLE_JS

#include "dom/execution_context.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"
#include "webapi/file/blob.h"
#include "webapi/url/dom_url.h"

namespace web::bindings::custom {

JSValue URL_createObjectURL(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  String result;
  if (argc < 1) {
    es.throwTypeError(String("Failed to execute 'createObjectURL' on 'URL': 1 argument required, but only 0 present."));
  } else {
    // Blob.kWrapperTypeKey.info is the interface's WrapperTypeInfo once the generated registry ran.
    auto* info = static_cast<const js::WrapperTypeInfo*>(webapi::Blob::kWrapperTypeKey.info);
    ScriptWrappable* object = info ? js::thisObject(ctx, argv[0], info, es) : nullptr;
    js::Realm* realm = js::realmFor(ctx);
    if (!object || !realm) {
      if (!es.hadException())
        es.throwTypeError(String("Failed to execute 'createObjectURL' on 'URL': Overload resolution failed."));
    } else {
      result = webapi::DOMURL::createObjectURL(realm->executionContext(), static_cast<webapi::Blob&>(*object));
    }
  }
  if (es.hadException()) {
    js::throwIfException(ctx, es);
    return JS_EXCEPTION;
  }
  return js::toJS(ctx, result);
}

}  // namespace web::bindings::custom

#endif  // CPP_HTML_ENABLE_JS
