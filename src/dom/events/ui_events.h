// UI Events (UIEvent, MouseEvent, PointerEvent, WheelEvent, KeyboardEvent,
// FocusEvent, InputEvent, CompositionEvent) and the generic events that
// several specs define with extra fields (ProgressEvent, ErrorEvent,
// MessageEvent, HashChangeEvent, PopStateEvent, PageTransitionEvent,
// BeforeUnloadEvent, AnimationEvent, TransitionEvent, ToggleEvent,
// SubmitEvent, FormDataEvent, StorageEvent, PromiseRejectionEvent).
//
// Field semantics follow UI Events / Pointer Events 3 / HTML. Coordinates
// are CSS px in the viewport (client), page, screen and offset flavours;
// offsetX/Y is computed lazily from layout (browser/input) through a hook.
#pragma once

#include <optional>

#include "dom/element.h"
#include "dom/event.h"
#include "dom/events/event_support.h"
#include "dom/range.h"

namespace web::dom {

class UIEvent : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    EventTarget* view = nullptr;  // Window; a non-Window value is a TypeError in the conversion
    int detail = 0;
    unsigned which = 0;  // legacy UIEventInit member; only UIEvent itself reports it (Chrome)
  };
  UIEvent(const AtomicString& type, const Init& init) : Event(type, init), view_(init.view), detail_(init.detail), which_(init.which) {}
  DOM_EVENT_CREATE(UIEvent)
  bool isUIEvent() const override { return true; }
  const char* interfaceName() const override { return "UIEvent"; }
  EventTarget* view() const { return view_.get(); }
  int detail() const { return detail_; }
  // Legacy `which`: UIEvent reports its init value, MouseEvent button + 1, KeyboardEvent keyCode.
  virtual unsigned which() const { return which_; }
  // UI Events §3.1.4 initUIEvent. Like every legacy init method it does nothing while the event is dispatching.
  void initUIEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail);
  void traceJS(JSTracer& tracer) const override;

 protected:
  WrapperRef<EventTarget> view_;
  int detail_;
  unsigned which_;
};

// UI Events §4 EventModifierInit: the modifier-key state shared by MouseEvent, KeyboardEvent and TouchEvent.
struct ModifierState {
  bool ctrlKey = false, shiftKey = false, altKey = false, metaKey = false;
  bool modifierAltGraph = false, modifierCapsLock = false, modifierFn = false, modifierFnLock = false, modifierHyper = false,
       modifierNumLock = false, modifierOS = false, modifierScrollLock = false, modifierSuper = false, modifierSymbol = false,
       modifierSymbolLock = false;
  // getModifierState(): the case-sensitive modifier key values of UI Events key-values (§3.7.2).
  bool test(StringView key) const;
};

struct EventModifierInit : UIEvent::Init, ModifierState {};

class MouseEvent : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventModifierInit {
    double screenX = 0, screenY = 0, clientX = 0, clientY = 0;
    short button = 0;
    unsigned short buttons = 0;
    EventTarget* relatedTarget = nullptr;
    double movementX = 0, movementY = 0;
  };
  MouseEvent(const AtomicString& type, const Init& init);
  DOM_EVENT_CREATE(MouseEvent)
  bool isMouseEvent() const override { return true; }
  const char* interfaceName() const override { return "MouseEvent"; }
  double screenX() const { return screenX_; }
  double screenY() const { return screenY_; }
  double clientX() const { return clientX_; }
  double clientY() const { return clientY_; }
  double x() const { return clientX_; }
  double y() const { return clientY_; }
  double pageX() const;  // client + scroll offset of the document (set by dispatcher)
  double pageY() const;
  void setPageOffset(double sx, double sy) {
    pageOffsetX_ = sx;
    pageOffsetY_ = sy;
  }
  double offsetX() const;  // relative to target's padding edge; computed via hook
  double offsetY() const;
  double layerX() const { return offsetX(); }  // legacy: no positioned-ancestor distinction without layout
  double layerY() const { return offsetY(); }
  double movementX() const { return movementX_; }
  double movementY() const { return movementY_; }
  bool ctrlKey() const { return mods_.ctrlKey; }
  bool shiftKey() const { return mods_.shiftKey; }
  bool altKey() const { return mods_.altKey; }
  bool metaKey() const { return mods_.metaKey; }
  bool getModifierState(const String& key) const { return mods_.test(key.view()); }
  short button() const { return button_; }
  unsigned short buttons() const { return buttons_; }
  unsigned which() const override { return button_ < 0 ? 0u : static_cast<unsigned>(button_) + 1u; }
  EventTarget* relatedTarget() const override { return relatedTarget_.get(); }
  void setRelatedTarget(EventTarget* t) override { relatedTarget_ = t; }
  // Legacy IE aliases (CSSOM View §Extensions to MouseEvent): relatedTarget for the entering/leaving half of a
  // mouseover/mouseout pair, the target otherwise.
  EventTarget* fromElement() const;
  EventTarget* toElement() const;
  void initMouseEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail, double screenX,
                      double screenY, double clientX, double clientY, bool ctrl, bool alt, bool shift, bool meta, short button,
                      EventTarget* relatedTarget);
  // Hook set by browser/input: (event, target) -> offset point.
  using OffsetResolver = std::pair<double, double> (*)(const MouseEvent&);
  static void setOffsetResolver(OffsetResolver r);
  void traceJS(JSTracer& tracer) const override;

 protected:
  double screenX_, screenY_, clientX_, clientY_, movementX_, movementY_;
  double pageOffsetX_ = 0, pageOffsetY_ = 0;
  ModifierState mods_;
  short button_;
  unsigned short buttons_;
  WrapperRef<EventTarget> relatedTarget_;
};

