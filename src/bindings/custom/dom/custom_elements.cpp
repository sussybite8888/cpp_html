// CustomElementRegistry.define / get / getName (HTML section 4.13.4), over js::JSCustomElementConstructor, the
// JS side of custom elements.
#include "bindings/custom/dom/dom_glue.h"
#include "generated/bindings/wrapper_types.h"
#include "js/custom_element.h"

namespace web::bindings::custom {

namespace {
JSValue fail(JSContext* ctx, ExceptionState& es, const char* prefix) {
  support::prefixException(es, prefix);
  return js::throwException(ctx, es);
}
}  // namespace

// HTML section 4.13.4 define(name, constructor, options): the early checks run before any JS property is read, as
// in the spec (a bad name never observes the constructor's prototype).
JSValue CustomElementRegistry_define(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'define' on 'CustomElementRegistry': ";
  auto* registry = support::thisAs<dom::CustomElementRegistry>(ctx, thisVal, &kCustomElementRegistryWrapperTypeInfo, es);
  if (!registry) return js::throwException(ctx, es);
  if (argc < 2) return support::throwNotEnoughArguments(ctx, prefix, 2, argc);
  AtomicString name = js::toAtomicString(ctx, argv[0], es);
  if (!es.hadException() && !JS_IsConstructor(ctx, argv[1])) es.throwTypeError("The provided callback is not a constructor.");
  dom::CustomElementRegistry::DefineOptions options;
  if (!es.hadException() && !support::missing(argc, argv, 2) && JS_IsObject(argv[2])) {  // ElementDefinitionOptions
    JSValue extends = JS_GetPropertyStr(ctx, argv[2], "extends");
    if (JS_IsException(extends)) {
      js::capturePendingException(ctx, es);
    } else {
      if (!JS_IsUndefined(extends)) options.extends = js::toAtomicString(ctx, extends, es);
      JS_FreeValue(ctx, extends);
    }
  }
  js::Realm& realm = support::currentRealm(ctx);
  if (!es.hadException()) {
    if (!dom::CustomElementRegistry::isValidCustomElementName(name))
      es.throwDOMException(DOMExceptionCode::SyntaxError, "\"" + name.string() + "\" is not a valid custom element name");
    else if (registry->get(name))
      es.throwDOMException(DOMExceptionCode::NotSupportedError, "the name \"" + name.string() + "\" has already been used with this registry");
    else if (RefPtr<js::JSCustomElementConstructor> probe = js::JSCustomElementConstructor::forLookup(realm, ctx, argv[1]);
             probe && registry->definitionForConstructor(*probe))
      es.throwDOMException(DOMExceptionCode::NotSupportedError, "this constructor has already been used with this registry");
  }
  if (es.hadException()) return fail(ctx, es, prefix);
  js::JSCustomElementConstructor::Definition def = js::JSCustomElementConstructor::create(realm, ctx, argv[1], es);
  if (es.hadException()) return es.kind() == ExceptionState::Kind::JSException ? JS_EXCEPTION : fail(ctx, es, prefix);
  dom::CEReactionsScope reactions;
  registry->define(name, def.constructor, def.observedAttributes, options, def.disableShadow, def.disableInternals,
                   def.formAssociated, es);
  if (es.hadException()) return fail(ctx, es, prefix);
  def.constructor->setDefinition(registry->get(name));
  if (dom::Document* document = realm.document()) registry->upgrade(*document);
  return JS_UNDEFINED;
}

JSValue CustomElementRegistry_get(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'get' on 'CustomElementRegistry': ";
  auto* registry = support::thisAs<dom::CustomElementRegistry>(ctx, thisVal, &kCustomElementRegistryWrapperTypeInfo, es);
  if (!registry) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  AtomicString name = js::toAtomicString(ctx, argv[0], es);
  if (es.hadException()) return fail(ctx, es, prefix);
  dom::CustomElementDefinition* def = registry->get(name);
  return def && def->constructor ? js::dupSlot(ctx, def->constructor->value()) : JS_UNDEFINED;
}

JSValue CustomElementRegistry_getName(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'getName' on 'CustomElementRegistry': ";
  auto* registry = support::thisAs<dom::CustomElementRegistry>(ctx, thisVal, &kCustomElementRegistryWrapperTypeInfo, es);
  if (!registry) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  if (!JS_IsConstructor(ctx, argv[0])) return JS_ThrowTypeError(ctx, "%sparameter 1 is not a constructor.", prefix);
  RefPtr<js::JSCustomElementConstructor> probe = js::JSCustomElementConstructor::forLookup(support::currentRealm(ctx), ctx, argv[0]);
  AtomicString name = probe ? registry->getName(*probe) : AtomicString();
  return name.isNull() ? JS_NULL : js::newString(ctx, name.string());
}

}  // namespace web::bindings::custom
