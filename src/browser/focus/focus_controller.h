// FocusController (docs/design/browser.md §7, ARCHITECTURE.md §13 "Focus"): HTML §6.6 focus for one page.
//
//   * The focused frame and, per document, the focused element (Document::focusedElement). An ancestor document of the
//     focused frame designates the frame's container element, silently (HTML §6.6.4 focus chains; Chrome fires no
//     events at the container).
//   * The focus update steps (HTML §6.6.4) with Chrome's event order: change (text controls), blur, focusout at the old
//     element; blur at the old frame's Window and focus at the new one when the focused frame changes; focus, focusin at
//     the new element. relatedTarget is the other element when both are in one document, else null (Chrome).
//   * Sequential focus navigation (HTML §6.6.5 "flattened tabindex-ordered focus navigation scope"): tabindex order
//     within each scope, shadow roots and slots as scopes of their owners, delegatesFocus, iframes as the scope of their
//     content document, the sequential focus navigation starting point.
//   * Mouse focus (Blink's MouseEventManager::HandleMouseFocus), script focus (Frame::requestFocusChange), focus fixup
//     (removed or no longer focusable focused elements), :focus-visible heuristics (CSS Selectors 4 §9.4, Chrome's rule)
//     and the "focus delegate" of a delegatesFocus shadow host.
// The headless page has system focus (document.hasFocus() is true).
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "base/ref_counted.h"

namespace web::dom {
class Document;
class Element;
class Node;
class Range;
}  // namespace web::dom

namespace web::browser {

class Frame;
class Page;

enum class FocusType : uint8_t { None, Mouse, Keyboard, Script, Page };
enum class FocusDirection : uint8_t { Forward, Backward };
struct FocusOptions {
  bool preventScroll = false;
  bool focusVisible = false;           // HTML focusVisible option
  bool focusVisibleSpecified = false;  // whether focusVisible was given (otherwise the heuristics decide)
};

class FocusController {
 public:
  explicit FocusController(Page& page);
  ~FocusController();
  FocusController(const FocusController&) = delete;
  FocusController& operator=(const FocusController&) = delete;

  // HTML §6.6.4 "focusing steps" for `element` (null: the focused frame's viewport). A delegatesFocus host focuses its
  // focus delegate; an iframe element focuses its content document. Elements that are not focusable areas are ignored.
  void setFocusedElement(dom::Element*, FocusType, FocusOptions);
  dom::Element* focusedElement() const;  // the focused element of the focused frame, or null
  bool advanceFocus(FocusDirection);     // Tab / Shift+Tab; false when focus left the page (or nothing to focus)
  void setActive(bool active) { active_ = active; }
  bool isActive() const { return active_; }
  void setFocused(bool focused) { focused_ = focused; }
  bool isFocused() const { return focused_; }
  bool shouldMatchFocusVisible(const dom::Element&) const;

  // --- additions (browser-input-focus) ---------------------------------------------------------------------------------
  Frame& focusedFrame() const;           // the main frame unless focus moved into a child frame
  // Focuses `frame`'s viewport: the old element blurs and the frames' Windows get blur/focus.
  void focusFrame(Frame& frame);
  // The default action of a mousedown (Blink's HandleMouseFocus): the nearest focusable flat-tree inclusive ancestor of
  // `target` (or a delegatesFocus host's delegate) gains focus; without one the focused element loses it. Returns false
  // when a focus handler moved focus elsewhere or detached the document.
  bool focusForMouseDown(Frame& frame, dom::Node* target);
  // HTML §6.6.5 "sequential focus navigation starting point" (set by a click on something not focusable).
  void setSequentialFocusNavigationStartingPoint(dom::Node* node);
  // Keyboard interaction makes the focused element match :focus-visible (Chrome's had_keyboard_event_); a mousedown
  // clears it. Invalidates :focus-visible on the focused element when its answer changes.
  void setHadKeyboardEvent(bool);
  // HTML §6.6.4 focus fixup (update the rendering): the focused element of `document` that is no longer a focusable area
  // (display: none, disabled, inert) loses focus, with blur/focusout as Chrome fires them.
  void runFocusFixup(dom::Document& document);
  // HTML §7.4.6.3 "scroll to the fragment": focus moves to the indicated element (or the viewport) and the starting point
  // follows it. Called through Document::setIndicatedElementHook when :target changes to an element.
  void fragmentNavigated(dom::Document& document, dom::Element& target);
  // HTML §6.6.4 "unfocusing steps" for an element of `frame`'s document (Element.blur(), dialogs): the frame's
  // viewport takes the focus when the frame has it, else the document just stops designating an element.
  void unfocus(Frame& frame);
  // A frame is going away (detach or navigation): focus that was in it moves to the main frame's viewport.
  void frameDetached(Frame& frame);

  // A focusable area for focus purposes: Element::isFocusable() (supports focus, connected, not inert, not disabled)
  // and being rendered (HTML §6.6.2: a layout object or display: contents, visibility: visible, not interactivity: inert).
  static bool isFocusableArea(dom::Element&);
  // isFocusableArea plus a non-negative tabindex (HTML §6.6.3 "sequentially focusable").
  static bool isSequentiallyFocusable(dom::Element&);
  // HTML §6.6.4 "focus delegate" of a delegatesFocus shadow host (or of a dialog/popover): the first focusable area in
  // its flat-tree descendants (autofocus first), descending into nested delegating hosts; null when none.
  static dom::Element* focusDelegate(dom::Element& host);
  // The tabbable elements of the whole page in sequential navigation order (main document first, frames inlined).
  std::vector<RefPtr<dom::Element>> sequentialOrder();
  // The node sequential navigation starts from when nothing in the order is focused, and whether it is itself a
  // candidate (the node that now stands where a removed starting point was); null for the start of the page.
  dom::Node* startingPointAnchor(bool& inclusive) const;

 private:
  // Moves focus to `element` in `frame` (null element: the frame's viewport) with the Chrome event order. False when
  // a handler moved focus elsewhere meanwhile.
  bool moveFocus(Frame& frame, dom::Element* element, FocusType type, const FocusOptions& options);
  void setContainerChain(Frame& frame);  // ancestors designate the container of the focused frame
  void scrollIntoViewForFocus(dom::Element& element);
  void focusVisibleMaybeChanged(bool before);
  static void focusedElementRemoved(dom::Document& document, dom::Element& removed);

  Page& page_;
  Frame* focusedFrame_ = nullptr;  // null means the main frame
  bool active_ = true, focused_ = true;
  FocusType lastFocusType_ = FocusType::None;  // of the last non-script focus (Chrome's last_focus_type_)
  bool hadKeyboardEvent_ = false;
  std::optional<bool> focusVisibleOverride_;   // FocusOptions.focusVisible of the current focus
  // HTML §6.6.5 starting point: the node, and a live range collapsed before it that keeps its place when the node is
  // removed (Chrome keeps a Range too: Tab after removing the focused element goes on from where it was).
  RefPtr<dom::Node> startingNode_;
  RefPtr<dom::Range> startingRange_;
  uint64_t focusGeneration_ = 0;  // bumped on each change; a handler that moved focus is detected by it
};

}  // namespace web::browser