class PointerEvent final : public MouseEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : MouseEvent::Init {
    int pointerId = 0;
    double width = 1, height = 1, pressure = 0, tangentialPressure = 0;
    std::optional<int> tiltX, tiltY;                      // no IDL default: derived from the angles when absent
    int twist = 0;
    std::optional<double> altitudeAngle, azimuthAngle;    // no IDL default: derived from the tilt when absent
    int persistentDeviceId = 0;
    String pointerType = String::emptyString();
    bool isPrimary = false;
    std::vector<RefPtr<PointerEvent>> coalescedEvents, predictedEvents;
  };
  PointerEvent(const AtomicString& type, const Init& init);
  DOM_EVENT_CREATE(PointerEvent)
  bool isPointerEvent() const override { return true; }
  const char* interfaceName() const override { return "PointerEvent"; }
  int pointerId() const { return pointerId_; }
  double width() const { return width_; }
  double height() const { return height_; }
  double pressure() const { return pressure_; }
  double tangentialPressure() const { return tangentialPressure_; }
  int tiltX() const { return tiltX_; }
  int tiltY() const { return tiltY_; }
  int twist() const { return twist_; }
  double altitudeAngle() const { return altitudeAngle_; }
  double azimuthAngle() const { return azimuthAngle_; }
  int persistentDeviceId() const { return persistentDeviceId_; }
  const String& pointerType() const { return pointerType_; }
  bool isPrimary() const { return isPrimary_; }
  const std::vector<RefPtr<PointerEvent>>& getCoalescedEvents() const { return coalesced_; }
  const std::vector<RefPtr<PointerEvent>>& getPredictedEvents() const { return predicted_; }
  // Pointer Events 3 appendix A: the two orientation encodings of a pen, converted in either direction.
  static void tiltToSpherical(int tiltX, int tiltY, double& altitude, double& azimuth);
  static void sphericalToTilt(double altitude, double azimuth, int& tiltX, int& tiltY);

 private:
  int pointerId_, tiltX_ = 0, tiltY_ = 0, twist_, persistentDeviceId_;
  double width_, height_, pressure_, tangentialPressure_, altitudeAngle_ = 1.5707963267948966, azimuthAngle_ = 0;
  String pointerType_;
  bool isPrimary_;
  std::vector<RefPtr<PointerEvent>> coalesced_, predicted_;
};

