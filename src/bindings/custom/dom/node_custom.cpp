// Hand-written members of the DOM interfaces: Element.setAttribute* (the Trusted Types union is a plain DOMString
// here: dom has no TrustedType objects), assignedSlot (HTMLSlotElement is claimed by html), createDocument (the
// XMLDocument result is a Document wrapper), XPath's createNSResolver, and the markup members of html-serializer's
// manifest (innerHTML & co., whose `(TrustedHTML or DOMString)` unions collapse to DOMString for the same reason).
#include "bindings/custom/dom/dom_glue.h"
#include "generated/bindings/wrapper_types.h"
#include "html/serializer.h"
#include "js/exceptions.h"

namespace web::bindings::custom {

namespace {

template <class T>
T* self(JSContext* ctx, JSValueConst thisVal, const js::WrapperTypeInfo* info, ExceptionState& es) {
  return support::thisAs<T>(ctx, thisVal, info, es);
}

JSValue fail(JSContext* ctx, ExceptionState& es, const char* prefix) {
  support::prefixException(es, prefix);
  return js::throwException(ctx, es);
}

JSValue nodeOrNull(JSContext* ctx, JSValueConst thisVal, dom::Node* node) {
  return node ? js::toJS(support::relevantRealm(ctx, thisVal), node) : JS_NULL;
}

// (TrustedHTML or [LegacyNullToEmptyString] DOMString) / (TrustedHTML or DOMString).
String markupArg(JSContext* ctx, JSValueConst v, bool nullToEmpty, ExceptionState& es) {
  return js::toDOMString(ctx, v, es, nullToEmpty ? js::NullHandling::LegacyNullToEmptyString : js::NullHandling::Default);
}

}  // namespace

// DOM section 4.9 setAttribute(qualifiedName, value) / setAttributeNS(namespace, qualifiedName, value).
JSValue Element_setAttribute(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'setAttribute' on 'Element': ";
  auto* e = self<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  if (argc < 2) return support::throwNotEnoughArguments(ctx, prefix, 2, argc);
  AtomicString name = js::toAtomicString(ctx, argv[0], es);
  String value = es.hadException() ? String() : js::toDOMString(ctx, argv[1], es);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    e->setAttribute(name, AtomicString(value), es);
  }
  return es.hadException() ? fail(ctx, es, prefix) : JS_UNDEFINED;
}

JSValue Element_setAttributeNS(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'setAttributeNS' on 'Element': ";
  auto* e = self<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  if (argc < 3) return support::throwNotEnoughArguments(ctx, prefix, 3, argc);
  AtomicString ns = JS_IsNull(argv[0]) ? AtomicString() : js::toAtomicString(ctx, argv[0], es);
  AtomicString name = es.hadException() ? AtomicString() : js::toAtomicString(ctx, argv[1], es);
  String value = es.hadException() ? String() : js::toDOMString(ctx, argv[2], es);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    e->setAttributeNS(ns, name, AtomicString(value), es);
  }
  return es.hadException() ? fail(ctx, es, prefix) : JS_UNDEFINED;
}

// DOM section 4.2.9 Slottable.assignedSlot: the slot is an HTMLSlotElement, an interface html claims.
JSValue Element_get_assignedSlot(JSContext* ctx, JSValueConst thisVal) {
  ExceptionState es;
  auto* n = self<dom::Node>(ctx, thisVal, &kNodeWrapperTypeInfo, es);
  return n ? nodeOrNull(ctx, thisVal, n->assignedSlot()) : js::throwException(ctx, es);
}
JSValue Text_get_assignedSlot(JSContext* ctx, JSValueConst thisVal) { return Element_get_assignedSlot(ctx, thisVal); }

