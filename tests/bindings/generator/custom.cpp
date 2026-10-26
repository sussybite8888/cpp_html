// Members the test manifest marks "custom" (docs/design/js.md section 6): hand-written in namespace
// web::bindings::custom with the generated signatures, as src/bindings/custom/<module>/ files are.
#include "base/atomic_string.h"
#include "bindings/support/support.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "generated/bindings_test/wrapper_types.h"
#include "js/custom_element.h"
#include "test_classes.h"

namespace web::bindings::custom {

// TestGlobal.collectGarbage(): a full JS_RunGC (wrapper lifetime tests).
JSValue TestGlobal_collectGarbage(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  if (js::Runtime* runtime = js::runtimeFor(ctx)) runtime->runGC();
  return JS_UNDEFINED;
}

// TestGlobal.takeReportedErrors(): exceptions reported since the last call (callbacks in Report mode).
JSValue TestGlobal_takeReportedErrors(JSContext* ctx, JSValueConst, int, JSValueConst*) {
  unsigned n = gentest::TestGlobal::reportedErrors;
  gentest::TestGlobal::reportedErrors = 0;
  return JS_NewUint32(ctx, n);
}

// TestGlobal.defineElement(name, constructor): CustomElementRegistry.define (HTML section 4.13.4) for the
// [HTMLConstructor] tests, then an upgrade of the document's candidates.
JSValue TestGlobal_defineElement(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  if (argc < 2) return support::throwNotEnoughArguments(ctx, "Failed to execute 'defineElement' on 'TestGlobal': ", 2, argc);
  js::Realm& realm = support::currentRealm(ctx);
  dom::Document* document = realm.document();
  dom::CustomElementRegistry* registry = document ? document->customElementRegistry() : nullptr;
  if (!registry) return JS_ThrowTypeError(ctx, "no custom element registry");
  AtomicString name = js::toAtomicString(ctx, argv[0], es);
  if (es.hadException()) return js::throwException(ctx, es);
  js::JSCustomElementConstructor::Definition def = js::JSCustomElementConstructor::create(realm, ctx, argv[1], es);
  if (es.hadException()) return js::throwException(ctx, es);
  dom::CEReactionsScope reactions;
  registry->define(name, def.constructor, def.observedAttributes, {}, def.disableShadow, def.disableInternals,
                   def.formAssociated, es);
  if (es.hadException()) return js::throwException(ctx, es);
  def.constructor->setDefinition(registry->get(name));
  registry->upgrade(*document);
  return JS_UNDEFINED;
}

// TestGlobal.makeElement(localName, connected = true): Document::createElement (HTML "create an element"),
// appended under the document element when `connected`, for the upgrade tests.
JSValue TestGlobal_makeElement(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  js::Realm& realm = support::currentRealm(ctx);
  dom::Document* document = realm.document();
  if (!document) return JS_ThrowTypeError(ctx, "no document");
  AtomicString localName = js::toAtomicString(ctx, support::arg(argc, argv, 0), es);
  bool connected = support::missing(argc, argv, 1) ? true : js::toBoolean(ctx, argv[1], es);
  if (es.hadException()) return js::throwException(ctx, es);
  RefPtr<dom::Element> element = document->createElement(localName, es);
  if (es.hadException()) return js::throwException(ctx, es);
  if (connected) {
    if (!document->documentElement()) {
      RefPtr<dom::Element> root = document->createElement(AtomicString("html"), es);
      document->appendChild(root, es);
    }
    dom::CEReactionsScope reactions;
    document->documentElement()->appendChild(element, es);
    if (es.hadException()) return js::throwException(ctx, es);
  }
  return js::toJS(realm, element.get());
}

// TestThing.customOp(x).
JSValue TestThing_customOp(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  ExceptionState es;
  auto* self = support::thisAs<gentest::TestThing>(ctx, thisVal, &kTestThingWrapperTypeInfo, es);
  if (!self) return js::throwException(ctx, es);
  int32_t x = js::toLong(ctx, support::arg(argc, argv, 0), js::IntegerConversion::Normal, es);
  if (es.hadException()) return js::throwException(ctx, es);
  return js::newString(ctx, String("custom:") + self->name() + String(":") + String::number(x));
}

}  // namespace web::bindings::custom
