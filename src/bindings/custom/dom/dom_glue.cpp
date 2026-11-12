#include "bindings/custom/dom/dom_glue.h"

#include <algorithm>
#include <cstring>

#include "js/callback.h"
#include "js/exceptions.h"
#include "js/quickjs_interop.h"

namespace web::bindings::domglue {

namespace {
// A plain EventTarget (`new EventTarget()`): the base class is abstract only by its protected constructor.
class PlainEventTarget final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO_AS(EventTarget);
};

// The value of an optional `any` argument as a slot: an empty slot reads back as the default (DOM section 3.1).
JSValueSlot slotOf(const std::optional<js::ScriptValue>& v) { return v ? v->slot() : JSValueSlot(); }
js::ScriptValue valueOf(const JSValueSlot& slot, bool emptyIsNull) {
  if (!slot.isEmpty()) return js::ScriptValue(slot);
  return emptyIsNull ? js::ScriptValue::null() : js::ScriptValue::undefined();
}
const char kSelectionKey = 0;
}  // namespace

RefPtr<InputDeviceCapabilities> InputDeviceCapabilities::create(const Init& init) {
  return adoptRef(new InputDeviceCapabilities(init));
}
RefPtr<InputDeviceCapabilities> sourceCapabilities(const dom::UIEvent&) { return nullptr; }

// --- events -----------------------------------------------------------------------------------------------------------

// DOM section 2.2: the constructor makes an untrusted event ("isTrusted" is false until the engine dispatches it).
RefPtr<dom::Event> createEvent(const AtomicString& type, const dom::EventInit& init) {
  RefPtr<dom::Event> event = makeRef<dom::Event>(type, init);
  event->setTrusted(false);
  return event;
}

RefPtr<dom::CustomEvent> createCustomEvent(const AtomicString& type, const CustomEventInit& init) {
  RefPtr<dom::CustomEvent> event = makeRef<dom::CustomEvent>(type, init);
  event->setDetail(init.detail.slot());
  event->setTrusted(false);
  return event;
}

js::ScriptValue customEventDetail(const dom::CustomEvent& event) { return valueOf(event.detail(), true); }

void initCustomEvent(dom::CustomEvent& event, const AtomicString& type, bool bubbles, bool cancelable,
                     const js::ScriptValue& detail) {
  event.initCustomEvent(type, bubbles, cancelable, detail.slot());
}

RefPtr<dom::EventTarget> createEventTarget() { return makeRef<PlainEventTarget>(); }

namespace {
// DOM section 3.2 "signal abort" step 2: without a reason the signal's reason is a new DOMException (AbortError, or
// TimeoutError for AbortSignal.timeout()). dom keeps an empty slot plus defaultReasonCode(); the bindings create the
// object when the value is first needed.
JSValueSlot defaultReason(DOMExceptionCode code) {
  JSContext* ctx = js::BindingCallScope::currentContext();
  if (!ctx) return JSValueSlot();
  const char* message = code == DOMExceptionCode::TimeoutError ? "signal timed out" : "signal is aborted without reason";
  return js::adopt(ctx, js::createDOMException(ctx, code, message)).slot();
}
JSValueSlot reasonOrDefault(const std::optional<js::ScriptValue>& reason) {
  if (reason && !reason->slot().isEmpty() && !reason->isUndefined()) return reason->slot();
  return defaultReason(DOMExceptionCode::AbortError);
}
}  // namespace

void abortController(dom::AbortController& controller, const std::optional<js::ScriptValue>& reason) {
  controller.abort(reasonOrDefault(reason));
}

RefPtr<dom::AbortSignal> abortSignalAbort(dom::ExecutionContext& context, const std::optional<js::ScriptValue>& reason) {
  return dom::AbortSignal::abort(context, reasonOrDefault(reason));
}

js::ScriptValue abortSignalReason(const dom::AbortSignal& signal) {
  if (!signal.aborted()) return js::ScriptValue::undefined();
  if (signal.reason().isEmpty()) {
    // A timeout signal (or a dependent of one): create the DOMException once and store it in the signal.
    const_cast<JSValueSlot&>(signal.reason()) = defaultReason(signal.defaultReasonCode());
  }
  return valueOf(signal.reason(), false);
}

