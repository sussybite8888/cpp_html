// Custom elements on the JS side (HTML §4.13.4-§4.13.6) and the
// [HTMLConstructor] runtime (HTML §3.2.3), docs/design/js.md §5.
// Owner: js-runtime-gc.
#if CPP_HTML_ENABLE_JS

#include "js/custom_element.h"

#include <cstring>

#include "dom/document.h"
#include "dom/element.h"
#include "js/binding_support.h"
#include "js/exceptions.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/state.h"
#include "js/wrapper.h"

namespace web::js {

namespace {

// HTML §4.13.4 define step 14.4 (and 14.10 for form-associated elements).
constexpr const char* kCallbackNames[] = {"connectedCallback",     "disconnectedCallback",    "adoptedCallback",
                                          "attributeChangedCallback", "connectedMoveCallback", "formAssociatedCallback",
                                          "formResetCallback",     "formDisabledCallback",    "formStateRestoreCallback"};

// Reads `name` from `object` and converts it to the callback Function type
// (WebIDL §3.2.21: undefined stays absent, anything not callable throws).
bool readCallback(JSContext* ctx, JSValueConst object, const char* name, JSValue* out, ExceptionState& es) {
  JSValue value = JS_GetPropertyStr(ctx, object, name);
  if (JS_IsException(value)) {
    es.rethrowJSException();
    return false;
  }
  if (JS_IsUndefined(value)) {
    *out = JS_UNDEFINED;
    return true;
  }
  if (!JS_IsFunction(ctx, value)) {
    JS_FreeValue(ctx, value);
    es.throwTypeError(String::fromUtf8(std::string("Failed to execute 'define' on 'CustomElementRegistry': The '") +
                                       name + "' property of the prototype is not a function."));
    return false;
  }
  *out = value;
  return true;
}

bool readBoolean(JSContext* ctx, JSValueConst object, const char* name, bool* out, ExceptionState& es) {
  JSValue value = JS_GetPropertyStr(ctx, object, name);
  if (JS_IsException(value)) {
    es.rethrowJSException();
    return false;
  }
  *out = JS_ToBool(ctx, value) > 0;
  JS_FreeValue(ctx, value);
  return true;
}

// sequence<DOMString> from Get(constructor, name) (undefined -> empty).
bool readStrings(JSContext* ctx, JSValueConst object, const char* name, std::vector<AtomicString>* out,
                 ExceptionState& es) {
  JSValue value = JS_GetPropertyStr(ctx, object, name);
  if (JS_IsException(value)) {
    es.rethrowJSException();
    return false;
  }
  if (!JS_IsUndefined(value)) {
    *out = toSequence<AtomicString>(ctx, value, toAtomicString, es);
  }
  JS_FreeValue(ctx, value);
  return !es.hadException();
}

}  // namespace

int JSCustomElementConstructor::callbackIndex(const char* name) {
  for (int i = 0; i < kCallbackCount; ++i) {
    if (std::strcmp(kCallbackNames[i], name) == 0) return i;
  }
  return -1;
}

JSCustomElementConstructor::~JSCustomElementConstructor() = default;

RefPtr<JSCustomElementConstructor> JSCustomElementConstructor::forLookup(Realm& realm, JSContext* ctx,
                                                                         JSValueConst constructor) {
  RefPtr<JSCustomElementConstructor> probe = adoptRef(new JSCustomElementConstructor(realm));
  setSlot(probe->constructor_, ctx, constructor);
  return probe;
}

JSCustomElementConstructor::Definition JSCustomElementConstructor::create(Realm& realm, JSContext* ctx,
                                                                          JSValueConst constructor,
                                                                          ExceptionState& es) {
  Definition result;
  // Step 1: IsConstructor(constructor).
  if (!JS_IsConstructor(ctx, constructor)) {
    es.throwTypeError("Failed to execute 'define' on 'CustomElementRegistry': The provided value cannot be "
                      "converted to a constructor.");
    return result;
  }
  RefPtr<JSCustomElementConstructor> ctor = adoptRef(new JSCustomElementConstructor(realm));
  setSlot(ctor->constructor_, ctx, constructor);
  // Step 14.1: prototype = ? Get(constructor, "prototype"), an Object.
  JSValue prototype = JS_GetPropertyStr(ctx, constructor, "prototype");
  if (JS_IsException(prototype)) {
    es.rethrowJSException();
    return result;
  }
  if (!JS_IsObject(prototype)) {
    JS_FreeValue(ctx, prototype);
    es.throwTypeError("Failed to execute 'define' on 'CustomElementRegistry': The prototype is not an object.");
    return result;
  }
  adoptIntoSlot(ctor->prototype_, ctx, prototype);
  // Steps 14.3-14.4: the lifecycle callbacks of the prototype.
  for (int i = 0; i < 5; ++i) {
    JSValue cb = JS_UNDEFINED;
    if (!readCallback(ctx, raw(ctor->prototype_), kCallbackNames[i], &cb, es)) return result;
    if (!JS_IsUndefined(cb)) adoptIntoSlot(ctor->callbacks_[i], ctx, cb);
  }
  // Step 14.5: observedAttributes when attributeChangedCallback exists.
  if (!ctor->callbacks_[3].isEmpty() &&
      !readStrings(ctx, constructor, "observedAttributes", &result.observedAttributes, es))
    return result;
  // Steps 14.6-14.7: disabledFeatures ("internals", "shadow").
  std::vector<AtomicString> disabled;
  if (!readStrings(ctx, constructor, "disabledFeatures", &disabled, es)) return result;
  for (const AtomicString& f : disabled) {
    if (f == "internals") result.disableInternals = true;
    if (f == "shadow") result.disableShadow = true;
  }
  // Steps 14.8-14.10: formAssociated and the form callbacks.
  if (!readBoolean(ctx, constructor, "formAssociated", &result.formAssociated, es)) return result;
  if (result.formAssociated) {
    for (int i = 5; i < kCallbackCount; ++i) {
      JSValue cb = JS_UNDEFINED;
      if (!readCallback(ctx, raw(ctor->prototype_), kCallbackNames[i], &cb, es)) return result;
      if (!JS_IsUndefined(cb)) adoptIntoSlot(ctor->callbacks_[i], ctx, cb);
    }
  }
  result.constructor = std::move(ctor);
  return result;
}

Realm* JSCustomElementConstructor::realm() const {
  if (!Runtime::isLive(runtime_) || !runtime_->isRealmAlive(realm_) || !realm_->isAlive()) return nullptr;
  return realm_;
}

// HTML §4.13.5 "upgrade an element" steps 6-11.
bool JSCustomElementConstructor::construct(dom::Element& element, ExceptionState& es) {
  Realm* r = realm();
  // "upgrade an element" step 2 set the element's definition first.
  if (!definition_) definition_ = element.customElementDefinition();
  if (!r || !definition_ || constructor_.isEmpty()) {
    es.throwTypeError("The custom element constructor is gone.");
    return false;
  }
  JSContext* ctx = context(*r);
  RefPtr<dom::Element> keep(&element);
  auto& stack = definition_->constructionStack;
  // Step 6 (dom's upgrade may already have pushed the element).
  if (stack.empty() || stack.back().get() != &element) stack.push_back(keep);
  size_t depth = stack.size();
  JSValue expected = toJS(*r, &element);
  JSValue result = JS_CallConstructor(ctx, raw(constructor_), 0, nullptr);  // step 8
  // Step 9: remove the last entry (the element or its marker).
  if (stack.size() >= depth) stack.erase(stack.begin() + static_cast<std::ptrdiff_t>(depth - 1));
  bool ok = true;
  if (JS_IsException(result)) {
    es.rethrowJSException();  // step 10: the caller reports it
    ok = false;
  } else if (!JS_IsObject(result) || !JS_IsObject(expected) ||
             JS_VALUE_GET_PTR(result) != JS_VALUE_GET_PTR(expected)) {
    // Step 11: SameValue(constructResult, element).
    es.throwTypeError("Failed to construct a custom element: the result must be the upgraded element.");
    ok = false;
  }
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, expected);
  return ok;
}