// DOM section 4.5.1 createDocument(): the XMLDocument interface has no C++ class of its own, so the result is a
// Document wrapper (Chrome: XMLDocument). Deliberate deviation.
JSValue DOMImplementation_createDocument(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'createDocument' on 'DOMImplementation': ";
  auto* impl = self<domglue::DOMImplementationHandle>(ctx, thisVal, &kDOMImplementationWrapperTypeInfo, es);
  if (!impl) return js::throwException(ctx, es);
  if (argc < 2) return support::throwNotEnoughArguments(ctx, prefix, 2, argc);
  AtomicString ns = JS_IsNull(argv[0]) ? AtomicString() : js::toAtomicString(ctx, argv[0], es);
  String qualifiedName = es.hadException() ? String() : js::toDOMString(ctx, argv[1], es, js::NullHandling::LegacyNullToEmptyString);
  dom::DocumentType* doctype = nullptr;
  if (!es.hadException() && !support::missing(argc, argv, 2) && !JS_IsNull(argv[2])) {
    doctype = static_cast<dom::DocumentType*>(support::unwrapInterface(ctx, argv[2], &kDocumentTypeWrapperTypeInfo));
    if (!doctype) es.throwTypeError("Parameter 3 is not of type 'DocumentType'.");
  }
  RefPtr<dom::Document> document;
  if (!es.hadException()) document = impl->implementation().createDocument(ns, qualifiedName, doctype, es);
  if (es.hadException()) return fail(ctx, es, prefix);
  return js::toJS(support::relevantRealm(ctx, thisVal), document.get());
}

// DOM section 8.1 createNSResolver(node): the node itself is the resolver (its lookupNamespaceURI() is used).
static JSValue createNSResolver(JSContext* ctx, int argc, JSValueConst* argv) {
  const char* prefix = "Failed to execute 'createNSResolver' on 'XPathEvaluator': ";
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  if (!support::unwrapInterface(ctx, argv[0], &kNodeWrapperTypeInfo))
    return JS_ThrowTypeError(ctx, "%sparameter 1 is not of type 'Node'.", prefix);
  return JS_DupValue(ctx, argv[0]);
}
JSValue XPathEvaluator_createNSResolver(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  return createNSResolver(ctx, argc, argv);
}
JSValue Document_createNSResolver(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  return createNSResolver(ctx, argc, argv);
}

// --- DOM Parsing and Serialization (html-serializer's functions) ------------------------------------------------

