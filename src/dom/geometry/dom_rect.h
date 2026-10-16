// DOMRectReadOnly / DOMRect / DOMRectList (Geometry Interfaces 1 §4).
// Owner after wave 0: dom-geometry (wave-0 stubs in geometry_stubs.cpp).
#pragma once

#include <vector>

#include "base/json.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"

namespace web::dom {

struct DOMRectInit {
  double x = 0, y = 0, width = 0, height = 0;
};

class DOMRectReadOnly : public RefCounted<DOMRectReadOnly>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMRectReadOnly> create(double x = 0, double y = 0, double width = 0, double height = 0);
  static RefPtr<DOMRectReadOnly> fromRect(const DOMRectInit& other);
  double x() const { return x_; }
  double y() const { return y_; }
  double width() const { return width_; }
  double height() const { return height_; }
  // §4: min/max of the edges (negative sizes allowed; NaN propagates).
  double top() const;
  double right() const;
  double bottom() const;
  double left() const;
  JsonValue toJSON() const;
  DOMRectInit toInit() const { return {x_, y_, width_, height_}; }

 protected:
  DOMRectReadOnly(double x, double y, double w, double h) : x_(x), y_(y), width_(w), height_(h) {}
  double x_, y_, width_, height_;
};

class DOMRect final : public DOMRectReadOnly {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMRect> create(double x = 0, double y = 0, double width = 0, double height = 0);
  static RefPtr<DOMRect> fromRect(const DOMRectInit& other);
  void setX(double v) { x_ = v; }
  void setY(double v) { y_ = v; }
  void setWidth(double v) { width_ = v; }
  void setHeight(double v) { height_ = v; }

 private:
  DOMRect(double x, double y, double w, double h) : DOMRectReadOnly(x, y, w, h) {}
};

// [LegacyArrayClass]-free list returned by getClientRects() (§4.3).
class DOMRectList final : public RefCounted<DOMRectList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMRectList> create(std::vector<RefPtr<DOMRect>> rects = {});
  unsigned length() const { return static_cast<unsigned>(rects_.size()); }
  DOMRect* item(unsigned index) const { return index < rects_.size() ? rects_[index].get() : nullptr; }

 private:
  explicit DOMRectList(std::vector<RefPtr<DOMRect>> rects) : rects_(std::move(rects)) {}
  std::vector<RefPtr<DOMRect>> rects_;
};

}  // namespace web::dom
