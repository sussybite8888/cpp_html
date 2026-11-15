// EventHandler, pointer side (docs/design/browser.md §7): mouse and wheel input to Pointer Events 3 and UI Events.
// Keyboard and composition input are in keyboard.cpp.
//
// Event order (checked against Chrome, tests/probes/browser-input-focus): boundary events when the target changes
// (pointerout, pointerleave..., pointerover, pointerenter..., then the mouse ones), then pointerdown/move/up and the
// compatibility mouse event; after the release mouseup, lostpointercapture, click (or auxclick), dblclick. Chrome
// behaviours kept on purpose:
//   * enter/leave go only to elements with a listener of that type, unless an ancestor node has a capturing one
//     (Blink's BoundaryEventDispatcher); a Window capture listener does not count.
//   * Boundary events caused by a press or release carry that button; the ones of a move carry -1 (pointer) and 0.
//   * click and auxclick (also for the secondary button) are PointerEvents with the click count as detail; a release
//     with a click count of 0 synthesizes no click.
//   * A press that starts in an iframe keeps the mouse in that frame until all buttons are up.
//   * A wheel with no non-passive listener on its path scrolls first and is dispatched, non-cancelable, at what is under
//     the mouse afterwards (the compositor scrolls before the main thread sees the event).
#include "browser/input/event_handler.h"

#include <algorithm>
#include <cmath>

#include "base/exception_state.h"
#include "browser/focus/focus_controller.h"
#include "browser/rendering.h"
#include "browser/frame.h"
#include "browser/page.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/events/ui_events.h"
#include "dom/geometry/dom_rect.h"
#include "dom/node_traversal.h"
#include "generated/css/keyword_ids.h"
#include "html/elements/forms/html_controls.h"
#include "html/elements/interactive/close_watcher.h"
#include "html/elements/interactive/html_dialog_element.h"
#include "html/elements/interactive/popover.h"
#include "html/frame_owner.h"
#include "layout/cssom_view.h"
#include "layout/layout_object.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/hit_test/hit_test.h"
#include "style/computed_style.h"

