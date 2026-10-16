#include "gfx/matrix.h"

#include <cmath>

namespace web::gfx {

AffineTransform AffineTransform::rotation(double radians) {
  double c = std::cos(radians), s = std::sin(radians);
  return {c, s, -s, c, 0, 0};
}

double AffineTransform::xScale() const { return std::sqrt(a * a + b * b); }
double AffineTransform::yScale() const { return std::sqrt(c * c + d * d); }

std::optional<AffineTransform> AffineTransform::inverse() const {
  double det = a * d - b * c;
  if (det == 0 || !std::isfinite(det)) return std::nullopt;
  double inv = 1 / det;
  return AffineTransform(d * inv, -b * inv, -c * inv, a * inv, (c * f - d * e) * inv, (b * e - a * f) * inv);
}

AffineTransform AffineTransform::operator*(const AffineTransform& o) const {
  // Result applies o first, then this: this.map(o.map(p)).
  return {a * o.a + c * o.b, b * o.a + d * o.b, a * o.c + c * o.d, b * o.c + d * o.d, a * o.e + c * o.f + e,
          b * o.e + d * o.f + f};
}

AffineTransform& AffineTransform::preTranslate(double tx, double ty) {
  *this = *this * translation(tx, ty);
  return *this;
}
AffineTransform& AffineTransform::preScale(double sx, double sy) {
  *this = *this * scaling(sx, sy);
  return *this;
}
AffineTransform& AffineTransform::preRotate(double radians) {
  *this = *this * rotation(radians);
  return *this;
}

Rect AffineTransform::mapRect(const Rect& r) const {
  Point p[4] = {map(Point(r.x, r.y)), map(Point(r.right(), r.y)), map(Point(r.right(), r.bottom())),
                map(Point(r.x, r.bottom()))};
  float l = p[0].x, t = p[0].y, rr = p[0].x, b = p[0].y;
  for (int i = 1; i < 4; ++i) {
    l = std::min(l, p[i].x);
    rr = std::max(rr, p[i].x);
    t = std::min(t, p[i].y);
    b = std::max(b, p[i].y);
  }
  return Rect::fromEdges(l, t, rr, b);
}

// --- Transform ---------------------------------------------------------------------

Transform::Transform() : m_{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1} {}

Transform Transform::fromAffine(const AffineTransform& t) {
  Transform m;
  m.at(0, 0) = t.a;
  m.at(1, 0) = t.b;
  m.at(0, 1) = t.c;
  m.at(1, 1) = t.d;
  m.at(0, 3) = t.e;
  m.at(1, 3) = t.f;
  return m;
}

Transform Transform::translation(double x, double y, double z) {
  Transform m;
  m.at(0, 3) = x;
  m.at(1, 3) = y;
  m.at(2, 3) = z;
  return m;
}

Transform Transform::scaling(double x, double y, double z) {
  Transform m;
  m.at(0, 0) = x;
  m.at(1, 1) = y;
  m.at(2, 2) = z;
  return m;
}

Transform Transform::rotation(double x, double y, double z, double angle) {
  double len = std::sqrt(x * x + y * y + z * z);
  if (len == 0) return Transform();
  x /= len;
  y /= len;
  z /= len;
  double c = std::cos(angle), s = std::sin(angle), t = 1 - c;
  Transform m;
  m.at(0, 0) = c + x * x * t;
  m.at(1, 0) = y * x * t + z * s;
  m.at(2, 0) = z * x * t - y * s;
  m.at(0, 1) = x * y * t - z * s;
  m.at(1, 1) = c + y * y * t;
  m.at(2, 1) = z * y * t + x * s;
  m.at(0, 2) = x * z * t + y * s;
  m.at(1, 2) = y * z * t - x * s;
  m.at(2, 2) = c + z * z * t;
  return m;
}

Transform Transform::skew(double ax, double ay) {
  Transform m;
  m.at(0, 1) = std::tan(ax);
  m.at(1, 0) = std::tan(ay);
  return m;
}

Transform Transform::perspective(double depth) {
  Transform m;
  if (depth > 0) m.at(3, 2) = -1 / depth;
  return m;
}

Transform Transform::fromColumnMajor(const std::array<double, 16>& m) {
  Transform t;
  t.m_ = m;
  return t;
}

bool Transform::isIdentity() const { return *this == Transform(); }

bool Transform::isIdentityOrTranslation() const {
  Transform t = *this;
  t.at(0, 3) = t.at(1, 3) = t.at(2, 3) = 0;
  return t.isIdentity();
}

bool Transform::isAffine() const {
  return at(2, 0) == 0 && at(2, 1) == 0 && at(0, 2) == 0 && at(1, 2) == 0 && at(2, 2) == 1 && at(2, 3) == 0 &&
         at(3, 0) == 0 && at(3, 1) == 0 && at(3, 2) == 0 && at(3, 3) == 1;
}

bool Transform::is2dTranslation() const { return isAffine() && at(0, 0) == 1 && at(1, 1) == 1 && at(0, 1) == 0 && at(1, 0) == 0; }
bool Transform::hasPerspective() const { return at(3, 0) != 0 || at(3, 1) != 0 || at(3, 2) != 0 || at(3, 3) != 1; }
bool Transform::isFlat() const {
  return at(0, 2) == 0 && at(1, 2) == 0 && at(2, 0) == 0 && at(2, 1) == 0 && at(2, 2) == 1 && at(2, 3) == 0 && at(3, 2) == 0;
}

AffineTransform Transform::toAffine() const { return {at(0, 0), at(1, 0), at(0, 1), at(1, 1), at(0, 3), at(1, 3)}; }

Transform Transform::operator*(const Transform& o) const {
  Transform r;
  for (int row = 0; row < 4; ++row)
    for (int col = 0; col < 4; ++col) {
      double s = 0;
      for (int k = 0; k < 4; ++k) s += at(row, k) * o.at(k, col);
      r.at(row, col) = s;
    }
  return r;
}

Transform& Transform::preConcat(const Transform& o) { return *this = *this * o; }
Transform& Transform::postConcat(const Transform& o) { return *this = o * *this; }
Transform& Transform::translate(double x, double y, double z) { return preConcat(translation(x, y, z)); }
Transform& Transform::scale(double x, double y, double z) { return preConcat(scaling(x, y, z)); }
Transform& Transform::rotate(double x, double y, double z, double radians) { return preConcat(rotation(x, y, z, radians)); }
Transform& Transform::applyPerspective(double depth) { return preConcat(perspective(depth)); }
Transform& Transform::applyTransformOrigin(double ox, double oy, double oz) {
  *this = translation(ox, oy, oz) * *this * translation(-ox, -oy, -oz);
  return *this;
}

void Transform::flattenTo2d() {
  at(0, 2) = at(1, 2) = at(2, 0) = at(2, 1) = at(2, 3) = at(3, 2) = 0;
  at(2, 2) = 1;
}

bool Transform::isInvertible() const { return inverse().has_value(); }

std::optional<Transform> Transform::inverse() const {
  // Gauss-Jordan on a 4x8 augmented matrix.
  double a[4][8];
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      a[r][c] = at(r, c);
      a[r][c + 4] = r == c ? 1 : 0;
    }
  for (int col = 0; col < 4; ++col) {
    int pivot = col;
    for (int r = col + 1; r < 4; ++r)
      if (std::fabs(a[r][col]) > std::fabs(a[pivot][col])) pivot = r;
    if (std::fabs(a[pivot][col]) < 1e-12) return std::nullopt;
    if (pivot != col)
      for (int c = 0; c < 8; ++c) std::swap(a[pivot][c], a[col][c]);
    double inv = 1 / a[col][col];
    for (int c = 0; c < 8; ++c) a[col][c] *= inv;
    for (int r = 0; r < 4; ++r) {
      if (r == col) continue;
      double f = a[r][col];
      if (f == 0) continue;
      for (int c = 0; c < 8; ++c) a[r][c] -= f * a[col][c];
    }
  }
  Transform out;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) out.at(r, c) = a[r][c + 4];
  return out;
}

