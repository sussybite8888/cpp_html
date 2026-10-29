// Glue between the DOM IDL and the dom C++ classes (docs/design/js.md section 6 conventions): free functions the
// dom manifests name as "impl" where a dom class does not have the member the IDL signature implies, the dictionary
// structs of IDL dictionaries that need more than the dom structs hold, and the support::assign overloads that let
// the generated dictionary conversions fill dom's `EventTarget*` / `JSValueSlot` fields. Hand-written bindings
// (custom::*) live next to it.
#pragma once

#include <optional>
#include <variant>
#include <vector>

#include "base/atomic_string.h"
#include "base/bytes.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "bindings/support/support.h"
#include "dom/abort_controller.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/events/more_events.h"
#include "dom/events/ui_events.h"
#include "dom/execution_context.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"
#include "dom/geometry/dom_quad.h"
#include "dom/geometry/dom_rect.h"
#include "dom/mutation_observer.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/traversal_api.h"
#include "dom/xpath/xpath_evaluator.h"
#include "js/structured_clone.h"
#include "js/value.h"

namespace web::bindings::domglue {

// InputDeviceCapabilities (Input Device Capabilities): UIEventInit.sourceCapabilities names it; dom's events keep no
// capabilities object, so the dictionary member is accepted and ignored and UIEvent.sourceCapabilities is null.
class InputDeviceCapabilities final : public RefCounted<InputDeviceCapabilities>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init {
    bool firesTouchEvents = false, pointerMovementScrolls = false;
  };
  static RefPtr<InputDeviceCapabilities> create(const Init& init);
  bool firesTouchEvents() const { return init_.firesTouchEvents; }
  bool pointerMovementScrolls() const { return init_.pointerMovementScrolls; }

 private:
  explicit InputDeviceCapabilities(const Init& init) : init_(init) {}
  Init init_;
};
RefPtr<InputDeviceCapabilities> sourceCapabilities(const dom::UIEvent& event);

// --- events and abort (DOM sections 2.2, 2.7, 3) -----------------------------------------------------------------
struct CustomEventInit : dom::EventInit {
  js::ScriptValue detail = js::ScriptValue::null();
};
RefPtr<dom::Event> createEvent(const AtomicString& type, const dom::EventInit& init);
RefPtr<dom::CustomEvent> createCustomEvent(const AtomicString& type, const CustomEventInit& init);
js::ScriptValue customEventDetail(const dom::CustomEvent& event);
void initCustomEvent(dom::CustomEvent& event, const AtomicString& type, bool bubbles, bool cancelable,
                     const js::ScriptValue& detail);
RefPtr<dom::EventTarget> createEventTarget();
void abortController(dom::AbortController& controller, const std::optional<js::ScriptValue>& reason);
RefPtr<dom::AbortSignal> abortSignalAbort(dom::ExecutionContext& context, const std::optional<js::ScriptValue>& reason);
js::ScriptValue abortSignalReason(const dom::AbortSignal& signal);
void abortSignalThrowIfAborted(const dom::AbortSignal& signal, ExceptionState& es);

// DOM section 2.2 / UI Events: events made by `new X(type, init)` are untrusted (isTrusted false until dispatched).
template <class E>
RefPtr<E> construct(const AtomicString& type, const typename E::Init& init) {
  RefPtr<E> event = E::create(type, init);
  event->setTrusted(false);
  return event;
}
// WheelEventInit.momentum (Pointer Events 3 draft): accepted, never reported (Chrome has no WheelEvent.momentum).
struct WheelInit : dom::WheelEvent::Init {
  bool momentum = false;
};
inline bool wheelMomentum(const dom::WheelEvent&) { return false; }
js::ScriptValue errorEventError(const dom::ErrorEvent& event);
js::ScriptValue popStateEventState(const dom::PopStateEvent& event);
js::ScriptValue rejectionPromise(const dom::PromiseRejectionEvent& event);
js::ScriptValue rejectionReason(const dom::PromiseRejectionEvent& event);

// Touch Events: TouchInit adds the Chrome-compatible altitudeAngle / azimuthAngle / touchType members, which dom's
// Touch does not keep (they read as 0 and "direct").
enum class TouchType : uint8_t { Direct, Stylus };
struct TouchInit : dom::Touch::Init {
  float altitudeAngle = 0, azimuthAngle = 0;
  TouchType touchType = TouchType::Direct;
};
RefPtr<dom::Touch> createTouch(const TouchInit& init);
float touchAltitudeAngle(const dom::Touch&);
float touchAzimuthAngle(const dom::Touch&);
TouchType touchType(const dom::Touch&);

