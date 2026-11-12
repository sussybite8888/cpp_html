// EventTarget, Event and the dispatch algorithm (DOM §2.2-§2.10): event
// paths through shadow trees, retargeting of target and relatedTarget,
// closed-tree hiding in composedPath(), passive/once/signal listeners,
// activation behaviour with legacy pre-activation, and the legacy
// webkit-prefixed type fallback.
#include <algorithm>

#include "base/time.h"
#include "dom/abort_controller.h"
#include "dom/document.h"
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
  // DOM §2.2 initEvent(): no-op while dispatching; otherwise "initialize".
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
  // DOM §2.2 composedPath(): the path seen from currentTarget, hiding the
  // insides of closed shadow trees the current target cannot see.
  std::vector<EventTarget*> composed;
  if (path_.empty() || !currentTarget_) return composed;
  composed.push_back(currentTarget_);
  int currentTargetIndex = 0, currentTargetHiddenSubtreeLevel = 0;
  for (int index = static_cast<int>(path_.size()) - 1; index >= 0; --index) {
    if (path_[index].rootOfClosedTree) ++currentTargetHiddenSubtreeLevel;
    if (path_[index].invocationTarget.get() == currentTarget_) {
      currentTargetIndex = index;
      break;
    }
    if (path_[index].slotInClosedTree) --currentTargetHiddenSubtreeLevel;
  }
  int currentHiddenLevel = currentTargetHiddenSubtreeLevel, maxHiddenLevel = currentTargetHiddenSubtreeLevel;
  for (int index = currentTargetIndex - 1; index >= 0; --index) {
    if (path_[index].rootOfClosedTree) ++currentHiddenLevel;
    if (currentHiddenLevel <= maxHiddenLevel) composed.insert(composed.begin(), path_[index].invocationTarget.get());
    if (path_[index].slotInClosedTree) {
      --currentHiddenLevel;
      maxHiddenLevel = std::min(maxHiddenLevel, currentHiddenLevel);
    }
  }
  currentHiddenLevel = maxHiddenLevel = currentTargetHiddenSubtreeLevel;
  for (size_t index = currentTargetIndex + 1; index < path_.size(); ++index) {
    if (path_[index].slotInClosedTree) ++currentHiddenLevel;
    if (currentHiddenLevel <= maxHiddenLevel) composed.push_back(path_[index].invocationTarget.get());
    if (path_[index].rootOfClosedTree) {
      --currentHiddenLevel;
      maxHiddenLevel = std::min(maxHiddenLevel, currentHiddenLevel);
    }
  }
  return composed;
}

void Event::resetAfterDispatch() {
  dispatching_ = false;
  stopPropagation_ = stopImmediate_ = false;
  phase_ = kNone;
  currentTarget_ = nullptr;
  path_.clear();
}

void Event::traceJS(JSTracer& tracer) const { tracer.trace(target_); }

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

EventTarget::~EventTarget() {
  for (RegisteredListener& l : listeners_)
    if (l.signal && l.abortHandle) l.signal->removeAlgorithm(l.abortHandle);
}

bool EventTarget::defaultPassiveValue(const AtomicString& type) const {
  // DOM §2.7 "default passive value": touchstart/touchmove/wheel/mousewheel
  // on the window, the document, its document element or its body.
  if (type != "touchstart" && type != "touchmove" && type != "wheel" && type != "mousewheel") return false;
  if (isWindow()) return true;
  if (!isNode()) return false;
  const Node& node = static_cast<const Node&>(*this);
  const Document& doc = node.isDocumentNode() ? static_cast<const Document&>(node) : node.document();
  return &node == &doc || &node == doc.documentElement() || &node == doc.body();
}

