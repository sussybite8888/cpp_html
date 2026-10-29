// Invoker commands and the popovertarget activation behavior (HTML §4.10.6, §6.12.3, §6.12.4).
#include "html/elements/interactive/invokers.h"

#include "dom/document.h"
#include "dom/events/more_events.h"
#include "html/elements/interactive/html_dialog_element.h"
#include "html/elements/interactive/interactive_names.h"
#include "html/elements/interactive/popover.h"

namespace web::html {

CommandState commandState(const dom::Element& button) {
  const AtomicString& v = button.getAttribute(names::command());
  if (v.isNull() || v.isEmpty()) return CommandState::Unknown;
  if (v.string().startsWith(u"--")) return CommandState::Custom;
  static const struct {
    const char16_t* keyword;
    CommandState state;
  } kStates[] = {{u"toggle-popover", CommandState::TogglePopover}, {u"show-popover", CommandState::ShowPopover},
                 {u"hide-popover", CommandState::HidePopover},     {u"close", CommandState::Close},
                 {u"request-close", CommandState::RequestClose},   {u"show-modal", CommandState::ShowModal}};
  for (const auto& s : kStates)
    if (v.equalsIgnoringASCIICase(s.keyword)) return s.state;
  return CommandState::Unknown;
}

dom::Element* commandForElement(dom::Element& button) {
  const AtomicString& id = button.getAttribute(names::commandfor());
  if (id.isNull() || id.isEmpty()) return nullptr;
  return button.treeScope().getElementById(id);
}

// HTML §4.10.6 button activation behavior, the commandfor steps.
bool runButtonInvokerActivation(HTMLElement& button, dom::Event&) {
  if (button.isDisabledFormControl() || button.hasAttribute(names::disabled()) || !button.document().host()) return false;
  RefPtr<dom::Element> target(commandForElement(button));
  if (!target) return false;
  RefPtr<HTMLElement> keep(&button);
  CommandState command = commandState(button);
  if (command == CommandState::Unknown) return true;
  const bool isPopover = popoverAttributeState(*target) != PopoverState::None;
  HTMLDialogElement* dialog = asDialog(target.get());
  if (!isPopover && command != CommandState::Custom) {
    // Only elements that define "is valid command steps" (dialog) accept the remaining built-in commands.
    if (!dialog || !isValidDialogCommand(button.getAttribute(names::command()).string())) return true;
  }
  // Fire the command event (cancelable).
  dom::CommandEvent::Init init;
  init.cancelable = true;
  init.source = &button;
  init.command = button.getAttribute(names::command()).string();
  RefPtr<dom::CommandEvent> event = makeRef<dom::CommandEvent>(names::commandEvent(), init);
  if (!target->dispatchEvent(*event)) return true;
  if (!target->isConnected() || command == CommandState::Custom) return true;
  auto& popover = static_cast<HTMLElement&>(*target);  // a popover, or a dialog
  IgnoredExceptionState es;
  switch (command) {
    case CommandState::HidePopover:
      if (isPopover && checkPopoverValidity(popover, true, false, nullptr, es)) hidePopoverElement(popover, true, true, false, &button, es);
      break;
    case CommandState::TogglePopover:
      if (!isPopover) break;
      if (checkPopoverValidity(popover, false, false, nullptr, es))
        showPopoverElement(popover, false, &button, es);
      else if (checkPopoverValidity(popover, true, false, nullptr, es))
        hidePopoverElement(popover, true, true, false, &button, es);
      break;
    case CommandState::ShowPopover:
      if (isPopover && checkPopoverValidity(popover, false, false, nullptr, es)) showPopoverElement(popover, false, &button, es);
      break;
    default:
      if (dialog) runDialogCommand(*dialog, button, button.getAttribute(names::command()).string());
      break;
  }
  return true;
}

// HTML §6.12.3 "popover target attribute activation behavior".
void runPopoverTargetActivation(HTMLElement& node, dom::EventTarget* eventTarget) {
  RefPtr<HTMLElement> keep(&node);
  RefPtr<HTMLElement> popover(popoverTargetElement(node));
  if (!popover) return;
  // Step 3: activation from inside the popover of an invoker that is itself inside the popover does nothing.
  if (eventTarget && eventTarget->isNode() && popover->isShadowIncludingInclusiveAncestorOf(*static_cast<dom::Node*>(eventTarget)) &&
      popover->isShadowIncludingInclusiveAncestorOf(node) && popover.get() != &node)
    return;
  String action = popoverTargetAction(node);
  const bool showing = isPopoverShowing(*popover);
  if (action == "show" && showing) return;
  if (action == "hide" && !showing) return;
  IgnoredExceptionState es;
  if (showing)
    hidePopoverElement(*popover, true, true, false, &node, es);
  else if (checkPopoverValidity(*popover, false, false, nullptr, es))
    showPopoverElement(*popover, false, &node, es);
}

}  // namespace web::html