namespace web::browser {

namespace {

MouseSelectionHooks* gSelectionHooks = nullptr;

int buttonBit(int button) {
  switch (button) {
    case 0: return 1;
    case 1: return 4;
    case 2: return 2;
    case 3: return 8;
    case 4: return 16;
    default: return 0;
  }
}

dom::ModifierState modifierState(uint32_t modifiers) {
  dom::ModifierState m;
  m.shiftKey = modifiers & kModifierShift;
  m.ctrlKey = modifiers & kModifierControl;
  m.altKey = modifiers & kModifierAlt;
  m.metaKey = modifiers & kModifierMeta;
  return m;
}

// The element and its flat-tree ancestors (Blink's BuildAncestorChain, elements only).
std::vector<RefPtr<dom::Element>> ancestorChain(dom::Element* element) {
  std::vector<RefPtr<dom::Element>> chain;
  for (dom::Element* e = element; e && chain.size() < 4096; e = dom::FlatTreeTraversal::parentElement(*e)) chain.push_back(e);
  return chain;
}

bool hasCapturingListener(const dom::EventTarget& target, const AtomicString& type) {
  for (const dom::RegisteredListener& l : target.listeners())
    if (!l.removed && l.capture && l.type == type) return true;
  return false;
}

// MouseEvent.offsetX/Y (CSSOM View §10): relative to the padding edge of the target node's first box.
std::pair<double, double> resolveOffset(const dom::MouseEvent& event) {
  dom::EventTarget* target = event.target();
  if (!target || !target->isNode()) return {event.clientX(), event.clientY()};
  auto* node = static_cast<dom::Node*>(target);
  dom::Element* element = node->isElementNode() ? static_cast<dom::Element*>(node) : node->parentElement();
  if (!element || !element->isConnected()) return {event.clientX(), event.clientY()};
  element->document().updateStyleAndLayoutIfNeeded();
  RefPtr<dom::DOMRect> rect = layout::getBoundingClientRect(*element);
  if (!rect) return {event.clientX(), event.clientY()};
  double left = rect->x(), top = rect->y();
  if (element->layoutObject() && element->layoutObject()->isBox()) {
    auto* box = static_cast<layout::LayoutBox*>(element->layoutObject());
    if (const layout::PhysicalBoxFragment* fragment = box->firstFragment()) {
      left += fragment->borders().left.toDouble();
      top += fragment->borders().top.toDouble();
    }
  }
  return {event.clientX() - left, event.clientY() - top};
}

// The frame's offset in the main frame's viewport (screenX/Y: the headless window sits at the screen origin).
gfx::Point frameOffsetInRoot(Frame& frame) {
  gfx::Point offset;
  for (Frame* f = &frame; f && f->parent(); f = f->parent()) offset = offset + f->ownerContentOrigin();
  return offset;
}

bool isChildOf(Frame& parent, Frame* child) {
  if (!child) return false;
  for (const auto& c : parent.children())
    if (c.get() == child) return !child->isDetached();
  return false;
}

}  // namespace

EventHandler::EventHandler(Frame& frame) : frame_(frame) {
  static bool installed = false;
  if (!installed) {
    installed = true;
    dom::MouseEvent::setOffsetResolver(&resolveOffset);
  }
}

EventHandler::~EventHandler() { *alive_ = false; }

void EventHandler::setMouseSelectionHooks(MouseSelectionHooks* hooks) { gSelectionHooks = hooks; }

void EventHandler::documentDetached() {
  elementUnderMouse_ = nullptr;
  subframeUnderMouse_ = nullptr;
  capturingSubframe_ = nullptr;
  mousePressTarget_ = nullptr;
  elementUnderMouseChain_.clear();
  pendingCapture_ = capture_ = nullptr;
  spaceActivationTarget_ = nullptr;
  preventMouseEvents_ = selecting_ = composing_ = false;
  fakeMoveQueued_ = false;
}

dom::Element* EventHandler::elementUnderMouse() const { return elementUnderMouse_.get(); }

// --- hit testing ---------------------------------------------------------------------------------------------------

// The element under `position` (paint::hitTest over this frame's layers). When it is an iframe with a document, the
// child frame and the position in its viewport are returned too.
RefPtr<dom::Element> EventHandler::hitTest(gfx::Point position, Frame** childFrame, gfx::Point* childPosition) {
  if (childFrame) *childFrame = nullptr;
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc || frame_.isDetached() || !frame_.hasLayoutView()) return nullptr;
  frame_.updateStyleAndLayout();
  if (frame_.isDetached() || frame_.document() != doc || !frame_.hasLayoutView()) return nullptr;
  if (!std::isfinite(position.x) || !std::isfinite(position.y)) return nullptr;
  gfx::IntSize viewport = frame_.frameViewportSize();
  if (position.x < 0 || position.y < 0 || position.x >= viewport.width || position.y >= viewport.height)
    return nullptr;
  paint::HitTestRequest request;
  request.flags = paint::HitTestRequest::ReadOnly | paint::HitTestRequest::Active;
  paint::HitTestResult result;
  paint::hitTest(frame_.layoutView(), gfx::LayoutPoint(gfx::LayoutUnit(position.x), gfx::LayoutUnit(position.y)), request,
                 result);
  RefPtr<dom::Element> element = result.innerElement;
  if (!element && result.innerNode) element = result.innerNode->parentElement();
  if (!element || !element->isConnected() || &element->document() != doc.get()) element = doc->documentElement();
  if (!element) return nullptr;
  if (auto* owner = dynamic_cast<html::HTMLFrameOwnerElement*>(element.get()); owner && childFrame) {
    Frame* child = frame_.childFor(*owner);
    if (child && child->document() && child->hasLayoutView() && !child->isDetached()) {
      gfx::Point local = position - child->ownerContentOrigin();
      gfx::IntSize size = child->frameViewportSize();
      if (local.x >= 0 && local.y >= 0 && local.x < size.width && local.y < size.height) {
        *childFrame = child;
        if (childPosition) *childPosition = local;
      }
    }
  }
  return element;
}

// --- events --------------------------------------------------------------------------------------------------------

// UI Events §4.3 MouseEvent and Pointer Events 3 §4 (pointerId 1, "mouse", primary, pressure 0.5 while a button is
// held). Coordinates: client = the frame viewport, page = client + the viewport scroll, screen = the root viewport.
bool EventHandler::dispatchMouseEvent(const char* type, dom::EventTarget& target, const PlatformMouseEvent& e, int button,
                                      int buttons, int detail, bool cancelable, dom::EventTarget* related,
                                      bool pointerEvent) {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc) return true;
  AtomicString name(type);
  const std::string_view t(type);
  const bool boundaryNoBubble = t.ends_with("enter") || t.ends_with("leave");
  const bool captureEvent = t == "gotpointercapture" || t == "lostpointercapture";
  dom::PointerEvent::Init init;
  init.bubbles = !boundaryNoBubble;
  init.cancelable = cancelable;
  init.composed = !boundaryNoBubble && !captureEvent;
  init.view = doc->windowEventTarget();
  init.detail = detail;
  static_cast<dom::ModifierState&>(init) = modifierState(e.modifiers);
  gfx::Point screen = e.position + frameOffsetInRoot(frame_);
  init.clientX = e.position.x;
  init.clientY = e.position.y;
  init.screenX = screen.x;
  init.screenY = screen.y;
  init.button = static_cast<short>(button);
  init.buttons = static_cast<unsigned short>(buttons);
  init.relatedTarget = related;
  if (t == "mousemove" || t == "pointermove") {
    init.movementX = hasMousePosition_ ? e.position.x - lastMousePosition_.x : 0;
    init.movementY = hasMousePosition_ ? e.position.y - lastMousePosition_.y : 0;
  }
  RefPtr<dom::MouseEvent> event;
  if (pointerEvent) {
    init.pointerId = kMousePointerId;
    init.pointerType = String("mouse");
    init.isPrimary = true;
    init.width = init.height = 1;
    init.pressure = buttons ? 0.5 : 0;
    event = makeRef<dom::PointerEvent>(name, init);
  } else {
    event = makeRef<dom::MouseEvent>(name, static_cast<const dom::MouseEvent::Init&>(init));
  }
  gfx::Point scroll = frame_.hasLayoutView() ? frame_.layoutView().viewportScroller().scrollOffset() : gfx::Point();
  event->setPageOffset(scroll.x, scroll.y);
  if (pointerEvent && (t == "pointerdown" || t == "pointerup")) beforeTrustedPointerEvent(*event, t == "pointerdown");
  return target.dispatchEvent(*event);
}