void EventTarget::addEventListener(const AtomicString& type, RefPtr<EventListener> listener, const AddEventListenerOptions& options) {
  // DOM §2.7 "add an event listener".
  if (!listener) return;
  if (options.signal && options.signal->aborted()) return;
  for (const RegisteredListener& l : listeners_)
    if (!l.removed && l.type == type && l.capture == options.capture && l.callback->matches(*listener)) return;
  RegisteredListener reg;
  reg.type = type;
  reg.callback = listener;
  reg.capture = options.capture;
  reg.passive = options.passiveSpecified ? options.passive : defaultPassiveValue(type);
  reg.once = options.once;
  reg.signal = options.signal;
  if (options.signal) {
    // The abort steps remove exactly this registration; the handle is
    // dropped when the listener is removed or the target dies.
    EventListener* raw = listener.get();
    bool capture = options.capture;
    reg.abortHandle = options.signal->addAlgorithm([this, type, raw, capture] { removeEventListener(type, *raw, capture); });
  }
  listeners_.push_back(std::move(reg));
}

void EventTarget::addEventListener(const AtomicString& type, RefPtr<EventListener> listener, bool capture) {
  AddEventListenerOptions o;
  o.capture = capture;
  addEventListener(type, std::move(listener), o);
}

void EventTarget::removeListenerAt(size_t index) {
  // DOM §2.7 "remove an event listener": set removed, then drop it (later
  // when a dispatch is iterating this list).
  RegisteredListener& l = listeners_[index];
  l.removed = true;
  if (l.signal && l.abortHandle) {
    l.signal->removeAlgorithm(l.abortHandle);
    l.abortHandle = 0;
  }
  if (dispatchDepth_ == 0) {
    // Move the entry out before erasing: dropping its callback can finalize this target's own wrapper (a closure holding the
    // last reference), whose traceJS walks listeners_, so the vector must be consistent when the destructor runs.
    RegisteredListener dead = std::move(listeners_[index]);
    listeners_.erase(listeners_.begin() + static_cast<long>(index));
  }
}

