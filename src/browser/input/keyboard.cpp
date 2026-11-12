// EventHandler, keyboard side (docs/design/browser.md §7, UI Events §4.5 and §7 legacy key models, HTML §6.6.5 and
// §6.11 access keys): keydown / keypress / keyup at the focused element of the focused frame (the body, or the root
// element, without one), with Chrome's legacy codes (keyCode on keydown/keyup, keyCode = charCode on keypress) and its
// default actions:
//   keydown   Tab / Shift+Tab sequential navigation; Escape close requests (dialogs, popovers, CloseWatcher); Enter on
//             a link clicks it; Space presses a button-like control (:active until keyup); arrows change the selection
//             of a single-line select and move through a radio group; arrows, Page Up/Down, Home, End scroll;
//             Backspace/Delete and caret keys go to the Editor in editable content; Alt+key access keys
//   keypress  text insertion through the Editor; Enter clicks buttons and submits a form implicitly from a text field
//             (HTML §4.10.21.2), or inserts a paragraph in textarea/contenteditable; Space scrolls a page
//   keyup     the Space press of keydown becomes a click on the same control
// A cancelled keydown suppresses the keypress (UI Events §4.5.3.2); a cancelled keypress suppresses its insertion.
#include <algorithm>

#include "browser/editing/editor.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/input/event_handler.h"
#include "browser/input/key_tables.h"
#include "browser/page.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "html/elements/forms/html_controls.h"
#include "html/elements/forms/html_form_element.h"
#include "html/elements/forms/html_input_element.h"
#include "html/elements/forms/html_select_element.h"
#include "html/elements/html_element.h"
#include "html/elements/interactive/close_watcher.h"
#include "html/forms/listed_element.h"