// HTML §4.13 "create an element" step 6.1: Construct(C) with no arguments;
// the result must be an HTML element (the caller checks the rest).
RefPtr<dom::Element> JSCustomElementConstructor::createElement(dom::Document&, ExceptionState& es) {
  Realm* r = realm();
  if (!r || constructor_.isEmpty()) {
    es.throwTypeError("The custom element constructor is gone.");
    return nullptr;
  }
  JSContext* ctx = context(*r);
  JSValue result = JS_CallConstructor(ctx, raw(constructor_), 0, nullptr);
  if (JS_IsException(result)) {
    es.rethrowJSException();
    return nullptr;
  }
  WrapperData* data = wrapperDataOf(result);
  auto* element = data && data->type && data->type->isNode ? dynamic_cast<dom::Element*>(data->object) : nullptr;
  RefPtr<dom::Element> out(element);
  JS_FreeValue(ctx, result);
  if (!out) es.throwTypeError("Failed to construct a custom element: the result is not an element.");
  return out;
}

// HTML §4.13.6 "invoke custom element reactions", callback reaction: invoke
// the callback with the element as `this`; exceptions are reported.
void JSCustomElementConstructor::invokeCallback(const char* name, dom::Element& element,
                                                const std::vector<String>& args) {
  int index = callbackIndex(name);
  Realm* r = realm();
  if (index < 0 || !r || callbacks_[index].isEmpty()) return;
  JSContext* ctx = context(*r);
  RefPtr<dom::Element> keep(&element);
  applyPendingRehoming(r->runtime());
  Realm::Scope scope(*r);
  JSValue self = toJS(*r, &element);
  std::vector<JSValue> argv;
  argv.reserve(args.size());
  // attributeChangedCallback(name, oldValue, newValue, namespace): null
  // Strings are JS null.
  for (const String& a : args) argv.push_back(toJS(ctx, a, true));
  JSValue fn = dupSlot(ctx, callbacks_[index]);
  JSValue result = JS_Call(ctx, fn, self, static_cast<int>(argv.size()), argv.data());
  if (JS_IsException(result)) reportPendingException(ctx);
  JS_FreeValue(ctx, result);
  JS_FreeValue(ctx, fn);
  JS_FreeValue(ctx, self);
  for (JSValue v : argv) JS_FreeValue(ctx, v);
}