std::optional<DoublePoint> Transform::mapPoint(DoublePoint p) const {
  double x = at(0, 0) * p.x + at(0, 1) * p.y + at(0, 3);
  double y = at(1, 0) * p.x + at(1, 1) * p.y + at(1, 3);
  double w = at(3, 0) * p.x + at(3, 1) * p.y + at(3, 3);
  if (w <= 0) return std::nullopt;
  return DoublePoint{x / w, y / w};
}

std::array<DoublePoint, 4> Transform::mapQuad(const Rect& r) const {
  DoublePoint corners[4] = {{r.x, r.y}, {r.right(), r.y}, {r.right(), r.bottom()}, {r.x, r.bottom()}};
  std::array<DoublePoint, 4> out;
  for (int i = 0; i < 4; ++i) {
    auto m = mapPoint(corners[i]);
    out[i] = m ? *m : corners[i];
  }
  return out;
}

Rect Transform::mapRect(const Rect& r) const {
  if (isAffine()) return toAffine().mapRect(r);
  auto q = mapQuad(r);
  double l = q[0].x, t = q[0].y, rr = q[0].x, b = q[0].y;
  for (int i = 1; i < 4; ++i) {
    l = std::min(l, q[i].x);
    rr = std::max(rr, q[i].x);
    t = std::min(t, q[i].y);
    b = std::max(b, q[i].y);
  }
  return Rect::fromEdges(static_cast<float>(l), static_cast<float>(t), static_cast<float>(rr), static_cast<float>(b));
}

// Decomposition/interpolation (CSS Transforms 2 §Interpolation of Matrices)
// belongs to the paint-transforms package.
std::optional<Transform::Decomposed> Transform::decompose() const { return std::nullopt; }
Transform Transform::recompose(const Decomposed&) { return Transform(); }
std::optional<Transform> Transform::interpolate(const Transform& from, const Transform& to, double progress) {
  if (progress <= 0) return from;
  if (progress >= 1) return to;
  return std::nullopt;
}

}  // namespace web::gfx