namespace web::browser {

namespace {

using html::forms::InputType;

bool isTag(const dom::Element& e, const char* name) { return e.isHTMLElement() && e.localName() == name; }

html::HTMLInputElement* asInput(dom::Element* e) { return dynamic_cast<html::HTMLInputElement*>(e); }

bool isTextField(dom::Element* e) {
  html::HTMLInputElement* input = asInput(e);
  if (!input) return false;
  switch (input->inputType()) {
    case InputType::Text: case InputType::Search: case InputType::Tel: case InputType::Url: case InputType::Email:
    case InputType::Password: case InputType::Number: case InputType::Date: case InputType::Month: case InputType::Week:
    case InputType::Time: case InputType::DatetimeLocal:
      return true;
    default:
      return false;
  }
}

// Text controls and editing hosts take the editing keys (HTML §6.8.5 editing hosts).
bool isEditable(dom::Element* e) {
  if (!e) return false;
  if (isTextField(e) || isTag(*e, "textarea")) return true;
  if (e->isHTMLElement() && static_cast<html::HTMLElement*>(e)->isContentEditable()) return true;
  return e->document().designMode() == "on";
}

// The controls whose activation Space triggers on keyup (Blink: buttons, checkable inputs, summary).
bool isSpaceActivatable(dom::Element* e) {
  if (!e) return false;
  if (isTag(*e, "button") || isTag(*e, "summary")) return true;
  if (html::HTMLInputElement* input = asInput(e)) {
    switch (input->inputType()) {
      case InputType::Checkbox: case InputType::Radio: case InputType::Submit: case InputType::Reset:
      case InputType::Button: case InputType::Image: case InputType::Color: case InputType::File:
        return true;
      default:
        return false;
    }
  }
  return false;  // ARIA roles carry no default activation (Chrome)
}

// Enter clicks these on keypress (Blink's HTMLButtonElement and BaseButtonInputType).
bool isEnterActivatable(dom::Element* e) {
  if (!e) return false;
  if (isTag(*e, "button") || isTag(*e, "summary")) return true;
  if (html::HTMLInputElement* input = asInput(e)) {
    switch (input->inputType()) {
      case InputType::Submit: case InputType::Reset: case InputType::Button: case InputType::Image:
        return true;
      default:
        return false;
    }
  }
  return false;
}

bool isLinkElement(dom::Element* e) {
  return e && e->isLink() && (isTag(*e, "a") || isTag(*e, "area"));
}

bool keyIs(const PlatformKeyEvent& e, const char* key) { return e.key == key; }

}  // namespace

// The focused element of this frame's document, else the body, else the root element (UI Events §4.5: the focused
// element, or the body as the default target).
RefPtr<dom::Element> EventHandler::keyboardTarget() {
  dom::Document* doc = frame_.document();
  if (!doc) return nullptr;
  if (dom::Element* focused = doc->focusedElement(); focused && focused->isConnected()) return focused;
  if (dom::Element* body = doc->body()) return body;
  return doc->documentElement();
}

bool EventHandler::dispatchKeyEvent(const char* type, dom::EventTarget& target, const PlatformKeyEvent& e, unsigned keyCode,
                                    unsigned charCode, const String& key) {
  dom::Document* doc = frame_.document();
  dom::KeyboardEvent::Init init;
  init.bubbles = true;
  init.cancelable = true;
  init.composed = true;
  init.view = doc ? doc->windowEventTarget() : nullptr;
  init.ctrlKey = e.modifiers & kModifierControl;
  init.shiftKey = e.modifiers & kModifierShift;
  init.altKey = e.modifiers & kModifierAlt;
  init.metaKey = e.modifiers & kModifierMeta;
  init.key = key.isNull() ? String::emptyString() : key;
  init.code = e.code.isNull() ? String::emptyString() : e.code;
  init.location = e.location;
  init.repeat = e.repeat;
  init.isComposing = e.isComposing || composing_;
  init.keyCode = keyCode;
  init.charCode = charCode;
  RefPtr<dom::KeyboardEvent> event = makeRef<dom::KeyboardEvent>(AtomicString(type), init);
  return target.dispatchEvent(*event);
}

// A click from the keyboard (Blink's DispatchSimulatedClick from a key event): a trusted PointerEvent with detail 0 and
// no pointer (pointerId -1, empty pointerType); the DOM dispatch runs the activation behaviour.
void EventHandler::simulatedClick(dom::Element& target) {
  dom::Document* doc = frame_.document();
  if (!doc || !target.isConnected()) return;
  RefPtr<dom::Element> keep(&target);
  dom::PointerEvent::Init init;
  init.bubbles = true;
  init.cancelable = true;
  init.composed = true;
  init.view = doc->windowEventTarget();
  init.pointerId = -1;
  RefPtr<dom::PointerEvent> event = makeRef<dom::PointerEvent>(AtomicString("click"), init);
  target.dispatchEvent(*event);
}

bool EventHandler::handleKey(const PlatformKeyEvent& input) {
  if (frame_.isDetached() || frame_.page().isTornDown() || !frame_.document()) return false;
  // Key events go to the focused frame (its own handler keeps its Space and composition state).
  Frame& focused = frame_.page().focusController().focusedFrame();
  if (&focused != &frame_ && !focused.isDetached()) return focused.eventHandler().handleKey(input);
  std::weak_ptr<bool> alive = alive_;
  auto gone = [&] { return alive.expired() || frame_.isDetached() || !frame_.document(); };
  FocusController& focus = frame_.page().focusController();
  PlatformKeyEvent e = input;
  if (e.key.isNull()) e.key = String::emptyString();
  RefPtr<dom::Element> target = keyboardTarget();
  if (!target) return false;
  bool consumed = false;
  switch (e.type) {
    case PlatformKeyEvent::Down:
    case PlatformKeyEvent::RawDown: {
      if (!keys::isModifierKey(e.key) && !(e.modifiers & (kModifierMeta | kModifierControl))) focus.setHadKeyboardEvent(true);
      // HTML §6.4.3: keydown is activation-triggering unless it is Escape (or a reserved shortcut).
      if (!keyIs(e, "Escape") && !keys::isModifierKey(e.key)) notifyUserActivation();
      // HTML §6.11.3: an access key runs before the keydown is dispatched; the keypress is then suppressed.
      if (handleAccessKey(e)) {
        if (!gone() && (target = keyboardTarget())) dispatchKeyEvent("keydown", *target, e, e.legacyKeyCode, 0, e.key);
        return true;
      }
      if (gone()) return false;
      bool keydownOk = dispatchKeyEvent("keydown", *target, e, static_cast<unsigned>(e.legacyKeyCode), 0, e.key);
      if (gone()) return !keydownOk;
      if (!keydownOk) return true;
      target = keyboardTarget();
      if (!target) return false;
      suppressKeypress_ = false;
      consumed |= keydownDefault(e, target.get());
      // A keydown default that Blink marks "default handled" (Enter on a link) leaves no keypress.
      if (gone() || e.type == PlatformKeyEvent::RawDown || e.text.isEmpty() || suppressKeypress_) return consumed;
      [[fallthrough]];
    }
    case PlatformKeyEvent::Char: {
      // UI Events §4.5.3.2 keypress: only for keys that produce a character value (and Enter); keyCode = charCode.
      if (e.text.isEmpty()) return consumed;
      if (e.modifiers & kModifierMeta) return consumed;  // Chrome on macOS: Command shortcuts produce no keypress
      target = keyboardTarget();
      if (!target) return consumed;
      char32_t c = e.text[0];
      if (c >= 0xD800 && c <= 0xDBFF && e.text.length() > 1) c = 0x10000 + ((c - 0xD800) << 10) + (e.text[1] - 0xDC00);
      if (c < 0x20 && c != u'\r') return consumed;  // control characters other than Enter have no keypress
      String key = e.key.isEmpty() ? e.text : e.key;
      bool keypressOk = dispatchKeyEvent("keypress", *target, e, static_cast<unsigned>(c), static_cast<unsigned>(c), key);
      if (gone()) return true;
      if (!keypressOk) return true;
      target = keyboardTarget();
      if (target) consumed |= keypressDefault(e, target.get(), e.text);
      return consumed;
    }
    case PlatformKeyEvent::Up: {
      bool keyupOk = dispatchKeyEvent("keyup", *target, e, static_cast<unsigned>(e.legacyKeyCode), 0, e.key);
      if (gone()) return !keyupOk;
      target = keyboardTarget();
      consumed |= !keyupOk;
      consumed |= keyupDefault(e, target.get());
      return consumed;
    }
  }
  return consumed;
}

bool EventHandler::keydownDefault(const PlatformKeyEvent& e, dom::Element* target) {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc) return false;
  RefPtr<dom::Element> keep(target);
  FocusController& focus = frame_.page().focusController();
  const bool shift = e.modifiers & kModifierShift;
  const bool otherModifier = e.modifiers & (kModifierControl | kModifierAlt | kModifierMeta);
  // HTML §6.6.5: Tab and Shift+Tab move the focus.
  if (keyIs(e, "Tab") && !otherModifier) {
    focus.advanceFocus(shift ? FocusDirection::Backward : FocusDirection::Forward);
    return true;
  }
  // HTML §6.7.1 close requests: Escape processes the close watchers (modal dialogs, popovers, CloseWatcher).
  if (keyIs(e, "Escape")) return html::CloseWatcherManager::of(*doc).processCloseWatchers();
  Editor& editor = frame_.editor();
  // The platform's editing commands (Command on macOS, or Control): copy, cut, paste, undo, redo, select all, and bold,
  // italic, underline in rich text. Other combinations fall through to the defaults below.
  if ((e.modifiers & (kModifierMeta | kModifierControl)) && editor.handleKeyboardShortcut(e.key, e.modifiers)) return true;
  if (isEditable(target)) {
    const bool word = e.modifiers & kModifierAlt;
    TextGranularity granularity = word ? TextGranularity::Word : TextGranularity::Character;
    if (keyIs(e, "Backspace")) return editor.deleteBackward(granularity);
    if (keyIs(e, "Delete")) return editor.deleteForward(granularity);
    if (keyIs(e, "ArrowLeft")) return editor.moveSelection(SelectionDirection::Left, granularity, shift), true;
    if (keyIs(e, "ArrowRight")) return editor.moveSelection(SelectionDirection::Right, granularity, shift), true;
    if (keyIs(e, "ArrowUp")) return editor.moveSelection(SelectionDirection::Up, TextGranularity::Line, shift), true;
    if (keyIs(e, "ArrowDown")) return editor.moveSelection(SelectionDirection::Down, TextGranularity::Line, shift), true;
    if (keyIs(e, "Home"))
      return editor.moveSelection(SelectionDirection::Backward, TextGranularity::LineBoundary, shift), true;
    if (keyIs(e, "End"))
      return editor.moveSelection(SelectionDirection::Forward, TextGranularity::LineBoundary, shift), true;
    if ((e.modifiers & (kModifierControl | kModifierMeta)) && (keyIs(e, "a") || keyIs(e, "A"))) return editor.selectAll(), true;
    return false;
  }
  // Blink's HTMLAnchorElement: Enter on a link clicks it at keydown.
  if (keyIs(e, "Enter") && isLinkElement(target)) {
    suppressKeypress_ = true;
    simulatedClick(*target);
    return true;
  }
  if (keyIs(e, " ") && isSpaceActivatable(target)) {
    spaceActivationTarget_ = target;
    doc->setActiveHoverElement(target);
    return true;
  }
  if (keyIs(e, "ArrowUp") || keyIs(e, "ArrowDown") || keyIs(e, "ArrowLeft") || keyIs(e, "ArrowRight")) {
    if (target && dynamic_cast<html::HTMLSelectElement*>(target)) return arrowInSelect(e, *target);
    if (html::HTMLInputElement* input = asInput(target); input && input->inputType() == InputType::Radio)
      return arrowInRadioGroup(e, *target);
  }
  if ((e.modifiers & (kModifierControl | kModifierMeta)) && (keyIs(e, "a") || keyIs(e, "A"))) return editor.selectAll(), true;
  // UI Events default actions of the scrolling keys (Chrome's DefaultArrowEventHandler and friends).
  if (otherModifier && !(e.modifiers & kModifierMeta)) return false;
  std::optional<KeyScroll> scroll;
  const bool meta = e.modifiers & kModifierMeta;  // Command+Up/Down go to the ends on macOS
  if (keyIs(e, "ArrowUp")) scroll = meta ? KeyScroll::Home : KeyScroll::LineUp;
  else if (keyIs(e, "ArrowDown")) scroll = meta ? KeyScroll::End : KeyScroll::LineDown;
  else if (keyIs(e, "ArrowLeft") && !meta) scroll = KeyScroll::LineLeft;
  else if (keyIs(e, "ArrowRight") && !meta) scroll = KeyScroll::LineRight;
  else if (keyIs(e, "PageUp") && !meta) scroll = KeyScroll::PageUp;
  else if (keyIs(e, "PageDown") && !meta) scroll = KeyScroll::PageDown;
  else if (keyIs(e, "Home") && !meta) scroll = KeyScroll::Home;
  else if (keyIs(e, "End") && !meta) scroll = KeyScroll::End;
  if (!scroll) return false;
  bool moved = frame_.page().scrollManager().scrollForKey(frame_, doc->focusedElement(), *scroll);
  if (moved) updateHoverAfterLayout();
  return moved;
}

