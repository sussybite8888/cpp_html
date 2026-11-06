// StyleSheetList (CSSOM section 6.3): the live list behind document.styleSheets / shadowRoot.styleSheets, written by
// hand because it must be live. style:: rebuilds the list's contents when the scope's style sheets changed, but only
// when somebody asks the StyleEngine (StyleEngine::styleSheetsFor); a script that keeps the list object and reads
// `list.length` later would see stale sheets. The getter in css_document.cpp therefore records the scope's wrapper on
// the list's wrapper, and every read of the list asks the engine to bring it up to date first.
#include "bindings/custom/css/css_glue.h"
#include "dom/shadow_root.h"
#include "generated/bindings/wrapper_types.h"
#include "js/exceptions.h"
#include "style/style_engine.h"

namespace web::bindings {

JSAtom styleSheetListScopeAtom(JSContext* ctx);                       // css_document.cpp
dom::TreeScope* treeScopeOf(JSContext* ctx, JSValueConst scopeValue);  // css_document.cpp

namespace {

// Updates the list's contents from its scope (a no-op for the snapshot of a document without a style engine).
void refresh(JSContext* ctx, ScriptWrappable& list) {
  js::Realm& realm = support::currentRealm(ctx);
  JSValue wrapper = js::toJS(realm, &list);
  if (!JS_IsObject(wrapper)) return;
  JSAtom key = styleSheetListScopeAtom(ctx);
  JSValue scopeValue = JS_GetProperty(ctx, wrapper, key);
  JS_FreeAtom(ctx, key);
  if (dom::TreeScope* scope = JS_IsObject(scopeValue) ? treeScopeOf(ctx, scopeValue) : nullptr) {
    dom::Document& document = scope->scopeDocument();
    if (document.renderingHost()) style::StyleEngine::from(document).styleSheetsFor(*scope);
  }
  JS_FreeValue(ctx, scopeValue);
  JS_FreeValue(ctx, wrapper);
}

css::StyleSheetList* thisList(JSContext* ctx, JSValueConst thisVal, ExceptionState& es) {
  return support::thisAs<css::StyleSheetList>(ctx, thisVal, &kStyleSheetListWrapperTypeInfo, es);
}

JSValue getLength(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  css::StyleSheetList* list = thisList(ctx, thisVal, es);
  if (!list) return js::throwException(ctx, es);
  refresh(ctx, *list);
  return JS_NewUint32(ctx, list->length());
}

// getter CSSStyleSheet? item(unsigned long index)
JSValue item(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  css::StyleSheetList* list = thisList(ctx, thisVal, es);
  if (!list) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, "Failed to execute 'item' on 'StyleSheetList': ", 1, argc);
  uint32_t index = js::toUnsignedLong(ctx, argv[0], js::IntegerConversion::Normal, es);
  if (es.hadException()) {
    support::prefixException(es, "Failed to execute 'item' on 'StyleSheetList': ");
    return js::throwException(ctx, es);
  }
  refresh(ctx, *list);
  css::CSSStyleSheet* sheet = list->item(index);
  return sheet ? js::toJS(support::relevantRealm(ctx, thisVal), sheet) : JS_NULL;
}

int indexedGet(JSContext* ctx, ScriptWrappable& o, uint32_t index, JSValue* out) {
  refresh(ctx, o);
  css::CSSStyleSheet* sheet = static_cast<css::StyleSheetList&>(o).item(index);
  if (!sheet) return 0;
  *out = js::toJS(support::currentRealm(ctx), sheet);
  return JS_IsException(*out) ? -1 : 1;
}
uint32_t indexedLength(ScriptWrappable& o) { return static_cast<css::StyleSheetList&>(o).length(); }
const js::LegacyPlatformObjectOps kLegacyOps{&indexedGet, &indexedLength, nullptr, nullptr, nullptr, nullptr, nullptr,
                                              false, false};

JSValue illegalConstructor(JSContext* ctx, JSValueConst newTarget, int, JSValueConst*) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "StyleSheetList");
  return support::throwIllegalConstructor(ctx);
}

ScriptWrappable* toNative(void* opaque) { return static_cast<ScriptWrappable*>(opaque); }

void installPrototype(js::Realm& realm, JSValue proto) {
  static const JSCFunctionListEntry kEntries[] = {
      JS_CGETSET_DEF2("length", getLength, nullptr, JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE),
      JS_CFUNC_DEF2("item", 1, item, JS_PROP_C_W_E),
  };
  JS_SetPropertyFunctionList(js::context(realm), proto, kEntries, 2);
  js::installValueIterable(realm, proto);
}

void installInterface(js::Realm& realm, JSValue global) {
  JSContext* ctx = js::context(realm);
  JSValue object = support::createInterfaceObject(realm, kStyleSheetListWrapperTypeInfo, "StyleSheetList", 0,
                                                  &illegalConstructor);
  support::defineHidden(ctx, global, "StyleSheetList", JS_DupValue(ctx, object));
  JS_FreeValue(ctx, object);
}

}  // namespace

extern const js::WrapperTypeInfo kStyleSheetListWrapperTypeInfo = {
    .interfaceName = "StyleSheetList",
    .parent = nullptr,
    .installPrototype = &installPrototype,
    .installInterface = &installInterface,
    .installUnforgeable = nullptr,
    .toNative = &toNative,
    .exotic = &js::LegacyPlatformExotic<kLegacyOps>::methods,
    .call = nullptr,
    .exposureMask = 1,
    .sameObjectSlotCount = 0,
    .serializable = nullptr,
    .isNode = false,
    .isGlobal = false,
    .isLegacyPlatformObject = true,
    .isActive = false,
};

void registerStyleSheetList() {
  css::StyleSheetList::kWrapperTypeKey.info = &kStyleSheetListWrapperTypeInfo;
  js::registerWrapperTypeInfo(kStyleSheetListWrapperTypeInfo);
}

void installStyleSheetList(js::Realm& realm) {
  if (!support::exposedIn(realm, 1, false)) return;
  kStyleSheetListWrapperTypeInfo.installInterface(realm, js::global(realm));
}

}  // namespace web::bindings