// DOM section 3.2 throwIfAborted(): throws the signal's reason itself (any JS value), not a wrapper of it.
void abortSignalThrowIfAborted(const dom::AbortSignal& signal, ExceptionState& es) {
  if (!signal.aborted()) return;
  JSContext* ctx = js::BindingCallScope::currentContext();
  js::ScriptValue reason = abortSignalReason(signal);
  if (!ctx) return;
  JS_Throw(ctx, JS_DupValue(ctx, js::raw(reason)));
  es.rethrowJSException();
}

js::ScriptValue errorEventError(const dom::ErrorEvent& event) { return valueOf(event.error(), false); }
js::ScriptValue popStateEventState(const dom::PopStateEvent& event) { return valueOf(event.state(), true); }
js::ScriptValue rejectionPromise(const dom::PromiseRejectionEvent& event) { return valueOf(event.promise(), false); }
js::ScriptValue rejectionReason(const dom::PromiseRejectionEvent& event) { return valueOf(event.reason(), false); }

RefPtr<dom::Touch> createTouch(const TouchInit& init) { return dom::Touch::create(init); }
float touchAltitudeAngle(const dom::Touch&) { return 0; }
float touchAzimuthAngle(const dom::Touch&) { return 0; }
TouchType touchType(const dom::Touch&) { return TouchType::Direct; }

// --- documents, elements, nodes -----------------------------------------------------------------------------------

// DOM section 4.5 `new Document()`: an XML document with the current global's URL and origin.
RefPtr<dom::Document> createDocument(dom::ExecutionContext& context) {
  dom::Document::Init init;
  init.url = context.url();
  init.type = dom::DocumentType_::XML;
  init.contentType = "application/xml";
  init.inertScripting = true;
  RefPtr<dom::Document> document = dom::Document::create(init);
  document->setOrigin(context.origin());
  return document;
}

const char kImplementationKey = 0;
RefPtr<DOMImplementationHandle> DOMImplementationHandle::forDocument(dom::Document& document) {
  if (RefCountedBase* existing = document.supplement(&kImplementationKey))
    return static_cast<DOMImplementationHandle*>(existing);
  RefPtr<DOMImplementationHandle> handle = adoptRef(new DOMImplementationHandle(document));
  document.setSupplement(&kImplementationKey, handle);
  return handle;
}
RefPtr<DOMImplementationHandle> documentImplementation(dom::Document& document) {
  return DOMImplementationHandle::forDocument(document);
}

// DOM section 4.5.1 createHTMLDocument(title): `title` is optional, and an absent one creates no <title>.
RefPtr<dom::Document> DOMImplementationHandle::createHTMLDocument(const std::optional<String>& title) const {
  return implementation().createHTMLDocument(title ? *title : String());
}

// `(DOMString or ElementCreationOptions)`: a string is the legacy `is` value (DOM section 4.5.1 createElement).
namespace {
AtomicString isValueOf(const std::optional<std::variant<String, ElementCreationOptions>>& options) {
  if (!options) return AtomicString::null();
  if (const String* s = std::get_if<String>(&*options)) return AtomicString(*s);
  const auto& o = std::get<ElementCreationOptions>(*options);
  return o.is ? AtomicString(*o.is) : AtomicString::null();
}
}  // namespace

RefPtr<dom::Element> createElement(dom::Document& document, const AtomicString& localName,
                                   const std::optional<std::variant<String, ElementCreationOptions>>& options,
                                   ExceptionState& es) {
  AtomicString is = isValueOf(options);
  return is.isNull() ? document.createElement(localName, es) : document.createElement(localName, is, es);
}

RefPtr<dom::Element> createElementNS(dom::Document& document, const AtomicString& namespaceURI,
                                     const AtomicString& qualifiedName,
                                     const std::optional<std::variant<String, ElementCreationOptions>>& options,
                                     ExceptionState& es) {
  AtomicString is = isValueOf(options);
  return is.isNull() ? document.createElementNS(namespaceURI, qualifiedName, es)
                     : document.createElementNS(namespaceURI, qualifiedName, is, es);
}

