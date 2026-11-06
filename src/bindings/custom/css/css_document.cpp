// DocumentOrShadowRoot.styleSheets and .adoptedStyleSheets (CSSOM section 6.3 / 6.2.1, Constructable Stylesheets).
//
// These two members belong to the cssom.idl fragment of the DocumentOrShadowRoot mixin. The generator excludes every
// member of a mixin that some manifest claims by name from the default claims of the interfaces including it, so a
// "partials.DocumentOrShadowRoot" entry here would unclaim dom.idl's members that bindings-dom binds through
// Document/ShadowRoot. They are therefore installed by hand, on the Document and ShadowRoot prototypes, when the
// CSSStyleProperties interface is installed (css_style_properties.cpp). Contract change request: per-file mixin claims.
//
// adoptedStyleSheets is an ObservableArray<CSSStyleSheet> (WebIDL section 3.2.28): the attribute returns one
// Array-backed Proxy per tree scope whose set/define/delete traps validate the complete resulting list through
// css::AdoptedStyleSheets::setSheets (its "set an indexed value" / "delete an indexed value" steps) before they
// change anything. The Proxy is cached on the wrapper under a global symbol (Symbol.for), so it is [SameObject].
#include <cstring>

#include "bindings/custom/css/css_glue.h"
#include "dom/shadow_root.h"
#include "generated/bindings/wrapper_types.h"
#include "html/elements/metadata/html_link_element.h"
#include "html/elements/metadata/html_style_element.h"
#include "js/exceptions.h"
#include "style/style_engine.h"

namespace web::bindings {

JSAtom styleSheetListScopeAtom(JSContext* ctx) {
  JSValue sym = JS_NewSymbol(ctx, "cpp_html.styleSheetListScope", true);
  JSAtom atom = JS_ValueToAtom(ctx, sym);
  JS_FreeValue(ctx, sym);
  return atom;
}

dom::TreeScope* treeScopeOf(JSContext* ctx, JSValueConst thisVal) {
  if (ScriptWrappable* o = support::unwrapInterface(ctx, thisVal, &kDocumentWrapperTypeInfo))
    return static_cast<dom::Document*>(o);
  if (ScriptWrappable* o = support::unwrapInterface(ctx, thisVal, &kShadowRootWrapperTypeInfo))
    return static_cast<dom::ShadowRoot*>(o);
  return nullptr;
}

namespace {

JSValue illegalInvocation(JSContext* ctx) { return JS_ThrowTypeError(ctx, "Illegal invocation"); }

void collectOwnedSheets(const dom::Node& node, std::vector<RefPtr<css::CSSStyleSheet>>& out) {
  for (const dom::Node* child = node.firstChild(); child; child = child->nextSibling()) {
    if (auto* style = dynamic_cast<const html::HTMLStyleElement*>(child)) {
      if (style->sheet()) out.push_back(RefPtr<css::CSSStyleSheet>(style->sheet()));
    } else if (auto* link = dynamic_cast<const html::HTMLLinkElement*>(child)) {
      if (link->sheet()) out.push_back(RefPtr<css::CSSStyleSheet>(link->sheet()));
    }
    collectOwnedSheets(*child, out);
  }
}

// CSSOM section 6.3: the style sheets of the scope's style/link elements in tree order. style:: maintains the list
// (the same object every time); a document without a style engine (DOMParser, createHTMLDocument) gets a snapshot.
JSValue getStyleSheets(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope callScope(ctx);
  dom::TreeScope* scope = treeScopeOf(ctx, thisVal);
  if (!scope) return illegalInvocation(ctx);
  js::Realm& realm = support::relevantRealm(ctx, thisVal);
  dom::Document& document = scope->scopeDocument();
  RefPtr<css::StyleSheetList> snapshot;
  css::StyleSheetList* list = nullptr;
  if (document.renderingHost()) {
    list = &style::StyleEngine::from(document).styleSheetsFor(*scope);
  } else {
    snapshot = makeRef<css::StyleSheetList>();
    std::vector<RefPtr<css::CSSStyleSheet>> sheets;
    collectOwnedSheets(scope->rootNode(), sheets);
    snapshot->setSheets(std::move(sheets));
    list = snapshot.get();
  }
  JSValue wrapper = js::toJS(realm, list);
  if (JS_IsObject(wrapper)) {   // the list refreshes itself from its scope on every read (css_style_sheet_list.cpp)
    JSAtom key = styleSheetListScopeAtom(ctx);
    if (!JS_HasProperty(ctx, wrapper, key)) JS_DefinePropertyValue(ctx, wrapper, key, JS_DupValue(ctx, thisVal), JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, key);
  }
  return wrapper;
}

// --- adoptedStyleSheets -------------------------------------------------------------------------------------

// The ObservableArray exotic object (WebIDL section 2.?.? "observable array exotic objects") as a Proxy over a plain
// Array: [[DefineOwnProperty]] of an index may not leave a hole (index > length is rejected), `length` can only
// shrink, [[Delete]] only removes the last element, and each accepted change is passed to `commit` (the "set an
// indexed value" / "delete an indexed value" steps, which may throw) before the backing Array changes.
const char kObservableArrayFactory[] = R"JS((function (arr, commit) {
  const isIndex = (k) => typeof k === 'string' && String(k >>> 0) === k && (k >>> 0) !== 4294967295;
  const refresh = (next) => { arr.length = 0; for (let i = 0; i < next.length; i++) arr[i] = next[i]; };
  const mutate = (change) => {
    const next = Array.prototype.slice.call(arr);
    if (change(next) === false) return false;
    commit(next);
    refresh(next);
    return true;
  };
  const write = (k, v) => {
    if (k === 'length') {
      const n = v >>> 0;
      if (n !== Number(v)) throw new RangeError('Invalid array length');
      return mutate((next) => { if (n > next.length) return false; next.length = n; });
    }
    if (!isIndex(k)) return null;
    return mutate((next) => { if (Number(k) > next.length) return false; next[k] = v; });
  };
  const proxy = new Proxy(arr, {
    set(t, k, v) { const r = write(k, v); return r === null ? Reflect.set(t, k, v) : r; },
    defineProperty(t, k, d) {
      if (!('value' in d)) return false;
      const r = write(k, d.value);
      return r === null ? Reflect.defineProperty(t, k, d) : r;
    },
    deleteProperty(t, k) {
      if (!isIndex(k)) return Reflect.deleteProperty(t, k);
      return mutate((next) => { if (Number(k) !== next.length - 1) return false; next.length -= 1; });
    },
  });
  return [proxy, refresh];
}))JS";

