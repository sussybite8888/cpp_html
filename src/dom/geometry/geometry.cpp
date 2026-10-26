// Geometry Interfaces 1 (DOMPoint, DOMRect, DOMQuad, DOMMatrix).
// Owner: dom-geometry. Points, rects, rect lists and quads; the matrix is in dom_matrix.cpp.
#include <algorithm>
#include <cmath>

#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"
#include "dom/geometry/dom_quad.h"
#include "dom/geometry/dom_rect.h"

namespace web::dom {

// --- DOMPoint ------------------------------------------------------------------------------

RefPtr<DOMPointReadOnly> DOMPointReadOnly::create(double x, double y, double z, double w) {
  return adoptRef(new DOMPointReadOnly(x, y, z, w));
}
RefPtr<DOMPointReadOnly> DOMPointReadOnly::fromPoint(const DOMPointInit& o) { return create(o.x, o.y, o.z, o.w); }
RefPtr<DOMPoint> DOMPointReadOnly::matrixTransform(const DOMMatrixInit& matrix, ExceptionState& es) const {
  // §2.1 matrixTransform(): create a DOMMatrixReadOnly from the init (validate and fixup, which throws a
  // TypeError), then transform a point by it.
  RefPtr<DOMMatrixReadOnly> m = DOMMatrixReadOnly::fromMatrix(matrix, es);
  if (!m) return nullptr;
  return m->transformPoint(toInit());
}
JsonValue DOMPointReadOnly::toJSON() const {
  JsonValue::Object o;
  o.emplace_back("x", JsonValue(x_));
  o.emplace_back("y", JsonValue(y_));
  o.emplace_back("z", JsonValue(z_));
  o.emplace_back("w", JsonValue(w_));
  return JsonValue(std::move(o));
}
RefPtr<DOMPoint> DOMPoint::create(double x, double y, double z, double w) { return adoptRef(new DOMPoint(x, y, z, w)); }
RefPtr<DOMPoint> DOMPoint::fromPoint(const DOMPointInit& o) { return create(o.x, o.y, o.z, o.w); }

// --- DOMRect -------------------------------------------------------------------------------

namespace {
// §4: "minimum/maximum" of the two edges; NaN in either argument gives NaN.
double nanSafeMin(double a, double b) { return std::isnan(a) || std::isnan(b) ? NAN : std::min(a, b); }
double nanSafeMax(double a, double b) { return std::isnan(a) || std::isnan(b) ? NAN : std::max(a, b); }
}  // namespace

RefPtr<DOMRectReadOnly> DOMRectReadOnly::create(double x, double y, double w, double h) { return adoptRef(new DOMRectReadOnly(x, y, w, h)); }
RefPtr<DOMRectReadOnly> DOMRectReadOnly::fromRect(const DOMRectInit& o) { return create(o.x, o.y, o.width, o.height); }
double DOMRectReadOnly::top() const { return nanSafeMin(y_, y_ + height_); }
double DOMRectReadOnly::right() const { return nanSafeMax(x_, x_ + width_); }
double DOMRectReadOnly::bottom() const { return nanSafeMax(y_, y_ + height_); }
double DOMRectReadOnly::left() const { return nanSafeMin(x_, x_ + width_); }
JsonValue DOMRectReadOnly::toJSON() const {
  JsonValue::Object o;
  for (auto [k, v] : {std::pair<const char*, double>{"x", x_}, {"y", y_}, {"width", width_}, {"height", height_}, {"top", top()},
                      {"right", right()}, {"bottom", bottom()}, {"left", left()}})
    o.emplace_back(k, JsonValue(v));
  return JsonValue(std::move(o));
}
RefPtr<DOMRect> DOMRect::create(double x, double y, double w, double h) { return adoptRef(new DOMRect(x, y, w, h)); }
RefPtr<DOMRect> DOMRect::fromRect(const DOMRectInit& o) { return create(o.x, o.y, o.width, o.height); }
RefPtr<DOMRectList> DOMRectList::create(std::vector<RefPtr<DOMRect>> rects) { return adoptRef(new DOMRectList(std::move(rects))); }

// --- DOMQuad -------------------------------------------------------------------------------

RefPtr<DOMQuad> DOMQuad::create(const DOMPointInit& p1, const DOMPointInit& p2, const DOMPointInit& p3, const DOMPointInit& p4) {
  return adoptRef(new DOMQuad(DOMPoint::fromPoint(p1), DOMPoint::fromPoint(p2), DOMPoint::fromPoint(p3), DOMPoint::fromPoint(p4)));
}
RefPtr<DOMQuad> DOMQuad::fromRect(const DOMRectInit& r) {
  // §5.1 "create a DOMQuad from a DOMRectInit dictionary".
  return create({r.x, r.y, 0, 1}, {r.x + r.width, r.y, 0, 1}, {r.x + r.width, r.y + r.height, 0, 1}, {r.x, r.y + r.height, 0, 1});
}
RefPtr<DOMQuad> DOMQuad::fromQuad(const DOMQuadInit& q) { return create(q.p1, q.p2, q.p3, q.p4); }
RefPtr<DOMRect> DOMQuad::getBounds() const {
  // §5.2 getBounds(): NaN-propagating min/max over the four points.
  double left = nanSafeMin(nanSafeMin(p1_->x(), p2_->x()), nanSafeMin(p3_->x(), p4_->x()));
  double top = nanSafeMin(nanSafeMin(p1_->y(), p2_->y()), nanSafeMin(p3_->y(), p4_->y()));
  double right = nanSafeMax(nanSafeMax(p1_->x(), p2_->x()), nanSafeMax(p3_->x(), p4_->x()));
  double bottom = nanSafeMax(nanSafeMax(p1_->y(), p2_->y()), nanSafeMax(p3_->y(), p4_->y()));
  return DOMRect::create(left, top, right - left, bottom - top);
}
JsonValue DOMQuad::toJSON() const {
  JsonValue::Object o;
  o.emplace_back("p1", p1_->toJSON());
  o.emplace_back("p2", p2_->toJSON());
  o.emplace_back("p3", p3_->toJSON());
  o.emplace_back("p4", p4_->toJSON());
  return JsonValue(std::move(o));
}

}  // namespace web::dom