// DOM section 4.5.1 importNode(node, options): `true` / `{selfOnly: false}` clone the subtree.
RefPtr<dom::Node> importNode(dom::Document& document, dom::Node& node,
                             const std::optional<std::variant<bool, ImportNodeOptions>>& options, ExceptionState& es) {
  bool deep = false;
  if (options) deep = std::holds_alternative<bool>(*options) ? std::get<bool>(*options)
                                                             : !std::get<ImportNodeOptions>(*options).selfOnly;
  return document.importNode(node, deep, es);
}

// Selection API: one Selection per document, the one the editor uses (Document::getSelection). A document without a
// browsing context has none there; it gets its own, created on first use and kept as a document supplement.
dom::Selection* getSelection(dom::Document& document) {
  if (RefPtr<dom::Selection> selection = document.getSelection()) return selection.get();
  if (RefCountedBase* existing = document.supplement(&kSelectionKey)) return static_cast<dom::Selection*>(existing);
  RefPtr<dom::Selection> selection = makeRef<dom::Selection>(document);
  document.setSupplement(&kSelectionKey, selection);
  return selection.get();
}

dom::CustomElementRegistry* documentRegistry(dom::Document& document) { return document.customElementRegistry(); }
dom::CustomElementRegistry* elementRegistry(dom::Element& element) { return element.document().customElementRegistry(); }
dom::CustomElementRegistry* shadowRootRegistry(dom::ShadowRoot& root) { return root.document().customElementRegistry(); }
RefPtr<dom::CustomElementRegistry> createCustomElementRegistry() { return makeRef<dom::CustomElementRegistry>(); }

RefPtr<dom::DocumentFragment> createDocumentFragment(dom::ExecutionContext& context) {
  return dom::DocumentFragment::create(*context.responsibleDocument());
}
// ProcessingInstruction constructor (DOM draft): the same checks as document.createProcessingInstruction() in the
// current global's document.
RefPtr<dom::ProcessingInstruction> createProcessingInstruction(dom::ExecutionContext& context, const String& target,
                                                               const String& data, ExceptionState& es) {
  return context.responsibleDocument()->createProcessingInstruction(target, data, es);
}
RefPtr<dom::Text> createText(dom::ExecutionContext& context, const String& data) {
  return dom::Text::create(*context.responsibleDocument(), data);
}
RefPtr<dom::Comment> createComment(dom::ExecutionContext& context, const String& data) {
  return dom::Comment::create(*context.responsibleDocument(), data);
}

// DOM section 7.1 DOMTokenList.replace(token, newToken): after the SyntaxError and InvalidCharacterError checks the first
// instance of either token is replaced by newToken in the ordered set (ordered set "replace", DOM section 2.1 / Infra
// 5.1.3) and every other instance is dropped. dom::DOMTokenList::replace keeps the later instance instead.
bool tokenListReplace(dom::DOMTokenList& list, const String& token, const String& newToken, ExceptionState& es) {
  if (token.isEmpty() || newToken.isEmpty()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The token provided must not be empty.");
    return false;
  }
  for (const String* t : {&token, &newToken}) {
    for (size_t i = 0; i < t->length(); ++i) {
      char16_t c = (*t)[i];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r') {
        es.throwDOMException(DOMExceptionCode::InvalidCharacterError,
                             String("The token provided ('") + *t + "') contains HTML space characters, which are not valid in tokens.");
        return false;
      }
    }
  }
  std::vector<String> tokens = list.tokens();
  if (std::find(tokens.begin(), tokens.end(), token) == tokens.end()) return false;
  String joined;
  bool placed = false, first = true;
  for (const String& t : tokens) {
    if (t == token || t == newToken) {
      if (placed) continue;
      placed = true;
    }
    if (!first) joined = joined + " ";
    joined = joined + ((t == token || t == newToken) ? newToken : t);
    first = false;
  }
  list.setValue(joined);
  return true;
}

