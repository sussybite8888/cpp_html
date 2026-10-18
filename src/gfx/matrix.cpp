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

// CSS Transforms 2 §"Interpolation of Matrices" (the unmatrix decomposition of Graphics Gems II, in this class's
// column-vector convention): M = Perspective * Translate * Rotate * Skew * Scale.
std::optional<Transform::Decomposed> Transform::decompose() const {
  double m[4][4];  // m[row][col]
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      m[r][c] = at(r, c);
      if (!std::isfinite(m[r][c])) return std::nullopt;
    }
  if (m[3][3] == 0) return std::nullopt;
  for (auto& row : m)
    for (double& v : row) v /= m[3][3];
  // M' = M without its perspective row; it must be invertible.
  Transform affinePart;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) affinePart.at(r, c) = m[r][c];
  auto inv = affinePart.inverse();
  if (!inv) return std::nullopt;
  Decomposed d{};
  if (m[3][0] != 0 || m[3][1] != 0 || m[3][2] != 0) {
    // perspective = (M'^-1)^T * (m30, m31, m32, 1)
    const double rhs[4] = {m[3][0], m[3][1], m[3][2], 1};
    for (int i = 0; i < 4; ++i) {
      d.perspective[i] = 0;
      for (int j = 0; j < 4; ++j) d.perspective[i] += inv->at(j, i) * rhs[j];
    }
  } else {
    d.perspective[0] = d.perspective[1] = d.perspective[2] = 0;
    d.perspective[3] = 1;
  }
  for (int i = 0; i < 3; ++i) d.translate[i] = m[i][3];
  double col[3][3];  // col[k] is the image of basis vector k
  for (int k = 0; k < 3; ++k)
    for (int i = 0; i < 3; ++i) col[k][i] = m[i][k];
  auto dot = [](const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
  auto len = [&](const double* a) { return std::sqrt(dot(a, a)); };
  auto normalize = [&](double* a, double l) {
    for (int i = 0; i < 3; ++i) a[i] /= l;
  };
  auto combine = [](double* a, const double* b, double k) {
    for (int i = 0; i < 3; ++i) a[i] -= k * b[i];
  };
  d.scale[0] = len(col[0]);
  if (d.scale[0] == 0) return std::nullopt;
  normalize(col[0], d.scale[0]);
  d.skew[0] = dot(col[0], col[1]);  // xy
  combine(col[1], col[0], d.skew[0]);
  d.scale[1] = len(col[1]);
  if (d.scale[1] == 0) return std::nullopt;
  normalize(col[1], d.scale[1]);
  d.skew[0] /= d.scale[1];
  d.skew[1] = dot(col[0], col[2]);  // xz
  combine(col[2], col[0], d.skew[1]);
  d.skew[2] = dot(col[1], col[2]);  // yz
  combine(col[2], col[1], d.skew[2]);
  d.scale[2] = len(col[2]);
  if (d.scale[2] == 0) return std::nullopt;
  normalize(col[2], d.scale[2]);
  d.skew[1] /= d.scale[2];
  d.skew[2] /= d.scale[2];
  // A left-handed basis means a reflection: fold it into the scale.
  double cross[3] = {col[1][1] * col[2][2] - col[1][2] * col[2][1], col[1][2] * col[2][0] - col[1][0] * col[2][2],
                     col[1][0] * col[2][1] - col[1][1] * col[2][0]};
  if (dot(col[0], cross) < 0) {
    for (int k = 0; k < 3; ++k) {
      d.scale[k] = -d.scale[k];
      for (int i = 0; i < 3; ++i) col[k][i] = -col[k][i];
    }
  }
  // Rotation matrix R (columns col[k]) to a unit quaternion; R[r][c] = col[c][r].
  auto R = [&](int r, int c) { return col[c][r]; };
  double trace = R(0, 0) + R(1, 1) + R(2, 2);
  double x, y, z, w;
  if (trace > 0) {
    double s = std::sqrt(trace + 1) * 2;
    w = 0.25 * s;
    x = (R(2, 1) - R(1, 2)) / s;
    y = (R(0, 2) - R(2, 0)) / s;
    z = (R(1, 0) - R(0, 1)) / s;
  } else if (R(0, 0) > R(1, 1) && R(0, 0) > R(2, 2)) {
    double s = std::sqrt(1 + R(0, 0) - R(1, 1) - R(2, 2)) * 2;
    w = (R(2, 1) - R(1, 2)) / s;
    x = 0.25 * s;
    y = (R(0, 1) + R(1, 0)) / s;
    z = (R(0, 2) + R(2, 0)) / s;
  } else if (R(1, 1) > R(2, 2)) {
    double s = std::sqrt(1 + R(1, 1) - R(0, 0) - R(2, 2)) * 2;
    w = (R(0, 2) - R(2, 0)) / s;
    x = (R(0, 1) + R(1, 0)) / s;
    y = 0.25 * s;
    z = (R(1, 2) + R(2, 1)) / s;
  } else {
    double s = std::sqrt(1 + R(2, 2) - R(0, 0) - R(1, 1)) * 2;
    w = (R(1, 0) - R(0, 1)) / s;
    x = (R(0, 2) + R(2, 0)) / s;
    y = (R(1, 2) + R(2, 1)) / s;
    z = 0.25 * s;
  }
  d.quaternion[0] = x;
  d.quaternion[1] = y;
  d.quaternion[2] = z;
  d.quaternion[3] = w;
  return d;
}

