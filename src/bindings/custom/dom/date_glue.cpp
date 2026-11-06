// HTMLInputElement.valueAsDate (HTML section 4.10.5.4 "value sanitization"): the IDL type is `object?`, a Date. html cannot
// name QuickJS, so the Date <-> milliseconds glue is here and the element exposes valueAsDateMs() / setValueAsDateMs().
#include <cmath>

#include "bindings/custom/dom/dom_glue.h"
#include "generated/bindings/wrapper_types.h"
#include "html/elements/forms/html_input_element.h"
#include "js/exceptions.h"

namespace web::bindings::custom {

// Getter: null when the control's value is not a valid date for its type (valueAsDateMs() is NaN), else a new Date.
JSValue HTMLInputElement_get_valueAsDate(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* input = support::thisAs<html::HTMLInputElement>(ctx, thisVal, &kHTMLInputElementWrapperTypeInfo, es);
  if (!input) return js::throwException(ctx, es);
  double ms = input->valueAsDateMs();
  return std::isnan(ms) ? JS_NULL : JS_NewDate(ctx, ms);
}

// Setter: null or undefined clears (a null date), a Date sets its time value, anything else is a TypeError.
JSValue HTMLInputElement_set_valueAsDate(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to set the 'valueAsDate' property on 'HTMLInputElement': ";
  auto* input = support::thisAs<html::HTMLInputElement>(ctx, thisVal, &kHTMLInputElementWrapperTypeInfo, es);
  if (!input) return js::throwException(ctx, es);
  double ms = 0;
  bool isNull = JS_IsNull(value) || JS_IsUndefined(value);
  if (!isNull) {
    if (!JS_IsDate(value)) return JS_ThrowTypeError(ctx, "%sThe provided value is not a Date.", prefix);
    if (JS_ToFloat64(ctx, &ms, value) < 0) return JS_EXCEPTION;
    isNull = std::isnan(ms);
  }
  js::CEReactionsScope reactions;
  input->setValueAsDateMs(ms, isNull, es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  return JS_UNDEFINED;
}

}  // namespace web::bindings::custom
