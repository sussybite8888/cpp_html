// Hand-written members of the SVG interfaces: `SVGElement.style` of the ElementCSSInlineStyle mixin (CSSOM §6.6.1),
// which the css manifest claims as a custom member for every includer (css_custom.cpp defines HTMLElement's).
#include "bindings/custom/css/css_glue.h"
#include "generated/bindings/wrapper_types.h"
#include "js/exceptions.h"
#include "svg/elements/svg_element.h"

namespace web::bindings::custom {

// `[SameObject, PutForwards=cssText] readonly attribute CSSStyleProperties style`: the element's style="" declaration
// block as the identity-preserving wrapper of its CSSStyleDeclaration.
JSValue SVGElement_get_style(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<svg::SVGElement>(ctx, thisVal, &kSVGElementWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  css::CSSStyleDeclaration* style = csscustom::inlineStyle(*self);
  return style ? js::toJS(support::relevantRealm(ctx, thisVal), style) : JS_NULL;
}

// The [PutForwards=cssText] setter (WebIDL §3.7.6.1). The generator gives a custom readonly attribute no setter, so
// css's installStyleAccessors defines it on the prototype; svg-dom's contract change request adds this function to
// that table (the SVGElement entry), until then `svgElement.style = "..."` is ignored.
JSValue SVGElement_set_style(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope callScope(ctx);
  ExceptionState es;
  auto* self = support::thisAs<svg::SVGElement>(ctx, thisVal, &kSVGElementWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  css::CSSStyleDeclaration* style = csscustom::inlineStyle(*self);
  String text = js::toDOMString(ctx, value, es);
  if (!es.hadException() && style) {
    js::CEReactionsScope reactions;
    style->setCssText(text, es);
  }
  if (!es.hadException()) return JS_UNDEFINED;
  support::prefixException(es, "Failed to set the 'style' property on 'SVGElement': ");
  return js::throwException(ctx, es);
}

}  // namespace web::bindings::custom