bool EventHandler::dispatchPointerEvent(const char* type, dom::Element& target, const PlatformMouseEvent& e, int button,
                                        int buttons, bool cancelable, dom::Element* related) {
  return dispatchMouseEvent(type, target, e, button, buttons, 0, cancelable, related, true);
}

// HTML §6.4.3 "activation notification" before an activation-triggering event (mousedown/pointerdown of a mouse,
// keydown), and the close watcher manager's user activation.
void EventHandler::notifyUserActivation() {
  if (Window* w = frame_.windowIfExists()) w->notifyUserActivation();
  if (dom::Document* doc = frame_.document()) html::CloseWatcherManager::of(*doc).notifyUserActivation();
}

namespace {
// HTML §4.11.4 light dismiss: whether the event's point lies outside the dialog's border box (on its ::backdrop).
bool pointOutsideDialog(dom::Event& event, html::HTMLDialogElement& dialog) {
  if (!event.isMouseEvent()) return false;
  auto& mouse = static_cast<dom::MouseEvent&>(event);
  RefPtr<dom::DOMRect> rect = layout::getBoundingClientRect(dialog);
  if (!rect) return true;
  return mouse.clientX() < rect->x() || mouse.clientY() < rect->y() || mouse.clientX() >= rect->x() + rect->width() ||
         mouse.clientY() >= rect->y() + rect->height();
}
}  // namespace

// HTML §6.12.? "light dismiss open popovers" and §4.11.4 "light dismiss open dialogs" for trusted pointerdown/pointerup,
// before the event is dispatched (the target is set first, as both algorithms read it).
void EventHandler::beforeTrustedPointerEvent(dom::Event& event, bool) {
  if (!event.target()) return;
  html::lightDismissOpenPopovers(event);
  html::lightDismissOpenDialogs(event, &pointOutsideDialog);
}

// --- boundary events -----------------------------------------------------------------------------------------------

// UI Events §4.3.3.2 / Pointer Events 3 §4.1.3: out at the old target, leave on its exited ancestors (child first), over
// at the new one, enter on the entered ancestors (parent first). The hover chain follows the new target.
void EventHandler::updateBoundary(dom::Element* newTargetIn, const PlatformMouseEvent& e, int pointerButton) {
  RefPtr<dom::Element> newTarget(newTargetIn);
  RefPtr<dom::Element> old = elementUnderMouse_;
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc || old == newTarget) return;
  elementUnderMouse_ = newTarget;
  doc->setHoverElement(newTarget);
  const bool oldValid = old && old->isConnected() && &old->document() == doc.get();
  std::vector<RefPtr<dom::Element>> oldChain;
  if (oldValid) {
    oldChain = ancestorChain(old.get());
  } else {
    // A removed target gets no out/leave; its former ancestors still in the document stay entered (Chrome sends no
    // enter to them again, tests/probes/browser-input-focus/remove-on-mousedown).
    for (const auto& a : elementUnderMouseChain_)
      if (a->isConnected() && &a->document() == doc.get()) oldChain.push_back(a);
  }
  std::vector<RefPtr<dom::Element>> newChain = ancestorChain(newTarget.get());
  elementUnderMouseChain_ = newChain;
  size_t exited = oldChain.size(), entered = newChain.size();
  while (exited > 0 && entered > 0 && oldChain[exited - 1] == newChain[entered - 1]) {
    --exited;
    --entered;
  }
  int mouseButton = std::max(pointerButton, 0);
  struct Kind {
    const char *out, *leave, *over, *enter;
    bool pointer;
  };
  const Kind kinds[] = {{"pointerout", "pointerleave", "pointerover", "pointerenter", true},
                        {"mouseout", "mouseleave", "mouseover", "mouseenter", false}};
  for (const Kind& k : kinds) {
    int button = k.pointer ? pointerButton : mouseButton;
    AtomicString leaveType(k.leave), enterType(k.enter);
    bool exitCapturing = false, enterCapturing = false;
    for (const auto& a : oldChain) exitCapturing = exitCapturing || hasCapturingListener(*a, leaveType);
    for (const auto& a : newChain) enterCapturing = enterCapturing || hasCapturingListener(*a, enterType);
    if (oldValid && old->isConnected())
      dispatchMouseEvent(k.out, *old, e, button, e.buttons, 0, true, newTarget.get(), k.pointer);
    for (size_t i = 0; i < exited; ++i)
      if (oldChain[i]->isConnected() && (exitCapturing || oldChain[i]->hasEventListeners(leaveType)))
        dispatchMouseEvent(k.leave, *oldChain[i], e, button, e.buttons, 0, false, newTarget.get(), k.pointer);
    if (newTarget && newTarget->isConnected())
      dispatchMouseEvent(k.over, *newTarget, e, button, e.buttons, 0, true, oldValid ? old.get() : nullptr, k.pointer);
    for (size_t i = entered; i-- > 0;)
      if (enterCapturing || newChain[i]->hasEventListeners(enterType))
        dispatchMouseEvent(k.enter, *newChain[i], e, button, e.buttons, 0, false, oldValid ? old.get() : nullptr, k.pointer);
  }
}