// DOM section 4.2.8 ChildNode.replaceWith(...nodes): with no arguments "converting nodes into a node" yields an empty
// DocumentFragment and the node is replaced by it, i.e. removed (dom::Node::replaceWith returns early for that case).
void replaceWith(dom::Node& self, std::vector<dom::NodeOrString> nodes, ExceptionState& es) {
  if (!nodes.empty()) {
    self.replaceWith(std::move(nodes), es);
    return;
  }
  if (RefPtr<dom::ContainerNode> parent = self.parentNode()) parent->removeChild(self, es);
}

// DOM section 4.2.8 NonDocumentTypeChildNode on CharacterData: the nearest Element sibling.
dom::Element* previousElementSibling(const dom::Node& node) {
  for (dom::Node* n = node.previousSibling(); n; n = n->previousSibling())
    if (n->isElementNode()) return static_cast<dom::Element*>(n);
  return nullptr;
}
dom::Element* nextElementSibling(const dom::Node& node) {
  for (dom::Node* n = node.nextSibling(); n; n = n->nextSibling())
    if (n->isElementNode()) return static_cast<dom::Element*>(n);
  return nullptr;
}

// DOM section 4.9 hasAttributeNS(): presence of an attribute with that namespace and local name.
bool hasAttributeNS(const dom::Element& element, const AtomicString& namespaceURI, const AtomicString& localName) {
  AtomicString ns = namespaceURI.isEmpty() ? AtomicString::null() : namespaceURI;
  for (const dom::Attribute& a : element.attributes()) {
    const AtomicString& ans = a.name.namespaceURI();
    if (a.name.localName() == localName && (ans.isEmpty() ? AtomicString::null() : ans) == ns) return true;
  }
  return false;
}

// --- ranges, selection, observers -----------------------------------------------------------------------------------

RefPtr<dom::StaticRange> createStaticRange(const StaticRangeInit& init, ExceptionState& es) {
  return dom::StaticRange::create({init.startContainer, init.startOffset}, {init.endContainer, init.endOffset}, es);
}
RefPtr<dom::Range> createRange(dom::ExecutionContext& context) { return dom::Range::create(*context.responsibleDocument()); }

// DOM section 5.5 compareBoundaryPoints(): a `how` outside 0..3 is a NotSupportedError.
short compareBoundaryPoints(const dom::Range& self, uint16_t how, const dom::Range& source, ExceptionState& es) {
  if (how > dom::Range::kEndToStart) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The comparison method provided must be one of 'START_TO_START', 'START_TO_END', 'END_TO_END', or 'END_TO_START'.");
    return 0;
  }
  return self.compareBoundaryPointsWith(static_cast<dom::Range::CompareHow>(how), source, es);
}

std::vector<RefPtr<dom::StaticRange>> getComposedRanges(const dom::Selection& selection,
                                                         const GetComposedRangesOptions& options) {
  std::vector<dom::ShadowRoot*> roots;
  for (const auto& r : options.shadowRoots) roots.push_back(r.get());
  return selection.getComposedRanges(roots);
}

void selectionModify(dom::Selection& selection, const std::optional<String>& alter, const std::optional<String>& direction,
                     const std::optional<String>& granularity) {
  selection.modify(alter ? *alter : String("undefined"), direction ? *direction : String("undefined"),
                   granularity ? *granularity : String("undefined"));
}

namespace {
// DOM section 4.3.3 "notify mutation observers" step 5.4: the callback runs with "callback this value" set to the
// observer. The generated callback invoker of a callback function uses an undefined `this`, so a JS-backed callback is
// re-invoked here with the observer as `this`.
class ObserverThisCallback final : public dom::MutationCallback {
 public:
  explicit ObserverThisCallback(RefPtr<dom::MutationCallback> inner)
      : inner_(std::move(inner)), base_(dynamic_cast<js::CallbackBase*>(inner_.get())) {}
  void call(const std::vector<RefPtr<dom::MutationRecord>>& records, dom::MutationObserver& observer) override {
    js::Realm* realm = base_ ? base_->callbackRealm() : nullptr;
    if (!base_) {
      inner_->call(records, observer);
      return;
    }
    if (!realm) return;
    JSContext* ctx = js::context(*realm);
    JSValue argv[2] = {
        support::sequenceToJS(ctx, records, [&](const auto& e) -> JSValue { return support::wrappableToJS(*realm, e); }, false),
        support::wrappableToJS(*realm, observer)};
    ExceptionState es;
    JS_FreeValue(ctx, base_->invoke(argv[1], 2, argv, nullptr, es, js::CallbackBase::OnException::Report));
    JS_FreeValue(ctx, argv[0]);
    JS_FreeValue(ctx, argv[1]);
  }
  void traceJS(JSTracer& tracer) const override { inner_->traceJS(tracer); }