bool JSCustomElementConstructor::hasCallback(const char* name) const {
  int index = callbackIndex(name);
  return index >= 0 && !callbacks_[index].isEmpty();
}

bool JSCustomElementConstructor::isSameConstructor(const dom::CustomElementConstructor& other) const {
  const auto* js = dynamic_cast<const JSCustomElementConstructor*>(&other);
  if (!js || constructor_.isEmpty() || js->constructor_.isEmpty()) return false;
  return JS_VALUE_GET_PTR(raw(constructor_)) == JS_VALUE_GET_PTR(raw(js->constructor_));
}

void JSCustomElementConstructor::traceJS(JSTracer& tracer) const {
  tracer.trace(constructor_);
  tracer.trace(prototype_);
  for (const JSValueSlot& cb : callbacks_) tracer.trace(cb);
}

JSValueConst customElementPrototype(Realm& realm, dom::Element& element) {
  if (element.customElementState() != dom::Element::kCustom) return JS_UNDEFINED;
  dom::CustomElementDefinition* definition = element.customElementDefinition();
  if (!definition || !definition->constructor) return JS_UNDEFINED;
  auto* js = dynamic_cast<JSCustomElementConstructor*>(definition->constructor.get());
  if (!js || js->realm() != &realm) return JS_UNDEFINED;
  return js->prototype();
}