// The mouse left this frame (into another frame, or out of the window). `e` is in this frame's coordinates.
void EventHandler::leaveFrame(const PlatformMouseEvent& e) {
  if (subframeUnderMouse_ && isChildOf(frame_, subframeUnderMouse_)) leaveSubframe(e);
  subframeUnderMouse_ = nullptr;
  mouseInside_ = false;
  if (elementUnderMouse_) updateBoundary(nullptr, e, -1);
}

void EventHandler::leaveSubframe(const PlatformMouseEvent& e) {
  Frame* child = subframeUnderMouse_;
  subframeUnderMouse_ = nullptr;
  if (!isChildOf(frame_, child)) return;
  PlatformMouseEvent inner = e;
  inner.position = e.position - child->ownerContentOrigin();
  child->eventHandler().leaveFrame(inner);
}

// --- pointer capture (Pointer Events 3 §10) ------------------------------------------------------------------------

void EventHandler::setPointerCapture(dom::Element& element, int pointerId, ExceptionState& es) {
  // §10.1 "set pointer capture": an unknown pointer, a disconnected element, then a pointer without active buttons.
  if (pointerId != kMousePointerId) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "No active pointer with the given id is found.");
    return;
  }
  if (!element.isConnected()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "InvalidStateError");
    return;
  }
  if (buttons_ == 0) return;
  pendingCapture_ = &element;
}

void EventHandler::releasePointerCapture(dom::Element& element, int pointerId, ExceptionState& es) {
  if (pointerId != kMousePointerId) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "No active pointer with the given id is found.");
    return;
  }
  if (!hasPointerCapture(element, pointerId)) return;
  pendingCapture_ = nullptr;
}

bool EventHandler::hasPointerCapture(const dom::Element& element, int pointerId) const {
  return pointerId == kMousePointerId && pendingCapture_.get() == &element;
}

dom::Element* EventHandler::captureTarget() const {
  dom::Document* doc = frame_.document();
  if (capture_ && capture_->isConnected() && doc && &capture_->document() == doc) return capture_.get();
  return nullptr;
}

// §10.4 "process pending pointer capture": lostpointercapture at the old override (the document once it left the
// tree), gotpointercapture at the new one.
void EventHandler::processPendingPointerCapture(const PlatformMouseEvent& e) {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc) return;
  if (pendingCapture_ && (!pendingCapture_->isConnected() || &pendingCapture_->document() != doc.get())) pendingCapture_ = nullptr;
  int button = e.type == PlatformMouseEvent::Move ? -1 : e.button;
  if (capture_ && capture_ != pendingCapture_) {
    RefPtr<dom::Element> old = std::move(capture_);
    capture_ = nullptr;
    if (old->isConnected() && &old->document() == doc.get())
      dispatchPointerEvent("lostpointercapture", *old, e, button, e.buttons, false);
    else
      dispatchMouseEvent("lostpointercapture", *doc, e, button, e.buttons, 0, false, nullptr, true);
  }
  if (pendingCapture_ && pendingCapture_ != capture_) {
    capture_ = pendingCapture_;
    RefPtr<dom::Element> target = capture_;
    dispatchPointerEvent("gotpointercapture", *target, e, button, e.buttons, false);
  }
}

// --- mouse ---------------------------------------------------------------------------------------------------------