bool EventHandler::keypressDefault(const PlatformKeyEvent& e, dom::Element* target, const String& text) {
  RefPtr<dom::Document> doc = frame_.document();
  if (!doc || !target) return false;
  RefPtr<dom::Element> keep(target);
  Editor& editor = frame_.editor();
  if (text == u"\r") {
    if (isEnterActivatable(target)) {
      simulatedClick(*target);
      return true;
    }
    // HTML §4.10.21.2 implicit submission from a text field (and Blink's checkable inputs).
    html::HTMLInputElement* input = asInput(target);
    if (input && (isTextField(target) || input->inputType() == InputType::Checkbox || input->inputType() == InputType::Radio)) {
      html::ListedElement* listed = html::listedElementOf(*input);
      html::HTMLFormElement* form = listed ? listed->formOwner() : nullptr;
      if (form) {
        RefPtr<html::HTMLFormElement> keepForm(form);
        form->implicitSubmission(*input);
        return true;
      }
      return false;
    }
    if (isEditable(target)) return (e.modifiers & kModifierShift) ? editor.insertLineBreak() : editor.insertParagraph();
    return false;
  }
  if (isEditable(target)) return editor.insertText(text);
  // Chrome's DefaultSpaceEventHandler: Space (Shift+Space) scrolls a page down (up) outside editable content.
  if (text == u" " && !isSpaceActivatable(target)) {
    bool shift = e.modifiers & kModifierShift;
    bool moved = frame_.page().scrollManager().scrollForKey(frame_, doc->focusedElement(),
                                                            shift ? KeyScroll::PageUp : KeyScroll::PageDown);
    if (moved) updateHoverAfterLayout();
    return moved;
  }
  return isSpaceActivatable(target) && text == u" ";
}