JSValue Element_get_innerHTML(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* e = self<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  String markup = html::innerHTML(*e, es);
  return es.hadException() ? fail(ctx, es, "Failed to read the 'innerHTML' property from 'Element': ")
                           : js::newString(ctx, markup);
}
JSValue Element_set_innerHTML(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* e = self<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  String markup = markupArg(ctx, value, true, es);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    html::setInnerHTML(*e, markup, es);
  }
  return es.hadException() ? fail(ctx, es, "Failed to set the 'innerHTML' property on 'Element': ") : JS_UNDEFINED;
}
JSValue Element_get_outerHTML(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* e = self<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  String markup = html::outerHTML(*e, es);
  return es.hadException() ? fail(ctx, es, "Failed to read the 'outerHTML' property from 'Element': ")
                           : js::newString(ctx, markup);
}
JSValue Element_set_outerHTML(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* e = self<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  String markup = markupArg(ctx, value, true, es);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    html::setOuterHTML(*e, markup, es);
  }
  return es.hadException() ? fail(ctx, es, "Failed to set the 'outerHTML' property on 'Element': ") : JS_UNDEFINED;
}
JSValue Element_insertAdjacentHTML(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'insertAdjacentHTML' on 'Element': ";
  auto* e = self<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  if (argc < 2) return support::throwNotEnoughArguments(ctx, prefix, 2, argc);
  String position = js::toDOMString(ctx, argv[0], es);
  String markup = es.hadException() ? String() : markupArg(ctx, argv[1], false, es);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    html::insertAdjacentHTML(*e, position, markup, es);
  }
  return es.hadException() ? fail(ctx, es, prefix) : JS_UNDEFINED;
}
// setHTMLUnsafe(html, options): the Sanitizer options are not supported (no sanitizer), so only the markup is used.
JSValue Element_setHTMLUnsafe(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'setHTMLUnsafe' on 'Element': ";
  auto* e = self<dom::Element>(ctx, thisVal, &kElementWrapperTypeInfo, es);
  if (!e) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  String markup = markupArg(ctx, argv[0], false, es);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    html::setHTMLUnsafe(*e, markup);
  }
  return es.hadException() ? fail(ctx, es, prefix) : JS_UNDEFINED;
}
JSValue ShadowRoot_get_innerHTML(JSContext* ctx, JSValueConst thisVal) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* r = self<dom::ShadowRoot>(ctx, thisVal, &kShadowRootWrapperTypeInfo, es);
  if (!r) return js::throwException(ctx, es);
  String markup = html::shadowRootInnerHTML(*r, es);
  return es.hadException() ? fail(ctx, es, "Failed to read the 'innerHTML' property from 'ShadowRoot': ")
                           : js::newString(ctx, markup);
}
JSValue ShadowRoot_set_innerHTML(JSContext* ctx, JSValueConst thisVal, JSValueConst value) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  auto* r = self<dom::ShadowRoot>(ctx, thisVal, &kShadowRootWrapperTypeInfo, es);
  if (!r) return js::throwException(ctx, es);
  String markup = markupArg(ctx, value, true, es);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    html::setShadowRootInnerHTML(*r, markup, es);
  }
  return es.hadException() ? fail(ctx, es, "Failed to set the 'innerHTML' property on 'ShadowRoot': ") : JS_UNDEFINED;
}
JSValue ShadowRoot_setHTMLUnsafe(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'setHTMLUnsafe' on 'ShadowRoot': ";
  auto* r = self<dom::ShadowRoot>(ctx, thisVal, &kShadowRootWrapperTypeInfo, es);
  if (!r) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  String markup = markupArg(ctx, argv[0], false, es);
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    html::setHTMLUnsafe(*r, markup);
  }
  return es.hadException() ? fail(ctx, es, prefix) : JS_UNDEFINED;
}
// Document.parseHTMLUnsafe(html, options) (static).
JSValue Document_parseHTMLUnsafe(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'parseHTMLUnsafe' on 'Document': ";
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  String markup = markupArg(ctx, argv[0], false, es);
  if (es.hadException()) return fail(ctx, es, prefix);
  RefPtr<dom::Document> document = html::parseHTMLUnsafe(support::executionContext(ctx), markup);
  return js::toJS(support::currentRealm(ctx), document.get());
}
JSValue Range_createContextualFragment(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  const char* prefix = "Failed to execute 'createContextualFragment' on 'Range': ";
  auto* r = self<dom::Range>(ctx, thisVal, &kRangeWrapperTypeInfo, es);
  if (!r) return js::throwException(ctx, es);
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  String markup = markupArg(ctx, argv[0], false, es);
  RefPtr<dom::DocumentFragment> fragment;
  if (!es.hadException()) {
    js::CEReactionsScope reactions;
    fragment = html::createContextualFragment(*r, markup, es);
  }
  if (es.hadException()) return fail(ctx, es, prefix);
  return js::toJS(support::relevantRealm(ctx, thisVal), fragment.get());
}

}  // namespace web::bindings::custom

// --- DOM section 8 XPath: XPathNSResolver is a callback interface whose nullable-prefix signature does not match the
// dom class, so the resolver argument is converted by hand -----------------------------------------------------------