bool EventHandler::handleMouse(const PlatformMouseEvent& input) {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc || frame_.isDetached() || frame_.page().isTornDown()) return false;
  std::weak_ptr<bool> alive = alive_;
  PlatformMouseEvent e = input;
  if (e.type == PlatformMouseEvent::Enter) e.type = PlatformMouseEvent::Move;
  if (!std::isfinite(e.position.x) || !std::isfinite(e.position.y)) return false;
  if (e.type == PlatformMouseEvent::Leave) {
    leaveFrame(e);
    lastMousePosition_ = e.position;
    hasMousePosition_ = false;
    buttons_ = 0;
    return false;
  }
  mouseInside_ = true;
  // A capture target that left the document releases the capture (lostpointercapture at the document).
  if (capture_ && !captureTarget()) {
    pendingCapture_ = nullptr;
    processPendingPointerCapture(e);
    if (alive.expired() || frame_.isDetached()) return false;
  }
  // Pointer Events 3 §10.4: pending capture is processed before the next pointer event, so the target follows it.
  if (pendingCapture_ != capture_) {
    processPendingPointerCapture(e);
    if (alive.expired() || frame_.isDetached()) return false;
  }
  Frame* child = nullptr;
  gfx::Point childPosition;
  RefPtr<dom::Element> target;
  if (capturingSubframe_ && isChildOf(frame_, capturingSubframe_) && e.type != PlatformMouseEvent::Down && !captureTarget()) {
    child = capturingSubframe_;
    childPosition = e.position - child->ownerContentOrigin();
    target = child->owner();
  } else if (dom::Element* captured = captureTarget()) {
    target = captured;
  } else {
    target = hitTest(e.position, &child, &childPosition);
  }
  if (alive.expired() || frame_.isDetached()) return false;
  if (child) {
    // This frame sees the iframe element (on moves: Blink passes presses and releases straight to the subframe, and
    // the parent's boundary follows at its next hover update); the child gets the event at its own coordinates.
    if (e.type == PlatformMouseEvent::Move) {
      updateBoundary(target.get(), e, -1);
      if (alive.expired() || frame_.isDetached() || !isChildOf(frame_, child)) return false;
    } else {
      fakeMoveQueued_ = true;
    }
    if (subframeUnderMouse_ && subframeUnderMouse_ != child) leaveSubframe(e);
    if (alive.expired() || frame_.isDetached() || !isChildOf(frame_, child)) return false;
    subframeUnderMouse_ = child;
    if (e.type == PlatformMouseEvent::Down) capturingSubframe_ = child;
    if (e.type == PlatformMouseEvent::Up && e.buttons == 0) capturingSubframe_ = nullptr;
    lastMousePosition_ = e.position;
    hasMousePosition_ = true;
    buttons_ = e.buttons;
    PlatformMouseEvent inner = e;
    inner.position = childPosition;
    return child->eventHandler().handleMouse(inner);
  }
  if (subframeUnderMouse_) {
    leaveSubframe(e);
    if (alive.expired() || frame_.isDetached()) return false;
  }
  if (e.type == PlatformMouseEvent::Up && e.buttons == 0) capturingSubframe_ = nullptr;
  buttons_ = e.buttons;  // setPointerCapture from a pointerdown listener sees the pressed button
  if (!target && (e.buttons != 0 || e.type == PlatformMouseEvent::Up) && (mousePressTarget_ || buttons_ != 0)) {
    // A drag that leaves the viewport stays with the document (Blink keeps the mouse with the frame of the press):
    // the root element takes the events, at coordinates outside the viewport.
    target = doc->documentElement();
  }
  if (!target && e.type == PlatformMouseEvent::Move) {
    // Outside the viewport: the pointer left the content (out and leave events, no move).
    updateBoundary(nullptr, e, -1);
    lastMousePosition_ = e.position;
    return false;
  }
  bool consumed = target ? dispatchMouseInFrame(e, target) : false;
  if (alive.expired()) return consumed;
  lastMousePosition_ = e.position;
  hasMousePosition_ = true;
  buttons_ = e.buttons;
  return consumed;
}