bool EventHandler::keyupDefault(const PlatformKeyEvent& e, dom::Element* target) {
  if (!keyIs(e, " ") || !spaceActivationTarget_) return false;
  RefPtr<dom::Element> pressed = std::move(spaceActivationTarget_);
  spaceActivationTarget_ = nullptr;
  if (dom::Document* doc = frame_.document(); doc && doc->activeHoverElement() == pressed.get())
    doc->setActiveHoverElement(nullptr);
  if (pressed.get() != target || !pressed->isConnected()) return false;
  simulatedClick(*pressed);
  return true;
}

// A single-line select (Chrome on Windows and Linux): the arrows select the previous or next enabled option and fire
// input and change.
bool EventHandler::arrowInSelect(const PlatformKeyEvent& e, dom::Element& target) {
  auto& select = static_cast<html::HTMLSelectElement&>(target);
  if (!select.usesMenuList() || select.isDisabledFormControl()) return false;
  std::vector<html::HTMLOptionElement*> options = select.optionList();
  if (options.empty()) return false;
  const bool forward = keyIs(e, "ArrowDown") || keyIs(e, "ArrowRight");
  int current = select.selectedIndex();
  int n = static_cast<int>(options.size());
  for (int i = current + (forward ? 1 : -1); i >= 0 && i < n; i += forward ? 1 : -1) {
    if (options[static_cast<size_t>(i)]->isDisabled()) continue;
    RefPtr<html::HTMLSelectElement> keep(&select);
    select.selectOptionByUser(*options[static_cast<size_t>(i)]);
    return true;
  }
  return true;
}

