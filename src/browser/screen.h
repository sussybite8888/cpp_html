// Screen (CSSOM View §4.3): the headless screen equals the viewport (ARCHITECTURE.md §15: no browser UI; Chrome's
// device metrics override reports the same numbers, tests/probes/browser-core/window_values.chrome.json).
// Owner after wave 0: browser-core.
#pragma once

#include "dom/event_target.h"
#include "html/event_handlers.h"

namespace web::browser {

class Screen final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Screen> create(int width, int height) { return adoptRef(new Screen(width, height)); }
  void setSize(int width, int height) { width_ = width, height_ = height; }
  int availWidth() const { return width_; }
  int availHeight() const { return height_; }
  int availLeft() const { return 0; }
  int availTop() const { return 0; }
  int width() const { return width_; }
  int height() const { return height_; }
  unsigned colorDepth() const { return 24; }
  unsigned pixelDepth() const { return 24; }
  bool isExtended() const { return false; }  // Window Management: one screen
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(change)
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }

 private:
  Screen(int width, int height) : width_(width), height_(height) {}
  int width_, height_;
  html::EventHandlerMap handlers_;
};

}  // namespace web::browser
