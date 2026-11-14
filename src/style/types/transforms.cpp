// Transform operations and matrices (CSS Transforms 1 §13, Transforms 2 §6, §14).
#include "style/types/transforms.h"
#include "style/computed/computed_value.h"

#include <algorithm>
#include <cmath>

#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/values/calc.h"
#include "dom/geometry/dom_matrix.h"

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

TransformOperations::TransformOperations(std::vector<TransformOperation> ops, RefPtr<const css::CSSValue> computed)
    : ops_(ops.empty() ? nullptr : std::make_shared<const std::vector<TransformOperation>>(std::move(ops))),
      value_(std::move(computed)) {}

TransformOperations::TransformOperations(const StyleValueRef& computed) {
  bool ok = true;
  if (computed.get()) *this = fromComputedValue(*computed.get(), ok);
  if (!ok) *this = TransformOperations();
}

const css::CSSValue* TransformOperations::get() const {
  if (empty()) return nullptr;
  if (!value_) value_ = toCSSValue(ComputedValueContext());
  return value_.get();
}

namespace {

// Reads the arguments of a computed transform function: px lengths, deg angles, plain numbers.
struct ComputedReader {
  bool ok = true;
  double number(const css::CSSValue& v) {
    if (v.is<css::CSSNumericValue>()) {
      const auto& n = v.to<css::CSSNumericValue>();
      if (n.unit() == css::Unit::Percentage) return n.value() / 100;
      if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return n.value();
    }
    ok = false;
    return 0;
  }
  double angle(const css::CSSValue& v) {
    if (v.is<css::CSSNumericValue>()) {
      const auto& n = v.to<css::CSSNumericValue>();
      if (css::categoryOf(n.unit()) == css::UnitCategory::Angle) return css::toCanonical(n.value(), n.unit());
      if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return n.value();   // unitless zero
    }
    ok = false;
    return 0;
  }
  Length length(const css::CSSValue& v) {
    if (v.is<css::CSSNumericValue>()) {
      const auto& n = v.to<css::CSSNumericValue>();
      if (n.unit() == css::Unit::Percentage) return Length::percent(static_cast<float>(n.value()));
      if (css::categoryOf(n.unit()) == css::UnitCategory::Length) return Length::fixed(static_cast<float>(css::toCanonical(n.value(), n.unit())));
      if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return Length::fixed(static_cast<float>(n.value()));
    } else if (v.is<css::CSSCalcValue>()) {
      const auto& calc = v.to<css::CSSCalcValue>();
      return Length::calculated(CalculationValue::create(RefPtr<const css::CalcNode>(&calc.root()), calc.range()));
    }
    ok = false;
    return Length::fixed(0);
  }
  double px(const css::CSSValue& v) {
    Length l = length(v);
    return l.isFixed() ? l.value() : (ok = false, 0);
  }
};

}  // namespace

