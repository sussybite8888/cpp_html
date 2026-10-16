// FocusController (docs/design/browser.md §7, ARCHITECTURE.md §13 "Focus"): sequential navigation (tabindex order,
// shadow scopes, delegatesFocus, iframes), focus()/blur(), focus fixup, autofocus, :focus-visible heuristics and the
// focus/blur/focusin/focusout events. The headless page has system focus (document.hasFocus() is true).
// Owner after wave 0: browser-input-focus. Wave 0: setFocusedElement updates Document::focusedElement and fires
// the four focus events; sequential navigation is not implemented (advanceFocus returns false).
#pragma once

#include "base/ref_counted.h"

namespace web::dom {
class Element;
}

namespace web::browser {

class Page;

enum class FocusType : uint8_t { None, Mouse, Keyboard, Script, Page };
enum class FocusDirection : uint8_t { Forward, Backward };
struct FocusOptions {
  bool preventScroll = false;
  bool focusVisible = false;  // HTML focusVisible option
};

class FocusController {
 public:
  explicit FocusController(Page& page) : page_(page) {}
  void setFocusedElement(dom::Element*, FocusType, FocusOptions);
  dom::Element* focusedElement() const;
  bool advanceFocus(FocusDirection);
  void setActive(bool active) { active_ = active; }
  bool isActive() const { return active_; }
  void setFocused(bool focused) { focused_ = focused; }
  bool isFocused() const { return focused_; }
  bool shouldMatchFocusVisible(const dom::Element&) const;

 private:
  Page& page_;
  bool active_ = true, focused_ = true;
  FocusType lastFocusType_ = FocusType::None;
};

}  // namespace web::browser
