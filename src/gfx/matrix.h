// Transforms.
//
// AffineTransform  2D affine (a b c d e f), the only kind cpp_canvas accepts.
// Transform        4x4 column-major matrix as CSS Transforms 2 defines
//                  (matrix3d order). Used for the full transform pipeline:
//                  compose transform functions, perspective, 3D rendering
//                  contexts, decomposition/interpolation for animations.
//                  isAffine() tells the painter whether it can push the
//                  matrix to cpp_canvas directly or must rasterize a layer and
//                  warp it (gfx::ExtCanvas::drawBitmapProjective).
// Doubles throughout: Chrome uses doubles for transforms and matching its
// layout geometry to 1px requires no extra drift.
#pragma once

#include <array>
#include <optional>

#include "gfx/geometry.h"

namespace web::gfx {

struct AffineTransform {
  // [a c e]
  // [b d f]
  double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;

  constexpr AffineTransform() = default;
  constexpr AffineTransform(double a_, double b_, double c_, double d_, double e_, double f_)
      : a(a_), b(b_), c(c_), d(d_), e(e_), f(f_) {}
  static AffineTransform translation(double tx, double ty) { return {1, 0, 0, 1, tx, ty}; }
  static AffineTransform scaling(double sx, double sy) { return {sx, 0, 0, sy, 0, 0}; }
  static AffineTransform rotation(double radians);

  bool isIdentity() const { return a == 1 && b == 0 && c == 0 && d == 1 && e == 0 && f == 0; }
  bool isIdentityOrTranslation() const { return a == 1 && b == 0 && c == 0 && d == 1; }
  bool isInvertible() const { return a * d - b * c != 0; }
  bool preservesAxisAlignment() const { return (b == 0 && c == 0) || (a == 0 && d == 0); }
  double xScale() const;  // length of the transformed unit x vector
  double yScale() const;
  std::optional<AffineTransform> inverse() const;
  // this * other (apply `other` first, then this), matching CSS composition.
  AffineTransform operator*(const AffineTransform& other) const;
  AffineTransform& preTranslate(double tx, double ty);
  AffineTransform& preScale(double sx, double sy);
  AffineTransform& preRotate(double radians);
  DoublePoint map(DoublePoint p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
  Point map(Point p) const {
    auto q = map(DoublePoint{p.x, p.y});
    return {static_cast<float>(q.x), static_cast<float>(q.y)};
  }
  Rect mapRect(const Rect& r) const;  // bounding box of the mapped corners
  bool operator==(const AffineTransform&) const = default;
};

class Transform {
 public:
  Transform();  // identity
  static Transform fromAffine(const AffineTransform& t);
  static Transform translation(double x, double y, double z = 0);
  static Transform scaling(double x, double y, double z = 1);
  static Transform rotation(double x, double y, double z, double radians);  // rotate3d
  static Transform skew(double radiansX, double radiansY);
  static Transform perspective(double depth);
  // Column-major 16 values (m11 m12 m13 m14 m21 ...), as matrix3d().
  static Transform fromColumnMajor(const std::array<double, 16>& m);

  double at(int row, int col) const { return m_[col * 4 + row]; }
  double& at(int row, int col) { return m_[col * 4 + row]; }
  const std::array<double, 16>& columnMajor() const { return m_; }

  bool isIdentity() const;
  bool isIdentityOrTranslation() const;
  bool isAffine() const;  // no 3D or perspective component (m13 m23 m31 m32 m33 m34 m43 trivial)
  bool is2dTranslation() const;
  bool hasPerspective() const;
  bool isInvertible() const;
  bool isFlat() const;  // z row/column are identity (used for 3D rendering context flattening)
  std::optional<Transform> inverse() const;
  AffineTransform toAffine() const;  // valid when isAffine()

  Transform operator*(const Transform& other) const;  // this * other
  Transform& preConcat(const Transform& other);   // *this = *this * other
  Transform& postConcat(const Transform& other);  // *this = other * *this
  Transform& translate(double x, double y, double z = 0);
  Transform& scale(double x, double y, double z = 1);
  Transform& rotate(double x, double y, double z, double radians);
  Transform& applyPerspective(double depth);
  // transform-origin handling: T(origin) * M * T(-origin).
  Transform& applyTransformOrigin(double ox, double oy, double oz);
  void flattenTo2d();

  // Point mapping with perspective divide. mapPoint returns nullopt when the
  // point maps behind the eye (w <= 0).
  std::optional<DoublePoint> mapPoint(DoublePoint p) const;
  Rect mapRect(const Rect& r) const;  // bounding box; clips points behind the eye to the rect edge
  // Maps a quad; used by hit testing and the projective warp.
  std::array<DoublePoint, 4> mapQuad(const Rect& r) const;

  // CSS Transforms 2 §Interpolation of Matrices: decompose, interpolate, recompose.
  struct Decomposed {
    double translate[3], scale[3], skew[3], perspective[4], quaternion[4];
  };
  std::optional<Decomposed> decompose() const;
  static Transform recompose(const Decomposed& d);
  static std::optional<Transform> interpolate(const Transform& from, const Transform& to, double progress);

  bool operator==(const Transform&) const = default;

 private:
  std::array<double, 16> m_;
};

}  // namespace web::gfx