// Transforms 1 §13 / Transforms 2 §15: each function in its canonical primitive (translateX(a) is translate(a, 0), ...).
TransformOperations TransformOperations::fromComputedValue(const css::CSSValue& value, bool& ok) {
  using FN = css::FunctionName;
  using Op = TransformOperation;
  ComputedReader r;
  std::vector<Op> ops;
  if (value.isKeyword(css::Keyword::None)) return {};
  css::CSSValueVector items = value.is<css::CSSValueList>() ? value.to<css::CSSValueList>().items() : css::CSSValueVector{RefPtr<const css::CSSValue>(&value)};
  for (const auto& item : items) {
    if (!item || !item->is<css::CSSFunctionValue>()) { ok = false; return {}; }
    const auto& f = item->to<css::CSSFunctionValue>();
    const css::CSSValueVector& a = f.items();
    auto need = [&](size_t n) {
      if (a.size() < n) r.ok = false;
      return a.size() >= n;
    };
    switch (f.name()) {
      case FN::Translate: if (need(1)) ops.push_back(Op::translate(r.length(*a[0]), a.size() > 1 ? r.length(*a[1]) : Length::fixed(0))); break;
      case FN::TranslateX: if (need(1)) ops.push_back(Op::translate(r.length(*a[0]), Length::fixed(0))); break;
      case FN::TranslateY: if (need(1)) ops.push_back(Op::translate(Length::fixed(0), r.length(*a[0]))); break;
      case FN::TranslateZ: if (need(1)) ops.push_back(Op::translate(Length::fixed(0), Length::fixed(0), r.px(*a[0]))); break;
      case FN::Translate3d: if (need(3)) ops.push_back(Op::translate(r.length(*a[0]), r.length(*a[1]), r.px(*a[2]))); break;
      case FN::Scale: if (need(1)) ops.push_back(Op::scale(r.number(*a[0]), a.size() > 1 ? r.number(*a[1]) : r.number(*a[0]))); break;
      case FN::ScaleX: if (need(1)) ops.push_back(Op::scale(r.number(*a[0]), 1)); break;
      case FN::ScaleY: if (need(1)) ops.push_back(Op::scale(1, r.number(*a[0]))); break;
      case FN::ScaleZ: if (need(1)) ops.push_back(Op::scale(1, 1, r.number(*a[0]))); break;
      case FN::Scale3d: if (need(3)) ops.push_back(Op::scale(r.number(*a[0]), r.number(*a[1]), r.number(*a[2]))); break;
      case FN::Rotate: case FN::RotateZ: if (need(1)) ops.push_back(Op::rotate(0, 0, 1, r.angle(*a[0]))); break;
      case FN::RotateX: if (need(1)) ops.push_back(Op::rotate(1, 0, 0, r.angle(*a[0]))); break;
      case FN::RotateY: if (need(1)) ops.push_back(Op::rotate(0, 1, 0, r.angle(*a[0]))); break;
      case FN::Rotate3d: if (need(4)) ops.push_back(Op::rotate(r.number(*a[0]), r.number(*a[1]), r.number(*a[2]), r.angle(*a[3]))); break;
      case FN::Skew: if (need(1)) ops.push_back(Op::skew(r.angle(*a[0]), a.size() > 1 ? r.angle(*a[1]) : 0)); break;
      case FN::SkewX: if (need(1)) ops.push_back(Op::skew(r.angle(*a[0]), 0)); break;
      case FN::SkewY: if (need(1)) ops.push_back(Op::skew(0, r.angle(*a[0]))); break;
      case FN::Perspective:
        if (need(1)) ops.push_back(Op::perspective(a[0]->isKeyword(css::Keyword::None) ? 0 : std::max(0.0, r.px(*a[0]))));
        break;
      case FN::Matrix:
        if (need(6)) {
          std::array<double, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
          m[0] = r.number(*a[0]), m[1] = r.number(*a[1]), m[4] = r.number(*a[2]), m[5] = r.number(*a[3]), m[12] = r.number(*a[4]), m[13] = r.number(*a[5]);
          ops.push_back(Op::matrix4(m, false));
        }
        break;
      case FN::Matrix3d:
        if (need(16)) {
          std::array<double, 16> m;
          for (size_t i = 0; i < 16; ++i) m[i] = r.number(*a[i]);
          ops.push_back(Op::matrix4(m, true));
        }
        break;
      default: r.ok = false;
    }
    if (!r.ok) { ok = false; return {}; }
  }
  return TransformOperations(std::move(ops), RefPtr<const css::CSSValue>(&value));
}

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

// ---- DOMMatrix(string): Geometry Interfaces 1 "parse a string into an abstract matrix" ---------------------------

