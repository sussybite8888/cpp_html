// VisualViewport (CSSOM View §9): equals the layout viewport (desktop, page zoom 1; ARCHITECTURE.md §13), so offsets
// stay 0 and scale 1; `resize` fires with the window's in "update the rendering" step 4.
// Owner after wave 0: browser-core.
#pragma once

#include "dom/event_target.h"
#include "html/event_handlers.h"

namespace web::browser {

class Frame;

class VisualViewport final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<VisualViewport> create(Frame& frame) { return adoptRef(new VisualViewport(frame)); }
  void detach() { frame_ = nullptr; }
  double offsetLeft() const { return 0; }
  double offsetTop() const { return 0; }
  double pageLeft() const;
  double pageTop() const;
  double width() const;
  double height() const;
  double scale() const { return 1; }
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(resize)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(scroll)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(scrollend)
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }

 private:
  explicit VisualViewport(Frame& frame) : frame_(&frame) {}
  Frame* frame_;
  html::EventHandlerMap handlers_;
};

}  // namespace web::browser