// HTML §4.10.5.1.18 / Blink's RadioInputType: the arrows focus and check the next (previous) radio of the group,
// wrapping, through a click (input and change follow from its activation behaviour).
bool EventHandler::arrowInRadioGroup(const PlatformKeyEvent& e, dom::Element& target) {
  auto& radio = static_cast<html::HTMLInputElement&>(target);
  std::vector<html::HTMLInputElement*> group = radio.radioGroup();
  if (group.size() < 2) return false;
  auto it = std::find(group.begin(), group.end(), &radio);
  if (it == group.end()) return false;
  const bool forward = keyIs(e, "ArrowDown") || keyIs(e, "ArrowRight");
  size_t at = static_cast<size_t>(it - group.begin());
  for (size_t step = 1; step < group.size(); ++step) {
    size_t i = forward ? (at + step) % group.size() : (at + group.size() - step) % group.size();
    RefPtr<html::HTMLInputElement> next(group[i]);
    if (!FocusController::isFocusableArea(*next)) continue;
    frame_.page().focusController().setFocusedElement(next.get(), FocusType::Keyboard, FocusOptions());
    if (next->isConnected()) simulatedClick(*next);
    return true;
  }
  return false;
}

// HTML §6.11.3 access keys: Alt (with or without Control, Chrome's macOS combination) and a key that matches an
// element's accesskey; the element is focused and clicked (Blink's AccessKeyAction).
bool EventHandler::handleAccessKey(const PlatformKeyEvent& e) {
  if (!(e.modifiers & kModifierAlt) || (e.modifiers & kModifierMeta)) return false;
  dom::Document* doc = frame_.document();
  if (!doc) return false;
  // The code identifies the character independently of what Option composes on macOS.
  String character;
  if (const keys::KeyInfo* info = keys::infoForCode(e.code); info && std::char_traits<char>::length(info->key) == 1)
    character = String(info->key);
  else if (e.key.length() == 1)
    character = e.key.toLowerASCII();
  if (character.isEmpty()) return false;
  static const dom::QualifiedName kAccessKey = dom::QualifiedName::attribute(AtomicString("accesskey"));
  for (dom::Element* el = dom::ElementTraversal::firstWithin(*doc); el; el = dom::ElementTraversal::next(*el)) {
    const AtomicString& value = el->getAttribute(kAccessKey);
    if (value.isNull()) continue;
    for (const String& token : value.string().splitOnWhitespace()) {
      if (token.length() != 1 || token.toLowerASCII() != character.toLowerASCII()) continue;
      RefPtr<dom::Element> element(el);
      if (FocusController::isFocusableArea(*element))
        frame_.page().focusController().setFocusedElement(element.get(), FocusType::Keyboard, FocusOptions());
      simulatedClick(*element);
      return true;
    }
  }
  return false;
}

