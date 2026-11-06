// Hand-written members of the CSSOM interfaces: StyleSheet.ownerNode (an (Element or ProcessingInstruction)
// union), the CSSStyleSheet constructor and its CSSStyleSheetInit dictionary, CSSContainerRule.conditions and
// CSSFunctionRule.getParameters (dictionary results).
#include "bindings/custom/css/css_glue.h"
#include "browser/window.h"
#include "dom/shadow_root.h"
#include "html/elements/html_element.h"
#include "generated/bindings/wrapper_types.h"
#include "js/exceptions.h"

namespace web::bindings::custom {

namespace {

JSValue fail(JSContext* ctx, ExceptionState& es, const char* prefix) {
  support::prefixException(es, prefix);
  return js::throwException(ctx, es);
}

void setString(JSContext* ctx, JSValueConst object, const char* name, const String& value) {
  JS_SetPropertyStr(ctx, object, name, js::newString(ctx, value));
}

// `[SameObject, PutForwards=cssText] readonly attribute CSSStyleProperties style` (CSSOM sections 6.4.1, 6.6.1; Nesting;
// Animations): the declaration block of `owner` as the (identity-preserving) wrapper of its CSSStyleDeclaration, and
// the setter forwarding to its cssText (WebIDL section 3.7.6.1 [PutForwards]). CSSStyleProperties has no C++ class of
// its own (see css_style_properties.cpp), so these members cannot be generated.
JSValue getStyle(JSContext* ctx, JSValueConst thisVal, css::CSSStyleDeclaration* style) {
  return style ? js::toJS(support::relevantRealm(ctx, thisVal), style) : JS_NULL;
}

JSValue forwardCssText(JSContext* ctx, css::CSSStyleDeclaration* style, JSValueConst value, const char* prefix) {
  ExceptionState es;
  String text = js::toDOMString(ctx, value, es);
  if (!es.hadException() && style) {
    js::CEReactionsScope reactions;
    style->setCssText(text, es);
  }
  return es.hadException() ? fail(ctx, es, prefix) : JS_UNDEFINED;
}

}  // namespace

#define CSS_STYLE_MEMBER(Iface, Class, Expr)                                                                       \
  JSValue Iface##_get_style(JSContext* ctx, JSValueConst thisVal) {                                                \
    js::BindingCallScope callScope(ctx);                                                                           \
    ExceptionState es;                                                                                             \
    auto* self = support::thisAs<Class>(ctx, thisVal, &k##Iface##WrapperTypeInfo, es);                             \
    if (!self) return js::throwException(ctx, es);                                                                 \
    return getStyle(ctx, thisVal, Expr);                                                                           \
  }                                                                                                                \
  JSValue Iface##_set_style(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {                            \
    js::BindingCallScope callScope(ctx);                                                                           \
    ExceptionState es;                                                                                             \
    auto* self = support::thisAs<Class>(ctx, thisVal, &k##Iface##WrapperTypeInfo, es);                             \
    if (!self) return js::throwException(ctx, es);                                                                 \
    return forwardCssText(ctx, Expr, value, "Failed to set the 'style' property on '" #Iface "': ");               \
  }

CSS_STYLE_MEMBER(CSSStyleRule, css::CSSStyleRule, self->style())
CSS_STYLE_MEMBER(CSSKeyframeRule, css::CSSKeyframeRule, self->style())
CSS_STYLE_MEMBER(CSSNestedDeclarations, css::CSSNestedDeclarations, self->style())
CSS_STYLE_MEMBER(HTMLElement, html::HTMLElement, csscustom::inlineStyle(*self))   // ElementCSSInlineStyle

#undef CSS_STYLE_MEMBER

// CSSOM section 6.2: ownerNode is the owner element (a <style> or <link>) or null.
JSValue StyleSheet_get_ownerNode(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<csscustom::StyleSheetBase>(ctx, thisVal, &kStyleSheetWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  dom::Node* node = self->ownerNode();
  return node ? js::toJS(support::relevantRealm(ctx, thisVal), node) : JS_NULL;
}

// CSSOM section 6.1.2 "new CSSStyleSheet(options)". The dictionary members are read in lexicographic order
// (baseURL, disabled, media; WebIDL section 3.2.17). `media` is a MediaList (its mediaText is used) or a DOMString.
JSValue CSSStyleSheet_constructor(JSContext* ctx, JSValueConst newTarget, int argc, JSValueConst* argv) {
  if (JS_IsUndefined(newTarget)) return support::throwConstructWithoutNew(ctx, "CSSStyleSheet");
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to construct 'CSSStyleSheet': ";
  String baseURL;
  bool disabled = false;
  String media = String::emptyString();
  JSValueConst options = support::arg(argc, argv, 0);
  if (!JS_IsUndefined(options) && !JS_IsNull(options)) {
    if (!JS_IsObject(options)) {
      es.throwTypeError(String("The provided value is not of type 'CSSStyleSheetInit'."));
      return fail(ctx, es, prefix);
    }
    JSValue v = JS_GetPropertyStr(ctx, options, "baseURL");
    if (JS_IsException(v)) return JS_EXCEPTION;
    if (!JS_IsUndefined(v) && !JS_IsNull(v)) baseURL = js::toDOMString(ctx, v, es);
    JS_FreeValue(ctx, v);
    if (es.hadException()) return fail(ctx, es, prefix);
    v = JS_GetPropertyStr(ctx, options, "disabled");
    if (JS_IsException(v)) return JS_EXCEPTION;
    if (!JS_IsUndefined(v)) disabled = js::toBoolean(ctx, v, es);
    JS_FreeValue(ctx, v);
    if (es.hadException()) return fail(ctx, es, prefix);
    v = JS_GetPropertyStr(ctx, options, "media");
    if (JS_IsException(v)) return JS_EXCEPTION;
    if (!JS_IsUndefined(v)) {
      if (auto* list = static_cast<css::MediaList*>(
              support::unwrapInterface(ctx, v, &kMediaListWrapperTypeInfo))) {
        media = list->mediaText();
      } else {
        media = js::toDOMString(ctx, v, es);
      }
    }
    JS_FreeValue(ctx, v);
    if (es.hadException()) return fail(ctx, es, prefix);
  }
  dom::Document* document = support::executionContext(ctx).responsibleDocument();
  if (!document) {
    es.throwTypeError(String("Illegal constructor"));
    return fail(ctx, es, prefix);
  }
  // CSSOM section 6.1.2 step 2: an unparsable baseURL is a NotAllowedError.
  if (!baseURL.isNull() && !url::URL::parse(baseURL.view(), &document->baseURL()).isValid()) {
    es.throwDOMException(DOMExceptionCode::NotAllowedError, String("Failed to construct 'CSSStyleSheet': Invalid base URL"));
    return fail(ctx, es, "");
  }
  RefPtr<css::CSSStyleSheet> sheet = css::CSSStyleSheet::createConstructed(*document, baseURL, media, disabled);
  return support::constructed(ctx, newTarget, kCSSStyleSheetWrapperTypeInfo, sheet);
}

// CSS Conditional 5 section 4.1: conditions is a frozen array of { name, query } (a container rule has one query).
JSValue CSSContainerRule_get_conditions(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<css::CSSContainerRule>(ctx, thisVal, &kCSSContainerRuleWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  JSValue entry = JS_NewObject(ctx);
  setString(ctx, entry, "name", self->containerName());
  setString(ctx, entry, "query", self->containerQuery());
  JSValue array = JS_NewArray(ctx);
  JS_SetPropertyUint32(ctx, array, 0, entry);
  JS_FreezeObject(ctx, array);
  return array;
}

// CSS Mixins 1 section 2.3 getParameters(): a new sequence of { name, type, defaultValue }.
JSValue CSSFunctionRule_getParameters(JSContext* ctx, JSValueConst thisVal, int, JSValueConst*) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<css::CSSFunctionRule>(ctx, thisVal, &kCSSFunctionRuleWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  JSValue array = JS_NewArray(ctx);
  uint32_t i = 0;
  for (const css::CSSFunctionRule::Parameter& p : self->parameters()) {
    JSValue entry = JS_NewObject(ctx);
    setString(ctx, entry, "name", p.name.string());
    setString(ctx, entry, "type", p.syntax);
    if (!p.defaultValue.isNull()) setString(ctx, entry, "defaultValue", p.defaultValue);
    JS_SetPropertyUint32(ctx, array, i++, entry);
  }
  return array;
}

}  // namespace web::bindings::custom

namespace web::bindings {

namespace {
JSValue failWith(JSContext* ctx, ExceptionState& es, const char* prefix) {
  support::prefixException(es, prefix);
  return js::throwException(ctx, es);
}
}  // namespace

// [PutForwards=cssText] members: the generator gives a custom *readonly* attribute no setter, so the accessors (the
// getters above and the forwarding setters) are defined on the prototypes here, over what the generator installed.
void installStyleAccessors(js::Realm& realm) {
  JSContext* ctx = js::context(realm);
  constexpr int kFlags = JS_PROP_ENUMERABLE | JS_PROP_CONFIGURABLE;
  const struct { const js::WrapperTypeInfo* info; JSCFunctionListEntry entry; } kMembers[] = {
      {&kCSSStyleRuleWrapperTypeInfo,
       JS_CGETSET_DEF2("style", custom::CSSStyleRule_get_style, custom::CSSStyleRule_set_style, kFlags)},
      {&kCSSKeyframeRuleWrapperTypeInfo,
       JS_CGETSET_DEF2("style", custom::CSSKeyframeRule_get_style, custom::CSSKeyframeRule_set_style, kFlags)},
      {&kCSSNestedDeclarationsWrapperTypeInfo,
       JS_CGETSET_DEF2("style", custom::CSSNestedDeclarations_get_style, custom::CSSNestedDeclarations_set_style, kFlags)},
      {&kHTMLElementWrapperTypeInfo,
       JS_CGETSET_DEF2("style", custom::HTMLElement_get_style, custom::HTMLElement_set_style, kFlags)},
  };
  for (const auto& m : kMembers) {
    JSValue proto = js::prototypeFor(realm, *m.info);
    JS_SetPropertyFunctionList(ctx, proto, &m.entry, 1);
    JS_FreeValue(ctx, proto);
  }
}

// CSSOM section 9 Window.getComputedStyle(elt, pseudoElt) -> CSSStyleProperties. The generated binding of this member
// (browser/manifests/window.json) needs CSSStyleProperties to be an ordinary generated interface class, which it is
// not (see css_style_properties.cpp), so it is defined here, on the global object, unless the generator already
// defined it.
JSValue windowGetComputedStyle(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'getComputedStyle' on 'Window': ";
  ScriptWrappable* window = js::thisObject(ctx, thisVal, &kWindowWrapperTypeInfo, es);
  if (!window) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  auto* element = static_cast<dom::Element*>(support::unwrapInterface(ctx, argv[0], &kElementWrapperTypeInfo));
  if (!element) {
    es.throwTypeError(String("parameter 1 is not of type 'Element'."));
    return failWith(ctx, es, prefix);
  }
  String pseudo;
  if (!support::missing(argc, argv, 1) && !JS_IsNull(argv[1])) pseudo = js::toDOMString(ctx, argv[1], es);
  if (es.hadException()) return failWith(ctx, es, prefix);
  RefPtr<css::CSSStyleDeclaration> declaration = static_cast<browser::Window*>(window)->getComputedStyle(*element, pseudo);
  return declaration ? js::toJS(support::relevantRealm(ctx, thisVal), declaration.get()) : JS_NULL;
}

}  // namespace web::bindings
