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

#include "dom/event.h"
#include "dom/range.h"

namespace web::dom {

class Element;

class UIEvent : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    EventTarget* view = nullptr;  // Window
    int detail = 0;
  };
  UIEvent(const AtomicString& type, const Init& init) : Event(type, init), view_(init.view), detail_(init.detail) {}
  bool isUIEvent() const override { return true; }
  const char* interfaceName() const override { return "UIEvent"; }
  EventTarget* view() const { return view_.get(); }
  int detail() const { return detail_; }
  void initUIEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, int detail);
  // Legacy: which/keyCode/charCode live on subclasses; sourceCapabilities omitted.

 protected:
  RefPtr<EventTarget> view_;
  int detail_;
};

struct EventModifierInit : UIEvent::Init {
  bool ctrlKey = false, shiftKey = false, altKey = false, metaKey = false;
  bool modifierAltGraph = false, modifierCapsLock = false, modifierFn = false, modifierNumLock = false;
};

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
  double movementX() const { return movementX_; }
  double movementY() const { return movementY_; }
  bool ctrlKey() const { return mods_.ctrlKey; }
  bool shiftKey() const { return mods_.shiftKey; }
  bool altKey() const { return mods_.altKey; }
  bool metaKey() const { return mods_.metaKey; }
  bool getModifierState(const String& key) const;
  short button() const { return button_; }
  unsigned short buttons() const { return buttons_; }
  EventTarget* relatedTarget() const override { return relatedTarget_.get(); }
  void setRelatedTarget(EventTarget* t) override { relatedTarget_ = t; }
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
  EventModifierInit mods_;
  short button_;
  unsigned short buttons_;
  RefPtr<EventTarget> relatedTarget_;
};

class PointerEvent final : public MouseEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : MouseEvent::Init {
    int pointerId = 0;
    double width = 1, height = 1, pressure = 0, tangentialPressure = 0;
    int tiltX = 0, tiltY = 0, twist = 0;
    double altitudeAngle = 1.5707963267948966, azimuthAngle = 0;
    String pointerType = "mouse";
    bool isPrimary = false;
    std::vector<RefPtr<PointerEvent>> coalescedEvents, predictedEvents;
  };
  PointerEvent(const AtomicString& type, const Init& init);
  bool isPointerEvent() const override { return true; }
  const char* interfaceName() const override { return "PointerEvent"; }
  int pointerId() const { return init_.pointerId; }
  double width() const { return init_.width; }
  double height() const { return init_.height; }
  double pressure() const { return init_.pressure; }
  double tangentialPressure() const { return init_.tangentialPressure; }
  int tiltX() const { return init_.tiltX; }
  int tiltY() const { return init_.tiltY; }
  int twist() const { return init_.twist; }
  double altitudeAngle() const { return init_.altitudeAngle; }
  double azimuthAngle() const { return init_.azimuthAngle; }
  const String& pointerType() const { return init_.pointerType; }
  bool isPrimary() const { return init_.isPrimary; }
  const std::vector<RefPtr<PointerEvent>>& getCoalescedEvents() const { return init_.coalescedEvents; }
  const std::vector<RefPtr<PointerEvent>>& getPredictedEvents() const { return init_.predictedEvents; }

 private:
  Init init_;
};

class WheelEvent final : public MouseEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : MouseEvent::Init {
    double deltaX = 0, deltaY = 0, deltaZ = 0;
    unsigned deltaMode = 0;  // DOM_DELTA_PIXEL
  };
  WheelEvent(const AtomicString& type, const Init& init) : MouseEvent(type, init), init_(init) {}
  bool isWheelEvent() const override { return true; }
  const char* interfaceName() const override { return "WheelEvent"; }
  double deltaX() const { return init_.deltaX; }
  double deltaY() const { return init_.deltaY; }
  double deltaZ() const { return init_.deltaZ; }
  unsigned deltaMode() const { return init_.deltaMode; }

 private:
  Init init_;
};

class KeyboardEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventModifierInit {
    String key, code;
    unsigned location = 0;
    bool repeat = false, isComposing = false;
    unsigned charCode = 0, keyCode = 0, which = 0;
  };
  KeyboardEvent(const AtomicString& type, const Init& init) : UIEvent(type, init), init_(init) {}
  bool isKeyboardEvent() const override { return true; }
  const char* interfaceName() const override { return "KeyboardEvent"; }
  const String& key() const { return init_.key; }
  const String& code() const { return init_.code; }
  unsigned location() const { return init_.location; }
  bool ctrlKey() const { return init_.ctrlKey; }
  bool shiftKey() const { return init_.shiftKey; }
  bool altKey() const { return init_.altKey; }
  bool metaKey() const { return init_.metaKey; }
  bool repeat() const { return init_.repeat; }
  bool isComposing() const { return init_.isComposing; }
  bool getModifierState(const String& key) const;
  unsigned charCode() const { return init_.charCode; }
  unsigned keyCode() const { return init_.keyCode; }
  unsigned which() const { return init_.which ? init_.which : init_.keyCode; }
  void initKeyboardEvent(const AtomicString& type, bool bubbles, bool cancelable, EventTarget* view, const String& key, unsigned location,
                         bool ctrl, bool alt, bool shift, bool meta);

 private:
  Init init_;
};

class FocusEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : UIEvent::Init {
    EventTarget* relatedTarget = nullptr;
  };
  FocusEvent(const AtomicString& type, const Init& init) : UIEvent(type, init), relatedTarget_(init.relatedTarget) {}
  bool isFocusEvent() const override { return true; }
  const char* interfaceName() const override { return "FocusEvent"; }
  EventTarget* relatedTarget() const override { return relatedTarget_.get(); }
  void setRelatedTarget(EventTarget* t) override { relatedTarget_ = t; }

 private:
  RefPtr<EventTarget> relatedTarget_;
};

class InputEvent final : public UIEvent {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : UIEvent::Init {
    String data;  // null when not applicable
    bool isComposing = false;
    String inputType;
    std::vector<RefPtr<class StaticRange>> targetRanges;
    JSValueSlot dataTransfer;  // DataTransfer object, or empty for null
  };
  InputEvent(const AtomicString& type, const Init& init) : UIEvent(type, init), init_(init) {}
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
    String data;
  };
  CompositionEvent(const AtomicString& type, const Init& init) : UIEvent(type, init), data_(init.data) {}
  const char* interfaceName() const override { return "CompositionEvent"; }
  const String& data() const { return data_; }

 private:
  String data_;
};

// --- Simple data events ------------------------------------------------------------

class ProgressEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ProgressEvent(const AtomicString& type, bool lengthComputable, double loaded, double total, const EventInit& init = {})
      : Event(type, init), lengthComputable_(lengthComputable), loaded_(loaded), total_(total) {}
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
    String message, filename;
    unsigned lineno = 0, colno = 0;
    JSValueSlot error;  // any JS value
  };
  ErrorEvent(const AtomicString& type, const Init& init) : Event(type, init), init_(init) {}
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
  HashChangeEvent(const AtomicString& type, const String& oldURL, const String& newURL, const EventInit& init = {})
      : Event(type, init), oldURL_(oldURL), newURL_(newURL) {}
  const char* interfaceName() const override { return "HashChangeEvent"; }
  const String& oldURL() const { return oldURL_; }
  const String& newURL() const { return newURL_; }

 private:
  String oldURL_, newURL_;
};

class PageTransitionEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PageTransitionEvent(const AtomicString& type, bool persisted, const EventInit& init = {}) : Event(type, init), persisted_(persisted) {}
  const char* interfaceName() const override { return "PageTransitionEvent"; }
  bool persisted() const { return persisted_; }

 private:
  bool persisted_;
};

class BeforeUnloadEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit BeforeUnloadEvent(const AtomicString& type) : Event(type, EventInit{false, true, false}) {}
  const char* interfaceName() const override { return "BeforeUnloadEvent"; }
  String returnValueString() const { return returnValue_; }
  void setReturnValueString(const String& v) { returnValue_ = v; }

 private:
  String returnValue_;
};

class AnimationEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  AnimationEvent(const AtomicString& type, const String& animationName, double elapsedTime, const String& pseudoElement,
                 const EventInit& init = {})
      : Event(type, init), animationName_(animationName), elapsedTime_(elapsedTime), pseudoElement_(pseudoElement) {}
  const char* interfaceName() const override { return "AnimationEvent"; }
  const String& animationName() const { return animationName_; }
  double elapsedTime() const { return elapsedTime_; }
  const String& pseudoElement() const { return pseudoElement_; }

 private:
  String animationName_;
  double elapsedTime_;
  String pseudoElement_;
};

class TransitionEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  TransitionEvent(const AtomicString& type, const String& propertyName, double elapsedTime, const String& pseudoElement,
                  const EventInit& init = {})
      : Event(type, init), propertyName_(propertyName), elapsedTime_(elapsedTime), pseudoElement_(pseudoElement) {}
  const char* interfaceName() const override { return "TransitionEvent"; }
  const String& propertyName() const { return propertyName_; }
  double elapsedTime() const { return elapsedTime_; }
  const String& pseudoElement() const { return pseudoElement_; }

 private:
  String propertyName_;
  double elapsedTime_;
  String pseudoElement_;
};

class ToggleEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ToggleEvent(const AtomicString& type, const String& oldState, const String& newState, const EventInit& init = {})
      : Event(type, init), oldState_(oldState), newState_(newState) {}
  const char* interfaceName() const override { return "ToggleEvent"; }
  const String& oldState() const { return oldState_; }
  const String& newState() const { return newState_; }

 private:
  String oldState_, newState_;
};

class SubmitEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  SubmitEvent(const AtomicString& type, Element* submitter, const EventInit& init) : Event(type, init), submitter_(submitter) {}
  const char* interfaceName() const override { return "SubmitEvent"; }
  Element* submitter() const { return submitter_.get(); }

 private:
  RefPtr<Element> submitter_;
};

class PopStateEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  PopStateEvent(const AtomicString& type, JSValueSlot state, bool hasUAVisualTransition, const EventInit& init = {})
      : Event(type, init), state_(std::move(state)), hasUAVisualTransition_(hasUAVisualTransition) {}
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
    JSValueSlot data;
    String origin = String::emptyString();
    String lastEventId = String::emptyString();
    RefPtr<EventTarget> source;  // WindowProxy or MessagePort, or null
    std::vector<RefPtr<EventTarget>> ports;  // MessagePorts
  };
  MessageEvent(const AtomicString& type, const Init& init);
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
  StorageEvent(const AtomicString& type, const Init& init) : Event(type, init), init_(init) {}
  const char* interfaceName() const override { return "StorageEvent"; }
  const String& key() const { return init_.key; }
  const String& oldValue() const { return init_.oldValue; }
  const String& newValue() const { return init_.newValue; }
  const String& url() const { return init_.url; }
  ScriptWrappable* storageArea() const { return init_.storageArea; }

 private:
  Init init_;
};

class PromiseRejectionEvent final : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : EventInit {
    JSValueSlot promise;  // the rejected JS promise (required)
    JSValueSlot reason;
  };
  PromiseRejectionEvent(const AtomicString& type, const Init& init) : Event(type, init), promise_(init.promise), reason_(init.reason) {}
  const char* interfaceName() const override { return "PromiseRejectionEvent"; }
  const JSValueSlot& promise() const { return promise_; }
  const JSValueSlot& reason() const { return reason_; }
  void traceJS(JSTracer& tracer) const override;

 private:
  JSValueSlot promise_, reason_;
};

}  // namespace web::dom
