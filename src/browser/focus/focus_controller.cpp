// FocusController: HTML §6.6 focus (focusable areas, focus chains, the focusing and unfocusing steps, the focus update
// steps, focus fixup, :focus-visible). Sequential navigation is in sequential_navigation.cpp.
//
// Chrome deviations, recorded here and in the report:
//   * The focus update steps fire no focus event at a navigable container (the iframe element), and the relatedTarget of
//     blur/focus is null when the old and new elements are in different documents (Blink's FocusController).
//   * blur/focusout fire at a focused element that leaves the document (Chrome 2024+; HTML's focus fixup fires nothing).
//     The DOM removal algorithm cannot run script, so they fire from a microtask queued by the removal.
//   * :focus-visible follows Blink's Element::ShouldHaveFocusAppearance: keyboard focus, script focus unless the last
//     user focus was by mouse, mouse focus of text fields, or any focus after a key press.
#include "browser/focus/focus_controller.h"

#include <cmath>

#include "base/exception_state.h"
#include "browser/frame.h"
#include "browser/input/event_handler.h"
#include "browser/page.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/events/ui_events.h"
#include "dom/geometry/dom_rect.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_textarea_element.h"
#include "html/forms/listed_element.h"
#include "html/frame_owner.h"
#include "layout/cssom_view.h"
#include "style/computed_style.h"
#include "style/selector/selector_checker.h"

