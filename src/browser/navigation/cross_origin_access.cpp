// Cross-origin WindowProxy results for frame-reaching getters. Owner: browser-navigation.
#include "browser/navigation/cross_origin_access.h"

#if CPP_HTML_ENABLE_JS

#include "browser/frame.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigation/navigation_policy.h"
#include "dom/document.h"
#include "html/parser/html_parser.h"
#include "js/cross_origin.h"
#include "js/quickjs_interop.h"
#include "js/wrapper.h"

namespace web::browser {

namespace {

// `value` (owned) is what the original getter returned: a Window's global, seen from the getter's realm as itself or as a cross-origin
// proxy. That realm stands for the script: only script same-origin with an element or an event can hold it at all. (The entry realm
// would not do: a promise job of a retired frame is the entry realm of whatever it calls.)
JSValue filterWindow(JSContext* ctx, JSValue value) {
  if (!JS_IsObject(value)) return value;
  js::Runtime* runtime = js::runtimeFor(ctx);
  js::Realm* target = runtime ? runtime->realmForGlobal(JS_VALUE_GET_PTR(value)) : nullptr;
  js::Realm* accessing = js::realmFor(ctx);
  if (!target || !accessing || target == accessing) return value;
  Frame* from = frameOfDocument(accessing->document());
  Frame* to = frameOfDocument(target->document());
  if (from && to && from->isSameOrigin(*to)) return value;
  JS_FreeValue(ctx, value);
  return js::CrossOriginWindowProxy::create(*accessing, *target);
}

JSValue filteredGetter(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*, int, JSValue* data) {
  JSValue result = JS_Call(ctx, data[0], thisVal, 0, nullptr);
  if (JS_IsException(result)) return result;
  return filterWindow(ctx, result);
}

void wrapGetter(js::Realm& realm, const char* interfaceName, const char* property) {
  const js::WrapperTypeInfo* type = js::wrapperTypeInfoByName(interfaceName);
  if (!type) return;
  JSContext* ctx = js::context(realm);
  JSValue prototype = js::prototypeFor(realm, *type);
  JSAtom atom = JS_NewAtom(ctx, property);
  JSPropertyDescriptor desc;
  if (JS_IsObject(prototype) && JS_GetOwnProperty(ctx, &desc, prototype, atom) > 0) {
    if ((desc.flags & JS_PROP_GETSET) && JS_IsFunction(ctx, desc.getter)) {
      JSValue getter = JS_NewCFunctionData(ctx, &filteredGetter, 0, 0, 1, &desc.getter);
      JS_DefinePropertyValueStr(ctx, getter, "name", JS_NewString(ctx, (std::string("get ") + property).c_str()), JS_PROP_CONFIGURABLE);
      JS_DefineProperty(ctx, prototype, atom, JS_UNDEFINED, getter, JS_UNDEFINED, JS_PROP_HAS_GET);
      JS_FreeValue(ctx, getter);
    }
    JS_FreeValue(ctx, desc.getter);
    JS_FreeValue(ctx, desc.setter);
    JS_FreeValue(ctx, desc.value);
  }
  JS_FreeAtom(ctx, atom);
  JS_FreeValue(ctx, prototype);
}

enum DocumentMethod { kOpen, kWrite };

// §8.4.1 for document.open(), §8.4.3 step 4 for a write with no insertion point: the write's own script must already see the origin, so
// that open is done here first. Anything else (a window.open overload, an error to throw, a detached document) is the original's.
JSValue documentMethod(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, int magic, JSValue* data) {
  auto original = [&] { return JS_Call(ctx, data[0], thisVal, argc, argv); };
  ExceptionState ignored;
  RefPtr<dom::Document> document = js::fromJS<dom::Document>(ctx, thisVal, ignored);
  Frame* frame = frameOfDocument(document.get());
  if (!frame || frame->document() != document.get() || document->isXMLDocument() || document->throwOnDynamicMarkupInsertionCounter() > 0) return original();
  if (magic == kOpen && argc > 2) return original();
  html::HTMLDocumentParser* parser = html::activeParser(*document);
  if (magic == kWrite && ((parser && parser->hasInsertionPoint()) || document->ignoreDestructiveWritesCounter() > 0)) return original();
  bool nested = parser && parser->scriptNestingLevel() > 0;  // open() returns without opening; so does it for an aborted parser, below
  std::string origin = document->origin();
  dom::Document* entry = entryDocument();
  // §8.4.1 "If document's unload counter is greater than 0, then return document"; §8.4.3 step 4.1 "then return". html::documentOpen has
  // no such step, and didOpenDocument would end the navigation that fired the handler. A live frame's document is only reachable from
  // script of its own origin, so step 3's SecurityError cannot come first.
  if (frame->loader().ignoresOpens()) return magic == kWrite ? JS_UNDEFINED : JS_DupValue(ctx, thisVal);
  JSValue result = JS_UNDEFINED;
  if (magic == kOpen) {
    result = original();
    if (JS_IsException(result)) return result;
  } else {
    html::documentOpen(*document, nullptr, ignored);
  }
  parser = html::activeParser(*document);
  if (!nested && parser && parser->isScriptCreated() && parser->hasInsertionPoint()) frame->loader().didOpenDocument(*document, origin, entry);
  return magic == kOpen ? result : original();
}

void wrapDocumentMethod(js::Realm& realm, const char* name, DocumentMethod magic) {
  const js::WrapperTypeInfo* type = js::wrapperTypeInfoByName("Document");
  if (!type) return;
  JSContext* ctx = js::context(realm);
  JSValue prototype = js::prototypeFor(realm, *type);
  JSValue method = JS_GetPropertyStr(ctx, prototype, name);
  if (JS_IsFunction(ctx, method)) {
    int length = 0;
    JSValue lengthValue = JS_GetPropertyStr(ctx, method, "length");
    JS_ToInt32(ctx, &length, lengthValue);
    JS_FreeValue(ctx, lengthValue);
    JSValue wrapped = JS_NewCFunctionData(ctx, &documentMethod, length, magic, 1, &method);
    JS_DefinePropertyValueStr(ctx, wrapped, "name", JS_NewString(ctx, name), JS_PROP_CONFIGURABLE);
    JS_DefinePropertyValueStr(ctx, prototype, name, wrapped, JS_PROP_C_W_E);
  }
  JS_FreeValue(ctx, method);
  JS_FreeValue(ctx, prototype);
}

}  // namespace

void installDocumentOpenSteps(js::Realm& realm) {
  if (!realm.isAlive()) return;
  wrapDocumentMethod(realm, "open", kOpen);
  wrapDocumentMethod(realm, "write", kWrite);
  wrapDocumentMethod(realm, "writeln", kWrite);
}

void installCrossOriginAccess(js::Realm& realm) {
  if (!realm.isAlive()) return;
  wrapGetter(realm, "HTMLIFrameElement", "contentWindow");
  wrapGetter(realm, "HTMLFrameElement", "contentWindow");
  wrapGetter(realm, "HTMLObjectElement", "contentWindow");
  wrapGetter(realm, "MessageEvent", "source");
}

}  // namespace web::browser

#else

namespace web::browser {
void installCrossOriginAccess(js::Realm&) {}
void installDocumentOpenSteps(js::Realm&) {}
}  // namespace web::browser

#endif