Transform Transform::recompose(const Decomposed& d) {
  double x = d.quaternion[0], y = d.quaternion[1], z = d.quaternion[2], w = d.quaternion[3];
  Transform rot;
  rot.at(0, 0) = 1 - 2 * (y * y + z * z);
  rot.at(0, 1) = 2 * (x * y - z * w);
  rot.at(0, 2) = 2 * (x * z + y * w);
  rot.at(1, 0) = 2 * (x * y + z * w);
  rot.at(1, 1) = 1 - 2 * (x * x + z * z);
  rot.at(1, 2) = 2 * (y * z - x * w);
  rot.at(2, 0) = 2 * (x * z - y * w);
  rot.at(2, 1) = 2 * (y * z + x * w);
  rot.at(2, 2) = 1 - 2 * (x * x + y * y);
  Transform skew;  // unit upper-triangular: columns (1,0,0), (xy,1,0), (xz,yz,1)
  skew.at(0, 1) = d.skew[0];
  skew.at(0, 2) = d.skew[1];
  skew.at(1, 2) = d.skew[2];
  Transform persp;
  for (int i = 0; i < 4; ++i) persp.at(3, i) = d.perspective[i];
  return persp * translation(d.translate[0], d.translate[1], d.translate[2]) * rot * skew *
         scaling(d.scale[0], d.scale[1], d.scale[2]);
}

std::optional<Transform> Transform::interpolate(const Transform& from, const Transform& to, double progress) {
  if (progress == 0) return from;
  if (progress == 1) return to;
  auto a = from.decompose(), b = to.decompose();
  if (!a || !b) return std::nullopt;
  Decomposed r{};
  auto mix = [&](double p, double q) { return p + (q - p) * progress; };
  for (int i = 0; i < 3; ++i) {
    r.translate[i] = mix(a->translate[i], b->translate[i]);
    r.scale[i] = mix(a->scale[i], b->scale[i]);
    r.skew[i] = mix(a->skew[i], b->skew[i]);
  }
  for (int i = 0; i < 4; ++i) r.perspective[i] = mix(a->perspective[i], b->perspective[i]);
  // Quaternion slerp, taking the shorter arc.
  double qa[4], qb[4], dot = 0;
  for (int i = 0; i < 4; ++i) {
    qa[i] = a->quaternion[i];
    qb[i] = b->quaternion[i];
    dot += qa[i] * qb[i];
  }
  if (dot < 0) {
    for (double& v : qb) v = -v;
    dot = -dot;
  }
  dot = std::min(dot, 1.0);
  double k1, k2;
  if (dot > 0.9995) {  // nearly parallel: linear interpolation is exact enough and avoids 0/0
    k1 = 1 - progress;
    k2 = progress;
  } else {
    double theta = std::acos(dot), s = std::sin(theta);
    k1 = std::sin((1 - progress) * theta) / s;
    k2 = std::sin(progress * theta) / s;
  }
  double len = 0;
  for (int i = 0; i < 4; ++i) {
    r.quaternion[i] = k1 * qa[i] + k2 * qb[i];
    len += r.quaternion[i] * r.quaternion[i];
  }
  len = std::sqrt(len);
  if (len > 0)
    for (double& v : r.quaternion) v /= len;
  return recompose(r);
}

}  // namespace web::gfx
