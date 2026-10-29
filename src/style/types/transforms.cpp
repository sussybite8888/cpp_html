// Transform operations and matrices (CSS Transforms 1 §13, Transforms 2 §6, §14).
#include "style/types/transforms.h"
#include "style/computed/computed_value.h"

#include <algorithm>
#include <cmath>

namespace web::style {

namespace {
constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
bool finite(double d) { return std::isfinite(d); }
}  // namespace

bool TransformOperation::operator==(const TransformOperation& o) const {
  if (type != o.type || is3D != o.is3D || !(x == o.x) || !(y == o.y)) return false;
  for (int i = 0; i < 4; ++i)
    if (v[i] != o.v[i]) return false;
  if (!matrix != !o.matrix) return false;
  return !matrix || *matrix == *o.matrix;
}

TransformOperation TransformOperation::translate(Length x, Length y, double z) {
  TransformOperation op;
  op.type = Type::Translate;
  op.x = std::move(x);
  op.y = std::move(y);
  op.v[0] = z;
  op.is3D = z != 0;
  return op;
}

TransformOperation TransformOperation::scale(double sx, double sy, double sz) {
  TransformOperation op;
  op.type = Type::Scale;
  op.v[0] = sx, op.v[1] = sy, op.v[2] = sz;
  op.is3D = sz != 1;
  return op;
}

TransformOperation TransformOperation::rotate(double ax, double ay, double az, double degrees) {
  TransformOperation op;
  op.type = Type::Rotate;
  op.v[0] = ax, op.v[1] = ay, op.v[2] = az, op.v[3] = degrees;
  op.is3D = ax != 0 || ay != 0;
  return op;
}

TransformOperation TransformOperation::skew(double ax, double ay) {
  TransformOperation op;
  op.type = Type::Skew;
  op.v[0] = ax, op.v[1] = ay;
  return op;
}

TransformOperation TransformOperation::perspective(double depthPx) {
  TransformOperation op;
  op.type = Type::Perspective;
  op.v[0] = depthPx;
  op.is3D = true;
  return op;
}

TransformOperation TransformOperation::matrix4(const std::array<double, 16>& m, bool is3D) {
  TransformOperation op;
  op.type = Type::Matrix;
  op.matrix = std::make_shared<const std::array<double, 16>>(m);
  op.is3D = is3D;
  return op;
}

bool TransformOperation::isIdentityOperation() const {
  switch (type) {
    case Type::Translate: return x.isZero() && y.isZero() && v[0] == 0;
    case Type::Scale: return v[0] == 1 && v[1] == 1 && v[2] == 1;
    case Type::Rotate: return v[3] == 0 || (v[0] == 0 && v[1] == 0 && v[2] == 0);
    case Type::Skew: return v[0] == 0 && v[1] == 0;
    case Type::Perspective: return v[0] == 0;
    case Type::Matrix: return matrix && gfx::Transform::fromColumnMajor(*matrix).isIdentity();
  }
  return false;
}

// Transforms 1 §13 (the matrices of the functions) and Transforms 2 §6.1 (percentages refer to the reference box).
gfx::Transform TransformOperation::toMatrix(double w, double h) const {
  switch (type) {
    case Type::Translate: {
      double tx = x.isCalculated() ? x.calculation().evaluate(static_cast<float>(w)) : x.isPercent() ? w * x.value() / 100 : x.value();
      double ty = y.isCalculated() ? y.calculation().evaluate(static_cast<float>(h)) : y.isPercent() ? h * y.value() / 100 : y.value();
      return gfx::Transform::translation(finite(tx) ? tx : 0, finite(ty) ? ty : 0, finite(v[0]) ? v[0] : 0);
    }
    case Type::Scale: return gfx::Transform::scaling(v[0], v[1], v[2]);
    case Type::Rotate: return gfx::Transform::rotation(v[0], v[1], v[2], v[3] * kDegToRad);
    case Type::Skew: return gfx::Transform::skew(v[0] * kDegToRad, v[1] * kDegToRad);
    case Type::Perspective:
      // Transforms 2 §14: perspective(none) and a depth under 1px contribute no / a clamped projection.
      return v[0] > 0 ? gfx::Transform::perspective(std::max(1.0, v[0])) : gfx::Transform();
    case Type::Matrix: return matrix ? gfx::Transform::fromColumnMajor(*matrix) : gfx::Transform();
  }
  return gfx::Transform();
}

TransformOperations::TransformOperations(std::vector<TransformOperation> ops)
    : ops_(ops.empty() ? nullptr : std::make_shared<const std::vector<TransformOperation>>(std::move(ops))) {}

const std::vector<TransformOperation>& TransformOperations::operations() const {
  static const std::vector<TransformOperation> kEmpty;
  return ops_ ? *ops_ : kEmpty;
}

bool TransformOperations::has3D() const {
  for (const auto& op : operations())
    if (op.is3D) return true;
  return false;
}

bool TransformOperations::hasPercent() const {
  for (const auto& op : operations())
    if (op.hasPercent()) return true;
  return false;
}

gfx::Transform TransformOperations::toMatrix(double w, double h) const {
  gfx::Transform m;
  for (const auto& op : operations()) m.preConcat(op.toMatrix(w, h));
  return m;
}

bool TransformOperations::operator==(const TransformOperations& o) const {
  return ops_ == o.ops_ || operations() == o.operations();
}

gfx::Transform computeTransform(const TransformOperations& transform, const std::optional<TransformOperation>& translate,
                                const std::optional<TransformOperation>& rotate,
                                const std::optional<TransformOperation>& scale, const TransformOrigin& origin,
                                double w, double h) {
  gfx::Transform m;
  if (translate) m.preConcat(translate->toMatrix(w, h));
  if (rotate) m.preConcat(rotate->toMatrix(w, h));
  if (scale) m.preConcat(scale->toMatrix(w, h));
  m.preConcat(transform.toMatrix(w, h));
  if (m.isIdentity()) return m;
  auto resolve = [](const Length& l, double base) {
    double r = l.isCalculated() ? l.calculation().evaluate(static_cast<float>(base)) : l.isPercent() ? base * l.value() / 100 : l.value();
    return finite(r) ? r : 0.0;
  };
  m.applyTransformOrigin(resolve(origin.x, w), resolve(origin.y, h), origin.z);
  return m;
}

RefPtr<const css::CSSValue> matrixCSSValue(const gfx::Transform& t) {
  auto num = [](double d) { return css::CSSNumericValue::create(std::isfinite(d) ? d : 0, css::Unit::Number); };
  css::CSSValueVector items;
  if (t.isAffine()) {
    gfx::AffineTransform a = t.toAffine();
    for (double d : {a.a, a.b, a.c, a.d, a.e, a.f}) items.push_back(num(d));
    return css::CSSFunctionValue::create(css::FunctionName::Matrix, std::move(items));
  }
  for (double d : t.columnMajor()) items.push_back(num(d));
  return css::CSSFunctionValue::create(css::FunctionName::Matrix3d, std::move(items));
}

}  // namespace web::style