namespace web::bindings::custom {
namespace {

// A JS-backed XPathNSResolver (a function, or an object with a lookupNamespaceURI method), WebIDL section 3.12.
class JSNSResolver final : public dom::XPathNSResolver, public js::CallbackBase {
 public:
  JSNSResolver(js::Realm& realm, JSContext* ctx, JSValueConst callable)
      : js::CallbackBase(realm, ctx, callable, !JS_IsFunction(ctx, callable)) {}
  String lookupNamespaceURI(const String& prefix, ExceptionState& es) override {
    js::Realm* realm = callbackRealm();
    if (!realm) return String();
    JSContext* ctx = js::context(*realm);
    JSValue arg = prefix.isNull() ? JS_NULL : js::newString(ctx, prefix);
    JSValue result = invoke(JS_UNDEFINED, 1, &arg, "lookupNamespaceURI", es, OnException::Rethrow);
    JS_FreeValue(ctx, arg);
    if (JS_IsException(result)) return String();
    String out;
    if (!JS_IsNull(result) && !JS_IsUndefined(result)) out = js::toDOMString(ctx, result, es);
    JS_FreeValue(ctx, result);
    return out;
  }
  void traceJS(JSTracer& tracer) const { traceCallback(tracer); }
};

RefPtr<dom::XPathNSResolver> resolverArg(JSContext* ctx, int argc, JSValueConst* argv, int i, ExceptionState& es) {
  if (support::missing(argc, argv, i) || JS_IsNull(argv[i])) return nullptr;
  if (!support::checkCallbackInterface(ctx, argv[i], es)) return nullptr;
  return adoptRef(new JSNSResolver(support::currentRealm(ctx), ctx, argv[i]));
}

JSValue xpathResult(JSContext* ctx, JSValueConst thisVal, RefPtr<dom::XPathResult> result) {
  return result ? js::toJS(support::relevantRealm(ctx, thisVal), result.get()) : JS_NULL;
}

JSValue createExpression(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, const char* prefix) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  if (argc < 1) return support::throwNotEnoughArguments(ctx, prefix, 1, argc);
  String expression = js::toDOMString(ctx, argv[0], es);
  RefPtr<dom::XPathNSResolver> resolver = es.hadException() ? nullptr : resolverArg(ctx, argc, argv, 1, es);
  RefPtr<dom::XPathExpression> compiled;
  if (!es.hadException()) compiled = dom::XPathEvaluator::createExpression(expression, resolver.get(), es);
  if (es.hadException()) return es.kind() == ExceptionState::Kind::JSException ? JS_EXCEPTION : (support::prefixException(es, prefix), js::throwException(ctx, es));
  return js::toJS(support::relevantRealm(ctx, thisVal), compiled.get());
}

JSValue evaluate(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv, const char* prefix) {
  js::BindingCallScope scope(ctx);
  ExceptionState es;
  if (argc < 2) return support::throwNotEnoughArguments(ctx, prefix, 2, argc);
  String expression = js::toDOMString(ctx, argv[0], es);
  auto* context = es.hadException() ? nullptr : static_cast<dom::Node*>(support::unwrapInterface(ctx, argv[1], &kNodeWrapperTypeInfo));
  if (!es.hadException() && !context) es.throwTypeError("parameter 2 is not of type 'Node'.");
  RefPtr<dom::XPathNSResolver> resolver = es.hadException() ? nullptr : resolverArg(ctx, argc, argv, 2, es);
  uint16_t type = es.hadException() || support::missing(argc, argv, 3) ? 0 : js::toUnsignedShort(ctx, argv[3], js::IntegerConversion::Normal, es);
  dom::XPathResult* reuse = nullptr;
  if (!es.hadException() && !support::missing(argc, argv, 4) && !JS_IsNull(argv[4])) {
    reuse = static_cast<dom::XPathResult*>(support::unwrapInterface(ctx, argv[4], &kXPathResultWrapperTypeInfo));
    if (!reuse) es.throwTypeError("parameter 5 is not of type 'XPathResult'.");
  }
  RefPtr<dom::XPathResult> result;
  if (!es.hadException()) result = dom::XPathEvaluator::evaluate(expression, *context, resolver.get(), type, reuse, es);
  if (es.hadException()) return es.kind() == ExceptionState::Kind::JSException ? JS_EXCEPTION : (support::prefixException(es, prefix), js::throwException(ctx, es));
  return xpathResult(ctx, thisVal, result);
}

}  // namespace

JSValue Document_createExpression(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return createExpression(ctx, thisVal, argc, argv, "Failed to execute 'createExpression' on 'Document': ");
}
JSValue XPathEvaluator_createExpression(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return createExpression(ctx, thisVal, argc, argv, "Failed to execute 'createExpression' on 'XPathEvaluator': ");
}
JSValue Document_evaluate(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return evaluate(ctx, thisVal, argc, argv, "Failed to execute 'evaluate' on 'Document': ");
}
JSValue XPathEvaluator_evaluate(JSContext* ctx, JSValueConst thisVal, int argc, JSValueConst* argv) {
  return evaluate(ctx, thisVal, argc, argv, "Failed to execute 'evaluate' on 'XPathEvaluator': ");
}

}  // namespace web::bindings::custom
