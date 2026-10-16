// HTML §6.6 focus. Wave-0 subset (w0-webapi-browser); owner: browser-input-focus.
#include "browser/focus/focus_controller.h"

#include "browser/frame.h"
#include "browser/page.h"
#include "dom/document.h"
#include "dom/element.h"

namespace web::browser {

dom::Element* FocusController::focusedElement() const {
  dom::Document* doc = page_.mainFrame().document();
  return doc ? doc->focusedElement() : nullptr;
}

// HTML §6.6.4 "focus update steps" for a single document: blur/focusout at the old element, then focus/focusin at
// the new one (focusout and focusin bubble).
void FocusController::setFocusedElement(dom::Element* element, FocusType type, FocusOptions) {
  dom::Document* doc = element ? &element->document() : page_.mainFrame().document();
  if (!doc) return;
  RefPtr<dom::Element> old = doc->focusedElement();
  if (old.get() == element) return;
  RefPtr<dom::Element> next = element;
  lastFocusType_ = type;
  doc->setFocusedElement(nullptr);
  if (old) {
    old->dispatchSimpleEvent(AtomicString("blur"));
    old->dispatchSimpleEvent(AtomicString("focusout"), true);
  }
  if (!next || !next->isConnected()) return;
  doc->setFocusedElement(next);
  next->dispatchSimpleEvent(AtomicString("focus"));
  next->dispatchSimpleEvent(AtomicString("focusin"), true);
}

bool FocusController::advanceFocus(FocusDirection) { return false; }

// HTML §6.6.3 / CSS Selectors 4 §9.4 heuristics, simplified: keyboard focus, or script focus after keyboard focus.
bool FocusController::shouldMatchFocusVisible(const dom::Element&) const {
  return lastFocusType_ == FocusType::Keyboard;
}

}  // namespace web::browser
