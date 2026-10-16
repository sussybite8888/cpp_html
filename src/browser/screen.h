// Screen (CSSOM View §4.3): the headless screen equals the viewport (ARCHITECTURE.md §15: no browser UI).
// Owner after wave 0: browser-core.
#pragma once

#include "dom/event_target.h"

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
  bool isExtended() const { return false; }

 private:
  Screen(int width, int height) : width_(width), height_(height) {}
  int width_, height_;
};

}  // namespace web::browser