namespace {

using FN = css::FunctionName;

// Step 4's "three-dimensional transform functions" (Transforms 2 §13.2), decided by name, not by value (Chrome:
// translate3d(1px, 2px, 0) and scaleZ(1) give is2D false). Chrome counts rotateZ() as 2D (a 2D RotateTransformOperation).
bool is3DFunction(FN n) {
  return n == FN::Matrix3d || n == FN::Translate3d || n == FN::TranslateZ || n == FN::Scale3d || n == FN::ScaleZ ||
         n == FN::Rotate3d || n == FN::RotateX || n == FN::RotateY || n == FN::Perspective;
}

// One argument as a context-free computed value, or null when it needs context. Step 2 fails a <length> without an
// absolute unit; Blink (TransformBuilder::HasRelativeLengths) also fails translate percentages, which need a box,
// while scale() percentages are numbers. Math functions are evaluated without context (relative units, percentages
// and sibling functions fail, as in Chrome: translate(calc(10px + 1em)) and translate(calc(10px * sibling-index())) throw).
RefPtr<const css::CSSValue> contextFreeArgument(const css::CSSValue& v, FN fn) {
  bool isScale = fn == FN::Scale || fn == FN::ScaleX || fn == FN::ScaleY || fn == FN::ScaleZ || fn == FN::Scale3d;
  double value = 0;
  css::Unit unit = css::Unit::Number;
  if (v.is<css::CSSNumericValue>()) {
    const auto& n = v.to<css::CSSNumericValue>();
    if (n.unit() == css::Unit::Percentage) return isScale ? RefPtr<const css::CSSValue>(&v) : nullptr;
    if (css::categoryOf(n.unit()) != css::UnitCategory::Number && !css::isAbsolute(n.unit())) return nullptr;
    value = css::toCanonical(n.value(), n.unit());
    unit = css::categoryOf(n.unit()) == css::UnitCategory::Length ? css::Unit::Px
           : css::categoryOf(n.unit()) == css::UnitCategory::Angle ? css::Unit::Deg : n.unit();
  } else if (v.is<css::CSSCalcValue>()) {
    const css::CalcType type = v.to<css::CSSCalcValue>().type();
    std::optional<double> d = css::evaluateContextFree(v.to<css::CSSCalcValue>().root());
    if (!d) return nullptr;
    value = *d;
    if (type.matches(css::UnitCategory::Length, false)) unit = css::Unit::Px;
    else if (type.matches(css::UnitCategory::Angle, false)) unit = css::Unit::Deg;
    else if (!type.isNumber()) return nullptr;
  } else {
    return RefPtr<const css::CSSValue>(&v);   // perspective(none)
  }
  // Transforms 2 §13.1 perspective(): a depth under 1px is treated as 1px (Chrome: perspective(0) gives m34 = -1).
  if (fn == FN::Perspective && unit == css::Unit::Px) value = std::max(1.0, value);
  return css::CSSNumericValue::create(value, unit);
}

}  // namespace

bool parseTransformListToMatrix(const String& transformList, dom::MatrixData& out) {
  out = dom::MatrixData{};
  // Step 1: the empty string is matrix(1, 0, 0, 1, 0, 0), the identity.
  if (transformList.isEmpty()) return true;
  // Step 2: the grammar of the transform property. A CSS-wide keyword or var() is not a <transform-list> or none.
  RefPtr<const css::TokenizedText> text = css::TokenizedText::tokenize(transformList.view());
  RefPtr<const css::CSSValue> parsed = css::parseLonghandValue(css::PropertyId::Transform, text->range(), css::ParserContext{});
  if (!parsed) return false;
  if (parsed->isKeyword(css::Keyword::None)) return true;   // step 3: none is the identity
  css::CSSValueVector items = parsed->is<css::CSSValueList>() ? parsed->to<css::CSSValueList>().items()
                                                              : css::CSSValueVector{parsed};
  css::CSSValueVector resolved;
  bool is2D = true;
  for (const auto& item : items) {
    if (!item || !item->is<css::CSSFunctionValue>()) return false;
    const auto& f = item->to<css::CSSFunctionValue>();
    css::CSSValueVector args;
    for (const auto& a : f.items()) {
      RefPtr<const css::CSSValue> r = a ? contextFreeArgument(*a, f.name()) : nullptr;
      if (!r) return false;
      args.push_back(std::move(r));
    }
    is2D = is2D && !is3DFunction(f.name());
    resolved.push_back(css::CSSFunctionValue::create(f.name(), std::move(args)));
  }
  bool ok = true;
  TransformOperations ops = TransformOperations::fromComputedValue(
      *css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(resolved)), ok);
  if (!ok) return false;
  // Steps 5-6: post-multiply the matrices of the functions from left to right (column-major is DOMMatrix's m11..m44).
  const gfx::Transform matrix = ops.toMatrix(0, 0);
  std::copy(matrix.columnMajor().begin(), matrix.columnMajor().end(), out.m);
  out.is2D = is2D;   // step 4
  return true;
}

void installTransformListParser() { dom::setTransformListParser(&parseTransformListToMatrix); }

}  // namespace web::style