// The pointer and mouse events of one platform event at `targetIn` in this frame (Pointer Events 3 §11 "compatibility
// mapping with mouse events").
bool EventHandler::dispatchMouseInFrame(const PlatformMouseEvent& e, RefPtr<dom::Element> target) {
  RefPtr<dom::Document> doc = frame_.document();
  std::weak_ptr<bool> alive = alive_;
  auto gone = [&] { return alive.expired() || frame_.isDetached() || frame_.document() != doc; };
  auto retarget = [&] {
    // A handler removed the target: the events that follow go to what is under the mouse now.
    if (target->isConnected() && &target->document() == doc.get()) return true;
    if (dom::Element* captured = captureTarget()) target = captured;
    else target = hitTest(e.position, nullptr, nullptr);
    return target && !gone();
  };
  const int bit = buttonBit(e.button);
  bool consumed = false;
  switch (e.type) {
    case PlatformMouseEvent::Move: {
      updateBoundary(target.get(), e, -1);
      if (gone() || !retarget()) return false;
      consumed |= !dispatchPointerEvent("pointermove", *target, e, -1, e.buttons, true);
      if (gone() || !retarget()) return consumed;
      if (!preventMouseEvents_) consumed |= !dispatchMouseEvent("mousemove", *target, e, 0, e.buttons, 0, true);
      if (gone()) return consumed;
      if (selecting_ && (e.buttons & 1) && gSelectionHooks) gSelectionHooks->mouseDragged(frame_, e.position);
      updateCursor(target.get());
      return consumed;
    }
    case PlatformMouseEvent::Down: {
      const bool firstButton = (e.buttons & ~bit) == 0;
      updateBoundary(target.get(), e, e.button);
      if (gone() || !retarget()) return false;
      notifyUserActivation();
      if (firstButton) {
        bool pointerDownOk = dispatchPointerEvent("pointerdown", *target, e, e.button, e.buttons, true);
        if (!pointerDownOk) preventMouseEvents_ = true;  // Pointer Events 3 §11: no mouse events until all are up
        consumed |= !pointerDownOk;
      } else {
        // A chorded button press is a pointermove with the changed button (§4.1.3.3).
        consumed |= !dispatchPointerEvent("pointermove", *target, e, e.button, e.buttons, true);
      }
      if (gone() || !retarget()) return consumed;
      bool mouseDownOk = true;
      if (!preventMouseEvents_) mouseDownOk = dispatchMouseEvent("mousedown", *target, e, e.button, e.buttons, e.clickCount, true);
      consumed |= !mouseDownOk;
      if (gone()) return consumed;
      // Blink keeps one press: a chorded press replaces the click target and count of the first.
      mousePressTarget_ = target;
      mousePressButton_ = e.button;
      clickCount_ = e.clickCount;
      if (mouseDownOk) {
        // Default actions of mousedown: focus (any button, as Chrome), :active and text selection for the main button.
        FocusController& focus = frame_.page().focusController();
        RefPtr<dom::Element> keep = target;
        focus.focusForMouseDown(frame_, target.get());
        if (gone()) return consumed;
        if (e.button == 0) {
          doc->setActiveHoverElement(target);
          if (gSelectionHooks) {
            selecting_ = true;
            gSelectionHooks->mousePressed(frame_, target.get(), e.position, e.clickCount, e.modifiers);
            if (gone()) return consumed;
          }
        }
      }
      // UI Events §4.3.4: contextmenu after the secondary button's mousedown (macOS; not cancelled by mousedown).
      if (e.button == 2 && retarget()) {
        consumed |= !dispatchMouseEvent("contextmenu", *target, e, e.button, e.buttons, 0, true, nullptr, true);
        if (gone()) return consumed;
      }
      updateCursor(target.get());
      return consumed;
    }
    case PlatformMouseEvent::Up: {
      const bool lastButton = e.buttons == 0;
      updateBoundary(target.get(), e, e.button);
      if (gone() || !retarget()) return false;
      if (lastButton)
        consumed |= !dispatchPointerEvent("pointerup", *target, e, e.button, e.buttons, true);
      else
        consumed |= !dispatchPointerEvent("pointermove", *target, e, e.button, e.buttons, true);
      if (gone() || !retarget()) return consumed;
      // The mouseup's detail is the click count of the press it ends (0 once a click consumed it, Blink's click_count_).
      if (!preventMouseEvents_) consumed |= !dispatchMouseEvent("mouseup", *target, e, e.button, e.buttons, clickCount_, true);
      if (gone()) return consumed;
      bool captureReleased = false;
      if (lastButton) {
        // §10.5 implicit release after pointerup (Chrome fires lostpointercapture after the mouseup).
        pendingCapture_ = nullptr;
        captureReleased = capture_ != nullptr;
        processPendingPointerCapture(e);
        if (gone()) return consumed;
      }
      dispatchClick(*target, e);
      if (gone()) return consumed;
      if (e.button == 0) doc->setActiveHoverElement(nullptr);
      if (selecting_ && e.button == 0) {
        selecting_ = false;
        if (gSelectionHooks) gSelectionHooks->mouseReleased(frame_, e.position);
        if (gone()) return consumed;
      }
      if (lastButton) preventMouseEvents_ = false;
      if (captureReleased) {
        // The pointer is over whatever is under it again (Chrome updates the boundary at once, with the release's button).
        RefPtr<dom::Element> under = hitTest(e.position, nullptr, nullptr);
        if (gone()) return consumed;
        if (under) updateBoundary(under.get(), e, e.button);
        if (gone()) return consumed;
        target = under ? under : target;
      }
      updateCursor(target.get());
      return consumed;
    }
    default:
      return false;
  }
}

