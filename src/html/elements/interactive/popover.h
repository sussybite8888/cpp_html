// The popover API (HTML §6.12): the popover attribute states, the showing auto and hint popover lists of a Document,
// show/hide/toggle with a source (invoker), beforetoggle/toggle events with toggle-event coalescing, the popover
// stack (topmost popover ancestor, hide all popovers until), light dismiss, the popover close watcher, the popover
// focusing steps and the implicit anchor element. Shared focus helpers for dialog and popover (HTML §6.6) live here
// too.
//
// Popover state is per element and lives in a supplement of the element's node document, so any HTML element can be
// a popover. The HTMLElement members showPopover/hidePopover/togglePopover (html-elements-core) and the bindings
// (html_interactive.json) call the functions below; HTMLElement's attribute change and removing steps must call
// popoverAttributeChanged and popoverRemovingSteps (until they do, the entry points also hide disconnected popovers).
#pragma once

#include <optional>
#include <variant>
#include <vector>

#include "base/exception_state.h"
#include "dom/document.h"
#include "html/elements/html_element.h"

namespace web::html {

// HTML §6.12.1 the popover attribute's states (missing: No Popover; "" or "auto": Auto; "hint": Hint; any other
// value: Manual, the invalid value default).
enum class PopoverState : uint8_t { None, Auto, Manual, Hint };
PopoverState popoverAttributeState(const dom::Element& element);

// ShowPopoverOptions / TogglePopoverOptions (HTML §6.12.2).
struct ShowPopoverOptions {
  RefPtr<HTMLElement> source;
};
struct TogglePopoverOptions : ShowPopoverOptions {
  std::optional<bool> force;
};

// --- IDL (HTMLElement partial, HTML §6.12.2; PopoverTargetAttributes, HTML §6.12.3) --------------------------------
void showPopover(HTMLElement& element, const ShowPopoverOptions& options, ExceptionState& es);
void hidePopover(HTMLElement& element, ExceptionState& es);
bool togglePopover(HTMLElement& element, const std::variant<TogglePopoverOptions, bool>& options, ExceptionState& es);
String popoverTargetAction(dom::Element& element);  // "toggle" | "show" | "hide" (limited to only known values)
void setPopoverTargetAction(dom::Element& element, const String& value);
// HTML §6.12.3 "popover target element": for a button or input button that is not disabled and not a submit button
// with a form owner (approximated by a form ancestor or a form attribute), the popover its popovertarget names.
HTMLElement* popoverTargetElement(dom::Node& node);

// --- state ------------------------------------------------------------------------------------------------------
bool isPopoverShowing(const dom::Element& element);  // the popover visibility state is "showing" (:popover-open)
dom::Element* popoverInvoker(const dom::Element& element);
dom::Element* popoverImplicitAnchor(const dom::Element& element);  // CSS Anchor Positioning's implicit anchor
const std::vector<RefPtr<HTMLElement>>& showingAutoPopovers(dom::Document& document);
const std::vector<RefPtr<HTMLElement>>& showingHintPopovers(dom::Document& document);

// --- algorithms (HTML §6.12.2) --------------------------------------------------------------------------------------
bool checkPopoverValidity(HTMLElement& element, bool expectedToBeShowing, bool throwExceptions, dom::Document* expectedDocument,
                          ExceptionState& es);
void showPopoverElement(HTMLElement& element, bool throwExceptions, dom::Element* source, ExceptionState& es);
void hidePopoverElement(HTMLElement& element, bool focusPreviousElement, bool fireEvents, bool throwExceptions,
                        dom::Element* source, ExceptionState& es);
// `endpoint` is a Document or a showing auto/hint popover.
void hideAllPopoversUntil(dom::Node& endpoint, bool focusPreviousElement, bool fireEvents);
// "Topmost popover ancestor" of a popover being shown (isPopover) or another top layer element (a dialog).
HTMLElement* topmostPopoverAncestor(dom::Element& element, const std::vector<RefPtr<HTMLElement>>& popoverList,
                                    dom::Element* source, bool isPopover);
// "Light dismiss open popovers" for a trusted pointerdown/pointerup event (the browser's input handling calls it
// before dispatching the event; the event's target must be set).
void lightDismissOpenPopovers(dom::Event& event);
// HTMLElement attribute change steps for `popover` and HTML element removing steps.
void popoverAttributeChanged(HTMLElement& element, const AtomicString& oldValue, const AtomicString& newValue);
void popoverRemovingSteps(HTMLElement& element);

// --- focus (HTML §6.6) shared with dialog ------------------------------------------------------------------------
// "Run the focusing steps" for an element (HTMLElement::focus for HTML elements; the focus controller otherwise).
void runFocusingSteps(dom::Element& element);
// "Focus delegate" (HTML §6.6.2) with focus trigger "other"; dialog = the focus target is a dialog.
dom::Element* focusDelegate(dom::Element& target);
// "Autofocus delegate" of an element or shadow root.
dom::Element* autofocusDelegate(dom::Node& root);
// The focused area of the document's DOM anchor is a shadow-including inclusive descendant of `element`.
bool focusIsWithin(dom::Element& element);
// HTML §6.6.? focus fixup for the autofocus candidates after a dialog or popover focused something: Chrome empties
// the top document's autofocus candidates; this engine has no candidate list outside the browser, so it is a hook.
using AutofocusProcessedHook = void (*)(dom::Document& topDocument);
void setAutofocusProcessedHook(AutofocusProcessedHook hook);
void autofocusProcessed(dom::Element& control);

}  // namespace web::html
