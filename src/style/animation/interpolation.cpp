// Combining computed values for animations (Web Animations 1 §5.3-§5.4.4, CSS Values 4 §3 "combining values",
// CSS Transforms 1 §9 / 2 §? "interpolation of transforms", Filter Effects 1 §? "interpolation of filters", CSS
// Backgrounds 3 §7.? shadow interpolation, CSS Color 4 §12 color interpolation).
//
// Values are the computed CSSValue forms style::computedValueForProperty produces (lengths in px, colors absolute,
// transforms as canonical function lists), so combining is structural: numbers with numbers of a compatible unit,
// lists and functions item by item, with property-specific padding for transform, filter and shadow lists. The
// result is again a valid specified value the style builder applies as the Animation or Transition origin.
#include "style/animation/interpolation.h"

#include <cmath>
#include <numeric>

#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "gfx/color_space.h"
#include "gfx/matrix.h"
#include "style/types/box.h"
#include "style/types/transforms.h"

namespace web::style::animation {

using css::CSSValue;
using css::Keyword;
using css::PropertyId;
using css::Unit;
using FN = css::FunctionName;
using Sep = css::CSSValueList::Separator;

namespace {

Value num(double v, Unit u) { return css::CSSNumericValue::create(std::isfinite(v) ? v : 0, u); }

bool isKeyword(const CSSValue& v, Keyword k) { return v.is<css::CSSKeywordValue>() && v.to<css::CSSKeywordValue>().keyword() == k; }

Unit canonicalUnit(css::UnitCategory c, Unit u) {
  switch (c) {
    case css::UnitCategory::Length: return css::isAbsolute(u) ? Unit::Px : u;
    case css::UnitCategory::Angle: return Unit::Deg;
    case css::UnitCategory::Time: return Unit::S;
    case css::UnitCategory::Frequency: return Unit::Hz;
    case css::UnitCategory::Resolution: return Unit::Dppx;
    default: return u;
  }
}

// A numeric value in its canonical unit.
void canonicalize(const css::CSSNumericValue& n, double& v, Unit& u) {
  const css::UnitCategory cat = css::categoryOf(n.unit());
  u = canonicalUnit(cat, n.unit());
  v = u == n.unit() ? n.value() : css::toCanonical(n.value(), n.unit());
}

bool isLengthPercentageLike(const CSSValue& v) {
  if (v.is<css::CSSNumericValue>()) {
    css::UnitCategory c = css::categoryOf(v.to<css::CSSNumericValue>().unit());
    return c == css::UnitCategory::Length || c == css::UnitCategory::Percent;
  }
  if (v.is<css::CSSCalcValue>()) {
    const css::CalcType& t = v.to<css::CSSCalcValue>().type();
    return t.matches(css::UnitCategory::Length, true) || t.matches(css::UnitCategory::Percent, false);
  }
  return false;
}

RefPtr<const css::CalcNode> calcNodeOf(const CSSValue& v) {
  if (v.is<css::CSSCalcValue>()) return RefPtr<const css::CalcNode>(&v.to<css::CSSCalcValue>().root());
  const auto& n = v.to<css::CSSNumericValue>();
  double cv;
  Unit cu;
  canonicalize(n, cv, cu);
  return css::CalcNode::leaf(cv, cu);
}

// <length-percentage> mixes become calc(): CSS Values 4 §3.? "interpolated as a calc() of the two".
Value combineCalc(const CSSValue& a, const CSSValue& b, double wa, double wb) {
  using css::CalcNode;
  using css::CalcOp;
  std::vector<RefPtr<const CalcNode>> terms;
  if (wa != 0) terms.push_back(CalcNode::create(CalcOp::Product, {calcNodeOf(a), CalcNode::leaf(wa, Unit::Number)}));
  if (wb != 0) terms.push_back(CalcNode::create(CalcOp::Product, {calcNodeOf(b), CalcNode::leaf(wb, Unit::Number)}));
  if (terms.empty()) return num(0, Unit::Px);
  RefPtr<const CalcNode> sum = terms.size() == 1 ? terms[0] : CalcNode::create(CalcOp::Sum, std::move(terms));
  if (!sum->type().valid) return nullptr;
  RefPtr<const CalcNode> s = css::simplify(*sum);
  if (!s) return nullptr;
  if (s->isNumericLeaf()) return num(s->value(), s->unit());
  return css::CSSCalcValue::create(std::move(s), css::ValueRange{});
}

Value combineNumeric(const CSSValue& a, const CSSValue& b, double wa, double wb) {
  if (a.is<css::CSSNumericValue>() && b.is<css::CSSNumericValue>()) {
    double va, vb;
    Unit ua, ub;
    canonicalize(a.to<css::CSSNumericValue>(), va, ua);
    canonicalize(b.to<css::CSSNumericValue>(), vb, ub);
    const bool numberA = ua == Unit::Number || ua == Unit::Integer, numberB = ub == Unit::Number || ub == Unit::Integer;
    if (numberA && numberB) {
      double r = va * wa + vb * wb;
      // CSS Values 4 §3: integers interpolate as reals, then round to the nearest integer (halfway up).
      if (ua == Unit::Integer && ub == Unit::Integer) return num(std::floor(r + 0.5), Unit::Integer);
      return num(r, Unit::Number);
    }
    if (ua == ub) return num(va * wa + vb * wb, ua);
  }
  if (isLengthPercentageLike(a) && isLengthPercentageLike(b)) return combineCalc(a, b, wa, wb);
  if ((a.is<css::CSSCalcValue>() || a.is<css::CSSNumericValue>()) && (b.is<css::CSSCalcValue>() || b.is<css::CSSNumericValue>())) {
    // Other calc() mixes of one category (angles, numbers) evaluate context-free.
    auto evalOf = [](const CSSValue& v, Unit& u) -> std::optional<double> {
      if (v.is<css::CSSNumericValue>()) {
        double d;
        canonicalize(v.to<css::CSSNumericValue>(), d, u);
        return d;
      }
      const css::CalcType& t = v.to<css::CSSCalcValue>().type();
      for (auto [cat, unit] : {std::pair{css::UnitCategory::Angle, Unit::Deg}, {css::UnitCategory::Time, Unit::S},
                               {css::UnitCategory::Number, Unit::Number}}) {
        if (t.matches(cat, false)) {
          u = unit;
          return css::evaluateContextFree(v.to<css::CSSCalcValue>().root());
        }
      }
      return std::nullopt;
    };
    Unit ua = Unit::Unknown, ub = Unit::Unknown;
    std::optional<double> va = evalOf(a, ua), vb = evalOf(b, ub);
    if (va && vb && ua == ub) return num(*va * wa + *vb * wb, ua);
  }
  return nullptr;
}

gfx::SpaceColor spaceColor(const css::CSSColor& c) {
  gfx::SpaceColor s;
  s.space = c.space;
  s.c = {c.components[0], c.components[1], c.components[2]};
  // Legacy colors are 8-bit RGBA in Chrome before they interpolate (rgba(0, 0, 255, 0.5) has alpha 128/255).
  s.alpha = c.legacySyntax && c.space == gfx::CssColorSpace::Srgb ? std::round(c.alpha * 255) / 255 : c.alpha;
  s.noneMask = c.noneMask;
  return s;
}

// CSS Color 4 §12: legacy colors interpolate in premultiplied sRGB and stay legacy; others in Oklab. Addition (the
// weights do not sum to one) adds premultiplied sRGB components (Web Animations: "color: by computed value").
Value combineColors(const css::CSSColor& a, const css::CSSColor& b, double wa, double wb) {
  if (!a.isAbsolute() || !b.isAbsolute()) return nullptr;
  const bool legacy = a.legacySyntax && b.legacySyntax;
  css::CSSColor out;
  out.legacySyntax = legacy;
  if (std::abs(wa + wb - 1) < 1e-9 && wa >= -1e-9) {
    const gfx::CssColorSpace space = legacy ? gfx::CssColorSpace::Srgb : gfx::CssColorSpace::Oklab;
    gfx::SpaceColor m = gfx::mixColors(spaceColor(a), spaceColor(b), wb, space, gfx::HueMethod::Shorter);
    out.space = space;
    out.components = {m.c[0], m.c[1], m.c[2]};
    out.alpha = std::clamp(m.alpha, 0.0, 1.0);
    out.noneMask = 0;
    if (legacy) {
      // Chrome's legacy colors stay 8-bit: channels and alpha round half up to the nearest 1/255.
      auto q = [](double v) { return std::floor(std::clamp(v, 0.0, 1.0) * 255 + 0.5 + 1e-7) / 255; };
      for (double& c : out.components) c = q(c);
      out.alpha = q(out.alpha);
    }
    return css::CSSColorValue::create(std::move(out));
  }
  gfx::SpaceColor sa = gfx::convertSpace(spaceColor(a), gfx::CssColorSpace::Srgb);
  gfx::SpaceColor sb = gfx::convertSpace(spaceColor(b), gfx::CssColorSpace::Srgb);
  const double alpha = std::clamp(sa.alpha * wa + sb.alpha * wb, 0.0, 1.0);
  out.space = gfx::CssColorSpace::Srgb;
  for (int i = 0; i < 3; ++i) {
    double premul = sa.c[i] * sa.alpha * wa + sb.c[i] * sb.alpha * wb;
    out.components[i] = alpha > 0 ? std::clamp(premul / alpha, 0.0, 1.0) : 0;
  }
  out.alpha = alpha;
  out.legacySyntax = true;
  return css::CSSColorValue::create(std::move(out));
}

Value combineGeneric(const PropertyKey& p, const CSSValue& a, const CSSValue& b, double wa, double wb);

// A value of the same shape with every number zero and every color transparent (the neutral shadow).
Value neutralLike(const CSSValue& v) {
  switch (v.kind()) {
    case CSSValue::Kind::Numeric: return num(0, v.to<css::CSSNumericValue>().unit());
    case CSSValue::Kind::Calc: return num(0, Unit::Px);
    case CSSValue::Kind::Color: return css::CSSColorValue::create(css::CSSColor::fromSrgb(gfx::Color::transparent()));
    case CSSValue::Kind::List: {
      css::CSSValueVector items;
      for (const auto& i : v.to<css::CSSValueList>().items()) items.push_back(i ? neutralLike(*i) : nullptr);
      return css::CSSValueList::create(v.to<css::CSSValueList>().separator(), std::move(items));
    }
    case CSSValue::Kind::Pair:
      return css::CSSPairValue::create(neutralLike(v.to<css::CSSPairValue>().first()),
                                       neutralLike(v.to<css::CSSPairValue>().second()));
    default: return Value(&v);
  }
}

std::vector<Value> itemsOf(const CSSValue& v, Sep sep) {
  if (v.is<css::CSSValueList>() && v.to<css::CSSValueList>().separator() == sep) return v.to<css::CSSValueList>().items();
  if (isKeyword(v, Keyword::None)) return {};
  return {Value(&v)};
}

Value listOf(std::vector<Value> items, Sep sep) {
  if (items.empty()) return css::CSSKeywordValue::get(Keyword::None);
  return css::CSSValueList::create(sep, std::move(items));
}

// --- shadows (CSS Backgrounds 3 §7.2 / Text Decoration 3: lists padded with transparent zero shadows) --------------

bool shadowInset(const CSSValue& s) {
  if (!s.is<css::CSSValueList>()) return false;
  for (const auto& i : s.to<css::CSSValueList>().items())
    if (i && isKeyword(*i, Keyword::Inset)) return true;
  return false;
}

Value combineShadows(const PropertyKey& p, const CSSValue& a, const CSSValue& b, double wa, double wb) {
  std::vector<Value> la = itemsOf(a, Sep::Comma), lb = itemsOf(b, Sep::Comma);
  const size_t n = std::max(la.size(), lb.size());
  std::vector<Value> out;
  for (size_t i = 0; i < n; ++i) {
    Value x = i < la.size() ? la[i] : neutralLike(*lb[i]);
    Value y = i < lb.size() ? lb[i] : neutralLike(*la[i]);
    if (!x || !y || shadowInset(*x) != shadowInset(*y)) return nullptr;
    Value r = combineGeneric(p, *x, *y, wa, wb);
    if (!r) return nullptr;
    out.push_back(std::move(r));
  }
  return listOf(std::move(out), Sep::Comma);
}

// --- filters (Filter Effects 1 §? "interpolation of <filter-value-list>") -------------------------------------------

Value filterNeutral(const css::CSSFunctionValue& f) {
  switch (f.name()) {
    case FN::Blur: return css::CSSFunctionValue::create(FN::Blur, {num(0, Unit::Px)});
    case FN::Brightness:
    case FN::Contrast:
    case FN::Opacity:
    case FN::Saturate: return css::CSSFunctionValue::create(f.name(), {num(1, Unit::Number)});
    case FN::Grayscale:
    case FN::Invert:
    case FN::Sepia: return css::CSSFunctionValue::create(f.name(), {num(0, Unit::Number)});
    case FN::HueRotate: return css::CSSFunctionValue::create(FN::HueRotate, {num(0, Unit::Deg)});
    case FN::DropShadow: {
      css::CSSValueVector items;
      for (const auto& i : f.items()) items.push_back(i ? neutralLike(*i) : nullptr);
      return css::CSSFunctionValue::create(FN::DropShadow, std::move(items), f.separator());
    }
    default: return nullptr;
  }
}

Value combineFilters(const PropertyKey& p, const CSSValue& a, const CSSValue& b, double wa, double wb) {
  std::vector<Value> la = itemsOf(a, Sep::Space), lb = itemsOf(b, Sep::Space);
  const size_t n = std::max(la.size(), lb.size());
  std::vector<Value> out;
  for (size_t i = 0; i < n; ++i) {
    const CSSValue* x = i < la.size() ? la[i].get() : nullptr;
    const CSSValue* y = i < lb.size() ? lb[i].get() : nullptr;
    if ((x && !x->is<css::CSSFunctionValue>()) || (y && !y->is<css::CSSFunctionValue>())) return nullptr;   // url()
    Value nx = x ? Value(x) : filterNeutral(y->to<css::CSSFunctionValue>());
    Value ny = y ? Value(y) : filterNeutral(x->to<css::CSSFunctionValue>());
    if (!nx || !ny || nx->to<css::CSSFunctionValue>().name() != ny->to<css::CSSFunctionValue>().name()) return nullptr;
    Value r = combineGeneric(p, *nx, *ny, wa, wb);
    if (!r) return nullptr;
    out.push_back(std::move(r));
  }
  return listOf(std::move(out), Sep::Space);
}

// --- transforms (CSS Transforms 1 §9-§10, Transforms 2 §? interpolation of primitives and matrices) ----------------

struct Primitive {
  enum class Type : uint8_t { Translate, Scale, Rotate, Skew, Perspective, Matrix } type = Type::Matrix;
  Value x, y;               // translate lengths
  double v[4] = {0, 0, 0, 0};   // translate z | scale xyz | rotate axis xyz + angle | skew ax ay | perspective d (0=none)
  Value fn;                 // the source function (matrix path)
};

std::optional<double> numberArg(const CSSValue* v) {
  if (!v) return std::nullopt;
  if (v->is<css::CSSNumericValue>()) {
    double d;
    Unit u;
    canonicalize(v->to<css::CSSNumericValue>(), d, u);
    return d;
  }
  if (v->is<css::CSSCalcValue>()) return css::evaluateContextFree(v->to<css::CSSCalcValue>().root());
  return std::nullopt;
}

std::optional<Primitive> primitiveOf(const Value& fnValue) {
  if (!fnValue || !fnValue->is<css::CSSFunctionValue>()) return std::nullopt;
  const auto& f = fnValue->to<css::CSSFunctionValue>();
  const auto& a = f.items();
  auto n = [&](size_t i, double dflt) { return i < a.size() ? numberArg(a[i].get()).value_or(dflt) : dflt; };
  Primitive p;
  p.fn = fnValue;
  using T = Primitive::Type;
  switch (f.name()) {
    case FN::Translate:
    case FN::Translate3d:
      if (a.empty()) return std::nullopt;
      p.type = T::Translate;
      p.x = a[0];
      p.y = a.size() > 1 && a[1] ? a[1] : num(0, Unit::Px);
      p.v[0] = n(2, 0);
      return p;
    case FN::TranslateX: p.type = T::Translate, p.x = a.empty() ? num(0, Unit::Px) : a[0], p.y = num(0, Unit::Px); return p;
    case FN::TranslateY: p.type = T::Translate, p.x = num(0, Unit::Px), p.y = a.empty() ? num(0, Unit::Px) : a[0]; return p;
    case FN::TranslateZ: p.type = T::Translate, p.x = num(0, Unit::Px), p.y = num(0, Unit::Px), p.v[0] = n(0, 0); return p;
    case FN::Scale:
    case FN::Scale3d:
      p.type = T::Scale;
      p.v[0] = n(0, 1);
      p.v[1] = n(1, p.v[0]);
      p.v[2] = n(2, 1);
      return p;
    case FN::ScaleX: p.type = T::Scale, p.v[0] = n(0, 1), p.v[1] = 1, p.v[2] = 1; return p;
    case FN::ScaleY: p.type = T::Scale, p.v[0] = 1, p.v[1] = n(0, 1), p.v[2] = 1; return p;
    case FN::ScaleZ: p.type = T::Scale, p.v[0] = 1, p.v[1] = 1, p.v[2] = n(0, 1); return p;
    case FN::Rotate:
    case FN::RotateZ: p.type = T::Rotate, p.v[2] = 1, p.v[3] = n(0, 0); return p;
    case FN::RotateX: p.type = T::Rotate, p.v[0] = 1, p.v[3] = n(0, 0); return p;
    case FN::RotateY: p.type = T::Rotate, p.v[1] = 1, p.v[3] = n(0, 0); return p;
    case FN::Rotate3d: {
      p.type = T::Rotate;
      double x = n(0, 0), y = n(1, 0), z = n(2, 1), len = std::sqrt(x * x + y * y + z * z);
      if (len == 0 || !std::isfinite(len)) return std::nullopt;
      p.v[0] = x / len, p.v[1] = y / len, p.v[2] = z / len, p.v[3] = n(3, 0);
      return p;
    }
    case FN::Skew: p.type = T::Skew, p.v[0] = n(0, 0), p.v[1] = n(1, 0); return p;
    case FN::SkewX: p.type = T::Skew, p.v[0] = n(0, 0), p.v[1] = 0; return p;
    case FN::SkewY: p.type = T::Skew, p.v[0] = 0, p.v[1] = n(0, 0); return p;
    case FN::Perspective:
      p.type = T::Perspective;
      p.v[0] = a.empty() || isKeyword(*a[0], Keyword::None) ? 0 : n(0, 0);
      return p;
    case FN::Matrix:
    case FN::Matrix3d: p.type = T::Matrix; return p;
    default: return std::nullopt;
  }
}

Primitive identityLike(const Primitive& o) {
  Primitive p;
  p.type = o.type;
  switch (o.type) {
    case Primitive::Type::Translate: p.x = num(0, Unit::Px), p.y = num(0, Unit::Px); break;
    case Primitive::Type::Scale: p.v[0] = p.v[1] = p.v[2] = 1; break;
    case Primitive::Type::Rotate: p.v[0] = o.v[0], p.v[1] = o.v[1], p.v[2] = o.v[2]; break;
    case Primitive::Type::Matrix:
      p.fn = css::CSSFunctionValue::create(FN::Matrix, {num(1, Unit::Number), num(0, Unit::Number), num(0, Unit::Number),
                                                        num(1, Unit::Number), num(0, Unit::Number), num(0, Unit::Number)});
      break;
    default: break;
  }
  return p;
}

Value primitiveValue(const Primitive& p) {
  auto n = [](double d) { return num(d, Unit::Number); };
  switch (p.type) {
    case Primitive::Type::Translate:
      if (p.v[0] != 0) return css::CSSFunctionValue::create(FN::Translate3d, {p.x, p.y, num(p.v[0], Unit::Px)});
      return css::CSSFunctionValue::create(FN::Translate, {p.x, p.y});
    case Primitive::Type::Scale:
      if (p.v[2] != 1) return css::CSSFunctionValue::create(FN::Scale3d, {n(p.v[0]), n(p.v[1]), n(p.v[2])});
      return css::CSSFunctionValue::create(FN::Scale, {n(p.v[0]), n(p.v[1])});
    case Primitive::Type::Rotate:
      if (p.v[0] == 0 && p.v[1] == 0 && p.v[2] > 0) return css::CSSFunctionValue::create(FN::Rotate, {num(p.v[3], Unit::Deg)});
      return css::CSSFunctionValue::create(FN::Rotate3d, {n(p.v[0]), n(p.v[1]), n(p.v[2]), num(p.v[3], Unit::Deg)});
    case Primitive::Type::Skew: return css::CSSFunctionValue::create(FN::Skew, {num(p.v[0], Unit::Deg), num(p.v[1], Unit::Deg)});
    case Primitive::Type::Perspective:
      return css::CSSFunctionValue::create(
          FN::Perspective, {p.v[0] > 0 ? num(p.v[0], Unit::Px) : Value(css::CSSKeywordValue::get(Keyword::None))});
    case Primitive::Type::Matrix: return p.fn;
  }
  return nullptr;
}

bool sameAxis(const Primitive& a, const Primitive& b) {
  return std::abs(a.v[0] - b.v[0]) < 1e-6 && std::abs(a.v[1] - b.v[1]) < 1e-6 && std::abs(a.v[2] - b.v[2]) < 1e-6;
}

// Pairwise combination of two primitives of one type; nullopt when the pair must go through matrices.
std::optional<Primitive> combinePrimitive(const PropertyKey& key, const Primitive& a, const Primitive& b, double wa,
                                          double wb, bool accumulate) {
  if (a.type != b.type) return std::nullopt;
  Primitive r = a;
  switch (a.type) {
    case Primitive::Type::Translate:
      r.x = combineNumeric(*a.x, *b.x, wa, wb);
      r.y = combineNumeric(*a.y, *b.y, wa, wb);
      if (!r.x || !r.y) return std::nullopt;
      r.v[0] = a.v[0] * wa + b.v[0] * wb;
      return r;
    case Primitive::Type::Scale:
      // Accumulation of scales is additive around 1 (Transforms 2 §?: "accumulate" of scale()).
      for (int i = 0; i < 3; ++i) r.v[i] = accumulate ? a.v[i] + b.v[i] - 1 : a.v[i] * wa + b.v[i] * wb;
      return r;
    case Primitive::Type::Rotate:
      if (!sameAxis(a, b)) {
        if (a.v[3] == 0) r.v[0] = b.v[0], r.v[1] = b.v[1], r.v[2] = b.v[2];
        else if (b.v[3] != 0) return std::nullopt;
      }
      r.v[3] = a.v[3] * wa + b.v[3] * wb;
      return r;
    case Primitive::Type::Skew:
      r.v[0] = a.v[0] * wa + b.v[0] * wb;
      r.v[1] = a.v[1] * wa + b.v[1] * wb;
      return r;
    case Primitive::Type::Perspective:
      if (a.v[0] <= 0 || b.v[0] <= 0) return std::nullopt;   // none: through matrices (infinite depth)
      r.v[0] = a.v[0] * wa + b.v[0] * wb;
      return r;
    case Primitive::Type::Matrix: return std::nullopt;
  }
  (void)key;
  return std::nullopt;
}

std::optional<gfx::Transform> matrixOf(const std::vector<Value>& fns) {
  if (fns.empty()) return gfx::Transform();
  bool ok = true;
  TransformOperations ops = TransformOperations::fromComputedValue(*css::CSSValueList::create(Sep::Space, fns), ok);
  if (!ok || ops.hasPercent()) return std::nullopt;   // percentages need the reference box
  return ops.toMatrix(0, 0);
}

Value combineTransforms(const PropertyKey& key, const CSSValue& a, const CSSValue& b, double wa, double wb, bool accumulate) {
  std::vector<Value> la = itemsOf(a, Sep::Space), lb = itemsOf(b, Sep::Space);
  std::vector<std::optional<Primitive>> pa, pb;
  for (const auto& v : la) pa.push_back(primitiveOf(v));
  for (const auto& v : lb) pb.push_back(primitiveOf(v));
  // Transforms 1 §9: `none` is replaced by the identity functions of the other list.
  if (la.empty()) {
    for (const auto& p : pb) {
      if (!p) return nullptr;
      pa.push_back(identityLike(*p));
      la.push_back(primitiveValue(*pa.back()));
    }
  } else if (lb.empty()) {
    for (const auto& p : pa) {
      if (!p) return nullptr;
      pb.push_back(identityLike(*p));
      lb.push_back(primitiveValue(*pb.back()));
    }
  }
  // Transforms 2 §? "interpolation of transform lists": a shorter list is padded with the identity functions of the
  // longer one's remaining primitives.
  if (pa.size() != pb.size()) {
    auto& shorter = pa.size() < pb.size() ? pa : pb;
    auto& shorterValues = pa.size() < pb.size() ? la : lb;
    const auto& longer = pa.size() < pb.size() ? pb : pa;
    bool paddable = true;
    for (size_t j = shorter.size(); j < longer.size(); ++j) paddable &= longer[j].has_value();
    if (paddable) {
      for (size_t j = shorter.size(); j < longer.size(); ++j) {
        shorter.push_back(identityLike(*longer[j]));
        shorterValues.push_back(primitiveValue(*shorter.back()));
      }
    }
  }
  std::vector<Value> out;
  size_t i = 0;
  const size_t common = std::min(pa.size(), pb.size());
  for (; i < common; ++i) {
    if (!pa[i] || !pb[i]) return nullptr;
    std::optional<Primitive> r = combinePrimitive(key, *pa[i], *pb[i], wa, wb, accumulate);
    if (!r) break;
    out.push_back(primitiveValue(*r));
  }
  if (i == pa.size() && i == pb.size()) return listOf(std::move(out), Sep::Space);
  // The remaining suffixes interpolate as matrices (Transforms 2 §? "interpolation of matrices").
  if (std::abs(wa + wb - 1) > 1e-9) return nullptr;
  std::optional<gfx::Transform> ma = matrixOf({la.begin() + i, la.end()}), mb = matrixOf({lb.begin() + i, lb.end()});
  if (!ma || !mb) return nullptr;
  std::optional<gfx::Transform> m = gfx::Transform::interpolate(*ma, *mb, wb);
  if (!m) return nullptr;
  out.push_back(matrixCSSValue(*m));
  return listOf(std::move(out), Sep::Space);
}

// The individual transform properties (Transforms 2 §4): `none` is the identity, missing components default.
Value individualTransformItem(PropertyId id, const CSSValue& v, size_t index) {
  if (id == PropertyId::Translate) return num(0, Unit::Px);
  if (id == PropertyId::Scale) {
    if (index == 1 && v.is<css::CSSValueList>() && !v.to<css::CSSValueList>().items().empty())
      return v.to<css::CSSValueList>().items()[0];
    return num(1, Unit::Number);
  }
  return nullptr;
}

Value combineIndividual(const PropertyKey& p, const CSSValue& a, const CSSValue& b, double wa, double wb, bool accumulate) {
  const PropertyId id = p.id;
  if (id == PropertyId::Rotate) {
    // rotate: an angle, or an axis and an angle; mismatched axes are not interpolable here.
    auto angleOnly = [](const CSSValue& v) -> Value {
      if (isKeyword(v, Keyword::None)) return num(0, Unit::Deg);
      if (v.is<css::CSSNumericValue>()) return Value(&v);
      if (v.is<css::CSSValueList>() && v.to<css::CSSValueList>().size() == 1) return v.to<css::CSSValueList>().items()[0];
      return nullptr;
    };
    Value x = angleOnly(a), y = angleOnly(b);
    if (x && y) return combineNumeric(*x, *y, wa, wb);
    return combineGeneric(p, a, b, wa, wb);
  }
  auto expand = [&](const CSSValue& v) {
    std::vector<Value> items = itemsOf(v, Sep::Space);
    return items;
  };
  std::vector<Value> la = expand(a), lb = expand(b);
  const size_t n = std::max({la.size(), lb.size(), size_t(1)});
  std::vector<Value> out;
  for (size_t i = 0; i < n; ++i) {
    Value x = i < la.size() ? la[i] : individualTransformItem(id, a, i);
    Value y = i < lb.size() ? lb[i] : individualTransformItem(id, b, i);
    if (!x || !y) return nullptr;
    Value r;
    if (id == PropertyId::Scale && accumulate) {
      std::optional<double> nx = numberArg(x.get()), ny = numberArg(y.get());
      if (nx && ny) r = num(*nx + *ny - 1, Unit::Number);
    } else {
      r = combineNumeric(*x, *y, wa, wb);
    }
    if (!r) return nullptr;
    out.push_back(std::move(r));
  }
  return listOf(std::move(out), Sep::Space);
}

// CSS Shapes 1 §? interpolation of basic shapes: the optional parts are filled in first, so that inset() with and
// without `round` (and circle()/ellipse() with and without `at`) pair up. inset(): four edges, then `round` with four
// horizontal / four vertical radii (zero when absent); circle()/ellipse(): `at 50% 50%` when no center is given.
std::vector<Value> expand4(std::vector<Value> v) {
  switch (v.size()) {
    case 1: return {v[0], v[0], v[0], v[0]};
    case 2: return {v[0], v[1], v[0], v[1]};
    case 3: return {v[0], v[1], v[2], v[1]};
    case 4: return v;
    default: return {};
  }
}

Value expandedShape(const css::CSSFunctionValue& f) {
  const css::CSSValueVector& items = f.items();
  for (const auto& i : items)
    if (!i) return nullptr;
  if (f.name() == FN::Circle || f.name() == FN::Ellipse) {
    for (const auto& i : items)
      if (isKeyword(*i, Keyword::At)) return Value(&f);
    css::CSSValueVector out = items;
    out.push_back(css::CSSKeywordValue::get(Keyword::At));
    out.push_back(num(50, Unit::Percentage));
    out.push_back(num(50, Unit::Percentage));
    return css::CSSFunctionValue::create(f.name(), std::move(out), f.separator());
  }
  if (f.name() != FN::Inset) return Value(&f);
  std::vector<Value> edges, h, v;
  size_t i = 0;
  for (; i < items.size() && !isKeyword(*items[i], Keyword::Round); ++i) edges.push_back(items[i]);
  if (i + 1 < items.size()) {
    const CSSValue& r = *items[i + 1];
    if (r.is<css::CSSValueList>() && r.to<css::CSSValueList>().separator() == Sep::Slash) {
      const auto& parts = r.to<css::CSSValueList>().items();
      if (parts.size() != 2 || !parts[0] || !parts[1]) return nullptr;
      h = itemsOf(*parts[0], Sep::Space), v = itemsOf(*parts[1], Sep::Space);
    } else {
      h = v = itemsOf(r, Sep::Space);
    }
  }
  if (h.empty()) h = v = {num(0, Unit::Px)};
  edges = expand4(std::move(edges)), h = expand4(std::move(h)), v = expand4(std::move(v));
  if (edges.empty() || h.empty() || v.empty()) return nullptr;
  css::CSSValueVector out(edges.begin(), edges.end());
  out.push_back(css::CSSKeywordValue::get(Keyword::Round));
  out.push_back(css::CSSValueList::create(Sep::Slash, {css::CSSValueList::create(Sep::Space, std::move(h)),
                                                      css::CSSValueList::create(Sep::Space, std::move(v))}));
  return css::CSSFunctionValue::create(FN::Inset, std::move(out), f.separator());
}

bool isRepeatableList(const PropertyKey& p) {
  return p.id != PropertyId::Variable && p.id != PropertyId::Invalid &&
         css::propertyMeta(p.id).animation == css::AnimationType::Repeatable;
}

Value combineGeneric(const PropertyKey& p, const CSSValue& a, const CSSValue& b, double wa, double wb) {
  // A single value against a comma list (a one-item computed list may come unwrapped).
  if (a.is<css::CSSValueList>() != b.is<css::CSSValueList>()) {
    const CSSValue& list = a.is<css::CSSValueList>() ? a : b;
    if (list.to<css::CSSValueList>().separator() == Sep::Comma) {
      Value wrapped = css::CSSValueList::create(Sep::Comma, {Value(a.is<css::CSSValueList>() ? &b : &a)});
      return a.is<css::CSSValueList>() ? combineGeneric(p, a, *wrapped, wa, wb) : combineGeneric(p, *wrapped, b, wa, wb);
    }
  }
  if (a.kind() == CSSValue::Kind::Other || b.kind() == CSSValue::Kind::Other) {
    // Full-precision integers (z-index, reading-order: style::CSSIntegerValue) round like <integer> (CSS Values 4 §3).
    std::optional<int64_t> x = integerValueOf(a), y = integerValueOf(b);
    if (!x || !y) return a.equals(b) ? Value(&a) : nullptr;
    const double r = static_cast<double>(*x) * wa + static_cast<double>(*y) * wb;
    if (!std::isfinite(r) || std::abs(r) > 9e15) return nullptr;
    return CSSIntegerValue::create(static_cast<int64_t>(std::floor(r + 0.5)));
  }
  if (a.kind() != b.kind()) {
    if ((a.is<css::CSSNumericValue>() || a.is<css::CSSCalcValue>()) && (b.is<css::CSSNumericValue>() || b.is<css::CSSCalcValue>()))
      return combineNumeric(a, b, wa, wb);
    return nullptr;
  }
  switch (a.kind()) {
    case CSSValue::Kind::Numeric:
    case CSSValue::Kind::Calc: return combineNumeric(a, b, wa, wb);
    case CSSValue::Kind::Color: return combineColors(a.to<css::CSSColorValue>().color(), b.to<css::CSSColorValue>().color(), wa, wb);
    case CSSValue::Kind::Ratio: {
      // CSS Sizing 4 §? aspect-ratio interpolates the logarithm of the ratio.
      const auto& ra = a.to<css::CSSRatioValue>();
      const auto& rb = b.to<css::CSSRatioValue>();
      if (!(ra.numerator() > 0 && ra.denominator() > 0 && rb.numerator() > 0 && rb.denominator() > 0)) return nullptr;
      double r = std::exp(std::log(ra.numerator() / ra.denominator()) * wa + std::log(rb.numerator() / rb.denominator()) * wb);
      return css::CSSRatioValue::create(r, 1);
    }
    case CSSValue::Kind::List: {
      const auto& x = a.to<css::CSSValueList>();
      const auto& y = b.to<css::CSSValueList>();
      if (x.separator() != y.separator()) return nullptr;
      size_t n = x.size();
      if (x.size() != y.size()) {
        // CSS Values 4 §3.? repeatable lists repeat to the least common multiple of their lengths.
        if (!isRepeatableList(p) || x.size() == 0 || y.size() == 0) return nullptr;
        n = std::lcm(x.size(), y.size());
        if (n > 256) return nullptr;
      }
      css::CSSValueVector items;
      for (size_t i = 0; i < n; ++i) {
        const Value& xi = x.items()[i % x.size()];
        const Value& yi = y.items()[i % y.size()];
        if (!xi || !yi) return nullptr;
        Value r = combineGeneric(p, *xi, *yi, wa, wb);
        if (!r) return nullptr;
        items.push_back(std::move(r));
      }
      return css::CSSValueList::create(x.separator(), std::move(items));
    }
    case CSSValue::Kind::Function: {
      const auto* xp = &a.to<css::CSSFunctionValue>();
      const auto* yp = &b.to<css::CSSFunctionValue>();
      Value ex, ey;
      if (xp->name() == yp->name() &&
          (xp->name() == FN::Inset || ((xp->name() == FN::Circle || xp->name() == FN::Ellipse) && xp->items().size() != yp->items().size()))) {
        ex = expandedShape(*xp), ey = expandedShape(*yp);
        if (!ex || !ey) return nullptr;
        xp = &ex->to<css::CSSFunctionValue>(), yp = &ey->to<css::CSSFunctionValue>();
      }
      const auto& x = *xp;
      const auto& y = *yp;
      if (x.name() != y.name() || x.customName() != y.customName() || x.items().size() != y.items().size()) return nullptr;
      css::CSSValueVector items;
      for (size_t i = 0; i < x.items().size(); ++i) {
        const Value& xi = x.items()[i];
        const Value& yi = y.items()[i];
        if (!xi || !yi) {
          if (xi || yi) return nullptr;
          items.push_back(nullptr);
          continue;
        }
        Value r = combineGeneric(p, *xi, *yi, wa, wb);
        if (!r) return nullptr;
        items.push_back(std::move(r));
      }
      if (x.name() == FN::Unknown) return css::CSSFunctionValue::createNamed(x.customName(), std::move(items), x.separator());
      return css::CSSFunctionValue::create(x.name(), std::move(items), x.separator());
    }
    case CSSValue::Kind::Pair: {
      const auto& x = a.to<css::CSSPairValue>();
      const auto& y = b.to<css::CSSPairValue>();
      Value f = combineGeneric(p, x.first(), y.first(), wa, wb);
      Value s = combineGeneric(p, x.second(), y.second(), wa, wb);
      if (!f || !s) return nullptr;
      return css::CSSPairValue::create(std::move(f), std::move(s));
    }
    default: return a.equals(b) ? Value(&a) : nullptr;
  }
}

// Properties whose values are never negative (CSS 2.1 / the property grammars' [0,∞] ranges): out-of-range easing
// results clamp, as Chrome's interpolation types do.
bool nonNegative(PropertyId id) {
  switch (id) {
    case PropertyId::Width: case PropertyId::Height: case PropertyId::MinWidth: case PropertyId::MinHeight:
    case PropertyId::MaxWidth: case PropertyId::MaxHeight: case PropertyId::InlineSize: case PropertyId::BlockSize:
    case PropertyId::MinInlineSize: case PropertyId::MinBlockSize: case PropertyId::MaxInlineSize:
    case PropertyId::MaxBlockSize: case PropertyId::BorderTopWidth: case PropertyId::BorderRightWidth:
    case PropertyId::BorderBottomWidth: case PropertyId::BorderLeftWidth: case PropertyId::OutlineWidth:
    case PropertyId::ColumnRuleWidth: case PropertyId::BorderTopLeftRadius: case PropertyId::BorderTopRightRadius:
    case PropertyId::BorderBottomLeftRadius: case PropertyId::BorderBottomRightRadius: case PropertyId::FlexGrow:
    case PropertyId::FlexShrink: case PropertyId::Perspective: case PropertyId::StrokeWidth: case PropertyId::R:
    case PropertyId::Rx: case PropertyId::Ry: case PropertyId::BackgroundSize: case PropertyId::ColumnWidth:
      return true;
    default: break;
  }
  const css::PropertyMeta& m = css::propertyMeta(id);
  return m.grammar && std::string_view(m.grammar).find("[0,\xE2\x88\x9E]") != std::string_view::npos &&
         std::string_view(m.grammar).find('#') == std::string_view::npos;
}

bool unitInterval(PropertyId id) {
  switch (id) {
    case PropertyId::Opacity: case PropertyId::FillOpacity: case PropertyId::StrokeOpacity:
    case PropertyId::FloodOpacity: case PropertyId::StopOpacity: case PropertyId::ShapeImageThreshold:
      return true;
    default: return false;
  }
}

Value clampValue(const CSSValue& v, double lo, double hi) {
  switch (v.kind()) {
    case CSSValue::Kind::Numeric: {
      const auto& n = v.to<css::CSSNumericValue>();
      if (n.value() >= lo && n.value() <= hi) return Value(&v);
      if (n.unit() == Unit::Percentage && hi < 2) return num(std::clamp(n.value(), lo * 100, hi * 100), n.unit());
      return num(std::clamp(n.value(), lo, hi), n.unit());
    }
    case CSSValue::Kind::Calc: {
      const auto& c = v.to<css::CSSCalcValue>();
      return css::CSSCalcValue::create(RefPtr<const css::CalcNode>(&c.root()), css::ValueRange{lo, hi});
    }
    case CSSValue::Kind::List: {
      css::CSSValueVector items;
      for (const auto& i : v.to<css::CSSValueList>().items()) items.push_back(i ? clampValue(*i, lo, hi) : nullptr);
      return css::CSSValueList::create(v.to<css::CSSValueList>().separator(), std::move(items));
    }
    case CSSValue::Kind::Pair:
      return css::CSSPairValue::create(clampValue(v.to<css::CSSPairValue>().first(), lo, hi),
                                       clampValue(v.to<css::CSSPairValue>().second(), lo, hi));
    default: return Value(&v);
  }
}

Value clampFor(const PropertyKey& p, Value v) {
  if (!v || p.id == PropertyId::Variable) return v;
  if (unitInterval(p.id)) return clampValue(*v, 0, 1);
  if (nonNegative(p.id)) return clampValue(*v, 0, std::numeric_limits<double>::infinity());
  return v;
}

bool isShadowProperty(PropertyId id) { return id == PropertyId::BoxShadow || id == PropertyId::TextShadow; }
bool isFilterProperty(PropertyId id) { return id == PropertyId::Filter || id == PropertyId::BackdropFilter; }

// letter-spacing / word-spacing: `normal` computes to (and interpolates as) zero (CSS Text 3 §8.1-§8.2, Chrome).
Value spacingZero(const PropertyKey& p, const CSSValue& v) {
  if ((p.id == PropertyId::LetterSpacing || p.id == PropertyId::WordSpacing) && isKeyword(v, Keyword::Normal)) return num(0, Unit::Px);
  return Value(&v);
}

Value combineFor(const PropertyKey& p, const CSSValue& a0, const CSSValue& b0, double wa, double wb, bool accumulate) {
  Value av = spacingZero(p, a0), bv = spacingZero(p, b0);
  const CSSValue& a = *av;
  const CSSValue& b = *bv;
  if (isShadowProperty(p.id)) return combineShadows(p, a, b, wa, wb);
  if (isFilterProperty(p.id)) return combineFilters(p, a, b, wa, wb);
  if (p.id == PropertyId::Transform) return combineTransforms(p, a, b, wa, wb, accumulate);
  if (p.id == PropertyId::Translate || p.id == PropertyId::Scale || p.id == PropertyId::Rotate) {
    if (isKeyword(a, Keyword::None) && isKeyword(b, Keyword::None)) return Value(&a);
    return combineIndividual(p, a, b, wa, wb, accumulate);
  }
  return combineGeneric(p, a, b, wa, wb);
}

}  // namespace

Value combine(const PropertyKey& p, const CSSValue& a, const CSSValue& b, double wa, double wb) {
  if (isDiscrete(p)) return nullptr;
  return clampFor(p, combineFor(p, a, b, wa, wb, false));
}

bool isAnimatable(const PropertyKey& p) {
  if (p.id == PropertyId::Variable) return !p.custom.isNull();
  if (p.id == PropertyId::Invalid || css::isShorthand(p.id) || css::isInternal(p.id)) return false;
  return css::propertyMeta(p.id).animation != css::AnimationType::NotAnimatable;
}

bool isDiscrete(const PropertyKey& p) {
  if (p.id == PropertyId::Variable || p.id == PropertyId::Invalid) return false;   // by the registered syntax
  return css::propertyMeta(p.id).animation == css::AnimationType::Discrete;
}

bool hasSpecialDiscreteStep(const PropertyKey& p) {
  return p.id == PropertyId::Display || p.id == PropertyId::ContentVisibility || p.id == PropertyId::Visibility ||
         p.id == PropertyId::Overlay;
}

Value interpolateValues(const PropertyKey& p, const CSSValue& a, const CSSValue& b, double t) {
  if (a.equals(b)) return Value(&a);
  if (hasSpecialDiscreteStep(p)) {
    // Web Animations 1 §5.? visibility: `visible` wins strictly inside (0, 1); CSS Display 4 / Transitions 2: display
    // and content-visibility keep the non-`none`/non-`hidden` value inside (0, 1); overlay keeps `auto`.
    Keyword special = p.id == PropertyId::Visibility ? Keyword::Visible
                      : p.id == PropertyId::Overlay  ? Keyword::Auto
                                                     : Keyword::Invalid;
    Keyword off = p.id == PropertyId::ContentVisibility ? Keyword::Hidden : Keyword::None;
    if (special != Keyword::Invalid) {
      if (isKeyword(a, special) || isKeyword(b, special)) {
        if (t > 0 && t < 1) return css::CSSKeywordValue::get(special);
        return t <= 0 ? Value(&a) : Value(&b);
      }
    } else if (isKeyword(a, off) != isKeyword(b, off)) {
      if (t > 0 && t < 1) return isKeyword(a, off) ? Value(&b) : Value(&a);
      return t <= 0 ? Value(&a) : Value(&b);
    }
    return t < 0.5 ? Value(&a) : Value(&b);
  }
  if (Value r = combine(p, a, b, 1 - t, t)) return r;
  return t < 0.5 ? Value(&a) : Value(&b);
}

bool isInterpolable(const PropertyKey& p, const CSSValue& a, const CSSValue& b) {
  // visibility interpolates (visible inside the interval) when one end is visible (Web Animations 1 §5.? / CSS
  // Transitions 1 §? "visibility"); display, content-visibility and overlay only transition with allow-discrete.
  if (p.id == PropertyId::Visibility) return isKeyword(a, Keyword::Visible) || isKeyword(b, Keyword::Visible);
  if (isDiscrete(p) || hasSpecialDiscreteStep(p)) return false;
  return combineFor(p, a, b, 0.5, 0.5, false) != nullptr;
}

Value composite(const PropertyKey& p, const CSSValue& underlying, const CSSValue& value, CompositeOperation op) {
  if (op == CompositeOperation::Replace || op == CompositeOperation::Auto || isDiscrete(p)) return Value(&value);
  const bool accumulate = op == CompositeOperation::Accumulate;
  // Web Animations 1 §5.4.4: addition of lists (transforms, filters, shadows) appends; accumulation combines items.
  if (!accumulate && (p.id == PropertyId::Transform || isFilterProperty(p.id) || isShadowProperty(p.id))) {
    const Sep sep = isShadowProperty(p.id) ? Sep::Comma : Sep::Space;
    std::vector<Value> items = itemsOf(underlying, sep);
    for (Value& v : itemsOf(value, sep)) items.push_back(std::move(v));
    return listOf(std::move(items), sep);
  }
  if (!accumulate && p.id == PropertyId::Scale) {
    // scale: addition multiplies (Transforms 2 §4.? the scale property's additive behaviour).
    std::vector<Value> la = itemsOf(underlying, Sep::Space), lb = itemsOf(value, Sep::Space);
    if (la.empty()) return Value(&value);
    if (lb.empty()) return Value(&underlying);
    std::vector<Value> out;
    for (size_t i = 0; i < std::max(la.size(), lb.size()); ++i) {
      auto at = [](const std::vector<Value>& l, size_t i) {
        return numberArg((i < l.size() ? l[i] : (i == 1 ? l[0] : nullptr)).get()).value_or(1);
      };
      out.push_back(num(at(la, i) * at(lb, i), Unit::Number));
    }
    return listOf(std::move(out), Sep::Space);
  }
  if (Value r = clampFor(p, combineFor(p, underlying, value, 1, 1, accumulate))) return r;
  return Value(&value);
}

Value accumulateIterations(const PropertyKey& p, const CSSValue& value, const CSSValue& last, double count) {
  if (count <= 0 || !std::isfinite(count) || isDiscrete(p)) return Value(&value);
  if (Value r = clampFor(p, combineFor(p, value, last, 1, count, true))) return r;
  return Value(&value);
}

}  // namespace web::style::animation