// --- documents, elements, nodes ------------------------------------------------------------------------------------
struct ElementCreationOptions {
  RefPtr<dom::CustomElementRegistry> customElementRegistry;
  std::optional<String> is;
};
struct ImportNodeOptions {
  RefPtr<dom::CustomElementRegistry> customElementRegistry;
  bool selfOnly = false;
};
struct ShadowRootInit : dom::ShadowRootInit {
  RefPtr<dom::CustomElementRegistry> customElementRegistry;
};
RefPtr<dom::Document> createDocument(dom::ExecutionContext& context);
RefPtr<dom::Element> createElement(dom::Document& document, const AtomicString& localName,
                                   const std::optional<std::variant<String, ElementCreationOptions>>& options,
                                   ExceptionState& es);
RefPtr<dom::Element> createElementNS(dom::Document& document, const AtomicString& namespaceURI,
                                     const AtomicString& qualifiedName,
                                     const std::optional<std::variant<String, ElementCreationOptions>>& options,
                                     ExceptionState& es);
RefPtr<dom::Node> importNode(dom::Document& document, dom::Node& node,
                             const std::optional<std::variant<bool, ImportNodeOptions>>& options, ExceptionState& es);
dom::Selection* getSelection(dom::Document& document);
dom::CustomElementRegistry* documentRegistry(dom::Document& document);
dom::CustomElementRegistry* elementRegistry(dom::Element& element);
dom::CustomElementRegistry* shadowRootRegistry(dom::ShadowRoot& root);
RefPtr<dom::DocumentFragment> createDocumentFragment(dom::ExecutionContext& context);
RefPtr<dom::ProcessingInstruction> createProcessingInstruction(dom::ExecutionContext& context, const String& target,
                                                               const String& data, ExceptionState& es);
RefPtr<dom::Text> createText(dom::ExecutionContext& context, const String& data);
RefPtr<dom::Comment> createComment(dom::ExecutionContext& context, const String& data);
bool tokenListReplace(dom::DOMTokenList& list, const String& token, const String& newToken, ExceptionState& es);
void replaceWith(dom::Node& self, std::vector<dom::NodeOrString> nodes, ExceptionState& es);
dom::Element* previousElementSibling(const dom::Node& node);
dom::Element* nextElementSibling(const dom::Node& node);
bool hasAttributeNS(const dom::Element& element, const AtomicString& namespaceURI, const AtomicString& localName);
RefPtr<dom::CustomElementRegistry> createCustomElementRegistry();
// document.implementation: dom::DOMImplementation is a plain member of its Document (not reference counted, which
// every wrapped object must be), so the bindings expose this reference-counted handle instead. One per document
// ([SameObject]); the wrapper keeps the document alive through wrapperOwner().
class DOMImplementationHandle final : public RefCounted<DOMImplementationHandle>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMImplementationHandle> forDocument(dom::Document& document);
  dom::DOMImplementation& implementation() const { return document_->implementation(); }
  RefPtr<dom::DocumentType> createDocumentType(const String& qualifiedName, const String& publicId, const String& systemId,
                                               ExceptionState& es) const {
    return implementation().createDocumentType(qualifiedName, publicId, systemId, es);
  }
  RefPtr<dom::Document> createHTMLDocument(const std::optional<String>& title) const;
  bool hasFeature() const { return true; }
  const ScriptWrappable* wrapperOwner() const override { return document_; }

 private:
  explicit DOMImplementationHandle(dom::Document& document) : document_(&document) {}
  dom::Document* document_;
};
RefPtr<DOMImplementationHandle> documentImplementation(dom::Document& document);

// --- ranges, selection, observers, geometry -------------------------------------------------------------------------
struct StaticRangeInit {
  RefPtr<dom::Node> startContainer, endContainer;
  uint32_t startOffset = 0, endOffset = 0;
};
struct GetComposedRangesOptions {
  std::vector<RefPtr<dom::ShadowRoot>> shadowRoots;
};
RefPtr<dom::StaticRange> createStaticRange(const StaticRangeInit& init, ExceptionState& es);
RefPtr<dom::Range> createRange(dom::ExecutionContext& context);
short compareBoundaryPoints(const dom::Range& self, uint16_t how, const dom::Range& source, ExceptionState& es);
std::vector<RefPtr<dom::StaticRange>> getComposedRanges(const dom::Selection& selection,
                                                         const GetComposedRangesOptions& options);
void selectionModify(dom::Selection& selection, const std::optional<String>& alter, const std::optional<String>& direction,
                     const std::optional<String>& granularity);
RefPtr<dom::MutationObserver> createMutationObserver(RefPtr<dom::MutationCallback> callback);
RefPtr<dom::Node> recordTarget(const dom::MutationRecord& record);
RefPtr<dom::NodeList> recordAddedNodes(const dom::MutationRecord& record);
RefPtr<dom::NodeList> recordRemovedNodes(const dom::MutationRecord& record);
RefPtr<dom::Node> recordPreviousSibling(const dom::MutationRecord& record);
RefPtr<dom::Node> recordNextSibling(const dom::MutationRecord& record);
AtomicString recordAttributeName(const dom::MutationRecord& record);
AtomicString recordAttributeNamespace(const dom::MutationRecord& record);
String recordOldValue(const dom::MutationRecord& record);
std::vector<float> floatsOf(const Bytes& bytes);
std::vector<double> doublesOf(const Bytes& bytes);
template <class M>
RefPtr<M> matrixFromFloat32Array(const Bytes& array, ExceptionState& es) {
  return M::fromFloat32Array(floatsOf(array), es);
}
template <class M>
RefPtr<M> matrixFromFloat64Array(const Bytes& array, ExceptionState& es) {
  return M::fromFloat64Array(doublesOf(array), es);
}
Bytes matrixToFloat32Array(const dom::DOMMatrixReadOnly& matrix);
Bytes matrixToFloat64Array(const dom::DOMMatrixReadOnly& matrix);