void EventTarget::removeEventListener(const AtomicString& type, const EventListener& listener, bool capture) {
  for (size_t i = 0; i < listeners_.size(); ++i) {
    const RegisteredListener& l = listeners_[i];
    if (!l.removed && l.type == type && l.capture == capture && l.callback->matches(listener)) {
      removeListenerAt(i);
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
  for (size_t i = listeners_.size(); i-- > 0;)
    if (!listeners_[i].removed) removeListenerAt(i);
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
  // DOM §2.7 dispatchEvent().
  if (event.dispatchFlag() || !event.initializedFlag()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The event is already being dispatched.");
    return false;
  }
  event.setTrusted(false);
  return dispatchEvent(event);
}

// --- dispatch (DOM §2.9) -------------------------------------------------------------------

class EventDispatcher {
 public:
  // DOM "retarget A against B" for event targets.
  static EventTarget* retarget(EventTarget* a, EventTarget& b) {
    if (!a || !a->isNode() || !b.isNode()) return a;
    Node* n = static_cast<Node*>(a);
    return n->treeScope().retarget(*n, static_cast<Node&>(b));
  }

  static void appendToPath(Event& event, EventTarget& invocationTarget, EventTarget* shadowAdjustedTarget, EventTarget* relatedTarget,
                           bool slotInClosedTree) {
    // DOM "append to an event path".
    Event::PathItem item;
    item.invocationTarget = &invocationTarget;
    if (invocationTarget.isNode()) {
      auto& n = static_cast<Node&>(invocationTarget);
      item.invocationTargetInShadowTree = n.isInShadowTree();  // O(1): the root is a shadow root
      item.rootOfClosedTree = n.isShadowRoot() && static_cast<ShadowRoot&>(n).mode() == ShadowRootMode::Closed;
    }
    item.shadowAdjustedTarget = shadowAdjustedTarget;
    item.relatedTarget = relatedTarget;
    item.slotInClosedTree = slotInClosedTree;
    event.path().push_back(std::move(item));
  }

  // DOM "inner invoke"; returns whether a listener of the event's type exists.
  static bool innerInvoke(Event& event, EventTarget& target, size_t count, bool capturing, bool inShadowTree) {
    bool found = false;
    for (size_t i = 0; i < count && i < target.listeners_.size(); ++i) {
      if (target.listeners_[i].removed || target.listeners_[i].type != event.type()) continue;
      found = true;
      if (capturing != target.listeners_[i].capture) continue;
      RefPtr<EventListener> callback = target.listeners_[i].callback;
      bool passive = target.listeners_[i].passive;
      if (target.listeners_[i].once) target.removeListenerAt(i);
      if (passive) event.setInPassiveListener(true);
      // Steps 8-10: the Window's current event is this event while the listener runs, unless the invocation target is
      // in a shadow tree (window.event stays what it was); step 13 restores it.
      Document::CurrentEventHooks* hooks = Document::currentEventHooks();
      RefPtr<EventTarget> global = hooks ? hooks->windowForListener(*callback) : nullptr;
      Event* previous = global ? hooks->currentEvent(*global) : nullptr;
      if (global && !inShadowTree) hooks->setCurrentEvent(*global, &event);
      callback->handleEvent(target, event);
      if (global) hooks->setCurrentEvent(*global, previous);
      event.setInPassiveListener(false);
      if (event.stopImmediatePropagationFlag()) break;
    }
    return found;
  }

  // DOM "invoke".
  // `targetIndex`: the last struct at or before `index` with a shadow-adjusted target.
  static void invoke(Event& event, size_t index, size_t targetIndex, bool capturing) {
    auto& path = event.path();
    event.setTarget(path[targetIndex].shadowAdjustedTarget.get());
    event.setRelatedTarget(path[index].relatedTarget.get());
    if (event.stopPropagationFlag()) return;
    RefPtr<EventTarget> current = path[index].invocationTarget;
    event.setCurrentTarget(current.get());
    // Listeners added during this invoke are not run: clone by count.
    size_t count = current->listeners_.size();
    bool inShadowTree = path[index].invocationTargetInShadowTree;
    bool found = innerInvoke(event, *current, count, capturing, inShadowTree);
    if (found || !event.isTrusted()) return;
    // Legacy-prefixed types (DOM §2.10 invoke step 8).
    static const char* const kLegacy[][2] = {{"animationend", "webkitAnimationEnd"}, {"animationiteration", "webkitAnimationIteration"},
                                             {"animationstart", "webkitAnimationStart"}, {"transitionend", "webkitTransitionEnd"}};
    for (const auto& pair : kLegacy) {
      if (event.type() != pair[0]) continue;
      AtomicString original = event.type();
      event.setTypeForDispatch(AtomicString(pair[1]));
      innerInvoke(event, *current, count, capturing, inShadowTree);
      event.setTypeForDispatch(original);
      return;
    }
  }

  static bool dispatch(EventTarget& targetIn, Event& event) {
    RefPtr<EventTarget> target(&targetIn);
    RefPtr<Event> protectEvent(&event);
    event.setDispatchFlag(true);
    event.clearPath();
    targetIn.willDispatchEvent(event);
    RefPtr<EventTarget> originalRelatedTarget = event.relatedTarget();
    RefPtr<EventTarget> activationTarget;
    RefPtr<EventTarget> relatedTarget = retarget(originalRelatedTarget.get(), *target);
    bool clearTargets = false;
    if (target != relatedTarget || target == originalRelatedTarget) {
      appendToPath(event, *target, target.get(), relatedTarget.get(), false);
      bool isActivationEvent = event.isMouseEvent() && event.type() == "click";
      if (isActivationEvent && target->hasActivationBehavior()) activationTarget = target;
      Node* slottable = target->isNode() && static_cast<Node&>(*target).assignedSlotInternal() ? static_cast<Node*>(target.get()) : nullptr;
      bool slotInClosedTree = false;
      RefPtr<EventTarget> parent = target->eventParent(event);
      // Roots are tracked along the walk so a deep path costs O(depth):
      // parent's root only changes where the walk leaves a tree.
      auto rootOf = [](EventTarget* t) { return t && t->isNode() ? static_cast<Node*>(t)->treeRoot() : nullptr; };
      Node* targetRoot = rootOf(target.get());
      Node* parentRoot = rootOf(parent.get());
      size_t guard = 0;
      while (parent && ++guard < 1000000) {
        if (slottable) {
          slottable = nullptr;
          if (parentRoot && parentRoot->isShadowRoot() && static_cast<ShadowRoot*>(parentRoot)->mode() == ShadowRootMode::Closed)
            slotInClosedTree = true;
        }
        if (parent->isNode() && static_cast<Node&>(*parent).assignedSlotInternal()) slottable = static_cast<Node*>(parent.get());
        relatedTarget = retarget(originalRelatedTarget.get(), *parent);
        if (parent->isWindow() || (parentRoot && targetRoot && targetRoot->isShadowIncludingInclusiveAncestorOf(*parentRoot))) {
          if (isActivationEvent && event.bubbles() && !activationTarget && parent->hasActivationBehavior()) activationTarget = parent;
          appendToPath(event, *parent, nullptr, relatedTarget.get(), slotInClosedTree);
        } else if (parent == relatedTarget) {
          parent = nullptr;
        } else {
          target = parent;
          targetRoot = parentRoot;
          if (isActivationEvent && !activationTarget && target->hasActivationBehavior()) activationTarget = target;
          appendToPath(event, *parent, target.get(), relatedTarget.get(), slotInClosedTree);
        }
        if (parent) {
          RefPtr<EventTarget> next = parent->eventParent(event);
          bool sameTree = next && parent->isNode() && next.get() == static_cast<Node&>(*parent).parentNode();
          if (!sameTree) parentRoot = rootOf(next.get());
          parent = std::move(next);
        }
        slotInClosedTree = false;
      }
      auto& path = event.path();
      std::vector<size_t> targetIndex(path.size());
      for (size_t i = 0, last = 0; i < path.size(); ++i) targetIndex[i] = last = path[i].shadowAdjustedTarget ? i : last;
      for (size_t i = path.size(); i-- > 0;)
        if (path[i].shadowAdjustedTarget) {
          auto inShadowTree = [](EventTarget* t) { return t && t->isNode() && static_cast<Node*>(t)->isInShadowTree(); };
          clearTargets = inShadowTree(path[i].shadowAdjustedTarget.get()) || inShadowTree(path[i].relatedTarget.get());
          break;
        }
      if (activationTarget) activationTarget->legacyPreActivationBehavior();
      for (const auto& item : path) ++item.invocationTarget->dispatchDepth_;
      for (size_t i = path.size(); i-- > 0;) {
        event.setPhase(path[i].shadowAdjustedTarget ? Event::kAtTarget : Event::kCapturingPhase);
        invoke(event, i, targetIndex[i], true);
      }
      for (size_t i = 0; i < path.size(); ++i) {
        if (path[i].shadowAdjustedTarget) {
          event.setPhase(Event::kAtTarget);
        } else {
          if (!event.bubbles()) continue;
          event.setPhase(Event::kBubblingPhase);
        }
        invoke(event, i, targetIndex[i], false);
      }
      for (const auto& item : path) {
        EventTarget& t = *item.invocationTarget;
        if (--t.dispatchDepth_ == 0) {
          // Removed entries are moved out and destroyed after the vector is consistent again (see removeListenerAt).
          std::vector<RegisteredListener> dead;
          size_t keep = 0;
          for (size_t r = 0; r < t.listeners_.size(); ++r) {
            if (t.listeners_[r].removed) {
              dead.push_back(std::move(t.listeners_[r]));
            } else {
              if (keep != r) t.listeners_[keep] = std::move(t.listeners_[r]);
              ++keep;
            }
          }
          t.listeners_.erase(t.listeners_.begin() + static_cast<long>(keep), t.listeners_.end());
          dead.clear();
        }
      }
    }
    std::vector<Event::PathItem> keepPath = std::move(event.path());  // targets stay alive until the end
    event.resetAfterDispatch();
    if (clearTargets) {
      event.setTarget(nullptr);
      event.setRelatedTarget(nullptr);
    }
    if (activationTarget) {
      if (!event.defaultPrevented())
        activationTarget->activationBehavior(event);
      else
        activationTarget->legacyCanceledActivationBehavior();
    }
    targetIn.didDispatchEvent(event);
    return !event.defaultPrevented();
  }
};

bool EventTarget::dispatchEvent(Event& event) { return EventDispatcher::dispatch(*this, event); }

}  // namespace web::dom