// UI Events §4.3.3.1: click (main button) or auxclick (the others) at the nearest common inclusive ancestor of the press
// and release targets; dblclick after a click with a click count of 2.
void EventHandler::dispatchClick(dom::Element& releaseTarget, const PlatformMouseEvent& e) {
  RefPtr<dom::Element> press = std::move(mousePressTarget_);
  mousePressTarget_ = nullptr;
  const int count = clickCount_;
  if (!press) return;
  clickCount_ = 0;
  if (e.clickCount <= 0 || count <= 0 || mousePressButton_ != e.button) return;
  // A press target that left the document has no common ancestor with the release target: no click (Chrome,
  // tests/probes/browser-input-focus/remove-on-mousedown).
  if (!press->isConnected() || &press->document() != &releaseTarget.document()) return;
  std::vector<RefPtr<dom::Element>> releaseChain = ancestorChain(&releaseTarget);
  std::vector<RefPtr<dom::Element>> anchorChain = ancestorChain(press.get());
  RefPtr<dom::Element> common;
  for (const auto& a : releaseChain) {
    if (std::find(anchorChain.begin(), anchorChain.end(), a) != anchorChain.end()) {
      common = a;
      break;
    }
  }
  if (!common) return;
  std::weak_ptr<bool> alive = alive_;
  bool clickOk = dispatchMouseEvent(e.button == 0 ? "click" : "auxclick", *common, e, e.button, e.buttons, count, true,
                                    nullptr, true);
  if (alive.expired() || frame_.isDetached()) return;
  if (clickOk && e.button == 0) focusLabeledControl(*common);
  if (alive.expired() || frame_.isDetached()) return;
  if (e.button == 0 && count == 2 && common->isConnected())
    dispatchMouseEvent("dblclick", *common, e, e.button, e.buttons, count, true);
}

// HTML §4.10.4: a mouse click on a label (not on interactive content inside it) focuses its labeled control, as
// Blink's HTMLLabelElement does. Deviation: Blink focuses before its simulated click on the control; html's label
// activation behaviour runs inside the click dispatch, so the focus comes after that click here (contract request).
void EventHandler::focusLabeledControl(dom::Element& clicked) {
  html::HTMLLabelElement* label = nullptr;
  for (dom::Element* e = &clicked; e; e = e->parentElement()) {
    if (auto* l = dynamic_cast<html::HTMLLabelElement*>(e)) {
      label = l;
      break;
    }
    if (e != &clicked && e->isInteractiveContent()) return;
  }
  if (!label || (&clicked != label && clicked.isInteractiveContent())) return;
  RefPtr<dom::Element> control = label->control();
  if (!control || control->contains(&clicked)) return;
  if (frame_.page().focusController().focusedElement() == control.get()) return;
  frame_.page().focusController().setFocusedElement(control.get(), FocusType::Mouse, FocusOptions{true, false, false});
}

// CSS UI 4 §5.1 cursor: the target's computed cursor; auto is "text" over editable or selectable text and "default"
// elsewhere, which the client resolves (Chrome's EventHandler::SelectCursor).
void EventHandler::updateCursor(dom::Element* target) {
  if (!target || !target->computedStyle()) return;
  const style::CursorList& list = target->computedStyle()->cursor();
  String cursor = String::fromLatin1(css::keywordName(list.keyword));
  if (cursor == lastCursor_) return;
  lastCursor_ = cursor;
  frame_.setCursor(cursor);
}

// --- hover after layout --------------------------------------------------------------------------------------------

void EventHandler::updateHoverAfterLayout() {
  if (!hasMousePosition_ || !mouseInside_ || frame_.isDetached()) return;
  fakeMoveQueued_ = true;  // runs from the next rendering update (FocusController's step-3 hook)
}

void EventHandler::updateHoverAfterScroll() {
  if (!hasMousePosition_ || !mouseInside_ || frame_.isDetached()) return;
  constexpr double kFakeMouseMoveAfterScroll = 0.1;
  EventLoop& loop = frame_.eventLoop();
  if (hoverAfterScrollTimer_) loop.cancelTimer(hoverAfterScrollTimer_);
  std::weak_ptr<bool> alive = alive_;
  hoverAfterScrollTimer_ = loop.postDelayedTask(TaskSource::UserInteraction, kFakeMouseMoveAfterScroll, [this, alive] {
    if (alive.expired()) return;
    hoverAfterScrollTimer_ = 0;
    if (frame_.isDetached()) return;
    updateHoverAfterLayout();
    frame_.page().renderingScheduler().scheduleFrame();
  });
}

void EventHandler::runPendingHoverUpdate() {
  if (!fakeMoveQueued_) return;
  fakeMoveQueued_ = false;
  if (!hasMousePosition_ || !mouseInside_ || frame_.isDetached() || buttons_ != 0 || captureTarget()) return;
  // Only the frame the mouse is in moves its own hover; a parent routes into its child again.
  PlatformMouseEvent e;
  e.type = PlatformMouseEvent::Move;
  e.position = lastMousePosition_;
  Frame* child = nullptr;
  gfx::Point childPosition;
  std::weak_ptr<bool> alive = alive_;
  RefPtr<dom::Element> target = hitTest(lastMousePosition_, &child, &childPosition);
  if (alive.expired() || frame_.isDetached()) return;
  if (child) {
    // The iframe element is under the mouse here; the child frame updates its own hover.
    updateBoundary(target.get(), e, -1);
    return;
  }
  if (subframeUnderMouse_) {
    leaveSubframe(e);
    if (alive.expired() || frame_.isDetached()) return;
  }
  updateBoundary(target.get(), e, -1);
}

