// EventTarget, Event and the dispatch algorithm (DOM §2.9).
//
// The skeleton implements the full propagation path (capture, target,
// bubble) with eventParent()-based path construction, once/passive/
// stopImmediatePropagation semantics, attribute handlers in order, and
// activation behaviour hooks. Shadow-tree retargeting of target/relatedTarget
// and composed-path "closed tree" hiding are the dom-events package.
#include <algorithm>

#include "base/time.h"
#include "dom/abort_controller.h"
#include "dom/event.h"
#include "dom/event_target.h"
#include "dom/node.h"
#include "dom/shadow_root.h"

namespace web::dom {

// --- Event --------------------------------------------------------------------------------

Event::Event(const AtomicString& type, const EventInit& init)
    : type_(type), bubbles_(init.bubbles), cancelable_(init.cancelable), composed_(init.composed), timeStamp_(monotonicNow() * 1000.0) {}

Event::~Event() = default;

void Event::initEvent(const AtomicString& type, bool bubbles, bool cancelable) {
  if (dispatching_) return;
  initialized_ = true;
  stopPropagation_ = stopImmediate_ = canceled_ = false;
  trusted_ = false;
  target_ = nullptr;
  type_ = type;
  bubbles_ = bubbles;
  cancelable_ = cancelable;
}

std::vector<EventTarget*> Event::composedPath() const {
  std::vector<EventTarget*> out;
  if (path_.empty()) return out;
  // Closed-tree hiding (DOM §2.2 composedPath steps 5-12) is the dom-events
  // package; the skeleton returns every invocation target.
  for (const PathItem& item : path_) out.push_back(item.invocationTarget.get());
  return out;
}

void Event::resetAfterDispatch() {
  dispatching_ = false;
  stopPropagation_ = stopImmediate_ = false;
  phase_ = kNone;
  currentTarget_ = nullptr;
  path_.clear();
}

void Event::traceJS(JSTracer&) const {}
void CustomEvent::initCustomEvent(const AtomicString& type, bool bubbles, bool cancelable, JSValueSlot detail) {
  // DOM §2.4: no-op while dispatching.
  if (dispatchFlag()) return;
  initEvent(type, bubbles, cancelable);
  detail_ = std::move(detail);
}

void CustomEvent::traceJS(JSTracer& tracer) const {
  Event::traceJS(tracer);
  tracer.trace(detail_);
}

// --- EventTarget ----------------------------------------------------------------------------

AddEventListenerOptions::AddEventListenerOptions() = default;
AddEventListenerOptions::AddEventListenerOptions(const AddEventListenerOptions&) = default;
AddEventListenerOptions& AddEventListenerOptions::operator=(const AddEventListenerOptions&) = default;
AddEventListenerOptions::~AddEventListenerOptions() = default;
RegisteredListener::RegisteredListener() = default;
RegisteredListener::RegisteredListener(const RegisteredListener&) = default;
RegisteredListener::RegisteredListener(RegisteredListener&&) noexcept = default;
RegisteredListener& RegisteredListener::operator=(const RegisteredListener&) = default;
RegisteredListener& RegisteredListener::operator=(RegisteredListener&&) noexcept = default;
RegisteredListener::~RegisteredListener() = default;

EventTarget::~EventTarget() = default;

void EventTarget::addEventListener(const AtomicString& type, RefPtr<EventListener> listener, const AddEventListenerOptions& options) {
  if (!listener) return;
  if (options.signal && options.signal->aborted()) return;
  for (const RegisteredListener& l : listeners_)
    if (l.type == type && l.capture == options.capture && l.callback->matches(*listener)) return;
  RegisteredListener reg;
  reg.type = type;
  reg.callback = listener;
  reg.capture = options.capture;
  reg.passive = options.passive;
  reg.once = options.once;
  reg.signal = options.signal;
  listeners_.push_back(std::move(reg));
  if (options.signal) {
    EventListener* raw = listener.get();
    bool capture = options.capture;
    options.signal->addAlgorithm([this, type, raw, capture] { removeEventListener(type, *raw, capture); });
  }
}

void EventTarget::addEventListener(const AtomicString& type, RefPtr<EventListener> listener, bool capture) {
  AddEventListenerOptions o;
  o.capture = capture;
  addEventListener(type, std::move(listener), o);
}

void EventTarget::removeEventListener(const AtomicString& type, const EventListener& listener, bool capture) {
  for (auto it = listeners_.begin(); it != listeners_.end(); ++it) {
    if (it->type == type && it->capture == capture && it->callback->matches(listener)) {
      it->removed = true;
      if (dispatchDepth_ == 0) listeners_.erase(it);
      return;
    }
  }
}

bool EventTarget::hasEventListeners(const AtomicString& type) const {
  for (const RegisteredListener& l : listeners_)
    if (l.type == type && !l.removed) return true;
  return false;
}

void EventTarget::removeAllEventListeners() {
  if (dispatchDepth_ == 0)
    listeners_.clear();
  else
    for (auto& l : listeners_) l.removed = true;
}

void EventTarget::traceJS(JSTracer& tracer) const {
  for (const RegisteredListener& l : listeners_)
    if (l.callback) l.callback->traceJS(tracer);
}

bool EventTarget::dispatchSimpleEvent(const AtomicString& type, bool bubbles, bool cancelable) {
  RefPtr<Event> event = Event::create(type, bubbles, cancelable);
  return dispatchEvent(*event);
}

bool EventTarget::dispatchEvent(Event& event, ExceptionState& es) {
  if (event.dispatchFlag() || !event.initializedFlag()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The event is already being dispatched.");
    return false;
  }
  event.setTrusted(false);
  return dispatchEvent(event);
}

namespace {

// Invokes the listeners of `target` for `event` in the given phase (DOM "inner invoke").
void innerInvoke(EventTarget& target, Event& event, uint16_t phase, bool& legacyOutputDidListenersThrow) {
  std::vector<RegisteredListener>& listeners = const_cast<std::vector<RegisteredListener>&>(target.listeners());
  // Snapshot indices: listeners added during dispatch are not invoked.
  size_t count = listeners.size();
  for (size_t i = 0; i < count && i < listeners.size(); ++i) {
    RegisteredListener& l = listeners[i];
    if (l.removed || l.type != event.type()) continue;
    if (phase == Event::kCapturingPhase && !l.capture) continue;
    if (phase == Event::kBubblingPhase && l.capture) continue;
    if (l.once) l.removed = true;
    RefPtr<EventListener> callback = l.callback;
    bool passive = l.passive;
    event.setInPassiveListener(passive);
    callback->handleEvent(target, event);
    event.setInPassiveListener(false);
    if (event.stopImmediatePropagationFlag()) break;
  }
  (void)legacyOutputDidListenersThrow;
}

void invoke(Event::PathItem& item, Event& event, uint16_t phase) {
  // Set target to the nearest shadow-adjusted target at or before this item.
  event.setCurrentTarget(item.invocationTarget.get());
  if (event.stopPropagationFlag()) return;
  bool dummy = false;
  innerInvoke(*item.invocationTarget, event, phase, dummy);
  // Compact removed listeners once dispatch for this target finished.
}

}  // namespace

bool EventTarget::dispatchEvent(Event& event) {
  RefPtr<EventTarget> protect(this);
  event.setDispatchFlag(true);
  event.clearPath();
  // Build the path: target then "get the parent" chain.
  std::vector<EventTarget*> chain;
  for (EventTarget* t = this; t; t = t->eventParent(event)) {
    if (std::find(chain.begin(), chain.end(), t) != chain.end()) break;  // guard against cycles
    chain.push_back(t);
  }
  // Retargeting: the target seen by listeners is the original target unless
  // it lives in a shadow tree the listener's node cannot see (dom-events package
  // refines this per path item).
  event.setTarget(this);
  for (EventTarget* t : chain) {
    Event::PathItem item;
    item.invocationTarget = t;
    item.shadowAdjustedTarget = this;
    event.path().push_back(std::move(item));
  }
  auto& path = event.path();
  bool activation = hasActivationBehavior() && event.type() == "click" && event.isMouseEvent();
  if (activation) legacyPreActivationBehavior();
  for (auto& item : path) ++item.invocationTarget->dispatchDepth_;
  // Capturing phase: from the last (root) down to the target.
  for (size_t i = path.size(); i-- > 0;) {
    if (event.stopPropagationFlag()) break;
    uint16_t phase = i == 0 ? Event::kAtTarget : Event::kCapturingPhase;
    event.setPhase(phase);
    // At target, capture listeners fire first (DOM 2021 change), bubble listeners in the next loop.
    if (phase == Event::kAtTarget) {
      event.setCurrentTarget(path[i].invocationTarget.get());
      bool dummy = false;
      innerInvoke(*path[i].invocationTarget, event, Event::kCapturingPhase, dummy);
    } else {
      invoke(path[i], event, phase);
    }
  }
  // Target (non-capture) and bubbling phase.
  for (size_t i = 0; i < path.size(); ++i) {
    if (event.stopPropagationFlag()) break;
    if (i == 0) {
      event.setPhase(Event::kAtTarget);
      event.setCurrentTarget(path[i].invocationTarget.get());
      bool dummy = false;
      innerInvoke(*path[i].invocationTarget, event, Event::kBubblingPhase, dummy);
    } else if (event.bubbles()) {
      event.setPhase(Event::kBubblingPhase);
      invoke(path[i], event, Event::kBubblingPhase);
    }
  }
  for (auto& item : path) {
    EventTarget* t = item.invocationTarget.get();
    if (--t->dispatchDepth_ == 0) {
      auto& ls = t->listeners_;
      ls.erase(std::remove_if(ls.begin(), ls.end(), [](const RegisteredListener& l) { return l.removed; }), ls.end());
    }
  }
  if (activation) {
    if (event.defaultPrevented())
      legacyCanceledActivationBehavior();
    else
      activationBehavior(event);
  }
  bool result = !event.defaultPrevented();
  event.resetAfterDispatch();
  return result;
}

}  // namespace web::dom