namespace web::browser {

namespace {

Frame* frameOf(dom::Document& document) { return dynamic_cast<Frame*>(document.host()); }

bool isDelegatingHost(const dom::Element& element) {
  dom::ShadowRoot* root = element.authorShadowRoot();
  return root && root->delegatesFocus();
}

bool isTag(const dom::Element& e, const char* name) { return e.isHTMLElement() && e.localName() == name; }

// Blink's Element::MayTriggerVirtualKeyboard: the controls a mouse focus still shows a focus ring on.
bool supportsKeyboardInput(const dom::Element& e) {
  if (auto* input = dynamic_cast<const html::HTMLInputElement*>(&e)) {
    using T = html::forms::InputType;
    switch (input->inputType()) {
      case T::Text: case T::Search: case T::Tel: case T::Url: case T::Email: case T::Password: case T::Number:
      case T::Date: case T::Month: case T::Week: case T::Time: case T::DatetimeLocal:
        return true;
      default:
        return false;
    }
  }
  if (isTag(e, "textarea")) return true;
  const AtomicString& editable = e.getAttribute(dom::QualifiedName::attribute(AtomicString("contenteditable")));
  return !editable.isNull() && !editable.string().equalsIgnoringASCIICase(u"false");
}

// HTML §6.6.4 steps 2.4 and 4.4 fire blur/focus at a Window too; Chrome makes those plain Events (no detail, no view).
void fireWindowFocusEvent(dom::EventTarget& window, const char* type) {
  RefPtr<dom::Event> event = dom::Event::create(AtomicString(type), false, false);
  window.dispatchEvent(*event);
}

// UI Events §5.2.2 focus event types: blur/focus do not bubble, focusin/focusout do; all are composed.
void fireFocusEvent(dom::EventTarget& target, const char* type, dom::EventTarget* related, dom::EventTarget* view) {
  dom::FocusEvent::Init init;
  bool bubbles = type[0] == 'f' && (type[5] == 'i' || type[5] == 'o');  // focusin, focusout
  init.bubbles = bubbles;
  init.composed = true;
  init.view = view;
  init.relatedTarget = related;
  RefPtr<dom::FocusEvent> event = makeRef<dom::FocusEvent>(AtomicString(type), init);
  target.dispatchEvent(*event);
}

bool focusVisiblePredicate(const dom::Element& element) {
  Frame* frame = frameOf(element.document());
  if (!frame || frame->isDetached()) return true;
  return frame->page().focusController().shouldMatchFocusVisible(element);
}

}  // namespace

FocusController::FocusController(Page& page) : page_(page) {
  style::setFocusVisiblePredicate(&focusVisiblePredicate);
  dom::Document::setFocusedElementRemovedHook(&FocusController::focusedElementRemoved);
  dom::Document::setIndicatedElementHook([](dom::Document& document, dom::Element& target) {
    if (Frame* frame = frameOf(document); frame && !frame->isDetached())
      frame->page().focusController().fragmentNavigated(document, target);
  });
  // HTML §8.4 "update the rendering": the focus fixup runs with the rendering steps (the page's step-3 hook; autofocus
  // candidates are flushed by html's own task), and so does the hover update a layout or scroll asked for (Blink runs
  // its fake mouse move at the start of a frame: once per frame, never inside the lifecycle).
  page_.setAutofocusFlusher([this](dom::Document& document) {
    if (Frame* frame = frameOf(document); frame && !frame->isDetached()) frame->eventHandler().runPendingHoverUpdate();
    runFocusFixup(document);
  });
}

FocusController::~FocusController() = default;

Frame& FocusController::focusedFrame() const {
  if (focusedFrame_ && !focusedFrame_->isDetached() && focusedFrame_->document()) return *focusedFrame_;
  return page_.mainFrame();
}

dom::Element* FocusController::focusedElement() const {
  dom::Document* doc = focusedFrame().document();
  return doc ? doc->focusedElement() : nullptr;
}

// HTML §6.6.2 "focusable area" plus "being rendered" (§15.1): Chrome lets display: contents elements take focus.
bool FocusController::isFocusableArea(dom::Element& element) {
  if (!element.isConnected() || !element.isFocusable()) return false;
  if (isTag(element, "area")) return true;  // an image map area is rendered through its image
  const auto& style = element.computedStyle();
  if (!style) return false;
  if (!element.layoutObject() && style->display() != style::EDisplay::Contents) return false;
  if (style->visibility() != style::EVisibility::Visible) return false;
  if (style->interactivity() == style::EInteractivity::Inert) return false;
  return true;
}

bool FocusController::isSequentiallyFocusable(dom::Element& element) {
  return isFocusableArea(element) && element.tabIndex() >= 0;
}

// HTML §6.6.4 "focus delegate": the autofocus delegate first, then the first focusable area among the descendants in
// tree order, looking through nested delegating hosts.
dom::Element* FocusController::focusDelegate(dom::Element& host) {
  dom::ShadowRoot* root = host.authorShadowRoot();
  if (!root || !root->delegatesFocus()) return nullptr;
  auto search = [](dom::ContainerNode& where, bool autofocusOnly, auto& self, int depth) -> dom::Element* {
    if (depth > 32) return nullptr;
    for (dom::Element* e = dom::ElementTraversal::firstWithin(where); e; e = dom::ElementTraversal::next(*e, &where)) {
      bool autofocus = e->hasAttribute(dom::QualifiedName::attribute(AtomicString("autofocus")));
      if (autofocusOnly && !autofocus) {
        if (isDelegatingHost(*e))
          if (dom::Element* inner = self(*e->authorShadowRoot(), true, self, depth + 1)) return inner;
        continue;
      }
      if (isDelegatingHost(*e)) {
        if (dom::Element* inner = self(*e->authorShadowRoot(), false, self, depth + 1)) return inner;
        continue;
      }
      if (isFocusableArea(*e)) return e;
    }
    return nullptr;
  };
  if (dom::Element* found = search(*root, true, search, 0)) return found;
  return search(*root, false, search, 0);
}

// --- the focusing steps -------------------------------------------------------------------------------------------

void FocusController::setFocusedElement(dom::Element* elementIn, FocusType type, FocusOptions options) {
  if (!elementIn) {
    moveFocus(focusedFrame(), nullptr, type, options);
    return;
  }
  RefPtr<dom::Element> element(elementIn);
  Frame* frame = frameOf(element->document());
  if (!frame || frame->isDetached() || &frame->page() != &page_ || !element->isConnected()) return;
  element->document().updateStyleAndLayoutIfNeeded();
  if (!element->isConnected() || frame->isDetached()) return;
  // Step 2: a navigable container focuses its content navigable's document (its viewport).
  if (auto* owner = dynamic_cast<html::HTMLFrameOwnerElement*>(element.get())) {
    if (Frame* child = frame->childFor(*owner); child && child->document() && isFocusableArea(*element)) {
      focusFrame(*child);
      return;
    }
  }
  // Step 1: a delegating host focuses its focus delegate, unless focus is already inside it.
  if (isDelegatingHost(*element)) {
    dom::Element* current = element->document().focusedElement();
    for (dom::Node* n = current; n; n = dom::ShadowIncludingTraversal::parent(*n))
      if (n == element.get()) return;
    dom::Element* delegate = focusDelegate(*element);
    if (!delegate) return;
    element = delegate;
  }
  if (!isFocusableArea(*element)) return;
  moveFocus(*frame, element.get(), type, options);
}

void FocusController::focusFrame(Frame& frame) {
  if (&frame.page() != &page_ || frame.isDetached() || !frame.document()) return;
  moveFocus(frame, nullptr, FocusType::Script, FocusOptions{true, false, false});
}

// The ancestors of the focused frame designate the containers on the way down (HTML §6.6.4 focus chain), silently.
void FocusController::setContainerChain(Frame& frame) {
  for (Frame* f = &frame; f->parent(); f = f->parent()) {
    dom::Document* parentDoc = f->parent()->document();
    if (parentDoc && f->owner() && &f->owner()->document() == parentDoc) parentDoc->setFocusedElement(f->owner());
  }
}

// HTML §6.6.4 "focus update steps", in Chrome's order (see the file comment).
bool FocusController::moveFocus(Frame& newFrame, dom::Element* newElementIn, FocusType type, const FocusOptions& options) {
  RefPtr<dom::Element> newElement(newElementIn);
  Frame& oldFrame = focusedFrame();
  RefPtr<dom::Document> oldDoc = oldFrame.document();
  RefPtr<dom::Element> oldElement = oldDoc ? oldDoc->focusedElement() : nullptr;
  // A container the old frame's document designates silently is no element of its own focus.
  if (oldElement && dynamic_cast<html::HTMLFrameOwnerElement*>(oldElement.get()) && &oldFrame != &newFrame &&
      oldFrame.childFor(static_cast<html::HTMLFrameOwnerElement&>(*oldElement)))
    oldElement = nullptr;
  const bool sameFrame = &oldFrame == &newFrame;
  if (sameFrame && oldElement == newElement) {
    // Focusing the focused element again changes only how it was focused (Blink records the focus type first).
    bool before = newElement && shouldMatchFocusVisible(*newElement);
    if (type != FocusType::Script && type != FocusType::None) lastFocusType_ = type;
    if (newElement && options.focusVisibleSpecified) focusVisibleOverride_ = options.focusVisible;
    else if (type != FocusType::Script && type != FocusType::None) focusVisibleOverride_.reset();
    focusVisibleMaybeChanged(before);
    return true;
  }
  const uint64_t generation = ++focusGeneration_;
  if (oldElement) {
    oldDoc->setFocusedElement(nullptr);
    // Step 2.1: a text control whose value the user changed without committing fires change before blur.
    html::ListedElement* listed = html::listedElementOf(*oldElement);
    if (listed && listed->userInteracted()) {
      if (auto* input = dynamic_cast<html::HTMLInputElement*>(oldElement.get())) input->commitValueChange();
      else if (auto* area = dynamic_cast<html::HTMLTextAreaElement*>(oldElement.get())) area->commitValueChange();
    }
    if (focusGeneration_ != generation) return false;
    dom::EventTarget* view = oldDoc->windowEventTarget();
    dom::EventTarget* related = sameFrame ? newElement.get() : nullptr;
    fireFocusEvent(*oldElement, "blur", related, view);
    if (focusGeneration_ != generation) return false;
    fireFocusEvent(*oldElement, "focusout", related, view);
    if (focusGeneration_ != generation) return false;
  } else if (sameFrame && oldDoc && oldDoc->focusedElement()) {
    oldDoc->setFocusedElement(nullptr);  // a stale container designation
  }
  if (!sameFrame) {
    if (!oldFrame.isDetached())
      if (Window* w = oldFrame.windowIfExists()) fireWindowFocusEvent(*w, "blur");
    if (focusGeneration_ != generation || newFrame.isDetached()) return false;
    // The old frame's ancestors that are not the new frame's stop designating their containers.
    for (Frame* f = oldFrame.parent(); f; f = f->parent()) {
      bool shared = false;
      for (Frame* g = &newFrame; g && !shared; g = g->parent()) shared = g == f;
      if (shared) break;
      if (dom::Document* d = f->document()) d->setFocusedElement(nullptr);
    }
    focusedFrame_ = &newFrame == &page_.mainFrame() ? nullptr : &newFrame;
    if (dom::Document* d = newFrame.document()) d->setFocusedElement(nullptr);
    setContainerChain(newFrame);
    if (Window* w = newFrame.windowIfExists()) fireWindowFocusEvent(*w, "focus");
    if (focusGeneration_ != generation) return false;
  }
  if (!newElement) {
    focusVisibleOverride_.reset();
    return true;
  }
  dom::Document* newDoc = newFrame.document();
  if (!newDoc || !newElement->isConnected() || &newElement->document() != newDoc || newFrame.isDetached()) return false;
  if (type != FocusType::Script && type != FocusType::None) lastFocusType_ = type;
  if (options.focusVisibleSpecified) focusVisibleOverride_ = options.focusVisible;
  else focusVisibleOverride_.reset();
  newDoc->setFocusedElement(newElement);
  setSequentialFocusNavigationStartingPoint(newElement.get());  // HTML §6.6.5: the focused area is the new starting point
  if (!options.preventScroll) scrollIntoViewForFocus(*newElement);
  if (focusGeneration_ != generation) return false;
  dom::EventTarget* view = newDoc->windowEventTarget();
  dom::EventTarget* related = sameFrame ? oldElement.get() : nullptr;
  fireFocusEvent(*newElement, "focus", related, view);
  if (focusGeneration_ != generation) return false;
  fireFocusEvent(*newElement, "focusin", related, view);
  return focusGeneration_ == generation;
}

// Blink's Element::focus scroll: ScrollAlignment::CenterIfNeeded (no scroll when fully visible, the nearest edge when
// partly visible, centred when hidden).
void FocusController::scrollIntoViewForFocus(dom::Element& element) {
  Frame* frame = frameOf(element.document());
  if (!frame || frame->isDetached() || !element.layoutObject()) return;
  RefPtr<dom::DOMRect> rect = layout::getBoundingClientRect(element);
  if (!rect) return;
  gfx::IntSize viewport = frame->frameViewportSize();
  double left = rect->x(), top = rect->y(), right = left + rect->width(), bottom = top + rect->height();
  bool fully = left >= 0 && top >= 0 && right <= viewport.width && bottom <= viewport.height;
  if (fully) return;
  bool partly = right > 0 && bottom > 0 && left < viewport.width && top < viewport.height;
  ScrollIntoViewOptions options;
  options.behavior = ScrollBehavior::Instant;
  options.block = partly ? ScrollLogicalPosition::Nearest : ScrollLogicalPosition::Center;
  options.inlinePosition = partly ? ScrollLogicalPosition::Nearest : ScrollLogicalPosition::Center;
  page_.scrollManager().scrollIntoView(element, options);
}

// HTML §7.4.6.3 "scroll to the fragment" steps 3.5-3.6: the focusing steps for the indicated element with the
// document's viewport as the fallback target, and the starting point moves to it (Chrome blurs a focused link whose
// fragment indicates something not focusable).
void FocusController::fragmentNavigated(dom::Document& document, dom::Element& target) {
  Frame* frame = frameOf(document);
  if (!frame || frame->isDetached() || &frame->page() != &page_ || !target.isConnected()) return;
  RefPtr<dom::Element> keep(&target);
  document.updateStyleAndLayoutIfNeeded();
  if (target.isConnected() && isFocusableArea(target)) {
    setFocusedElement(&target, FocusType::Script, FocusOptions{true, false, false});
  } else if (document.focusedElement()) {
    if (&focusedFrame() == frame) moveFocus(*frame, nullptr, FocusType::Script, FocusOptions{true, false, false});
    else document.setFocusedElement(nullptr);
  }
  if (target.isConnected()) setSequentialFocusNavigationStartingPoint(&target);
}

// --- mouse focus ---------------------------------------------------------------------------------------------------

bool FocusController::focusForMouseDown(Frame& frame, dom::Node* target) {
  setHadKeyboardEvent(false);
  RefPtr<dom::Document> doc = frame.document();
  if (!doc || frame.isDetached()) return false;
  doc->updateStyleAndLayoutIfNeeded();
  RefPtr<dom::Node> keepTarget(target);
  RefPtr<dom::Element> candidate;
  for (dom::Node* n = target; n; n = dom::FlatTreeTraversal::parent(*n)) {
    if (!n->isElementNode()) continue;
    auto& e = static_cast<dom::Element&>(*n);
    if (isDelegatingHost(e)) {
      // A click in a delegating host keeps a focus that is already inside it, else focuses its delegate.
      dom::Element* current = doc->focusedElement();
      bool inside = false;
      for (dom::Node* c = current; c && !inside; c = dom::ShadowIncludingTraversal::parent(*c)) inside = c == &e;
      if (inside) return true;
      if (dom::Element* delegate = focusDelegate(e)) {
        candidate = delegate;
        break;
      }
      continue;
    }
    if (isFocusableArea(e)) {
      candidate = &e;
      break;
    }
  }
  if (!candidate) {
    setSequentialFocusNavigationStartingPoint(target);
    return moveFocus(frame, nullptr, FocusType::Mouse, FocusOptions{true, false, false});
  }
  return moveFocus(frame, candidate.get(), FocusType::Mouse, FocusOptions{true, false, false});
}

void FocusController::setSequentialFocusNavigationStartingPoint(dom::Node* node) {
  startingNode_ = node;
  startingRange_ = nullptr;
  if (!node || !node->parentNode()) return;
  startingRange_ = dom::Range::create(node->document());
  ExceptionState es;
  startingRange_->setStartBefore(*node, es);
  startingRange_->collapse(true);
  if (es.hadException()) startingRange_ = nullptr;
}

dom::Node* FocusController::startingPointAnchor(bool& inclusive) const {
  inclusive = false;
  if (startingNode_ && startingNode_->isConnected() && startingNode_->document().host()) return startingNode_.get();
  if (!startingRange_) return nullptr;
  dom::Node* container = startingRange_->startContainer();
  if (!container || !container->isConnected() || !container->document().host()) return nullptr;
  if (container->isContainerNode())
    if (dom::Node* child = dom::NodeTraversal::childAt(static_cast<dom::ContainerNode&>(*container), startingRange_->startOffset())) {
      inclusive = true;
      return child;
    }
  return container;
}

// --- :focus-visible ------------------------------------------------------------------------------------------------

bool FocusController::shouldMatchFocusVisible(const dom::Element& element) const {
  if (focusVisibleOverride_ && element.document().focusedElement() == &element) return *focusVisibleOverride_;
  if (hadKeyboardEvent_) return true;
  if (lastFocusType_ == FocusType::Mouse) return supportsKeyboardInput(element);
  return true;
}

void FocusController::setHadKeyboardEvent(bool value) {
  if (hadKeyboardEvent_ == value) return;
  dom::Element* focused = focusedElement();
  bool before = focused && shouldMatchFocusVisible(*focused);
  hadKeyboardEvent_ = value;
  focusVisibleMaybeChanged(before);
}

void FocusController::focusVisibleMaybeChanged(bool before) {
  dom::Element* focused = focusedElement();
  if (!focused || shouldMatchFocusVisible(*focused) == before) return;
  if (dom::RenderingHost* host = focused->document().renderingHost())
    host->pseudoStateChanged(*focused, dom::PseudoState::FocusVisible);
}

// --- focus fixup ---------------------------------------------------------------------------------------------------

void FocusController::runFocusFixup(dom::Document& document) {
  dom::Element* focused = document.focusedElement();
  Frame* frame = frameOf(document);
  if (!focused || !frame || frame->isDetached() || &frame->page() != &page_) return;
  if (auto* owner = dynamic_cast<html::HTMLFrameOwnerElement*>(focused); owner && frame->childFor(*owner)) return;
  // The style and layout tree of the last rendering update decide, without forcing a new one here (Chrome clears the
  // focus from a task after the style update that took the element away, so a frame later too).
  if (frame->lifecycleState() < DocumentLifecycle::LayoutTreeClean && frame->lifecycleState() != DocumentLifecycle::VisualUpdatePending)
    return;
  if (isFocusableArea(*focused)) return;
  if (&focusedFrame() == frame) moveFocus(*frame, nullptr, FocusType::None, FocusOptions{true, false, false});
  else document.setFocusedElement(nullptr);
}

// Chrome fires blur and focusout at a focused element removed from the document (see the file comment).
void FocusController::focusedElementRemoved(dom::Document& document, dom::Element& removed) {
  Frame* frame = frameOf(document);
  if (!frame || frame->isDetached() || document.focusedElement() == &removed) return;
  // A container designated for a focused child frame was never focused itself (its frame detaches with it).
  if (dynamic_cast<html::HTMLFrameOwnerElement*>(&removed)) return;
  RefPtr<dom::Element> keep(&removed);
  dom::EventTarget* view = document.windowEventTarget();
  fireFocusEvent(removed, "blur", nullptr, view);
  fireFocusEvent(removed, "focusout", nullptr, view);
}

void FocusController::frameDetached(Frame& frame) {
  for (Frame* f = focusedFrame_; f; f = f->parent()) {
    if (f == &frame) {
      focusedFrame_ = nullptr;
      if (!page_.isTornDown() && &frame != &page_.mainFrame())
        if (dom::Document* d = page_.mainFrame().document()) d->setFocusedElement(nullptr);
      return;
    }
  }
  if (startingNode_ && &startingNode_->document() == frame.document()) setSequentialFocusNavigationStartingPoint(nullptr);
}

void FocusController::unfocus(Frame& frame) {
  dom::Document* doc = frame.document();
  if (!doc || !doc->focusedElement()) return;
  if (&focusedFrame() == &frame) moveFocus(frame, nullptr, FocusType::Script, FocusOptions{true, false, false});
  else doc->setFocusedElement(nullptr);
}

}  // namespace web::browser
