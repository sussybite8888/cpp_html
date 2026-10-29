// The JavaScript side of custom elements (HTML §4.13) and the
// [HTMLConstructor] runtime (HTML §3.2.3), docs/design/js.md §5.
// Internal header (src/js, src/bindings).
//
// - JSCustomElementConstructor is the dom::CustomElementConstructor that
//   customElements.define() (bindings-dom's custom binding) creates: it runs
//   the JS-observable define steps (prototype, lifecycle callbacks,
//   observedAttributes, disabledFeatures, formAssociated), constructs
//   elements for "upgrade an element" and "create an element", and invokes
//   the lifecycle callbacks. Its JS values are counted references reported
//   through CustomElementRegistry::traceJS from the registry's wrapper.
// - The construction stack lives in dom::CustomElementDefinition; the
//   "already constructed" marker is a null entry.
// - js::toJS gives an element in the "custom" state the definition's
//   prototype (customElementPrototype); upgrading an element that already
//   has a wrapper calls JS_SetPrototype (HTMLConstructor step 12).
#pragma once

#include <vector>

#include "base/atomic_string.h"
#include "base/exception_state.h"
#include "dom/custom_elements.h"
#include "js/quickjs_interop.h"

namespace web::js {

struct WrapperTypeInfo;

class JSCustomElementConstructor final : public dom::CustomElementConstructor {
 public:
  // HTML §4.13.4 define(), steps 10-14 (the steps that read from JS). On
  // failure `es` holds the exception (JSException for a throwing getter).
  struct Definition {
    RefPtr<JSCustomElementConstructor> constructor;
    std::vector<AtomicString> observedAttributes;
    bool disableShadow = false;
    bool disableInternals = false;
    bool formAssociated = false;
  };
  static Definition create(Realm& realm, JSContext* ctx, JSValueConst constructor, ExceptionState& es);
  // A constructor wrapper used only to look a definition up by constructor
  // (CustomElementRegistry::definitionForConstructor compares with it).
  static RefPtr<JSCustomElementConstructor> forLookup(Realm& realm, JSContext* ctx, JSValueConst constructor);
  ~JSCustomElementConstructor() override;

  // "upgrade an element" steps 6-11 (the element is pushed on the
  // construction stack unless dom already did).
  bool construct(dom::Element& element, ExceptionState& es) override;
  // "create an element" step 6.1 (synchronous custom elements flag).
  RefPtr<dom::Element> createElement(dom::Document& document, ExceptionState& es) override;
  // HTML §4.13.6 "invoke custom element reactions" (callback reactions):
  // exceptions are reported.
  void invokeCallback(const char* name, dom::Element& element, const std::vector<String>& args) override;
  bool hasCallback(const char* name) const override;
  bool isSameConstructor(const dom::CustomElementConstructor& other) const override;
  // The constructor function (customElements.get() and whenDefined() resolve with it).
  JSValueSlot value() const override { return constructor_; }
  void traceJS(JSTracer& tracer) const override;

  Realm* realm() const;  // null once the realm is gone
  JSValueConst constructorFunction() const { return raw(constructor_); }
  JSValueConst prototype() const { return raw(prototype_); }
  // The definition this constructor belongs to (set by define's caller).
  void setDefinition(dom::CustomElementDefinition* definition) { definition_ = definition; }
  dom::CustomElementDefinition* definition() const { return definition_; }

 private:
  JSCustomElementConstructor(Realm& realm) : realm_(&realm), runtime_(&realm.runtime()) {}
  static constexpr int kCallbackCount = 9;
  static int callbackIndex(const char* name);
  Realm* realm_;
  Runtime* runtime_;
  dom::CustomElementDefinition* definition_ = nullptr;
  JSValueSlot constructor_;
  JSValueSlot prototype_;
  JSValueSlot callbacks_[kCallbackCount];
};

// The definition's prototype when `element` is in the "custom" state with a
// JS definition of `realm`; JS_UNDEFINED otherwise. Not a new reference.
JSValueConst customElementPrototype(Realm& realm, dom::Element& element);

// HTML §3.2.3 HTML element constructors, for the generated [HTMLConstructor]
// constructors: `newTarget` is NewTarget, `activeInterface` the interface of
// the active function object (HTMLElement or a subclass), `activeFunction`
// the constructor being run (step 2 compares it with NewTarget). Returns the
// element's wrapper or JS_EXCEPTION.
JSValue htmlConstructor(JSContext* ctx, JSValueConst newTarget, JSValueConst activeFunction,
                        const WrapperTypeInfo& activeInterface);

}  // namespace web::js
