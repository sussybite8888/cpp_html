// VisualViewport (CSSOM View §9): equals the layout viewport (desktop, page zoom 1; ARCHITECTURE.md §13).
// Owner after wave 0: browser-core.
#pragma once

#include "dom/event_target.h"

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

 private:
  explicit VisualViewport(Frame& frame) : frame_(&frame) {}
  Frame* frame_;
};

}  // namespace web::browser