 private:
  RefPtr<dom::MutationCallback> inner_;
  js::CallbackBase* base_;
};
}  // namespace

RefPtr<dom::MutationObserver> createMutationObserver(RefPtr<dom::MutationCallback> callback) {
  return makeRef<dom::MutationObserver>(makeRef<ObserverThisCallback>(std::move(callback)));
}

RefPtr<dom::Node> recordTarget(const dom::MutationRecord& r) { return r.target; }
RefPtr<dom::NodeList> recordAddedNodes(const dom::MutationRecord& r) { return dom::StaticNodeList::create(r.addedNodes); }
RefPtr<dom::NodeList> recordRemovedNodes(const dom::MutationRecord& r) { return dom::StaticNodeList::create(r.removedNodes); }
RefPtr<dom::Node> recordPreviousSibling(const dom::MutationRecord& r) { return r.previousSibling; }
RefPtr<dom::Node> recordNextSibling(const dom::MutationRecord& r) { return r.nextSibling; }
AtomicString recordAttributeName(const dom::MutationRecord& r) { return r.attributeName; }
AtomicString recordAttributeNamespace(const dom::MutationRecord& r) { return r.attributeNamespace; }
String recordOldValue(const dom::MutationRecord& r) { return r.oldValue; }

// --- geometry: typed arrays are passed as bytes --------------------------------------------------------------------

namespace {
template <class F>
std::vector<F> reinterpret(const Bytes& bytes) {
  std::vector<F> out(bytes.size() / sizeof(F));
  if (!out.empty()) std::memcpy(out.data(), bytes.data(), out.size() * sizeof(F));
  return out;
}
template <class F>
Bytes toBytes(const std::vector<F>& v) {
  Bytes out(v.size() * sizeof(F));
  if (!v.empty()) std::memcpy(out.data(), v.data(), out.size());
  return out;
}
}  // namespace

std::vector<float> floatsOf(const Bytes& bytes) { return reinterpret<float>(bytes); }
std::vector<double> doublesOf(const Bytes& bytes) { return reinterpret<double>(bytes); }
Bytes matrixToFloat32Array(const dom::DOMMatrixReadOnly& m) { return toBytes(m.toFloat32Array()); }
Bytes matrixToFloat64Array(const dom::DOMMatrixReadOnly& m) { return toBytes(m.toFloat64Array()); }

// DOMQuad serialization: p1..p4, four doubles each.
bool serializeQuad(ScriptWrappable& object, js::SerializedWriter& writer, ExceptionState& es) {
  const auto& q = static_cast<const dom::DOMQuad&>(object);
  for (const dom::DOMPoint* p : {&q.p1(), &q.p2(), &q.p3(), &q.p4()})
    if (!serializePoint<dom::DOMPoint>(*const_cast<dom::DOMPoint*>(p), writer, es)) return false;
  return true;
}
RefPtr<RefCountedBase> deserializeQuad(js::Realm&, js::SerializedReader& reader, ExceptionState&) {
  dom::DOMPointInit pts[4];
  for (dom::DOMPointInit& p : pts)
    if (!reader.readDouble(p.x) || !reader.readDouble(p.y) || !reader.readDouble(p.z) || !reader.readDouble(p.w)) return nullptr;
  return dom::DOMQuad::create(pts[0], pts[1], pts[2], pts[3]);
}

}  // namespace web::bindings::domglue