// UI Events §4.7 composition events; the committed text is inserted by the Editor (beforeinput/input are its).
bool EventHandler::handleComposition(const PlatformCompositionEvent& c) {
  if (frame_.isDetached() || frame_.page().isTornDown() || !frame_.document()) return false;
  Frame& focused = frame_.page().focusController().focusedFrame();
  if (&focused != &frame_ && !focused.isDetached()) return focused.eventHandler().handleComposition(c);
  std::weak_ptr<bool> alive = alive_;
  RefPtr<dom::Element> target = keyboardTarget();
  dom::Document* doc = frame_.document();
  if (!target || !doc) return false;
  auto fire = [&](const char* type, const String& data) {
    dom::CompositionEvent::Init init;
    init.bubbles = true;
    init.cancelable = std::string_view(type) == "compositionstart";
    init.composed = true;
    init.view = doc->windowEventTarget();
    init.data = data.isNull() ? String::emptyString() : data;
    RefPtr<dom::CompositionEvent> event = makeRef<dom::CompositionEvent>(AtomicString(type), init);
    return target->dispatchEvent(*event);
  };
  switch (c.type) {
    case PlatformCompositionEvent::Start:
      composing_ = true;
      return !fire("compositionstart", String::emptyString());
    case PlatformCompositionEvent::Update:
      if (!composing_) {
        composing_ = true;
        fire("compositionstart", String::emptyString());
        if (alive.expired() || frame_.isDetached()) return true;
      }
      fire("compositionupdate", c.data);
      return true;
    case PlatformCompositionEvent::End: {
      if (!composing_) return false;
      fire("compositionupdate", c.data);
      if (alive.expired() || frame_.isDetached()) return true;
      composing_ = false;
      if (isEditable(target.get()) && !c.data.isEmpty()) frame_.editor().insertText(c.data);
      if (alive.expired() || frame_.isDetached()) return true;
      fire("compositionend", c.data);
      return true;
    }
  }
  return false;
}

}  // namespace web::browser