// --- [Serializable] geometry (HTML section 2.7.3 serialization steps; Geometry Interfaces 1 sections 2-6) -----------
// The structured clone engine writes the interface name and the payload length; these functions write the fields:
// DOMPoint x, y, z, w; DOMRect x, y, width, height; DOMMatrix is2D then the 16 values; DOMQuad its four points.
template <class T>
bool serializePoint(ScriptWrappable& object, js::SerializedWriter& writer, ExceptionState&) {
  const auto& p = static_cast<const T&>(object);
  writer.writeDouble(p.x());
  writer.writeDouble(p.y());
  writer.writeDouble(p.z());
  writer.writeDouble(p.w());
  return true;
}
template <class T>
RefPtr<RefCountedBase> deserializePoint(js::Realm&, js::SerializedReader& reader, ExceptionState&) {
  double v[4];
  for (double& d : v)
    if (!reader.readDouble(d)) return nullptr;
  return T::create(v[0], v[1], v[2], v[3]);
}
template <class T>
bool serializeRect(ScriptWrappable& object, js::SerializedWriter& writer, ExceptionState&) {
  const auto& r = static_cast<const T&>(object);
  writer.writeDouble(r.x());
  writer.writeDouble(r.y());
  writer.writeDouble(r.width());
  writer.writeDouble(r.height());
  return true;
}
template <class T>
RefPtr<RefCountedBase> deserializeRect(js::Realm&, js::SerializedReader& reader, ExceptionState&) {
  double v[4];
  for (double& d : v)
    if (!reader.readDouble(d)) return nullptr;
  return T::create(v[0], v[1], v[2], v[3]);
}
template <class T>
bool serializeMatrix(ScriptWrappable& object, js::SerializedWriter& writer, ExceptionState&) {
  const dom::MatrixData& data = static_cast<const T&>(object).data();
  writer.writeUint8(data.is2D ? 1 : 0);
  for (double d : data.m) writer.writeDouble(d);
  return true;
}
template <class T>
RefPtr<RefCountedBase> deserializeMatrix(js::Realm&, js::SerializedReader& reader, ExceptionState&) {
  dom::MatrixData data;
  uint8_t is2D = 0;
  if (!reader.readUint8(is2D)) return nullptr;
  data.is2D = is2D != 0;
  for (double& d : data.m)
    if (!reader.readDouble(d)) return nullptr;
  return T::fromData(data);
}
bool serializeQuad(ScriptWrappable& object, js::SerializedWriter& writer, ExceptionState& es);
RefPtr<RefCountedBase> deserializeQuad(js::Realm&, js::SerializedReader& reader, ExceptionState& es);

}  // namespace web::bindings::domglue

// Dictionary member storage the generated conversions cannot express with the default `support::assign`: dom keeps
// non-owning `EventTarget*` / `Element*` fields (the event's WrapperRef retains), `JSValueSlot` for `any` members and
// AtomicString lists for sequence<DOMString> members.
namespace web::bindings::support {
template <class P, class T>
  requires std::is_convertible_v<T*, P*>
void assign(P*& field, RefPtr<T>&& value) {
  field = value.get();
}
inline void assign(JSValueSlot& field, js::ScriptValue&& value) { field = value.slot(); }
inline void assign(std::vector<AtomicString>& field, std::vector<String>&& value) {
  field.assign(value.begin(), value.end());
}
// UIEventInit.sourceCapabilities is mapped onto the `detail` field (dom's UIEvent::Init keeps no capabilities object):
// a supplied value is accepted and ignored, and reads back as null.
inline void assign(int&, RefPtr<domglue::InputDeviceCapabilities>&&) {}
template <>
inline ScriptWrappable* asWrappable<int>(const int&) {
  return nullptr;
}

}  // namespace web::bindings::support

namespace web::bindings {
// `any` dictionary members (ErrorEventInit.error, PopStateEventInit.state, ...) are JSValueSlot fields in dom: the
// dictionary-to-JS direction converts them as script values (an empty slot reads as undefined).
template <>
struct DictionaryTraits<JSValueSlot> {
  static JSValue toJS(JSContext* ctx, js::Realm&, const JSValueSlot& slot) { return js::toJS(ctx, slot); }
};
}  // namespace web::bindings