class WheelEvent final : public MouseEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static constexpr unsigned DOM_DELTA_PIXEL = 0, DOM_DELTA_LINE = 1, DOM_DELTA_PAGE = 2;
  struct Init : MouseEvent::Init {
    double deltaX = 0, deltaY = 0, deltaZ = 0;
    unsigned deltaMode = DOM_DELTA_PIXEL;
    int wheelDeltaX = 0, wheelDeltaY = 0;  // legacy members of Chrome's WheelEventInit
  };
  WheelEvent(const AtomicString& type, const Init& init);
  DOM_EVENT_CREATE(WheelEvent)
  bool isWheelEvent() const override { return true; }
  const char* interfaceName() const override { return "WheelEvent"; }
  double deltaX() const { return deltaX_; }
  double deltaY() const { return deltaY_; }
  double deltaZ() const { return deltaZ_; }
  unsigned deltaMode() const { return deltaMode_; }
  int wheelDeltaX() const { return wheelDeltaX_; }
  int wheelDeltaY() const { return wheelDeltaY_; }
  int wheelDelta() const { return wheelDeltaY_ ? wheelDeltaY_ : wheelDeltaX_; }

 private:
  double deltaX_, deltaY_, deltaZ_;
  unsigned deltaMode_;
  int wheelDeltaX_, wheelDeltaY_;
};

class KeyboardEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static constexpr unsigned DOM_KEY_LOCATION_STANDARD = 0, DOM_KEY_LOCATION_LEFT = 1, DOM_KEY_LOCATION_RIGHT = 2,
                            DOM_KEY_LOCATION_NUMPAD = 3;
  struct Init : EventModifierInit {
    String key = String::emptyString(), code = String::emptyString();
    unsigned location = 0;
    bool repeat = false, isComposing = false;
    unsigned charCode = 0, keyCode = 0;
  };
  KeyboardEvent(const AtomicString& type, const Init& init);
  DOM_EVENT_CREATE(KeyboardEvent)
  bool isKeyboardEvent() const override { return true; }
  const char* interfaceName() const override { return "KeyboardEvent"; }
  const String& key() const { return key_; }
  const String& code() const { return code_; }
  unsigned location() const { return location_; }
  bool ctrlKey() const { return mods_.ctrlKey; }
  bool shiftKey() const { return mods_.shiftKey; }
  bool altKey() const { return mods_.altKey; }
  bool metaKey() const { return mods_.metaKey; }
  bool repeat() const { return repeat_; }
  bool isComposing() const { return isComposing_; }
  bool getModifierState(const String& key) const { return mods_.test(key.view()); }
  unsigned charCode() const { return charCode_; }
  unsigned keyCode() const { return keyCode_; }
  unsigned which() const override { return keyCode_; }
  // Chrome's legacy initKeyboardEvent: the key argument is the obsolete keyIdentifier and does not set `key`.
  void initKeyboardEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, const String& keyIdentifier,
                         unsigned location, bool ctrl, bool alt, bool shift, bool meta);

 private:
  String key_, code_;
  unsigned location_, charCode_, keyCode_;
  bool repeat_, isComposing_;
  ModifierState mods_;
};

class FocusEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : UIEvent::Init {
    EventTarget* relatedTarget = nullptr;
  };
  FocusEvent(const AtomicString& type, const Init& init) : UIEvent(type, init), relatedTarget_(init.relatedTarget) {}
  DOM_EVENT_CREATE(FocusEvent)
  bool isFocusEvent() const override { return true; }
  const char* interfaceName() const override { return "FocusEvent"; }
  EventTarget* relatedTarget() const override { return relatedTarget_.get(); }
  void setRelatedTarget(EventTarget* t) override { relatedTarget_ = t; }
  void traceJS(JSTracer& tracer) const override;

 private:
  WrapperRef<EventTarget> relatedTarget_;
};

class InputEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : UIEvent::Init {
    String data;  // null when not applicable
    bool isComposing = false;
    String inputType = String::emptyString();
    std::vector<RefPtr<class StaticRange>> targetRanges;
    JSValueSlot dataTransfer;  // DataTransfer object, or empty for null
  };
  InputEvent(const AtomicString& type, const Init& init) : UIEvent(type, init), init_(init) {}
  DOM_EVENT_CREATE(InputEvent)
  bool isInputEvent() const override { return true; }
  const char* interfaceName() const override { return "InputEvent"; }
  const String& data() const { return init_.data; }
  bool isComposing() const { return init_.isComposing; }
  const String& inputType() const { return init_.inputType; }
  const std::vector<RefPtr<class StaticRange>>& getTargetRanges() const { return init_.targetRanges; }
  const JSValueSlot& dataTransfer() const { return init_.dataTransfer; }
  void traceJS(JSTracer& tracer) const override;

 private:
  Init init_;
};

class CompositionEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : UIEvent::Init {
    String data = String::emptyString();
  };
  CompositionEvent(const AtomicString& type, const Init& init) : UIEvent(type, init), data_(init.data) {}
  DOM_EVENT_CREATE(CompositionEvent)
  const char* interfaceName() const override { return "CompositionEvent"; }
  const String& data() const { return data_; }
  void initCompositionEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, const String& data);

 private:
  String data_;
};

// Chrome's legacy TextEvent (reachable through createEvent("TextEvent") only).
class TextEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  TextEvent(const AtomicString& type, const UIEvent::Init& init) : UIEvent(type, init) {}
  const char* interfaceName() const override { return "TextEvent"; }
  const String& data() const { return data_; }
  void initTextEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, const String& data);

 private:
  String data_ = String::emptyString();
};

// --- Simple data events ------------------------------------------------------------

class ProgressEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    bool lengthComputable = false;
    double loaded = 0, total = 0;  // unsigned long long in IDL; doubles carry every JS integer
  };
  ProgressEvent(const AtomicString& type, const Init& init)
      : Event(type, init), lengthComputable_(init.lengthComputable), loaded_(init.loaded), total_(init.total) {}
  ProgressEvent(const AtomicString& type, bool lengthComputable, double loaded, double total, const EventInit& init = {})
      : Event(type, init), lengthComputable_(lengthComputable), loaded_(loaded), total_(total) {}
  DOM_EVENT_CREATE(ProgressEvent)
  const char* interfaceName() const override { return "ProgressEvent"; }
  bool lengthComputable() const { return lengthComputable_; }
  double loaded() const { return loaded_; }
  double total() const { return total_; }

 private:
  bool lengthComputable_;
  double loaded_, total_;
};

class ErrorEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    String message = String::emptyString(), filename = String::emptyString();
    unsigned lineno = 0, colno = 0;
    JSValueSlot error;  // any JS value; an empty slot reads back as undefined
  };
  ErrorEvent(const AtomicString& type, const Init& init) : Event(type, init), init_(init) {}
  DOM_EVENT_CREATE(ErrorEvent)
  const char* interfaceName() const override { return "ErrorEvent"; }
  const String& message() const { return init_.message; }
  const String& filename() const { return init_.filename; }
  unsigned lineno() const { return init_.lineno; }
  unsigned colno() const { return init_.colno; }
  const JSValueSlot& error() const { return init_.error; }
  void traceJS(JSTracer& tracer) const override;

 private:
  Init init_;
};

class HashChangeEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    String oldURL = String::emptyString(), newURL = String::emptyString();
  };
  HashChangeEvent(const AtomicString& type, const Init& init) : Event(type, init), oldURL_(init.oldURL), newURL_(init.newURL) {}
  HashChangeEvent(const AtomicString& type, const String& oldURL, const String& newURL, const EventInit& init = {})
      : Event(type, init), oldURL_(oldURL), newURL_(newURL) {}
  DOM_EVENT_CREATE(HashChangeEvent)
  const char* interfaceName() const override { return "HashChangeEvent"; }
  const String& oldURL() const { return oldURL_; }
  const String& newURL() const { return newURL_; }

 private:
  String oldURL_, newURL_;
};

class PageTransitionEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    bool persisted = false;
  };
  PageTransitionEvent(const AtomicString& type, const Init& init) : Event(type, init), persisted_(init.persisted) {}
  PageTransitionEvent(const AtomicString& type, bool persisted, const EventInit& init = {}) : Event(type, init), persisted_(persisted) {}
  DOM_EVENT_CREATE(PageTransitionEvent)
  const char* interfaceName() const override { return "PageTransitionEvent"; }
  bool persisted() const { return persisted_; }

 private:
  bool persisted_;
};

// HTML §7.4.3 BeforeUnloadEvent: not constructible from script; the engine fires it and createEvent makes an empty one.
class BeforeUnloadEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit BeforeUnloadEvent(const AtomicString& type) : Event(type, EventInit{false, true, false}) {}
  BeforeUnloadEvent(const AtomicString& type, const EventInit& init) : Event(type, init) {}
  const char* interfaceName() const override { return "BeforeUnloadEvent"; }
  const String& returnValueString() const { return returnValue_; }
  void setReturnValueString(const String& v) { returnValue_ = v; }
  // HTML "prompt to unload" step: the user is asked when a handler cancelled the event or set a non-empty returnValue.
  bool shouldPrompt() const { return defaultPrevented() || !returnValue_.isEmpty(); }

 private:
  String returnValue_ = String::emptyString();
};

class AnimationEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    String animationName = String::emptyString();
    double elapsedTime = 0;
    String pseudoElement = String::emptyString();
    WrappableRef animation;  // Chrome: the Animation that fired it
  };
  AnimationEvent(const AtomicString& type, const Init& init)
      : Event(type, init), animationName_(init.animationName), elapsedTime_(init.elapsedTime), pseudoElement_(init.pseudoElement),
        animation_(init.animation) {}
  AnimationEvent(const AtomicString& type, const String& animationName, double elapsedTime, const String& pseudoElement,
                 const EventInit& init = {})
      : Event(type, init), animationName_(animationName), elapsedTime_(elapsedTime), pseudoElement_(pseudoElement) {}
  DOM_EVENT_CREATE(AnimationEvent)
  const char* interfaceName() const override { return "AnimationEvent"; }
  const String& animationName() const { return animationName_; }
  double elapsedTime() const { return elapsedTime_; }
  const String& pseudoElement() const { return pseudoElement_; }
  ScriptWrappable* animation() const { return animation_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  String animationName_;
  double elapsedTime_;
  String pseudoElement_;
  ForeignRef animation_;
};

class TransitionEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    String propertyName = String::emptyString();
    double elapsedTime = 0;
    String pseudoElement = String::emptyString();
    WrappableRef animation;
  };
  TransitionEvent(const AtomicString& type, const Init& init)
      : Event(type, init), propertyName_(init.propertyName), elapsedTime_(init.elapsedTime), pseudoElement_(init.pseudoElement),
        animation_(init.animation) {}
  TransitionEvent(const AtomicString& type, const String& propertyName, double elapsedTime, const String& pseudoElement,
                  const EventInit& init = {})
      : Event(type, init), propertyName_(propertyName), elapsedTime_(elapsedTime), pseudoElement_(pseudoElement) {}
  DOM_EVENT_CREATE(TransitionEvent)
  const char* interfaceName() const override { return "TransitionEvent"; }
  const String& propertyName() const { return propertyName_; }
  double elapsedTime() const { return elapsedTime_; }
  const String& pseudoElement() const { return pseudoElement_; }
  ScriptWrappable* animation() const { return animation_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  String propertyName_;
  double elapsedTime_;
  String pseudoElement_;
  ForeignRef animation_;
};

class ToggleEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    String oldState = String::emptyString(), newState = String::emptyString();
    Element* source = nullptr;
  };
  ToggleEvent(const AtomicString& type, const Init& init)
      : Event(type, init), oldState_(init.oldState), newState_(init.newState), source_(init.source) {}
  ToggleEvent(const AtomicString& type, const String& oldState, const String& newState, const EventInit& init = {})
      : Event(type, init), oldState_(oldState), newState_(newState) {}
  DOM_EVENT_CREATE(ToggleEvent)
  const char* interfaceName() const override { return "ToggleEvent"; }
  const String& oldState() const { return oldState_; }
  const String& newState() const { return newState_; }
  Element* source() const { return source_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  String oldState_, newState_;
  WrapperRef<Element> source_;
};

class SubmitEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    Element* submitter = nullptr;  // HTMLElement or null; anything else is a TypeError in the conversion
  };
  SubmitEvent(const AtomicString& type, const Init& init) : Event(type, init), submitter_(init.submitter) {}
  SubmitEvent(const AtomicString& type, Element* submitter, const EventInit& init) : Event(type, init), submitter_(submitter) {}
  DOM_EVENT_CREATE(SubmitEvent)
  const char* interfaceName() const override { return "SubmitEvent"; }
  Element* submitter() const { return submitter_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  WrapperRef<Element> submitter_;
};

class PopStateEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    JSValueSlot state;  // any JS value; an empty slot reads back as null
    bool hasUAVisualTransition = false;
  };
  PopStateEvent(const AtomicString& type, const Init& init)
      : Event(type, init), state_(init.state), hasUAVisualTransition_(init.hasUAVisualTransition) {}
  PopStateEvent(const AtomicString& type, JSValueSlot state, bool hasUAVisualTransition, const EventInit& init = {})
      : Event(type, init), state_(std::move(state)), hasUAVisualTransition_(hasUAVisualTransition) {}
  DOM_EVENT_CREATE(PopStateEvent)
  const char* interfaceName() const override { return "PopStateEvent"; }
  const JSValueSlot& state() const { return state_; }
  bool hasUAVisualTransition() const { return hasUAVisualTransition_; }
  void traceJS(JSTracer& tracer) const override;

 private:
  JSValueSlot state_;
  bool hasUAVisualTransition_;
};

// --- Events with JS values or cross-module payloads (declared in wave 0;
// webapi and browser create and dispatch them) -----------------------------------

class MessageEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    JSValueSlot data;  // an empty slot reads back as null
    String origin = String::emptyString();
    String lastEventId = String::emptyString();
    RefPtr<EventTarget> source;  // WindowProxy or MessagePort, or null
    std::vector<RefPtr<EventTarget>> ports;  // MessagePorts
  };
  MessageEvent(const AtomicString& type, const Init& init);
  DOM_EVENT_CREATE(MessageEvent)
  const char* interfaceName() const override { return "MessageEvent"; }
  const JSValueSlot& data() const { return data_; }
  const String& origin() const { return origin_; }
  const String& lastEventId() const { return lastEventId_; }
  EventTarget* source() const { return source_.get(); }
  std::vector<EventTarget*> ports() const;
  void initMessageEvent(const AtomicString& type, bool bubbles, bool cancelable, JSValueSlot data, const String& origin,
                        const String& lastEventId, EventTarget* source, std::vector<RefPtr<EventTarget>> ports);
  void traceJS(JSTracer& tracer) const override;

 private:
  JSValueSlot data_;
  String origin_, lastEventId_;
  WrapperRef<EventTarget> source_;
  std::vector<WrapperRef<EventTarget>> ports_;
};

class CloseEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    bool wasClean = false;
    unsigned short code = 0;
    String reason = String::emptyString();
  };
  CloseEvent(const AtomicString& type, const Init& init) : Event(type, init), init_(init) {}
  DOM_EVENT_CREATE(CloseEvent)
  const char* interfaceName() const override { return "CloseEvent"; }
  bool wasClean() const { return init_.wasClean; }
  unsigned short code() const { return init_.code; }
  const String& reason() const { return init_.reason; }

 private:
  Init init_;
};

class StorageEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    String key, oldValue, newValue;  // null Strings for IDL null
    String url = String::emptyString();
    // The Storage object (a webapi::StorageArea wrapper), or empty.
    RefPtr<RefCountedBase> storageAreaKeepAlive;
    ScriptWrappable* storageArea = nullptr;
  };
  StorageEvent(const AtomicString& type, const Init& init)
      : Event(type, init), key_(init.key), oldValue_(init.oldValue), newValue_(init.newValue), url_(init.url),
        storageArea_(WrappableRef{init.storageAreaKeepAlive, init.storageArea}) {}
  DOM_EVENT_CREATE(StorageEvent)
  const char* interfaceName() const override { return "StorageEvent"; }
  const String& key() const { return key_; }
  const String& oldValue() const { return oldValue_; }
  const String& newValue() const { return newValue_; }
  const String& url() const { return url_; }
  ScriptWrappable* storageArea() const { return storageArea_.get(); }
  void initStorageEvent(const AtomicString& type, bool bubbles, bool cancelable, const String& key, const String& oldValue,
                        const String& newValue, const String& url, WrappableRef storageArea = {});
  void traceJS(JSTracer& tracer) const override;

 private:
  String key_, oldValue_, newValue_, url_;
  ForeignRef storageArea_;
};

class PromiseRejectionEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    JSValueSlot promise;  // the rejected JS promise (required)
    JSValueSlot reason;   // an empty slot reads back as undefined
  };
  PromiseRejectionEvent(const AtomicString& type, const Init& init) : Event(type, init), promise_(init.promise), reason_(init.reason) {}
  DOM_EVENT_CREATE(PromiseRejectionEvent)
  const char* interfaceName() const override { return "PromiseRejectionEvent"; }
  const JSValueSlot& promise() const { return promise_; }
  const JSValueSlot& reason() const { return reason_; }
  void traceJS(JSTracer& tracer) const override;

 private:
  JSValueSlot promise_, reason_;
};

}  // namespace web::dom