bool eachSheet(JSContext* ctx, JSValueConst v, void* data) {
  auto* sheet = static_cast<css::CSSStyleSheet*>(support::unwrapInterface(ctx, v, &kCSSStyleSheetWrapperTypeInfo));
  if (!sheet) return false;
  static_cast<std::vector<RefPtr<css::CSSStyleSheet>>*>(data)->push_back(RefPtr<css::CSSStyleSheet>(sheet));
  return true;
}

// sequence<CSSStyleSheet> (WebIDL section 3.2.18); TypeError for a non-iterable or a non-sheet element.
bool collectSheets(JSContext* ctx, JSValueConst iterable, std::vector<RefPtr<css::CSSStyleSheet>>& out,
                   ExceptionState& es) {
  size_t before = out.size();
  bool ok = js::iterate(ctx, iterable, &eachSheet, &out, es);
  if (!ok && !es.hadException()) es.throwTypeError(String("The provided value is not of type 'CSSStyleSheet'."));
  (void)before;
  return ok && !es.hadException();
}

void applySheets(dom::TreeScope& scope, std::vector<RefPtr<css::CSSStyleSheet>> sheets, ExceptionState& es) {
  auto* data = static_cast<css::AdoptedStyleSheets*>(scope.adoptedStyleSheetsData());
  if (!data) {
    RefPtr<css::AdoptedStyleSheets> fresh = makeRef<css::AdoptedStyleSheets>();
    data = fresh.get();
    scope.setAdoptedStyleSheetsData(std::move(fresh));
  }
  data->setSheets(std::move(sheets), scope.scopeDocument(), es);
}

JSAtom cacheAtom(JSContext* ctx) {
  JSValue sym = JS_NewSymbol(ctx, "cpp_html.adoptedStyleSheets", true);
  JSAtom atom = JS_ValueToAtom(ctx, sym);
  JS_FreeValue(ctx, sym);
  return atom;
}

JSValue sheetsToArray(js::Realm& realm, const std::vector<RefPtr<css::CSSStyleSheet>>& sheets) {
  JSContext* ctx = js::context(realm);
  JSValue array = JS_NewArray(ctx);
  uint32_t i = 0;
  for (const RefPtr<css::CSSStyleSheet>& s : sheets) JS_SetPropertyUint32(ctx, array, i++, js::toJS(realm, s.get()));
  return array;
}

