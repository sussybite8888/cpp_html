// HTMLInputElement.valueAsDate (HTML section 4.10.5.4 "value sanitization"): the IDL type is `object?`, a Date. html cannot
// name QuickJS, so the Date <-> milliseconds glue is here and the element exposes valueAsDateMs() / setValueAsDateMs().
#include <cmath>

#include "bindings/custom/dom/dom_glue.h"
#include "generated/bindings/wrapper_types.h"
#include "dom/custom_elements.h"
#include "html/elements/embedded/html_media_element.h"
#include "html/elements/forms/form_associated_custom.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_form_element.h"
#include "js/binding_support.h"
#include "webapi/formdata/form_data.h"
#include "js/exceptions.h"
#include "js/wrapper.h"
#include "webapi/file/blob.h"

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
    // The [[DateValue]] slot, not ToNumber(value): an own valueOf / Symbol.toPrimitive on the Date must not run (Chrome
    // reads the internal time value). Date.prototype.getTime comes from the prototype of a fresh Date.
    JSValue fresh = JS_NewDate(ctx, 0);
    JSValue proto = JS_GetPrototype(ctx, fresh);
    JSValue getTime = JS_GetPropertyStr(ctx, proto, "getTime");
    JS_FreeValue(ctx, fresh);
    JS_FreeValue(ctx, proto);
    JSValue time = JS_IsFunction(ctx, getTime) ? JS_Call(ctx, getTime, value, 0, nullptr) : JS_EXCEPTION;
    JS_FreeValue(ctx, getTime);
    if (JS_IsException(time)) return JS_EXCEPTION;
    const int rc = JS_ToFloat64(ctx, &ms, time);
    JS_FreeValue(ctx, time);
    if (rc < 0) return JS_EXCEPTION;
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

// HTMLMediaElement.srcObject (MediaProvider? = MediaStream / MediaSource / Blob): none of the alternatives has a manifest,
// so the getter reads null and the setter accepts null or an object and drops it, as a page without MediaStream would see.
JSValue HTMLMediaElement_get_srcObject(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* media = support::thisAs<html::HTMLMediaElement>(ctx, thisVal, &kHTMLMediaElementWrapperTypeInfo, es);
  if (!media) return js::throwException(ctx, es);
  return JS_NULL;
}

JSValue HTMLMediaElement_set_srcObject(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* media = support::thisAs<html::HTMLMediaElement>(ctx, thisVal, &kHTMLMediaElementWrapperTypeInfo, es);
  if (!media) return js::throwException(ctx, es);
  if (!JS_IsNull(value) && !JS_IsUndefined(value) && !JS_IsObject(value))
    return JS_ThrowTypeError(ctx, "Failed to set the 'srcObject' property on 'HTMLMediaElement': The provided value is not of type 'MediaProvider'.");
  return JS_UNDEFINED;
}

// HTMLInputElement.files (HTML section 4.10.5.1.17 File Upload state): null unless type=file; there is no file picker, so
// the selected files are an empty FileList (a new list per read: the list is not cached on the control).
JSValue HTMLInputElement_get_files(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* input = support::thisAs<html::HTMLInputElement>(ctx, thisVal, &kHTMLInputElementWrapperTypeInfo, es);
  if (!input) return js::throwException(ctx, es);
  if (!(input->type() == String("file"))) return JS_NULL;
  RefPtr<webapi::FileList> list = webapi::FileList::create({});
  return js::toJS(support::relevantRealm(ctx, thisVal), list.get());
}

JSValue HTMLInputElement_set_files(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* input = support::thisAs<html::HTMLInputElement>(ctx, thisVal, &kHTMLInputElementWrapperTypeInfo, es);
  if (!input) return js::throwException(ctx, es);
  if (!JS_IsObject(value)) return JS_ThrowTypeError(ctx, "Failed to set the 'files' property on 'HTMLInputElement': The provided value is not of type 'FileList'.");
  return JS_UNDEFINED;
}

// ElementInternals.setFormValue((File or USVString or FormData)? value, optional (File or USVString or FormData)? state)
// (HTML section 4.13.7.3). The union has members from webapi, which html cannot name, so the dispatch is here.
JSValue ElementInternals_setFormValue(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'setFormValue' on 'ElementInternals': ";
  auto* internals = support::thisAs<dom::ElementInternals>(ctx, thisVal, &kElementInternalsWrapperTypeInfo, es);
  if (!internals) return js::throwException(ctx, es);
  if (argc < 1) return JS_ThrowTypeError(ctx, "%s1 argument required, but only 0 present.", prefix);
  JSValueConst v = argv[0];
  std::optional<String> text;
  std::vector<html::FormDataEntry> entries;
  bool haveEntries = false, fromFile = false;
  if (JS_IsNull(v) || JS_IsUndefined(v)) {
    // no value
  } else if (auto* file = dynamic_cast<webapi::File*>(support::unwrapInterface(ctx, v, &kFileWrapperTypeInfo))) {
    html::FormDataEntry e;
    e.isFile = true;
    e.file = WrappableRef::of(file);
    e.fileName = file->name();
    e.fileType = file->type().isEmpty() ? String("application/octet-stream") : file->type();
    entries.push_back(std::move(e));
    haveEntries = fromFile = true;
  } else if (ScriptWrappable* data = support::unwrapInterface(ctx, v, &kFormDataWrapperTypeInfo)) {
    if (html::formDataBridge().read) entries = html::formDataBridge().read(*data);
    haveEntries = true;
  } else {
    text = js::toUSVString(ctx, v, es);
    if (es.hadException()) {
      support::prefixException(es, prefix);
      return js::throwException(ctx, es);
    }
  }
  js::CEReactionsScope reactions;
  if (haveEntries) html::internalsSetFormEntries(*internals, std::move(entries), fromFile, es);
  else html::internalsSetFormValue(*internals, text, es);
  if (es.hadException()) {
    support::prefixException(es, prefix);
    return js::throwException(ctx, es);
  }
  return JS_UNDEFINED;
}

}  // namespace web::bindings::custom