// ---- computed-value serialization ------------------------------------------------------------------------------


namespace web::style {

namespace {
RefPtr<const css::CSSValue> number(double d) { return css::CSSNumericValue::create(std::isfinite(d) ? d : 0, css::Unit::Number); }
}  // namespace

RefPtr<const css::CSSValue> TransformOperation::toCSSValue(const ComputedValueContext& ctx) const {
  using FN = css::FunctionName;
  css::CSSValueVector items;
  switch (type) {
    case Type::Translate:
      items = {computedLength(x, ctx), computedLength(y, ctx)};
      if (v[0] != 0) {
        items.push_back(computedPixels(static_cast<float>(v[0]), ctx));
        return css::CSSFunctionValue::create(FN::Translate3d, std::move(items));
      }
      return css::CSSFunctionValue::create(FN::Translate, std::move(items));
    case Type::Scale:
      items = {number(v[0]), number(v[1])};
      if (is3D) {
        items.push_back(number(v[2]));
        return css::CSSFunctionValue::create(FN::Scale3d, std::move(items));
      }
      return css::CSSFunctionValue::create(FN::Scale, std::move(items));
    case Type::Rotate:
      if (!is3D) return css::CSSFunctionValue::create(FN::Rotate, {computedAngle(v[3])});
      return css::CSSFunctionValue::create(FN::Rotate3d, {number(v[0]), number(v[1]), number(v[2]), computedAngle(v[3])});
    case Type::Skew: return css::CSSFunctionValue::create(FN::Skew, {computedAngle(v[0]), computedAngle(v[1])});
    case Type::Perspective:
      return css::CSSFunctionValue::create(FN::Perspective, {v[0] > 0 ? computedPixels(static_cast<float>(v[0]), ctx) : computedKeyword(css::Keyword::None)});
    case Type::Matrix: {
      for (double d : *matrix) items.push_back(number(d));
      if (!is3D) {
        items = {items[0], items[1], items[4], items[5], items[12], items[13]};
        return css::CSSFunctionValue::create(FN::Matrix, std::move(items));
      }
      return css::CSSFunctionValue::create(FN::Matrix3d, std::move(items));
    }
  }
  return computedKeyword(css::Keyword::None);
}

RefPtr<const css::CSSValue> TransformOperations::toCSSValue(const ComputedValueContext& ctx) const {
  if (empty()) return computedKeyword(css::Keyword::None);
  css::CSSValueVector items;
  for (const auto& op : operations()) items.push_back(op.toCSSValue(ctx));
  return css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(items));
}

}  // namespace web::style