// The commit function the Proxy traps call with the complete resulting list: validates and stores it.
JSValue commitAdopted(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv, int, JSValueConst* data) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  dom::TreeScope* scope = treeScopeOf(ctx, data[0]);
  if (!scope) return illegalInvocation(ctx);
  std::vector<RefPtr<css::CSSStyleSheet>> sheets;
  if (collectSheets(ctx, support::arg(argc, argv, 0), sheets, es)) applySheets(*scope, std::move(sheets), es);
  if (es.hadException()) {
    support::prefixException(es, "Failed to set an indexed property on 'ObservableArray': ");
    return js::throwException(ctx, es);
  }
  return JS_UNDEFINED;
}

JSValue getAdopted(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope callScope(ctx);
  dom::TreeScope* scope = treeScopeOf(ctx, thisVal);
  if (!scope) return illegalInvocation(ctx);
  JSAtom key = cacheAtom(ctx);
  JSValue cached = JS_GetProperty(ctx, thisVal, key);
  if (JS_IsObject(cached)) {   // [proxy, refresh]
    JSValue proxy = JS_GetPropertyUint32(ctx, cached, 0);
    JS_FreeValue(ctx, cached);
    JS_FreeAtom(ctx, key);
    return proxy;
  }
  JS_FreeValue(ctx, cached);
  js::Realm& realm = support::relevantRealm(ctx, thisVal);
  std::vector<RefPtr<css::CSSStyleSheet>> current;
  if (auto* data = static_cast<css::AdoptedStyleSheets*>(scope->adoptedStyleSheetsData())) current = data->sheets();
  JSValue backing = sheetsToArray(realm, current);
  JSValue commit = JS_NewCFunctionData(ctx, &commitAdopted, 1, 0, 1, &thisVal);
  JSValue factory = JS_Eval(ctx, kObservableArrayFactory, std::strlen(kObservableArrayFactory), "<cssom>",
                            JS_EVAL_TYPE_GLOBAL);
  JSValue args[2] = {backing, commit};
  JSValue pair = JS_IsException(factory) ? JS_EXCEPTION : JS_Call(ctx, factory, JS_UNDEFINED, 2, args);
  JS_FreeValue(ctx, factory);
  JS_FreeValue(ctx, backing);
  JS_FreeValue(ctx, commit);
  if (JS_IsException(pair)) {
    JS_FreeAtom(ctx, key);
    return pair;
  }
  JSValue proxy = JS_GetPropertyUint32(ctx, pair, 0);
  JS_DefinePropertyValue(ctx, thisVal, key, pair, JS_PROP_CONFIGURABLE);   // non-enumerable, read-only
  JS_FreeAtom(ctx, key);
  return proxy;
}

// The attribute setter: Set the value to a new list (WebIDL section 3.5.? ObservableArray attribute setter: "set the
// value"), after which a live Proxy shows the new contents.
JSValue setAdopted(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  dom::TreeScope* scope = treeScopeOf(ctx, thisVal);
  if (!scope) return illegalInvocation(ctx);
  std::vector<RefPtr<css::CSSStyleSheet>> sheets;
  if (collectSheets(ctx, value, sheets, es)) {
    std::vector<RefPtr<css::CSSStyleSheet>> kept = sheets;
    applySheets(*scope, std::move(sheets), es);
    if (!es.hadException()) {
      JSAtom key = cacheAtom(ctx);
      JSValue cached = JS_GetProperty(ctx, thisVal, key);
      JS_FreeAtom(ctx, key);
      if (JS_IsObject(cached)) {
        JSValue refresh = JS_GetPropertyUint32(ctx, cached, 1);
        JSValue next = sheetsToArray(support::relevantRealm(ctx, thisVal), kept);
        JSValue r = JS_Call(ctx, refresh, JS_UNDEFINED, 1, &next);
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, next);
        JS_FreeValue(ctx, refresh);
      }
      JS_FreeValue(ctx, cached);
    }
  }
  if (es.hadException()) {
    support::prefixException(es, "Failed to set the 'adoptedStyleSheets' property on 'Document': ");
    return js::throwException(ctx, es);
  }
  return JS_UNDEFINED;
}

}  // namespace

void installDocumentStyleSheets(js::Realm& realm) {
  static const JSCFunctionListEntry kEntries[] = {
      JS_CGETSET_DEF2("styleSheets", getStyleSheets, nullptr, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),
      JS_CGETSET_DEF2("adoptedStyleSheets", getAdopted, setAdopted, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),
  };
  JSContext* ctx = js::context(realm);
  for (const js::WrapperTypeInfo* info : {&kDocumentWrapperTypeInfo, &kShadowRootWrapperTypeInfo}) {
    JSValue proto = js::prototypeFor(realm, *info);
    JS_SetPropertyFunctionList(ctx, proto, kEntries, 2);
    JS_FreeValue(ctx, proto);
  }
}

}  // namespace web::bindings
