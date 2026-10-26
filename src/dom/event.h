// Event (DOM §2.2) and the dispatch bookkeeping fields. Subclasses live in
// dom/events/ (UIEvent and friends) and in html/ (HTML-specific events).
//
// Event objects are ScriptWrappable; their wrapper is self-owned. isTrusted
// is true only for events created by the engine (dispatchEvent from JS
// clears it). timeStamp is DOMHighResTimeStamp relative to the time origin.
#pragma once

#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "dom/event_target.h"

namespace web::dom {

struct EventInit {
  bool bubbles = false;
  bool cancelable = false;
  bool composed = false;
};

class Event : public RefCounted<Event>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum Phase : uint16_t { kNone = 0, kCapturingPhase = 1, kAtTarget = 2, kBubblingPhase = 3 };

  Event(const AtomicString& type, const EventInit& init = {});
  static RefPtr<Event> create(const AtomicString& type, bool bubbles = false, bool cancelable = false) {
    return makeRef<Event>(type, EventInit{bubbles, cancelable, false});
  }
  ~Event() override;

  const AtomicString& type() const { return type_; }
  EventTarget* target() const { return target_.get(); }
  EventTarget* currentTarget() const { return currentTarget_; }
  EventTarget* srcElement() const { return target(); }
  uint16_t eventPhase() const { return phase_; }
  bool bubbles() const { return bubbles_; }
  bool cancelable() const { return cancelable_; }
  bool composed() const { return composed_; }
  bool defaultPrevented() const { return canceled_; }
  bool isTrusted() const { return trusted_; }
  double timeStamp() const { return timeStamp_; }
  bool returnValue() const { return !canceled_; }
  void setReturnValue(bool v) {
    if (!v) preventDefault();
  }
  bool cancelBubble() const { return stopPropagation_; }
  void setCancelBubble(bool v) {
    if (v) stopPropagation_ = true;
  }

  void stopPropagation() { stopPropagation_ = true; }
  void stopImmediatePropagation() { stopPropagation_ = stopImmediate_ = true; }
  void preventDefault() {
    if (cancelable_ && !inPassiveListener_) canceled_ = true;
  }
  void initEvent(const AtomicString& type, bool bubbles, bool cancelable);
  // composedPath() per DOM §2.2 (closed-tree hiding relative to currentTarget).
  std::vector<EventTarget*> composedPath() const;

  // Type checks used by dispatch and default handlers (avoid RTTI).
  virtual bool isUIEvent() const { return false; }
  virtual bool isMouseEvent() const { return false; }
  virtual bool isPointerEvent() const { return false; }
  virtual bool isKeyboardEvent() const { return false; }
  virtual bool isWheelEvent() const { return false; }
  virtual bool isFocusEvent() const { return false; }
  virtual bool isInputEvent() const { return false; }
  virtual bool isCustomEvent() const { return false; }
  virtual const char* interfaceName() const { return "Event"; }

  // --- dispatch internals (EventDispatcher only) ------------------------------
  struct PathItem {
    RefPtr<EventTarget> invocationTarget;
    bool invocationTargetInShadowTree = false;
    RefPtr<EventTarget> shadowAdjustedTarget;
    RefPtr<EventTarget> relatedTarget;
    std::vector<RefPtr<EventTarget>> touchTargets;
    bool rootOfClosedTree = false;
    bool slotInClosedTree = false;
  };
  std::vector<PathItem>& path() { return path_; }
  void setTarget(EventTarget* t) { target_ = t; }
  void setCurrentTarget(EventTarget* t) { currentTarget_ = t; }
  void setPhase(uint16_t p) { phase_ = p; }
  void setTrusted(bool v) { trusted_ = v; }
  void setInPassiveListener(bool v) { inPassiveListener_ = v; }
  bool stopPropagationFlag() const { return stopPropagation_; }
  bool stopImmediatePropagationFlag() const { return stopImmediate_; }
  bool dispatchFlag() const { return dispatching_; }
  void setDispatchFlag(bool v) { dispatching_ = v; }
  bool initializedFlag() const { return initialized_; }
  // Document.createEvent leaves the initialized flag unset (DOM §4.5).
  void setInitializedFlag(bool v) { initialized_ = v; }
  // Legacy webkit-prefixed type fallback in "invoke" (DOM §2.10 step 8).
  void setTypeForDispatch(const AtomicString& type) { type_ = type; }
  void clearPath() { path_.clear(); }
  void resetAfterDispatch();
  // Related target for mouse/focus events (retargeted during dispatch).
  virtual EventTarget* relatedTarget() const { return nullptr; }
  virtual void setRelatedTarget(EventTarget*) {}
  void traceJS(JSTracer& tracer) const override;

 protected:
  AtomicString type_;

 private:
  // Event.target keeps its wrapper alive (ARCHITECTURE.md §6.4).
  WrapperRef<EventTarget> target_;
  EventTarget* currentTarget_ = nullptr;
  std::vector<PathItem> path_;
  uint16_t phase_ = kNone;
  bool bubbles_, cancelable_, composed_;
  bool canceled_ = false, stopPropagation_ = false, stopImmediate_ = false;
  bool trusted_ = true, dispatching_ = false, initialized_ = true, inPassiveListener_ = false;
  double timeStamp_;
};

class CustomEvent : public Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CustomEvent(const AtomicString& type, const EventInit& init) : Event(type, init) {}
  bool isCustomEvent() const override { return true; }
  const char* interfaceName() const override { return "CustomEvent"; }
  // `detail` is an arbitrary JS value (reported by traceJS).
  const JSValueSlot& detail() const { return detail_; }
  void setDetail(JSValueSlot detail) { detail_ = std::move(detail); }
  void initCustomEvent(const AtomicString& type, bool bubbles, bool cancelable, JSValueSlot detail);
  void traceJS(JSTracer& tracer) const override;

 private:
  JSValueSlot detail_;
};

}  // namespace web::dom