// HTML §3.2.3 "HTML element constructors".
JSValue htmlConstructor(JSContext* ctx, JSValueConst newTarget, JSValueConst activeFunction,
                        const WrapperTypeInfo& activeInterface) {
  Realm* realm = realmFor(ctx);
  if (!realm || !realm->isAlive()) return JS_ThrowTypeError(ctx, "Illegal constructor");
  BindingCallScope scope(ctx);
  // Step 1: the current global object's CustomElementRegistry.
  dom::Document* document = realm->document();
  dom::CustomElementRegistry* registry = document ? document->customElementRegistry() : nullptr;
  // Step 2: NewTarget is the active function object -> TypeError.
  if (!JS_IsObject(newTarget) || JS_VALUE_GET_PTR(newTarget) == JS_VALUE_GET_PTR(activeFunction))
    return JS_ThrowTypeError(ctx, "Illegal constructor");
  // Step 3: the definition whose constructor is NewTarget.
  dom::CustomElementDefinition* definition = nullptr;
  if (registry) {
    // definitionForConstructor asks each definition's constructor whether
    // it is the same as this lookup wrapper of NewTarget.
    RefPtr<JSCustomElementConstructor> p = JSCustomElementConstructor::forLookup(*realm, ctx, newTarget);
    definition = registry->definitionForConstructor(*p);
  }
  if (!definition) return JS_ThrowTypeError(ctx, "Illegal constructor");
  auto* jsCtor = dynamic_cast<JSCustomElementConstructor*>(definition->constructor.get());
  if (jsCtor && !jsCtor->definition()) jsCtor->setDefinition(definition);
  AtomicString isValue;
  bool autonomous = definition->localName == definition->name;
  bool activeIsHTMLElement = std::strcmp(activeInterface.interfaceName, "HTMLElement") == 0;
  if (autonomous) {
    // Step 5: an autonomous custom element extends HTMLElement itself.
    if (!activeIsHTMLElement) return JS_ThrowTypeError(ctx, "Illegal constructor");
  } else {
    // Step 6: the active interface must be the element interface of the
    // definition's local name (checked by creating that element).
    RefPtr<dom::Element> sample = document->createElement(dom::QualifiedName::html(definition->localName), false);
    const WrapperTypeInfo* sampleType = sample ? wrapperTypeInfoFor(*sample) : nullptr;
    if (sampleType != &activeInterface) return JS_ThrowTypeError(ctx, "Illegal constructor");
    isValue = definition->name;
  }
  // Step 8-9: prototype = Get(NewTarget, "prototype"), else the active
  // interface's prototype in NewTarget's realm (approximated by the current realm).
  JSValue prototype = JS_GetPropertyStr(ctx, newTarget, "prototype");
  if (JS_IsException(prototype)) return prototype;
  if (!JS_IsObject(prototype)) {
    JS_FreeValue(ctx, prototype);
    prototype = prototypeFor(*realm, activeInterface);
  }
  auto& stack = definition->constructionStack;
  JSValue result;
  if (stack.empty()) {
    // Step 7: a new element with the definition, in the "custom" state.
    RefPtr<dom::Element> element =
        document->createElement(dom::QualifiedName::html(definition->localName), false, isValue, false);
    if (!element) {
      JS_FreeValue(ctx, prototype);
      return JS_ThrowTypeError(ctx, "Illegal constructor");
    }
    element->setCustomElementState(dom::Element::kCustom);
    element->setCustomElementDefinition(definition);
    result = toJSWithPrototype(*realm, *element, prototype);
  } else {
    // Steps 10-14: the element being upgraded; the entry becomes the
    // "already constructed" marker (a null entry).
    RefPtr<dom::Element> element = stack.back();
    if (!element) {
      JS_FreeValue(ctx, prototype);
      return JS_ThrowTypeError(ctx, "Failed to construct 'HTMLElement': This instance is already constructed");
    }
    result = toJSWithPrototype(*realm, *element, prototype);  // step 12: SetPrototypeOf
    stack.back() = nullptr;                                    // step 13
  }
  JS_FreeValue(ctx, prototype);
  return result;
}

}  // namespace web::js

#endif  // CPP_HTML_ENABLE_JS
