// EventTarget and the EventListener contract (DOM §2.6-§2.9).
//
// Listener invocation order, capture/bubble phases, `once`, `passive`,
// AbortSignal removal, composed paths across shadow roots, retargeting and
// activation behaviour (DOM §2.9 "dispatch") are implemented in
// event_dispatch.cpp. Event handler IDL attributes (onclick etc.) are stored
// as a special listener per event type (see EventHandlerMap in
// html/event_handlers.h) so that ordering matches the spec: the handler
// occupies the position where it was first set.
//
// EventListener is an abstract C++ class; the js module implements
// JSEventListener (holds a JS function or callback object and reports it in
// traceJS), native code implements subclasses directly (NativeEventListener
// wraps a std::function).
#pragma once

#include <functional>
#include <memory>
#include <vector>

#include "base/atomic_string.h"
#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"

namespace web::dom {

class Event;
class EventTarget;
class AbortSignal;

class EventListener : public RefCounted<EventListener> {
 public:
  ~EventListener() override = default;
  virtual void handleEvent(EventTarget& currentTarget, Event& event) = 0;
  // Two listeners are the same for add/remove purposes when they wrap the
  // same JS callback (or are the same C++ object).
  virtual bool matches(const EventListener& other) const { return this == &other; }
  virtual void traceJS(JSTracer&) const {}
  // True for listeners created from event handler content/IDL attributes.
  virtual bool isAttributeHandler() const { return false; }
};

class NativeEventListener : public EventListener {
 public:
  explicit NativeEventListener(std::function<void(Event&)> fn) : fn_(std::move(fn)) {}
  void handleEvent(EventTarget&, Event& event) override { fn_(event); }

 private:
  std::function<void(Event&)> fn_;
};

// Special members are out of line (event_dispatch.cpp) because AbortSignal is
// only forward-declared here and RefPtr needs the complete type to release.
struct AddEventListenerOptions {
  AddEventListenerOptions();
  AddEventListenerOptions(const AddEventListenerOptions&);
  AddEventListenerOptions& operator=(const AddEventListenerOptions&);
  ~AddEventListenerOptions();
  bool capture = false;
  bool passive = false;
  bool once = false;
  bool passiveSpecified = false;
  RefPtr<AbortSignal> signal;
};

struct RegisteredListener {
  RegisteredListener();
  RegisteredListener(const RegisteredListener&);
  RegisteredListener(RegisteredListener&&) noexcept;
  RegisteredListener& operator=(const RegisteredListener&);
  RegisteredListener& operator=(RegisteredListener&&) noexcept;
  ~RegisteredListener();
  AtomicString type;
  RefPtr<EventListener> callback;
  bool capture = false, passive = false, once = false;
  bool removed = false;  // set during dispatch when removed mid-iteration
  RefPtr<AbortSignal> signal;
  size_t abortHandle = 0;  // the signal's abort algorithm removing this listener
};

class EventTarget : public RefCounted<EventTarget>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ~EventTarget() override;
  // Shadows RefCountedBase::deref so a Document can outlive its last external
  // reference while nodes of it are alive (ARCHITECTURE.md §6.1). Code that
  // derefs through a RefCountedBase* bypasses the hook.
  void deref() const {
    if (derefHook_ && const_cast<EventTarget*>(this)->interceptDeref()) return;
    RefCountedBase::deref();
  }

  void addEventListener(const AtomicString& type, RefPtr<EventListener> listener, const AddEventListenerOptions& options = {});
  void addEventListener(const AtomicString& type, RefPtr<EventListener> listener, bool capture);
  void removeEventListener(const AtomicString& type, const EventListener& listener, bool capture);
  // DOM §2.9 dispatch. Returns !event.defaultPrevented (the IDL result).
  bool dispatchEvent(Event& event);
  bool dispatchEvent(Event& event, ExceptionState& es);  // throws InvalidStateError when already dispatching
  // Convenience: create-and-dispatch simple events by type.
  bool dispatchSimpleEvent(const AtomicString& type, bool bubbles = false, bool cancelable = false);

  bool hasEventListeners(const AtomicString& type) const;
  bool hasAnyEventListeners() const { return !listeners_.empty(); }
  const std::vector<RegisteredListener>& listeners() const { return listeners_; }
  // Removes every listener (used when a Window is unloaded).
  void removeAllEventListeners();
  // DOM §2.7 "default passive value" for `type` on this target.
  bool defaultPassiveValue(const AtomicString& type) const;

  // The DOM "get the parent" step for the event path. Nodes override to
  // return their parent (or shadow host / document / window); Window returns null.
  virtual EventTarget* eventParent(Event& event) { return nullptr; }
  // Hooks for dispatch: activation behaviour and legacy pre-activation.
  virtual bool hasActivationBehavior() const { return false; }
  virtual void legacyPreActivationBehavior() {}
  virtual void legacyCanceledActivationBehavior() {}
  virtual void activationBehavior(Event&) {}
  virtual bool isNode() const { return false; }
  virtual bool isWindow() const { return false; }
  // Event handler IDL attributes (onxxx) live in the subclass maps; this
  // lets dispatch fire them in order with regular listeners.
  virtual EventListener* attributeEventHandler(const AtomicString& type) { return nullptr; }
  // ScriptWrappable
  void traceJS(JSTracer& tracer) const override;

 protected:
  EventTarget() = default;
  // With derefHook_ set, deref() asks interceptDeref() first; true means the
  // reference was consumed.
  virtual bool interceptDeref() { return false; }
  bool derefHook_ = false;
  // Called by dispatch before/after invoking listeners (Document uses this
  // for "set the document's pending ...", Window for error handling).
  virtual void willDispatchEvent(Event&) {}
  virtual void didDispatchEvent(Event&) {}

 private:
  friend class EventDispatcher;
  void removeListenerAt(size_t index);
  std::vector<RegisteredListener> listeners_;
  int dispatchDepth_ = 0;
};

}  // namespace web::dom
