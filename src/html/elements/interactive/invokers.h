// Invoker commands (HTML §6.12.4 / the button element's command and commandfor attributes) and the popover target
// attribute activation behavior (HTML §6.12.3). HTMLButtonElement's activation behavior (html-forms-dom) calls
// runButtonInvokerActivation after its form submission/reset steps; input buttons call
// runPopoverTargetActivation.
#pragma once

#include "dom/event.h"
#include "html/elements/html_element.h"

namespace web::html {

// The command attribute's state (HTML §4.10.6): the built-in keywords, Custom ("--" followed by anything) or Unknown
// (missing, empty or any other value).
enum class CommandState : uint8_t { Unknown, TogglePopover, ShowPopover, HidePopover, Close, RequestClose, ShowModal, Custom };
CommandState commandState(const dom::Element& button);

// "Get the commandfor-associated element": the element whose ID is the commandfor attribute's value in the button's
// tree (explicitly set element references are not modelled: the bindings cannot reflect Element attributes yet).
dom::Element* commandForElement(dom::Element& button);

// Button activation behavior steps for commandfor (HTML §4.10.6 steps 5-6). Returns true when the button had a
// commandfor-associated element (the popovertarget behavior then does not run).
bool runButtonInvokerActivation(HTMLElement& button, dom::Event& event);
// The command steps after the command event was not canceled (HTML §4.10.6 activation behavior steps 6.7-6.12),
// with the "is valid command steps" check of step 6.4: the signature of html-forms-dom's CommandHandler
// (setCommandHandler in html_controls.h), so the button can install it.
void runInvokerCommandSteps(dom::Element& target, const String& command, dom::Element& source);
// HTML §6.12.3 "popover target attribute activation behavior" given node and eventTarget.
void runPopoverTargetActivation(HTMLElement& node, dom::EventTarget* eventTarget);

}  // namespace web::html