// --- wheel ---------------------------------------------------------------------------------------------------------

void EventHandler::dispatchCompositorWheel(const PlatformWheelEvent& input) { handleWheelInternal(input, true); }

bool EventHandler::handleWheel(const PlatformWheelEvent& input) { return handleWheelInternal(input, false); }

bool EventHandler::handleWheelInternal(const PlatformWheelEvent& input, bool scrolledByCompositor) {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc || frame_.isDetached() || frame_.page().isTornDown()) return false;
  if (!std::isfinite(input.deltaX) || !std::isfinite(input.deltaY) || !std::isfinite(input.position.x) ||
      !std::isfinite(input.position.y))
    return false;
  std::weak_ptr<bool> alive = alive_;
  Frame* child = nullptr;
  gfx::Point childPosition;
  RefPtr<dom::Element> target = hitTest(input.position, &child, &childPosition);
  if (alive.expired() || frame_.isDetached()) return false;
  if (child) {
    PlatformWheelEvent inner = input;
    inner.position = childPosition;
    return child->eventHandler().handleWheelInternal(inner, scrolledByCompositor);
  }
  if (!target) return false;
  // UI Events §4.4: deltas in pixels (Chrome reports DOM_DELTA_PIXEL; a notch is 40 px here, ScrollManager's line).
  const double scale = input.precise ? 1.0 : 40.0;
  const double dx = input.deltaX * scale, dy = input.deltaY * scale;
  // Whether a listener on the path may cancel: one that is not passive (wheel listeners on the window, the document,
  // the root and the body are passive by default, DOM §2.6 "default passive value").
  auto blocking = [&](dom::Element& at) {
    static const AtomicString wheel("wheel"), mousewheel("mousewheel");
    auto check = [&](const dom::EventTarget& t) {
      for (const dom::RegisteredListener& l : t.listeners())
        if (!l.removed && !l.passive && (l.type == wheel || l.type == mousewheel)) return true;
      return false;
    };
    for (dom::Node* n = &at; n; n = dom::ShadowIncludingTraversal::parent(*n))
      if (check(*n)) return true;
    if (dom::EventTarget* w = doc->windowEventTarget()) return check(*w);
    return false;
  };
  auto dispatchWheel = [&](dom::Element& at, bool cancelable) {
    dom::WheelEvent::Init init;
    init.bubbles = true;
    init.cancelable = cancelable;
    init.composed = true;
    init.view = doc->windowEventTarget();
    static_cast<dom::ModifierState&>(init) = modifierState(input.modifiers);
    gfx::Point screen = input.position + frameOffsetInRoot(frame_);
    init.clientX = input.position.x;
    init.clientY = input.position.y;
    init.screenX = screen.x;
    init.screenY = screen.y;
    init.buttons = static_cast<unsigned short>(input.buttons);
    init.deltaX = dx;
    init.deltaY = dy;
    init.deltaMode = dom::WheelEvent::DOM_DELTA_PIXEL;
    init.wheelDeltaX = static_cast<int>(std::lround(-dx * 1.2));
    init.wheelDeltaY = static_cast<int>(std::lround(-dy * 1.2));
    RefPtr<dom::WheelEvent> event = makeRef<dom::WheelEvent>(AtomicString("wheel"), init);
    gfx::Point scroll = frame_.hasLayoutView() ? frame_.layoutView().viewportScroller().scrollOffset() : gfx::Point();
    event->setPageOffset(scroll.x, scroll.y);
    return at.dispatchEvent(*event);
  };
  ScrollManager& scroller = frame_.page().scrollManager();
  if (scrolledByCompositor) {
    dispatchWheel(*target, false);
    return false;
  }
  if (blocking(*target)) {
    if (!dispatchWheel(*target, true)) return true;
    if (alive.expired() || frame_.isDetached()) return true;
    bool scrolled = scroller.scrollByWheel(frame_, input.position, input.deltaX, input.deltaY, input.precise, input.modifiers);
    if (scrolled) updateHoverAfterLayout();
    return scrolled;
  }
  bool scrolled = scroller.scrollByWheel(frame_, input.position, input.deltaX, input.deltaY, input.precise, input.modifiers);
  if (alive.expired() || frame_.isDetached()) return scrolled;
  if (scrolled) {
    updateHoverAfterLayout();
    RefPtr<dom::Element> after = hitTest(input.position, nullptr, nullptr);
    if (alive.expired() || frame_.isDetached()) return scrolled;
    if (after) target = after;
  }
  dispatchWheel(*target, false);
  return scrolled;
}

}  // namespace web::browser
