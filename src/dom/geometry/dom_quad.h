// DOMQuad (Geometry Interfaces 1 §5).
// Owner after wave 0: dom-geometry (wave-0 stubs in geometry_stubs.cpp).
#pragma once

#include "dom/geometry/dom_point.h"
#include "dom/geometry/dom_rect.h"

namespace web::dom {

struct DOMQuadInit {
  DOMPointInit p1, p2, p3, p4;
};

class DOMQuad final : public RefCounted<DOMQuad>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<DOMQuad> create(const DOMPointInit& p1 = {}, const DOMPointInit& p2 = {}, const DOMPointInit& p3 = {},
                                const DOMPointInit& p4 = {});
  static RefPtr<DOMQuad> fromRect(const DOMRectInit& other);
  static RefPtr<DOMQuad> fromQuad(const DOMQuadInit& other);
  // [SameObject] points.
  DOMPoint& p1() const { return *p1_; }
  DOMPoint& p2() const { return *p2_; }
  DOMPoint& p3() const { return *p3_; }
  DOMPoint& p4() const { return *p4_; }
  RefPtr<DOMRect> getBounds() const;
  JsonValue toJSON() const;

 private:
  DOMQuad(RefPtr<DOMPoint> p1, RefPtr<DOMPoint> p2, RefPtr<DOMPoint> p3, RefPtr<DOMPoint> p4)
      : p1_(std::move(p1)), p2_(std::move(p2)), p3_(std::move(p3)), p4_(std::move(p4)) {}
  RefPtr<DOMPoint> p1_, p2_, p3_, p4_;
};

}  // namespace web::dom
