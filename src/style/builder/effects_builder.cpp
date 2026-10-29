// Custom appliers ("converter": "custom") of the effects property group (docs/design/style.md §2.1): specified
// css::CSSValue -> the typed computed values of style/types/{transforms,filters,shapes,animations,scroll,ui}.h
// (CSS Transforms 1/2, Filter Effects 1, CSS Shapes 1/2, CSS Masking 1, Motion Path 1, CSS Transitions 1/2, CSS
// Animations 1/2, Scroll-driven Animations 1, Scroll Snap 1, Scrollbars 1, Basic UI 4, Color Adjust 1, View
// Transitions 1). Owned by props-effects-animation.
//
// The values arrive in the normal forms of properties/effects_parsers.cpp and of the generic grammar engine; each
// converter reads those shapes and, on a shape it does not know, marks the value invalid at computed-value time
// (CSS Variables 1 §3.1), which applies the property's initial / inherited value.
#include <algorithm>
#include <cmath>

#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "css/values/image_value.h"
#include "style/builder/converters.h"
#include "style/computed/computed_value.h"
#include "style/style_resolver.h"
#include "style/types/animations.h"
#include "style/types/filters.h"
#include "style/types/scroll.h"
#include "style/types/shapes.h"
#include "style/types/transforms.h"
#include "style/types/ui.h"

namespace web::style::builder {

namespace {

using css::CSSValue;
using css::Keyword;
using Kind = css::CSSValue::Kind;
using Sep = css::CSSValueList::Separator;
using Vec = css::CSSValueVector;
using Ref = RefPtr<const CSSValue>;

Keyword kwOf(const Ref& v) { return v ? keywordOf(*v) : Keyword::Invalid; }

void flatten(const Ref& v, Vec& out) {
  if (v && v->is<css::CSSValueList>() && v->to<css::CSSValueList>().separator() == Sep::Space) {
    for (const auto& i : v->to<css::CSSValueList>().items()) flatten(i, out);
  } else if (v) {
    out.push_back(v);
  }
}
// Every component of a value, descending into lists of any separator.
void flattenAny(const Ref& v, Vec& out) {
  if (v && v->is<css::CSSValueList>()) {
    for (const auto& i : v->to<css::CSSValueList>().items()) flattenAny(i, out);
  } else if (v) {
    out.push_back(v);
  }
}
// The components of a space-separated value (nested space lists flattened).
Vec flat(const CSSValue& v) {
  Vec out;
  flatten(Ref(&v), out);
  return out;
}
// The items of a comma-separated list (a single value is a one-item list).
Vec commaItems(const CSSValue& v) {
  if (v.is<css::CSSValueList>() && v.to<css::CSSValueList>().separator() == Sep::Comma) return v.to<css::CSSValueList>().items();
  return {Ref(&v)};
}

bool isAngle(const CSSValue& v) {
  if (v.kind() == Kind::Numeric) return css::categoryOf(v.to<css::CSSNumericValue>().unit()) == css::UnitCategory::Angle;
  return v.kind() == Kind::Calc && v.to<css::CSSCalcValue>().type().matches(css::UnitCategory::Angle, false);
}

double pxOf(StyleResolverState& s, const CSSValue& v) {
  auto px = lengthToPx(s, v);
  if (!px) s.markComputedValueInvalid();
  return px ? *px : 0;
}

// A <number> or <percentage> (as a fraction), including a math function that folds to a bare percentage
// (calc(50% + 25%) is 0.75; convertNumber needs a percentage base for those).
double numberFrom(StyleResolverState& s, const CSSValue& v) {
  if (v.kind() == Kind::Calc) {
    RefPtr<const css::CalcNode> simple = css::simplify(v.to<css::CSSCalcValue>().root());
    if (simple && simple->op() == css::CalcOp::Leaf) {
      if (simple->unit() == css::Unit::Percentage) return simple->value() / 100;
      if (simple->unit() == css::Unit::Number || simple->unit() == css::Unit::Integer) return simple->value();
    }
  }
  return convertNumber(s, v);
}

// The computed form of an <image> (CSS Images 3 §2.1): URLs absolute, gradient stop colors computed, image-set()
// options' images and resolutions in dppx. StyleImage::computedValue() does the same once an image factory exists.
Ref computeImage(StyleResolverState& s, const CSSValue& v) {
  switch (v.kind()) {
    case Kind::Image:
    case Kind::URL: return computeGenericValue(s, v);
    case Kind::Gradient: {
      css::CSSGradientValue::Data data = v.to<css::CSSGradientValue>().data();
      for (auto& stop : data.stops)
        if (stop.color) stop.color = computeGenericValue(s, *stop.color);
      return css::CSSGradientValue::create(std::move(data));
    }
    case Kind::ImageSet: {
      std::vector<css::CSSImageSetValue::Option> options = v.to<css::CSSImageSetValue>().options();
      for (auto& o : options) {
        if (o.image) o.image = computeImage(s, *o.image);
        o.resolution = css::CSSNumericValue::create(o.resolutionDppx, css::Unit::Dppx);
      }
      return css::CSSImageSetValue::create(std::move(options), v.to<css::CSSImageSetValue>().webkitPrefixed());
    }
    default: return Ref(&v);
  }
}

// --- Lengths in sums (CSS Values 4 §10.12: px and % leaves) -----------------------------------------------------------

void splitLength(const Length& l, float& px, float& pct, bool& ok) {
  ok = true;
  if (l.isFixed()) px = l.value(), pct = 0;
  else if (l.isPercent()) px = 0, pct = l.value();
  else if (l.isCalculated() && !l.calculation().hasExpression()) px = l.calculation().pixels(), pct = l.calculation().percent();
  else px = pct = 0, ok = false;
}

// A px + % length; the sum is an expression with the percentage first, as Chrome serializes it (calc(100% - 10px)).
Length fromPxPct(float px, float pct) {
  if (pct == 0) return Length::fixed(px);
  if (px == 0) return Length::percent(pct);
  RefPtr<const css::CalcNode> sum = css::CalcNode::create(
      css::CalcOp::Sum, {css::CalcNode::leaf(pct, css::Unit::Percentage), css::CalcNode::leaf(px, css::Unit::Px)});
  return Length::calculated(CalculationValue::create(sum, css::ValueRange{}));
}

// a + k*b for k = +1 or -1.
Length combine(const Length& a, const Length& b, float k) {
  float apx, apc, bpx, bpc;
  bool aok, bok;
  splitLength(a, apx, apc, aok);
  splitLength(b, bpx, bpc, bok);
  if (aok && bok) {
    const float px = apx + k * bpx, pct = apc + k * bpc;
    if (px == 0 && pct == 0 && (apc != 0 || bpc != 0)) return Length::percent(0);   // calc(100% - 100%) is 0%
    return fromPxPct(px, pct);
  }
  auto node = [](const Length& l) -> RefPtr<const css::CalcNode> {
    if (l.isFixed()) return css::CalcNode::leaf(l.value(), css::Unit::Px);
    if (l.isPercent()) return css::CalcNode::leaf(l.value(), css::Unit::Percentage);
    return RefPtr<const css::CalcNode>(&l.calculation().expression());
  };
  RefPtr<const css::CalcNode> bn = node(b);
  if (k < 0) bn = css::CalcNode::create(css::CalcOp::Negate, {bn});
  RefPtr<const css::CalcNode> sum = css::CalcNode::create(css::CalcOp::Sum, {node(a), bn});
  RefPtr<const css::CalcNode> simple = css::simplify(*sum);
  return Length::calculated(CalculationValue::create(simple ? simple : sum, css::ValueRange{}));
}

// --- <position> (CSS Values 4 §9.1): keywords and edge offsets to percentages / calc ----------------------------------

Length positionAxis(StyleResolverState& s, const CSSValue& v) {
  if (v.is<css::CSSPairValue>()) {   // <edge> <offset>: right / bottom measure from the far edge
    const auto& p = v.to<css::CSSPairValue>();
    Length off = convertLength(s, p.second());
    Keyword edge = keywordOf(p.first());
    return edge == Keyword::Right || edge == Keyword::Bottom ? combine(Length::percent(100), off, -1) : off;
  }
  switch (keywordOf(v)) {
    case Keyword::Left: case Keyword::Top: return Length::percent(0);
    case Keyword::Right: case Keyword::Bottom: return Length::percent(100);
    case Keyword::Center: return Length::percent(50);
    default: return convertLength(s, v);
  }
}

LengthPoint convertPosition(StyleResolverState& s, const CSSValue& v) {
  if (v.is<css::CSSPairValue>()) {
    const auto& p = v.to<css::CSSPairValue>();
    return {positionAxis(s, p.first()), positionAxis(s, p.second())};
  }
  s.markComputedValueInvalid();
  return {};
}

// --- transform functions (Transforms 1 §13, Transforms 2 §15) ---------------------------------------------------------

std::optional<TransformOperation> convertTransformFunction(StyleResolverState& s, const css::CSSFunctionValue& f) {
  using FN = css::FunctionName;
  const Vec& a = f.items();
  auto need = [&](size_t n) { return a.size() >= n && std::all_of(a.begin(), a.begin() + n, [](const Ref& r) { return r != nullptr; }); };
  auto num = [&](size_t i) { return static_cast<double>(numberFrom(s, *a[i])); };
  auto ang = [&](size_t i) { return convertAngle(s, *a[i]); };
  auto lp = [&](size_t i) { return convertLength(s, *a[i]); };
  using Op = TransformOperation;
  switch (f.name()) {
    case FN::Translate: if (need(1)) return Op::translate(lp(0), a.size() > 1 ? lp(1) : Length::fixed(0)); break;
    case FN::TranslateX: if (need(1)) return Op::translate(lp(0), Length::fixed(0)); break;
    case FN::TranslateY: if (need(1)) return Op::translate(Length::fixed(0), lp(0)); break;
    case FN::TranslateZ: if (need(1)) return Op::translate(Length::fixed(0), Length::fixed(0), pxOf(s, *a[0])); break;
    case FN::Translate3d: if (need(3)) return Op::translate(lp(0), lp(1), pxOf(s, *a[2])); break;
    case FN::Scale: if (need(1)) return Op::scale(num(0), a.size() > 1 ? num(1) : num(0)); break;
    case FN::ScaleX: if (need(1)) return Op::scale(num(0), 1); break;
    case FN::ScaleY: if (need(1)) return Op::scale(1, num(0)); break;
    case FN::ScaleZ: if (need(1)) return Op::scale(1, 1, num(0)); break;
    case FN::Scale3d: if (need(3)) return Op::scale(num(0), num(1), num(2)); break;
    case FN::Rotate: case FN::RotateZ: if (need(1)) return Op::rotate(0, 0, 1, ang(0)); break;
    case FN::RotateX: if (need(1)) return Op::rotate(1, 0, 0, ang(0)); break;
    case FN::RotateY: if (need(1)) return Op::rotate(0, 1, 0, ang(0)); break;
    case FN::Rotate3d: if (need(4)) return Op::rotate(num(0), num(1), num(2), ang(3)); break;
    case FN::Skew: if (need(1)) return Op::skew(ang(0), a.size() > 1 ? ang(1) : 0); break;
    case FN::SkewX: if (need(1)) return Op::skew(ang(0), 0); break;
    case FN::SkewY: if (need(1)) return Op::skew(0, ang(0)); break;
    case FN::Perspective:
      if (need(1)) return Op::perspective(keywordOf(*a[0]) == Keyword::None ? 0 : std::max(0.0, pxOf(s, *a[0])));
      break;
    case FN::Matrix:
      if (need(6)) {
        std::array<double, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        m[0] = num(0), m[1] = num(1), m[4] = num(2), m[5] = num(3), m[12] = num(4), m[13] = num(5);
        return Op::matrix4(m, false);
      }
      break;
    case FN::Matrix3d:
      if (need(16)) {
        std::array<double, 16> m;
        for (size_t i = 0; i < 16; ++i) m[i] = num(i);
        return Op::matrix4(m, true);
      }
      break;
    default: break;
  }
  s.markComputedValueInvalid();
  return std::nullopt;
}

TransformOperations convertTransformList(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::None) return {};
  Vec items = v.is<css::CSSValueList>() ? v.to<css::CSSValueList>().items() : Vec{Ref(&v)};
  std::vector<TransformOperation> ops;
  for (const auto& item : items) {
    if (!item || !item->is<css::CSSFunctionValue>()) return s.markComputedValueInvalid(), TransformOperations();
    auto op = convertTransformFunction(s, item->to<css::CSSFunctionValue>());
    if (!op) return {};
    ops.push_back(std::move(*op));
  }
  return TransformOperations(std::move(ops));
}

// translate: none | <length-percentage> [<length-percentage> <length>?]? (Transforms 2 §3).
std::optional<TransformOperation> convertTranslate(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::None) return std::nullopt;
  Vec it = flat(v);
  if (it.empty() || it.size() > 3) return s.markComputedValueInvalid(), std::nullopt;
  return TransformOperation::translate(convertLength(s, *it[0]), it.size() > 1 ? convertLength(s, *it[1]) : Length::fixed(0),
                                       it.size() > 2 ? pxOf(s, *it[2]) : 0);
}

// rotate: none | <angle> | [x | y | z | <number>{3}] && <angle> (Transforms 2 §4).
std::optional<TransformOperation> convertRotate(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::None) return std::nullopt;
  Vec it = flat(v);
  size_t angleIndex = it.size();
  for (size_t i = 0; i < it.size(); ++i)
    if (it[i] && isAngle(*it[i])) angleIndex = i;
  if (angleIndex == it.size()) return s.markComputedValueInvalid(), std::nullopt;
  const double deg = convertAngle(s, *it[angleIndex]);
  it.erase(it.begin() + static_cast<long>(angleIndex));
  double ax = 0, ay = 0, az = 1;
  if (it.size() == 1) {
    switch (kwOf(it[0])) {
      case Keyword::X: ax = 1, az = 0; break;
      case Keyword::Y: ay = 1, az = 0; break;
      case Keyword::Z: break;
      default: return s.markComputedValueInvalid(), std::nullopt;
    }
  } else if (it.size() == 3) {
    ax = numberFrom(s, *it[0]), ay = numberFrom(s, *it[1]), az = numberFrom(s, *it[2]);
  } else if (!it.empty()) {
    return s.markComputedValueInvalid(), std::nullopt;
  }
  return TransformOperation::rotate(ax, ay, az, deg);
}

// scale: none | [<number> | <percentage>]{1,3} (Transforms 2 §5).
std::optional<TransformOperation> convertScale(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::None) return std::nullopt;
  Vec it = flat(v);
  if (it.empty() || it.size() > 3) return s.markComputedValueInvalid(), std::nullopt;
  double x = numberFrom(s, *it[0]);
  double y = it.size() > 1 ? numberFrom(s, *it[1]) : x;
  double z = it.size() > 2 ? numberFrom(s, *it[2]) : 1;
  return TransformOperation::scale(x, y, z);
}

// transform-origin: [x y] z? with keywords already resolved to percentages (Transforms 1 §?, Transforms 2 §6.1).
TransformOrigin convertTransformOrigin(StyleResolverState& s, const CSSValue& v) {
  TransformOrigin o;
  if (v.is<css::CSSValueList>()) {
    Vec it = flat(v);
    if (it.size() >= 2) {
      o.x = positionAxis(s, *it[0]);
      o.y = positionAxis(s, *it[1]);
      if (it.size() > 2) o.z = static_cast<float>(pxOf(s, *it[2]));
      return o;
    }
  } else if (v.is<css::CSSPairValue>()) {
    LengthPoint p = convertPosition(s, v);
    o.x = p.x, o.y = p.y;
    return o;
  }
  s.markComputedValueInvalid();
  return o;
}

// --- filters (Filter Effects 1 §5) ------------------------------------------------------------------------------------

FilterOperations convertFilterList(StyleResolverState& s, const CSSValue& v) {
  using T = FilterOperation::Type;
  if (keywordOf(v) == Keyword::None) return {};
  Vec items = v.is<css::CSSValueList>() ? v.to<css::CSSValueList>().items() : Vec{Ref(&v)};
  std::vector<FilterOperation> ops;
  for (const auto& item : items) {
    FilterOperation op;
    if (!item) return s.markComputedValueInvalid(), FilterOperations();
    if (item->is<css::CSSURLValue>()) {
      const auto& u = item->to<css::CSSURLValue>();
      op.type = T::Reference;
      op.url = u.isFragmentOnly() || !u.resolved().isValid() ? u.specified() : u.resolved().toString();
      size_t hash = op.url.view().find(u'#');
      if (hash != StringView::npos) op.fragment = AtomicString(op.url.view().substr(hash + 1));
      ops.push_back(std::move(op));
      continue;
    }
    if (!item->is<css::CSSFunctionValue>()) return s.markComputedValueInvalid(), FilterOperations();
    const auto& f = item->to<css::CSSFunctionValue>();
    const Vec& a = f.items();
    auto amount = [&](double dflt) { return a.empty() || !a[0] ? dflt : static_cast<double>(numberFrom(s, *a[0])); };
    switch (f.name()) {
      case css::FunctionName::Blur:
        op.type = T::Blur;
        op.amount = a.empty() || !a[0] ? 0 : std::max(0.0, pxOf(s, *a[0]));
        break;
      case css::FunctionName::HueRotate:
        op.type = T::HueRotate;
        op.amount = a.empty() || !a[0] ? 0 : convertAngle(s, *a[0]);
        break;
      case css::FunctionName::Brightness: op.type = T::Brightness, op.amount = std::max(0.0, amount(1)); break;
      case css::FunctionName::Contrast: op.type = T::Contrast, op.amount = std::max(0.0, amount(1)); break;
      case css::FunctionName::Saturate: op.type = T::Saturate, op.amount = std::max(0.0, amount(1)); break;
      case css::FunctionName::Grayscale: op.type = T::Grayscale, op.amount = std::clamp(amount(1), 0.0, 1.0); break;
      case css::FunctionName::Invert: op.type = T::Invert, op.amount = std::clamp(amount(1), 0.0, 1.0); break;
      case css::FunctionName::Opacity: op.type = T::Opacity, op.amount = std::clamp(amount(1), 0.0, 1.0); break;
      case css::FunctionName::Sepia: op.type = T::Sepia, op.amount = std::clamp(amount(1), 0.0, 1.0); break;
      case css::FunctionName::DropShadow: {
        // The grammar's order: <color>? then the lengths (x y blur?) as a list.
        op.type = T::DropShadow;
        Vec parts;
        for (const auto& p : a) flatten(p, parts);
        std::vector<double> lens;
        for (const auto& p : parts) {
          if (!p) continue;
          if (p->kind() == Kind::Color || keywordOf(*p) == Keyword::Currentcolor) op.color = convertColor(s, *p);
          else lens.push_back(pxOf(s, *p));
        }
        if (lens.size() < 2) return s.markComputedValueInvalid(), FilterOperations();
        op.dx = static_cast<float>(lens[0]), op.dy = static_cast<float>(lens[1]);
        op.blur = lens.size() > 2 ? static_cast<float>(std::max(0.0, lens[2])) : 0;
        break;
      }
      default: return s.markComputedValueInvalid(), FilterOperations();
    }
    ops.push_back(std::move(op));
  }
  return FilterOperations(std::move(ops));
}

// --- basic shapes (Shapes 1 §3, Shapes 2 §3.2, Motion Path 1 §3) -----------------------------------------------------

template <class T>
std::array<T, 4> expand4(const std::vector<T>& v) {   // 1-4 values: top right bottom left (Box 4 §3)
  return {v[0], v.size() > 1 ? v[1] : v[0], v.size() > 2 ? v[2] : v[0], v.size() > 3 ? v[3] : (v.size() > 1 ? v[1] : v[0])};
}

// round <'border-radius'>: h-radii [/ v-radii]; corners tl tr br bl (Backgrounds 3 §5.1).
void convertRadii(StyleResolverState& s, const CSSValue& radius, LengthSize out[4]) {
  std::vector<Length> h, v;
  auto collect = [&](const CSSValue& list, std::vector<Length>& into) {
    for (const auto& i : flat(list)) into.push_back(convertLength(s, *i));
  };
  if (radius.is<css::CSSValueList>() && radius.to<css::CSSValueList>().separator() == Sep::Slash &&
      radius.to<css::CSSValueList>().size() == 2) {
    collect(*radius.to<css::CSSValueList>().items()[0], h);
    collect(*radius.to<css::CSSValueList>().items()[1], v);
  } else {
    collect(radius, h);
  }
  if (h.empty() || h.size() > 4) return s.markComputedValueInvalid();
  if (v.empty()) v = h;
  auto eh = expand4(h), ev = expand4(v);
  for (int i = 0; i < 4; ++i) out[i] = {eh[i], ev[i]};
}

ShapeRadius convertShapeRadius(StyleResolverState& s, const CSSValue& v) {
  ShapeRadius r;
  switch (keywordOf(v)) {
    case Keyword::ClosestSide: break;
    case Keyword::FarthestSide: r.kind = ShapeRadius::Kind::FarthestSide; break;
    default: r.kind = ShapeRadius::Kind::Length, r.length = convertLength(s, v);
  }
  return r;
}

// The `round <radius>` tail of inset() / rect() / xywh(): items after the keyword round (or a [round r] list).
bool splitRound(const Vec& items, Vec& head, Ref& radius) {
  for (size_t i = 0; i < items.size(); ++i) {
    if (kwOf(items[i]) == Keyword::Round && i + 1 < items.size()) {
      radius = items[i + 1];
      return true;
    }
    if (items[i] && items[i]->is<css::CSSValueList>()) {
      Vec inner = flat(*items[i]);
      if (!inner.empty() && kwOf(inner[0]) == Keyword::Round && inner.size() >= 2) {
        radius = items[i]->to<css::CSSValueList>().items()[1];
        return true;
      }
    }
    head.push_back(items[i]);
  }
  return false;
}

std::shared_ptr<const BasicShape> convertBasicShape(StyleResolverState& s, const css::CSSFunctionValue& f) {
  using FN = css::FunctionName;
  auto shape = std::make_shared<BasicShape>();
  Vec items = f.items();
  auto fail = [&]() -> std::shared_ptr<const BasicShape> { return s.markComputedValueInvalid(), nullptr; };
  switch (f.name()) {
    case FN::Inset: case FN::Rect: case FN::Xywh: {
      Vec head;
      Ref radius;
      Vec all;
      for (const auto& i : items) flatten(i, all);
      Vec flatItems;
      // `round` may sit inside a nested list: split on the flattened items, keeping the radius value as written.
      Vec top;
      bool hasRound = splitRound(items, top, radius);
      if (!hasRound) top = items;
      for (const auto& i : top) flatten(i, flatItems);
      shape->type = BasicShape::Type::Inset;
      if (f.name() == FN::Inset) {
        if (flatItems.empty() || flatItems.size() > 4) return fail();
        std::vector<Length> sides;
        for (const auto& i : flatItems) sides.push_back(convertLength(s, *i));
        auto e = expand4(sides);
        for (int i = 0; i < 4; ++i) shape->edges[i] = e[i];
      } else if (f.name() == FN::Rect) {   // rect(t r b l): auto = the box edge; computes to inset() (Shapes 1 §3.1)
        if (flatItems.size() != 4) return fail();
        auto edge = [&](int i, bool far) {
          if (kwOf(flatItems[static_cast<size_t>(i)]) == Keyword::Auto) return Length::percent(0);
          Length l = convertLength(s, *flatItems[static_cast<size_t>(i)]);
          return far ? combine(Length::percent(100), l, -1) : l;
        };
        shape->edges[0] = edge(0, false), shape->edges[1] = edge(1, true), shape->edges[2] = edge(2, true), shape->edges[3] = edge(3, false);
      } else {                             // xywh(x y w h) -> insets
        if (flatItems.size() != 4) return fail();
        Length x = convertLength(s, *flatItems[0]), y = convertLength(s, *flatItems[1]);
        Length w = convertLength(s, *flatItems[2]), h = convertLength(s, *flatItems[3]);
        shape->edges[0] = y;
        shape->edges[1] = combine(Length::percent(100), combine(x, w, 1), -1);
        shape->edges[2] = combine(Length::percent(100), combine(y, h, 1), -1);
        shape->edges[3] = x;
      }
      if (radius) convertRadii(s, *radius, shape->radii);
      return shape;
    }
    case FN::Circle: case FN::Ellipse: {
      shape->type = f.name() == FN::Circle ? BasicShape::Type::Circle : BasicShape::Type::Ellipse;
      Vec it;
      for (const auto& i : items) flatten(i, it);
      size_t n = 0;
      for (; n < it.size() && kwOf(it[n]) != Keyword::At; ++n) {}
      const size_t want = f.name() == FN::Circle ? 1 : 2;
      if (n != 0 && n != want) return fail();
      for (size_t i = 0; i < n; ++i) shape->radius[i] = convertShapeRadius(s, *it[i]);
      if (n + 1 < it.size() && it[n + 1]) {
        shape->center = convertPosition(s, *it[n + 1]);
        shape->hasCenter = true;
      }
      return shape;
    }
    case FN::Polygon: {
      shape->type = BasicShape::Type::Polygon;
      size_t first = 0;
      if (!items.empty() && (kwOf(items[0]) == Keyword::Evenodd || kwOf(items[0]) == Keyword::Nonzero)) {
        shape->evenOdd = kwOf(items[0]) == Keyword::Evenodd;
        first = 1;
      }
      Vec pts(items.begin() + static_cast<long>(first), items.end());
      if (pts.size() == 1 && pts[0] && pts[0]->is<css::CSSValueList>() && pts[0]->to<css::CSSValueList>().separator() == Sep::Comma)
        pts = pts[0]->to<css::CSSValueList>().items();
      for (const auto& p : pts) {
        Vec xy = p ? flat(*p) : Vec{};
        if (xy.size() != 2) return fail();
        shape->points.push_back({convertLength(s, *xy[0]), convertLength(s, *xy[1])});
      }
      if (shape->points.empty()) return fail();
      return shape;
    }
    case FN::Path: {
      shape->type = BasicShape::Type::Path;
      for (const auto& i : items) {
        if (kwOf(i) == Keyword::Evenodd) shape->evenOdd = true;
        else if (i && i->is<css::CSSStringValue>()) shape->pathData = i->to<css::CSSStringValue>().value();
      }
      if (shape->pathData.isEmpty()) return fail();
      return shape;
    }
    case FN::Shape: {
      shape->type = BasicShape::Type::Shape;
      if (items.size() != 2 || !items[0] || !items[1]) return fail();
      Vec head = flat(*items[0]);
      size_t h = 0;
      if (h < head.size() && (kwOf(head[h]) == Keyword::Evenodd || kwOf(head[h]) == Keyword::Nonzero)) shape->evenOdd = kwOf(head[h++]) == Keyword::Evenodd;
      if (h + 1 >= head.size() || kwOf(head[h]) != Keyword::From) return fail();
      shape->points.push_back(convertPosition(s, *head[h + 1]));
      for (const auto& cmdValue : commaItems(*items[1])) {
        if (!cmdValue) return fail();
        // Flatten the command; a `/` list separates the second control point.
        Vec t;
        std::function<void(const Ref&)> walk = [&](const Ref& r) {
          if (r && r->is<css::CSSValueList>()) {
            const auto& l = r->to<css::CSSValueList>();
            for (size_t i = 0; i < l.size(); ++i) {
              if (i && l.separator() == Sep::Slash) t.push_back(nullptr);
              walk(l.items()[i]);
            }
          } else {
            t.push_back(r);
          }
        };
        walk(cmdValue);
        if (t.empty()) return fail();
        ShapeCommand c;
        // A coordinate pair: a <position> value, or two lengths (the `by` form flattens to two items).
        auto point = [&](size_t& i, Length& x, Length& y) {
          if (i >= t.size() || !t[i]) return false;
          if (t[i]->is<css::CSSPairValue>()) {
            LengthPoint p = convertPosition(s, *t[i++]);
            x = p.x, y = p.y;
            return true;
          }
          if (i + 1 >= t.size() || !t[i + 1] || kwOf(t[i]) != Keyword::Invalid || kwOf(t[i + 1]) != Keyword::Invalid) return false;
          x = convertLength(s, *t[i]);
          y = convertLength(s, *t[i + 1]);
          i += 2;
          return true;
        };
        const Keyword k = kwOf(t[0]);
        size_t i = 1;
        auto toBy = [&]() {
          if (i < t.size() && (kwOf(t[i]) == Keyword::To || kwOf(t[i]) == Keyword::By)) c.relative = kwOf(t[i++]) == Keyword::By;
        };
        switch (k) {
          case Keyword::Close: c.kind = ShapeCommand::Kind::Close; break;
          case Keyword::Move: case Keyword::Line:
            c.kind = k == Keyword::Move ? ShapeCommand::Kind::Move : ShapeCommand::Kind::Line;
            toBy();
            if (!point(i, c.x, c.y)) return fail();
            break;
          case Keyword::Hline: case Keyword::Vline:
            c.kind = k == Keyword::Hline ? ShapeCommand::Kind::HLine : ShapeCommand::Kind::VLine;
            toBy();
            if (i >= t.size() || !t[i]) return fail();
            (k == Keyword::Hline ? c.x : c.y) = convertLength(s, *t[i]);
            break;
          case Keyword::Curve: case Keyword::Smooth: {
            c.kind = k == Keyword::Curve ? ShapeCommand::Kind::Curve : ShapeCommand::Kind::Smooth;
            toBy();
            if (!point(i, c.x, c.y)) return fail();
            if (i < t.size() && kwOf(t[i]) == Keyword::With) {
              ++i;
              c.hasControl1 = point(i, c.c1x, c.c1y);
              if (i < t.size() && !t[i]) {   // `/ <point>`: the second control point
                ++i;
                c.hasControl2 = point(i, c.c2x, c.c2y);
              }
            }
            if (c.kind == ShapeCommand::Kind::Curve && !c.hasControl1) return fail();
            break;
          }
          case Keyword::Arc: {
            c.kind = ShapeCommand::Kind::Arc;
            toBy();
            if (!point(i, c.x, c.y)) return fail();
            if (i >= t.size() || kwOf(t[i]) != Keyword::Of) return fail();
            ++i;
            Vec rest;
            for (size_t j = i; j < t.size(); ++j) rest.push_back(t[j]);
            size_t r = 0;
            if (r < rest.size() && rest[r]) c.rx = convertLength(s, *rest[r++]);
            c.ry = r < rest.size() && rest[r] && kwOf(rest[r]) == Keyword::Invalid && rest[r]->kind() != Kind::Keyword ? convertLength(s, *rest[r++]) : c.rx;
            for (; r < rest.size(); ++r) {
              if (!rest[r]) continue;
              switch (kwOf(rest[r])) {
                case Keyword::Cw: c.clockwise = true; break;
                case Keyword::Large: c.large = true; break;
                case Keyword::Rotate: if (r + 1 < rest.size() && rest[r + 1]) c.rotation = convertAngle(s, *rest[++r]); break;
                default: break;
              }
            }
            break;
          }
          default: return fail();
        }
        shape->commands.push_back(c);
      }
      return shape;
    }
    case FN::Ray: {
      shape->type = BasicShape::Type::Ray;
      Vec it;
      for (const auto& i : items) flatten(i, it);
      bool at = false;
      for (size_t i = 0; i < it.size(); ++i) {
        if (!it[i]) continue;
        if (at) { shape->center = convertPosition(s, *it[i]); shape->hasCenter = true; at = false; continue; }
        switch (kwOf(it[i])) {
          case Keyword::ClosestSide: shape->raySize = BasicShape::RaySize::ClosestSide; break;
          case Keyword::ClosestCorner: shape->raySize = BasicShape::RaySize::ClosestCorner; break;
          case Keyword::FarthestSide: shape->raySize = BasicShape::RaySize::FarthestSide; break;
          case Keyword::FarthestCorner: shape->raySize = BasicShape::RaySize::FarthestCorner; break;
          case Keyword::Sides: shape->raySize = BasicShape::RaySize::Sides; break;
          case Keyword::Contain: shape->rayContain = true; break;
          case Keyword::At: at = true; break;
          default:
            if (isAngle(*it[i])) shape->angle = convertAngle(s, *it[i]);
            else return fail();
        }
      }
      return shape;
    }
    default: return fail();
  }
}

std::optional<GeometryBox> geometryBox(Keyword k) {
  switch (k) {
    case Keyword::BorderBox: return GeometryBox::BorderBox;
    case Keyword::PaddingBox: return GeometryBox::PaddingBox;
    case Keyword::ContentBox: return GeometryBox::ContentBox;
    case Keyword::MarginBox: return GeometryBox::MarginBox;
    case Keyword::FillBox: return GeometryBox::FillBox;
    case Keyword::StrokeBox: return GeometryBox::StrokeBox;
    case Keyword::ViewBox: return GeometryBox::ViewBox;
    default: return std::nullopt;
  }
}

// none | <url> | <basic-shape> || <box> | <box> (clip-path, offset-path), plus <image> for shape-outside.
ShapeSource convertShapeSource(StyleResolverState& s, const CSSValue& v) {
  ShapeSource out;
  if (keywordOf(v) == Keyword::None) return out;
  if (v.is<css::CSSURLValue>()) {
    const auto& u = v.to<css::CSSURLValue>();
    out.kind = ShapeSource::Kind::Reference;
    out.url = u.isFragmentOnly() || !u.resolved().isValid() ? u.specified() : u.resolved().toString();
    size_t hash = out.url.view().find(u'#');
    if (hash != StringView::npos) out.fragment = AtomicString(out.url.view().substr(hash + 1));
    return out;
  }
  if (v.kind() == Kind::Image || v.kind() == Kind::Gradient || v.kind() == Kind::ImageSet || v.kind() == Kind::CrossFade) {
    out.kind = ShapeSource::Kind::Image;
    out.image = s.imageLoader().load(v, s.style().style());
    out.imageValue = computeImage(s, v);
    return out;
  }
  Vec parts = v.is<css::CSSValueList>() ? v.to<css::CSSValueList>().items() : Vec{Ref(&v)};
  for (const auto& p : parts) {
    if (!p) return s.markComputedValueInvalid(), ShapeSource();
    if (p->is<css::CSSFunctionValue>()) {
      out.shape = convertBasicShape(s, p->to<css::CSSFunctionValue>());
      if (!out.shape) return ShapeSource();
      out.kind = ShapeSource::Kind::Shape;
    } else if (auto box = geometryBox(keywordOf(*p))) {
      out.box = box;
      if (out.kind == ShapeSource::Kind::None) out.kind = ShapeSource::Kind::Box;
    } else {
      return s.markComputedValueInvalid(), ShapeSource();
    }
  }
  return out;
}

// --- generic list helpers ---------------------------------------------------------------------------------------------

template <class E>
std::vector<E> keywordList(StyleResolverState& s, const CSSValue& v, std::optional<E> (*map)(Keyword)) {
  std::vector<E> out;
  for (const auto& item : commaItems(v)) {
    auto e = item ? map(kwOf(item)) : std::nullopt;
    if (!e) return s.markComputedValueInvalid(), std::vector<E>();
    out.push_back(*e);
  }
  return out;
}

// fill / auto / 0 stretch: a slash list of space lists.
Ref CSSValueListSlash(std::pair<Sep, Vec> first, Vec second, Vec third) {
  auto list = [](Sep sep, Vec v) -> Ref { return v.size() == 1 ? v[0] : css::CSSValueList::create(sep, std::move(v)); };
  return css::CSSValueList::create(Sep::Slash, {list(first.first, std::move(first.second)), list(Sep::Space, std::move(second)),
                                                list(Sep::Space, std::move(third))});
}

}  // namespace

// --- transforms ---

void applyValueOpacity(StyleResolverState& s, const css::CSSValue& v) {
  double o = numberFrom(s, v);
  if (s.takeComputedValueInvalid()) o = 1;
  s.style().setOpacity(static_cast<float>(std::clamp(o, 0.0, 1.0)));
}

void applyValueTransform(StyleResolverState& s, const css::CSSValue& v) {
  TransformOperations t = convertTransformList(s, v);
  if (s.takeComputedValueInvalid()) t = TransformOperations();
  s.style().setTransform(std::move(t));
}
void applyValueTranslate(StyleResolverState& s, const css::CSSValue& v) {
  auto t = convertTranslate(s, v);
  if (s.takeComputedValueInvalid()) t.reset();
  s.style().setTranslate(std::move(t));
}
void applyValueRotate(StyleResolverState& s, const css::CSSValue& v) {
  auto t = convertRotate(s, v);
  if (s.takeComputedValueInvalid()) t.reset();
  s.style().setRotate(std::move(t));
}
void applyValueScale(StyleResolverState& s, const css::CSSValue& v) {
  auto t = convertScale(s, v);
  if (s.takeComputedValueInvalid()) t.reset();
  s.style().setScale(std::move(t));
}
void applyValueTransformOrigin(StyleResolverState& s, const css::CSSValue& v) {
  TransformOrigin o = convertTransformOrigin(s, v);
  if (s.takeComputedValueInvalid()) o = TransformOrigin();
  s.style().setTransformOrigin(std::move(o));
}
void applyValuePerspective(StyleResolverState& s, const css::CSSValue& v) {
  std::optional<float> p;
  if (keywordOf(v) != Keyword::None) p = static_cast<float>(std::max(0.0, pxOf(s, v)));
  if (s.takeComputedValueInvalid()) p.reset();
  s.style().setPerspective(p);
}
void applyValuePerspectiveOrigin(StyleResolverState& s, const css::CSSValue& v) {
  LengthPoint p = convertPosition(s, v);
  if (s.takeComputedValueInvalid()) p = {Length::percent(50), Length::percent(50)};
  s.style().setPerspectiveOrigin(std::move(p));
}

// --- filters, clipping ---

void applyValueFilter(StyleResolverState& s, const css::CSSValue& v) {
  FilterOperations f = convertFilterList(s, v);
  if (s.takeComputedValueInvalid()) f = FilterOperations();
  s.style().setFilter(std::move(f));
}
void applyValueBackdropFilter(StyleResolverState& s, const css::CSSValue& v) {
  FilterOperations f = convertFilterList(s, v);
  if (s.takeComputedValueInvalid()) f = FilterOperations();
  s.style().setBackdropFilter(std::move(f));
}

// clip: auto | rect(<top>, <right>, <bottom>, <left>) with auto or <length> edges (Masking 1 §6.1).
void applyValueClip(StyleResolverState& s, const css::CSSValue& v) {
  ClipRect rect;
  if (keywordOf(v) != Keyword::Auto) {
    if (v.is<css::CSSFunctionValue>() && v.to<css::CSSFunctionValue>().items().size() == 4) {
      const Vec& a = v.to<css::CSSFunctionValue>().items();
      LengthBox box;
      Length* sides[4] = {&box.top, &box.right, &box.bottom, &box.left};
      for (int i = 0; i < 4; ++i) *sides[i] = convertLength(s, *a[static_cast<size_t>(i)]);
      rect = box;
    } else {
      s.markComputedValueInvalid();
    }
  }
  if (s.takeComputedValueInvalid()) rect.reset();
  s.style().setClip(std::move(rect));
}

void applyValueClipPath(StyleResolverState& s, const css::CSSValue& v) {
  ShapeSource src = convertShapeSource(s, v);
  if (s.takeComputedValueInvalid()) src = ShapeSource();
  s.style().setClipPath(std::move(src));
}
void applyValueShapeOutside(StyleResolverState& s, const css::CSSValue& v) {
  ShapeSource src = convertShapeSource(s, v);
  if (s.takeComputedValueInvalid()) src = ShapeSource();
  s.style().setShapeOutside(std::move(src));
}
void applyValueOffsetPath(StyleResolverState& s, const css::CSSValue& v) {
  ShapeSource src = convertShapeSource(s, v);
  if (s.takeComputedValueInvalid()) src = ShapeSource();
  s.style().setOffsetPath(std::move(src));
}

// offset-rotate: [auto | reverse] || <angle> (Motion Path 1 §4).
void applyValueOffsetRotate(StyleResolverState& s, const css::CSSValue& v) {
  OffsetRotate r;
  r.autoRotate = false;
  for (const auto& i : flat(v)) {
    switch (kwOf(i)) {
      case Keyword::Auto: r.autoRotate = true; break;
      case Keyword::Reverse: r.autoRotate = true, r.reverse = true; break;
      default:
        if (i && isAngle(*i)) r.angle = convertAngle(s, *i);
        else s.markComputedValueInvalid();
    }
  }
  if (s.takeComputedValueInvalid()) r = OffsetRotate();
  s.style().setOffsetRotate(r);
}

// offset-position: normal | auto | <position>; offset-anchor: auto | <position>.
void applyValueOffsetPosition(StyleResolverState& s, const css::CSSValue& v) {
  OffsetPosition p;
  switch (keywordOf(v)) {
    case Keyword::Normal: break;
    case Keyword::Auto: p.kind = OffsetPosition::Kind::Auto; break;
    default: p.kind = OffsetPosition::Kind::Position, p.position = convertPosition(s, v);
  }
  if (s.takeComputedValueInvalid()) p = OffsetPosition();
  s.style().setOffsetPosition(std::move(p));
}
void applyValueOffsetAnchor(StyleResolverState& s, const css::CSSValue& v) {
  std::optional<LengthPoint> p;
  if (keywordOf(v) != Keyword::Auto) p = convertPosition(s, v);
  if (s.takeComputedValueInvalid()) p.reset();
  s.style().setOffsetAnchor(std::move(p));
}

// --- masks (Masking 1 §6) ---

void applyValueMaskImage(StyleResolverState& s, const css::CSSValue& v) {
  ImageList list;
  for (const auto& i : commaItems(v)) {
    if (!i) { s.markComputedValueInvalid(); break; }
    const bool none = keywordOf(*i) == Keyword::None;
    list.images.push_back({none ? nullptr : convertImage(s, *i), none ? Ref(computedKeyword(Keyword::None)) : computeImage(s, *i)});
  }
  if (s.takeComputedValueInvalid()) list = ImageList();
  s.style().setMaskImage(std::move(list));
}

void applyValueMaskMode(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<MaskMode> {
    switch (k) {
      case Keyword::MatchSource: return MaskMode::MatchSource;
      case Keyword::Alpha: return MaskMode::Alpha;
      case Keyword::Luminance: return MaskMode::Luminance;
      default: return std::nullopt;
    }
  };
  auto l = keywordList<MaskMode>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {MaskMode::MatchSource};
  s.style().setMaskMode(std::move(l));
}

void applyValueMaskComposite(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<MaskComposite> {
    switch (k) {
      case Keyword::Add: case Keyword::SourceOver: return MaskComposite::Add;
      case Keyword::Subtract: case Keyword::SourceOut: return MaskComposite::Subtract;
      case Keyword::Intersect: case Keyword::SourceIn: return MaskComposite::Intersect;
      case Keyword::Exclude: case Keyword::Xor: return MaskComposite::Exclude;
      default: return std::nullopt;
    }
  };
  auto l = keywordList<MaskComposite>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {MaskComposite::Add};
  s.style().setMaskComposite(std::move(l));
}

void applyValueMaskClip(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<MaskClip> {
    switch (k) {
      case Keyword::BorderBox: case Keyword::Text: return MaskClip::BorderBox;
      case Keyword::PaddingBox: return MaskClip::PaddingBox;
      case Keyword::ContentBox: return MaskClip::ContentBox;
      case Keyword::FillBox: return MaskClip::FillBox;
      case Keyword::StrokeBox: return MaskClip::StrokeBox;
      case Keyword::ViewBox: return MaskClip::ViewBox;
      case Keyword::NoClip: return MaskClip::NoClip;
      default: return std::nullopt;
    }
  };
  auto l = keywordList<MaskClip>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {MaskClip::BorderBox};
  s.style().setMaskClip(std::move(l));
}

void applyValueMaskOrigin(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<MaskOrigin> {
    switch (k) {
      case Keyword::BorderBox: return MaskOrigin::BorderBox;
      case Keyword::PaddingBox: return MaskOrigin::PaddingBox;
      case Keyword::ContentBox: return MaskOrigin::ContentBox;
      case Keyword::FillBox: return MaskOrigin::FillBox;
      case Keyword::StrokeBox: return MaskOrigin::StrokeBox;
      case Keyword::ViewBox: return MaskOrigin::ViewBox;
      default: return std::nullopt;
    }
  };
  auto l = keywordList<MaskOrigin>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {MaskOrigin::BorderBox};
  s.style().setMaskOrigin(std::move(l));
}

void applyValueMaskRepeat(StyleResolverState& s, const css::CSSValue& v) {
  auto one = [](Keyword k) -> std::optional<MaskRepeat> {
    switch (k) {
      case Keyword::Repeat: return MaskRepeat::Repeat;
      case Keyword::NoRepeat: return MaskRepeat::NoRepeat;
      case Keyword::Space: return MaskRepeat::Space;
      case Keyword::Round: return MaskRepeat::Round;
      default: return std::nullopt;
    }
  };
  std::vector<MaskRepeatPair> out;
  for (const auto& item : commaItems(v)) {
    MaskRepeatPair p;
    Keyword k = kwOf(item);
    if (k == Keyword::RepeatX) p = {MaskRepeat::Repeat, MaskRepeat::NoRepeat};
    else if (k == Keyword::RepeatY) p = {MaskRepeat::NoRepeat, MaskRepeat::Repeat};
    else if (auto r = one(k)) p = {*r, *r};
    else {
      Vec two = item ? flat(*item) : Vec{};
      auto a = two.size() == 2 ? one(kwOf(two[0])) : std::nullopt, b = two.size() == 2 ? one(kwOf(two[1])) : std::nullopt;
      if (!a || !b) { s.markComputedValueInvalid(); break; }
      p = {*a, *b};
    }
    out.push_back(p);
  }
  if (s.takeComputedValueInvalid() || out.empty()) out = {MaskRepeatPair{}};
  s.style().setMaskRepeat(std::move(out));
}

void applyValueMaskSize(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<MaskSize> out;
  for (const auto& item : commaItems(v)) {
    MaskSize m;
    Keyword k = kwOf(item);
    if (k == Keyword::Cover) m.kind = MaskSize::Kind::Cover;
    else if (k == Keyword::Contain) m.kind = MaskSize::Kind::Contain;
    else {
      Vec wh = item ? flat(*item) : Vec{};
      if (wh.empty() || wh.size() > 2) { s.markComputedValueInvalid(); break; }
      m.kind = MaskSize::Kind::Lengths;
      m.width = convertLength(s, *wh[0]);
      m.height = wh.size() > 1 ? convertLength(s, *wh[1]) : Length::autoLength();
    }
    out.push_back(m);
  }
  if (s.takeComputedValueInvalid() || out.empty()) out = {MaskSize{}};
  s.style().setMaskSize(std::move(out));
}

namespace {
std::vector<Length> maskPositionList(StyleResolverState& s, const CSSValue& v, bool horizontal) {
  std::vector<Length> out;
  for (const auto& item : commaItems(v)) {
    if (!item) { s.markComputedValueInvalid(); break; }
    if (item->is<css::CSSPairValue>() && !(item->to<css::CSSPairValue>().first().kind() == Kind::Keyword &&
                                           item->to<css::CSSPairValue>().second().kind() != Kind::Keyword &&
                                           false)) {
      // mask-position: a (x, y) pair; a lone axis (-webkit-mask-position-x) is one value.
      LengthPoint p = convertPosition(s, *item);
      out.push_back(horizontal ? p.x : p.y);
    } else {
      out.push_back(positionAxis(s, *item));
    }
  }
  return out;
}
}  // namespace

void applyValueWebkitMaskPositionX(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<Length> l;
  for (const auto& item : commaItems(v)) l.push_back(item ? positionAxis(s, *item) : Length::percent(0));
  if (s.takeComputedValueInvalid() || l.empty()) l = {Length::percent(0)};
  s.style().setMaskPositionX(std::move(l));
}
void applyValueWebkitMaskPositionY(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<Length> l;
  for (const auto& item : commaItems(v)) l.push_back(item ? positionAxis(s, *item) : Length::percent(0));
  if (s.takeComputedValueInvalid() || l.empty()) l = {Length::percent(0)};
  s.style().setMaskPositionY(std::move(l));
}
void applyValueMaskPosition(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<Length> x = maskPositionList(s, v, true), y = maskPositionList(s, v, false);
  if (s.takeComputedValueInvalid() || x.empty()) x = y = {Length::percent(0)};
  s.style().setMaskPositionX(std::move(x));
  s.style().setMaskPositionY(std::move(y));
}
void applyInitialMaskPosition(StyleResolverState& s) {
  s.style().setMaskPositionX({Length::percent(0)});
  s.style().setMaskPositionY({Length::percent(0)});
}
void applyInheritMaskPosition(StyleResolverState& s) {
  if (!s.parentStyle()) return applyInitialMaskPosition(s);
  s.markExplicitInheritance();
  s.style().setMaskPositionX(s.parentStyle()->maskPositionX());
  s.style().setMaskPositionY(s.parentStyle()->maskPositionY());
}

// --- will-change, view transitions, -webkit-box-reflect ---

// CSS Will Change 1 §2.1: a property that creates a stacking context (or a containing block) when it has a
// non-initial value does so when listed.
void applyValueWillChange(StyleResolverState& s, const css::CSSValue& v) {
  WillChange w;
  if (keywordOf(v) != Keyword::Auto) {
    for (const auto& item : commaItems(v)) {
      if (!item) { s.markComputedValueInvalid(); break; }
      if (kwOf(item) == Keyword::ScrollPosition) { w.scrollPosition = true; w.properties.push_back(AtomicString("scroll-position")); continue; }
      if (kwOf(item) == Keyword::Contents) { w.contents = true; w.properties.push_back(AtomicString("contents")); continue; }
      AtomicString name = item->is<css::CSSCustomIdentValue>() ? item->to<css::CSSCustomIdentValue>().value()
                                                               : AtomicString::fromUtf8(css::keywordName(kwOf(item)));
      w.properties.push_back(name);
      css::PropertyId id = css::propertyIdFromName(name.string().view());
      switch (id) {
        case css::PropertyId::Transform: case css::PropertyId::Translate: case css::PropertyId::Rotate:
        case css::PropertyId::Scale: case css::PropertyId::Perspective: case css::PropertyId::Filter:
        case css::PropertyId::BackdropFilter:
          w.createsContainingBlock = true;
          [[fallthrough]];
        case css::PropertyId::Opacity: case css::PropertyId::MixBlendMode: case css::PropertyId::Isolation:
        case css::PropertyId::ClipPath: case css::PropertyId::MaskImage: case css::PropertyId::OffsetPath:
        case css::PropertyId::ViewTransitionName:
          w.createsStackingContext = true;
          break;
        default: break;
      }
    }
  }
  if (s.takeComputedValueInvalid()) w = WillChange();
  s.style().setWillChange(std::move(w));
}

void applyValueViewTransitionName(StyleResolverState& s, const css::CSSValue& v) {
  ViewTransitionName n;
  if (v.is<css::CSSCustomIdentValue>() && v.to<css::CSSCustomIdentValue>().value() == AtomicString("match-element")) n.kind = ViewTransitionName::Kind::MatchElement;
  else if (v.is<css::CSSCustomIdentValue>()) n.kind = ViewTransitionName::Kind::Ident, n.name = v.to<css::CSSCustomIdentValue>().value();
  else if (keywordOf(v) != Keyword::None) s.markComputedValueInvalid();
  if (s.takeComputedValueInvalid()) n = ViewTransitionName();
  s.style().setViewTransitionName(std::move(n));
}

void applyValueViewTransitionClass(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<AtomicString> names;
  if (keywordOf(v) != Keyword::None) {
    for (const auto& i : flat(v)) names.push_back(convertCustomIdent(s, *i));
  }
  if (s.takeComputedValueInvalid()) names.clear();
  s.style().setViewTransitionClass(std::move(names));
}

// -webkit-box-reflect: <direction> <length-percentage>? <border-image>? (the mask is kept as the computed value).
void applyValueWebkitBoxReflect(StyleResolverState& s, const css::CSSValue& v) {
  BoxReflection r;
  r.none = false;
  Vec it = flat(v);
  if (it.empty()) { s.markComputedValueInvalid(); }
  else {
    switch (kwOf(it[0])) {
      case Keyword::Above: r.direction = BoxReflection::Direction::Above; break;
      case Keyword::Left: r.direction = BoxReflection::Direction::Left; break;
      case Keyword::Right: r.direction = BoxReflection::Direction::Right; break;
      default: break;
    }
    size_t i = 1;
    if (i < it.size() && it[i] && it[i]->kind() != Kind::List && it[i]->kind() != Kind::Image && it[i]->kind() != Kind::Gradient &&
        it[i]->kind() != Kind::ImageSet && it[i]->kind() != Kind::CrossFade)
      r.offset = convertLength(s, *it[i++]);
    if (i < it.size() && it[i]) {
      // The mask is a border-image-like value: <image> <slice>{1,4} fill / auto / 0 stretch (Chrome's computed form).
      Vec slice;
      for (size_t j = i + 1; j < it.size(); ++j)
        if (it[j] && it[j]->kind() == Kind::Numeric) slice.push_back(it[j]);
      if (slice.empty()) slice.push_back(css::CSSNumericValue::create(0, css::Unit::Number));
      slice.push_back(computedKeyword(Keyword::Fill));
      Ref rest = CSSValueListSlash({Sep::Space, std::move(slice)}, {computedKeyword(Keyword::Auto)},
                                   {css::CSSNumericValue::create(0, css::Unit::Number), computedKeyword(Keyword::Stretch)});
      r.mask = css::CSSValueList::create(Sep::Space, {computeImage(s, *it[i]), rest});
    }
  }
  if (s.takeComputedValueInvalid()) r = BoxReflection();
  s.style().setBoxReflect(std::move(r));
}

// --- transitions (Transitions 1 §2-§3, Transitions 2 §2) ---

namespace {

RefPtr<const TimingFunction> convertTimingFunction(StyleResolverState& s, const Ref& v) {
  using TF = CubicBezierTimingFunction;
  if (!v) return s.markComputedValueInvalid(), initialTimingFunction();
  switch (kwOf(v)) {
    case Keyword::Ease: return TF::preset(TF::Preset::Ease);
    case Keyword::EaseIn: return TF::preset(TF::Preset::EaseIn);
    case Keyword::EaseOut: return TF::preset(TF::Preset::EaseOut);
    case Keyword::EaseInOut: return TF::preset(TF::Preset::EaseInOut);
    case Keyword::Linear: return makeRef<LinearTimingFunction>();
    case Keyword::StepStart: return makeRef<StepsTimingFunction>(1, StepsTimingFunction::Position::Start);
    case Keyword::StepEnd: return makeRef<StepsTimingFunction>(1, StepsTimingFunction::Position::End);
    default: break;
  }
  if (v->is<css::CSSFunctionValue>()) {
    const auto& f = v->to<css::CSSFunctionValue>();
    const Vec& a = f.items();
    auto n = [&](size_t i) { return i < a.size() && a[i] ? static_cast<double>(numberFrom(s, *a[i])) : 0.0; };
    if (f.name() == css::FunctionName::CubicBezier && a.size() == 4) return makeRef<TF>(n(0), n(1), n(2), n(3));
    if (f.name() == css::FunctionName::Steps && !a.empty()) {
      using P = StepsTimingFunction::Position;
      P p = P::End;
      switch (a.size() > 1 ? kwOf(a[1]) : Keyword::End) {
        case Keyword::Start: p = P::Start; break;
        case Keyword::JumpStart: p = P::JumpStart; break;
        case Keyword::JumpEnd: p = P::JumpEnd; break;
        case Keyword::JumpBoth: p = P::JumpBoth; break;
        case Keyword::JumpNone: p = P::JumpNone; break;
        default: break;
      }
      int steps = static_cast<int>(std::lround(n(0)));
      return makeRef<StepsTimingFunction>(std::max(1, steps), p);
    }
    if (f.name() == css::FunctionName::Linear) {
      std::vector<LinearPointsTimingFunction::Point> pts;
      for (const auto& stop : a) {
        Vec io = stop ? flat(*stop) : Vec{};
        if (io.size() != 2) return s.markComputedValueInvalid(), initialTimingFunction();
        pts.push_back({numberFrom(s, *io[1]), numberFrom(s, *io[0])});   // [output input%] -> {input, output}
      }
      if (pts.size() < 2) return s.markComputedValueInvalid(), initialTimingFunction();
      return makeRef<LinearPointsTimingFunction>(std::move(pts));
    }
  }
  s.markComputedValueInvalid();
  return initialTimingFunction();
}

std::vector<double> timeList(StyleResolverState& s, const CSSValue& v) {
  std::vector<double> out;
  for (const auto& i : commaItems(v)) out.push_back(i ? convertTime(s, *i) : 0);
  return out;
}

TimingFunctionList timingList(StyleResolverState& s, const CSSValue& v) {
  TimingFunctionList out;
  for (const auto& i : commaItems(v)) out.list.push_back(convertTimingFunction(s, i));
  return out;
}

}  // namespace

void applyValueTransitionProperty(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<TransitionProperty> out;
  for (const auto& item : commaItems(v)) {
    TransitionProperty p;
    if (!item) { s.markComputedValueInvalid(); break; }
    if (kwOf(item) == Keyword::All) p.kind = TransitionProperty::Kind::All;
    else if (kwOf(item) == Keyword::None) p.kind = TransitionProperty::Kind::None;
    else {
      AtomicString name = item->is<css::CSSCustomIdentValue>() ? item->to<css::CSSCustomIdentValue>().value()
                                                               : AtomicString::fromUtf8(css::keywordName(kwOf(item)));
      if (name.string().view().size() > 2 && name.string().view().substr(0, 2) == u"--") {
        p.kind = TransitionProperty::Kind::Custom, p.name = name;
      } else {
        css::PropertyId id = css::parsablePropertyId(name.string().view(), false);
        p.name = name;   // as written (an alias such as -webkit-transform keeps its own name)
        p.kind = id != css::PropertyId::Invalid ? TransitionProperty::Kind::Property : TransitionProperty::Kind::Unknown;
        p.id = id;
      }
    }
    out.push_back(std::move(p));
  }
  if (s.takeComputedValueInvalid() || out.empty()) out = {TransitionProperty{}};
  s.style().setTransitionProperty(std::move(out));
}
void applyValueTransitionDuration(StyleResolverState& s, const css::CSSValue& v) {
  auto l = timeList(s, v);
  if (s.takeComputedValueInvalid() || l.empty()) l = {0};
  for (double& d : l) d = std::max(0.0, d);
  s.style().setTransitionDuration(std::move(l));
}
void applyValueTransitionDelay(StyleResolverState& s, const css::CSSValue& v) {
  auto l = timeList(s, v);
  if (s.takeComputedValueInvalid() || l.empty()) l = {0};
  s.style().setTransitionDelay(std::move(l));
}
void applyValueTransitionTimingFunction(StyleResolverState& s, const css::CSSValue& v) {
  TimingFunctionList l = timingList(s, v);
  if (s.takeComputedValueInvalid() || l.list.empty()) l = TimingFunctionList::initial();
  s.style().setTransitionTimingFunction(std::move(l));
}
void applyValueTransitionBehavior(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<TransitionBehavior> {
    if (k == Keyword::Normal) return TransitionBehavior::Normal;
    if (k == Keyword::AllowDiscrete) return TransitionBehavior::AllowDiscrete;
    return std::nullopt;
  };
  auto l = keywordList<TransitionBehavior>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {TransitionBehavior::Normal};
  s.style().setTransitionBehavior(std::move(l));
}

// --- animations (Animations 1 §3, Animations 2, Scroll-driven Animations 1 §4-§6) ---

void applyValueAnimationName(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<AnimationList::Name> out;
  for (const auto& item : commaItems(v)) {
    AnimationList::Name n;
    if (kwOf(item) == Keyword::None) {
      n.none = true;
    } else if (item && item->is<css::CSSCustomIdentValue>()) {
      n.none = false, n.name = item->to<css::CSSCustomIdentValue>().value();
    } else if (item && item->is<css::CSSStringValue>()) {
      n.none = false, n.name = AtomicString(item->to<css::CSSStringValue>().value());
      n.isString = n.name == AtomicString("none");   // the string "none" is a name, not the keyword
    } else if (item && kwOf(item) != Keyword::Invalid) {
      n.none = false, n.name = AtomicString::fromUtf8(css::keywordName(kwOf(item)));
    } else {
      s.markComputedValueInvalid();
      break;
    }
    out.push_back(std::move(n));
  }
  if (s.takeComputedValueInvalid() || out.empty()) out = {AnimationList::Name{}};
  s.style().setAnimationName(std::move(out));
}
void applyValueAnimationDuration(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<std::optional<double>> out;
  for (const auto& item : commaItems(v)) {
    if (kwOf(item) == Keyword::Auto) out.push_back(std::nullopt);
    else out.push_back(item ? std::max(0.0, convertTime(s, *item)) : 0.0);
  }
  if (s.takeComputedValueInvalid() || out.empty()) out = {std::nullopt};
  s.style().setAnimationDuration(std::move(out));
}
void applyValueAnimationDelay(StyleResolverState& s, const css::CSSValue& v) {
  auto l = timeList(s, v);
  if (s.takeComputedValueInvalid() || l.empty()) l = {0};
  s.style().setAnimationDelay(std::move(l));
}
void applyValueAnimationTimingFunction(StyleResolverState& s, const css::CSSValue& v) {
  TimingFunctionList l = timingList(s, v);
  if (s.takeComputedValueInvalid() || l.list.empty()) l = TimingFunctionList::initial();
  s.style().setAnimationTimingFunction(std::move(l));
}
void applyValueAnimationIterationCount(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<double> out;
  for (const auto& item : commaItems(v)) {
    if (kwOf(item) == Keyword::Infinite) out.push_back(kInfiniteIterations);
    else out.push_back(item ? std::max(0.0, static_cast<double>(numberFrom(s, *item))) : 1.0);
  }
  if (s.takeComputedValueInvalid() || out.empty()) out = {1};
  s.style().setAnimationIterationCount(std::move(out));
}
void applyValueAnimationDirection(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<PlaybackDirection> {
    switch (k) {
      case Keyword::Normal: return PlaybackDirection::Normal;
      case Keyword::Reverse: return PlaybackDirection::Reverse;
      case Keyword::Alternate: return PlaybackDirection::Alternate;
      case Keyword::AlternateReverse: return PlaybackDirection::AlternateReverse;
      default: return std::nullopt;
    }
  };
  auto l = keywordList<PlaybackDirection>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {PlaybackDirection::Normal};
  s.style().setAnimationDirection(std::move(l));
}
void applyValueAnimationFillMode(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<FillMode> {
    switch (k) {
      case Keyword::None: return FillMode::None;
      case Keyword::Forwards: return FillMode::Forwards;
      case Keyword::Backwards: return FillMode::Backwards;
      case Keyword::Both: return FillMode::Both;
      default: return std::nullopt;
    }
  };
  auto l = keywordList<FillMode>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {FillMode::None};
  s.style().setAnimationFillMode(std::move(l));
}
void applyValueAnimationPlayState(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<AnimationPlayState> {
    if (k == Keyword::Running) return AnimationPlayState::Running;
    if (k == Keyword::Paused) return AnimationPlayState::Paused;
    return std::nullopt;
  };
  auto l = keywordList<AnimationPlayState>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {AnimationPlayState::Running};
  s.style().setAnimationPlayState(std::move(l));
}
void applyValueAnimationComposition(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<CompositeOperation> {
    switch (k) {
      case Keyword::Replace: return CompositeOperation::Replace;
      case Keyword::Add: return CompositeOperation::Add;
      case Keyword::Accumulate: return CompositeOperation::Accumulate;
      default: return std::nullopt;
    }
  };
  auto l = keywordList<CompositeOperation>(s, v, +map);
  if (s.takeComputedValueInvalid() || l.empty()) l = {CompositeOperation::Replace};
  s.style().setAnimationComposition(std::move(l));
}

namespace {

std::optional<Axis> axisOf(Keyword k) {
  switch (k) {
    case Keyword::Block: return Axis::Block;
    case Keyword::Inline: return Axis::Inline;
    case Keyword::X: return Axis::X;
    case Keyword::Y: return Axis::Y;
    default: return std::nullopt;
  }
}

// view-timeline-inset item: [auto | <length-percentage>]{1,2}; the second defaults to the first.
TimelineInset convertInsetPair(StyleResolverState& s, const Ref& item) {
  TimelineInset in;
  Vec parts = item ? flat(*item) : Vec{};
  if (parts.empty() || parts.size() > 2) return s.markComputedValueInvalid(), in;
  in.start = convertLength(s, *parts[0]);
  in.end = parts.size() > 1 ? convertLength(s, *parts[1]) : in.start;
  return in;
}

}  // namespace

void applyValueAnimationTimeline(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<TimelineRef> out;
  for (const auto& item : commaItems(v)) {
    TimelineRef t;
    Keyword k = kwOf(item);
    if (k == Keyword::Auto) t.kind = TimelineRef::Kind::Auto;
    else if (k == Keyword::None) t.kind = TimelineRef::Kind::None;
    else if (item && item->is<css::CSSCustomIdentValue>()) t.kind = TimelineRef::Kind::Named, t.name = item->to<css::CSSCustomIdentValue>().value();
    else if (item && item->is<css::CSSFunctionValue>()) {
      const auto& f = item->to<css::CSSFunctionValue>();
      Vec args;
      for (const auto& a : f.items()) flattenAny(a, args);
      if (f.name() == css::FunctionName::Scroll) {
        t.kind = TimelineRef::Kind::Scroll;
        for (const auto& a : args) {
          switch (kwOf(a)) {
            case Keyword::Root: t.scroller = TimelineRef::Scroller::Root; break;
            case Keyword::Self: t.scroller = TimelineRef::Scroller::Self; break;
            case Keyword::Nearest: break;
            default: if (auto ax = axisOf(kwOf(a))) t.axis = *ax; else s.markComputedValueInvalid();
          }
        }
      } else if (f.name() == css::FunctionName::View) {
        t.kind = TimelineRef::Kind::View;
        std::vector<Length> insets;
        for (const auto& a : args) {
          if (auto ax = axisOf(kwOf(a))) t.axis = *ax;
          else if (a) insets.push_back(convertLength(s, *a));
        }
        if (insets.size() > 2) s.markComputedValueInvalid();
        if (!insets.empty()) t.insetStart = insets[0], t.insetEnd = insets.size() > 1 ? insets[1] : insets[0];
      } else {
        s.markComputedValueInvalid();
      }
    } else {
      s.markComputedValueInvalid();
    }
    out.push_back(std::move(t));
  }
  if (s.takeComputedValueInvalid() || out.empty()) out = {TimelineRef{}};
  s.style().setAnimationTimeline(std::move(out));
}

namespace {
std::vector<RangeOffset> convertRangeList(StyleResolverState& s, const CSSValue& v) {
  std::vector<RangeOffset> out;
  for (const auto& item : commaItems(v)) {
    RangeOffset r;
    Vec parts = item ? flat(*item) : Vec{};
    if (parts.empty() || parts.size() > 2) { s.markComputedValueInvalid(); break; }
    size_t i = 0;
    Keyword k = kwOf(parts[0]);
    if (k == Keyword::Normal) {
      r.normal = true;
      out.push_back(r);
      continue;
    }
    r.normal = false;
    switch (k) {
      case Keyword::Cover: r.name = RangeOffset::Name::Cover; break;
      case Keyword::Contain: r.name = RangeOffset::Name::Contain; break;
      case Keyword::Entry: r.name = RangeOffset::Name::Entry; break;
      case Keyword::Exit: r.name = RangeOffset::Name::Exit; break;
      case Keyword::EntryCrossing: r.name = RangeOffset::Name::EntryCrossing; break;
      case Keyword::ExitCrossing: r.name = RangeOffset::Name::ExitCrossing; break;
      default: r.name = RangeOffset::Name::None;
    }
    if (r.name != RangeOffset::Name::None) i = 1;
    if (i < parts.size() && parts[i]) r.offset = convertLength(s, *parts[i]);
    else r.offset = Length::autoLength();   // a bare range name: the default offset (0% start / 100% end)
    out.push_back(r);
  }
  return out;
}
}  // namespace

void applyValueAnimationRangeStart(StyleResolverState& s, const css::CSSValue& v) {
  auto l = convertRangeList(s, v);
  for (auto& r : l)
    if (!r.normal && r.offset.isAuto()) r.offset = Length::percent(0);
  if (s.takeComputedValueInvalid() || l.empty()) l = {RangeOffset{}};
  s.style().setAnimationRangeStart(std::move(l));
}
void applyValueAnimationRangeEnd(StyleResolverState& s, const css::CSSValue& v) {
  auto l = convertRangeList(s, v);
  for (auto& r : l)
    if (!r.normal && r.offset.isAuto()) r.offset = Length::percent(100);
  if (s.takeComputedValueInvalid() || l.empty()) l = {RangeOffset{}};
  s.style().setAnimationRangeEnd(std::move(l));
}

// --- scroll ---

void applyValueScrollSnapType(StyleResolverState& s, const css::CSSValue& v) {
  ScrollSnapType t;
  for (const auto& i : flat(v)) {
    switch (kwOf(i)) {
      case Keyword::None: t.axis = ScrollSnapType::Axis::None; break;
      case Keyword::X: t.axis = ScrollSnapType::Axis::X; break;
      case Keyword::Y: t.axis = ScrollSnapType::Axis::Y; break;
      case Keyword::Block: t.axis = ScrollSnapType::Axis::Block; break;
      case Keyword::Inline: t.axis = ScrollSnapType::Axis::Inline; break;
      case Keyword::Both: t.axis = ScrollSnapType::Axis::Both; break;
      case Keyword::Mandatory: t.mandatory = true; break;
      case Keyword::Proximity: break;
      default: s.markComputedValueInvalid();
    }
  }
  if (s.takeComputedValueInvalid()) t = ScrollSnapType();
  s.style().setScrollSnapType(t);
}

void applyValueScrollSnapAlign(StyleResolverState& s, const css::CSSValue& v) {
  auto map = [](Keyword k) -> std::optional<ScrollSnapAlign::Value> {
    switch (k) {
      case Keyword::None: return ScrollSnapAlign::Value::None;
      case Keyword::Start: return ScrollSnapAlign::Value::Start;
      case Keyword::End: return ScrollSnapAlign::Value::End;
      case Keyword::Center: return ScrollSnapAlign::Value::Center;
      default: return std::nullopt;
    }
  };
  Vec it = flat(v);
  ScrollSnapAlign a;
  auto b = it.empty() ? std::nullopt : map(kwOf(it[0]));
  auto i = it.size() > 1 ? map(kwOf(it[1])) : b;
  if (!b || !i || it.size() > 2) s.markComputedValueInvalid();
  else a.block = *b, a.inlineAxis = *i;
  if (s.takeComputedValueInvalid()) a = ScrollSnapAlign();
  s.style().setScrollSnapAlign(a);
}

void applyValueScrollbarGutter(StyleResolverState& s, const css::CSSValue& v) {
  ScrollbarGutter g;
  for (const auto& i : flat(v)) {
    switch (kwOf(i)) {
      case Keyword::Stable: g.stable = true; break;
      case Keyword::BothEdges: g.bothEdges = true; break;
      case Keyword::Auto: break;
      default: s.markComputedValueInvalid();
    }
  }
  if (s.takeComputedValueInvalid()) g = ScrollbarGutter();
  s.style().setScrollbarGutter(g);
}

void applyValueScrollMarkerGroup(StyleResolverState& s, const css::CSSValue& v) {
  ScrollMarkerGroup g;
  if (keywordOf(v) != Keyword::None) {
    g.none = false;
    for (const auto& i : flat(v)) {
      switch (kwOf(i)) {
        case Keyword::Before: break;
        case Keyword::After: g.after = true; break;
        case Keyword::Links: break;
        case Keyword::Tabs: g.tabs = true; break;
        default: s.markComputedValueInvalid();
      }
    }
  }
  if (s.takeComputedValueInvalid()) g = ScrollMarkerGroup();
  s.style().setScrollMarkerGroup(g);
}

namespace {
std::vector<AtomicString> timelineNames(StyleResolverState& s, const CSSValue& v) {
  std::vector<AtomicString> out;
  for (const auto& i : commaItems(v)) out.push_back(kwOf(i) == Keyword::None ? AtomicString() : convertCustomIdent(s, *i));
  return out;
}
std::vector<Axis> timelineAxes(StyleResolverState& s, const CSSValue& v) {
  std::vector<Axis> out;
  for (const auto& i : commaItems(v)) {
    auto ax = axisOf(kwOf(i));
    if (!ax) { s.markComputedValueInvalid(); return {}; }
    out.push_back(*ax);
  }
  return out;
}
}  // namespace

void applyValueScrollTimelineName(StyleResolverState& s, const css::CSSValue& v) {
  auto l = timelineNames(s, v);
  if (s.takeComputedValueInvalid()) l.clear();
  s.style().setScrollTimelineName(std::move(l));
}
void applyValueScrollTimelineAxis(StyleResolverState& s, const css::CSSValue& v) {
  auto l = timelineAxes(s, v);
  if (s.takeComputedValueInvalid() || l.empty()) l = {Axis::Block};
  s.style().setScrollTimelineAxis(std::move(l));
}
void applyValueViewTimelineName(StyleResolverState& s, const css::CSSValue& v) {
  auto l = timelineNames(s, v);
  if (s.takeComputedValueInvalid()) l.clear();
  s.style().setViewTimelineName(std::move(l));
}
void applyValueViewTimelineAxis(StyleResolverState& s, const css::CSSValue& v) {
  auto l = timelineAxes(s, v);
  if (s.takeComputedValueInvalid() || l.empty()) l = {Axis::Block};
  s.style().setViewTimelineAxis(std::move(l));
}
void applyValueViewTimelineInset(StyleResolverState& s, const css::CSSValue& v) {
  std::vector<TimelineInset> l;
  for (const auto& i : commaItems(v)) l.push_back(convertInsetPair(s, i));
  if (s.takeComputedValueInvalid() || l.empty()) l = {TimelineInset{}};
  s.style().setViewTimelineInset(std::move(l));
}
void applyValueTimelineScope(StyleResolverState& s, const css::CSSValue& v) {
  TimelineScope t;
  if (keywordOf(v) == Keyword::All) {
    t.kind = TimelineScope::Kind::All;
  } else if (keywordOf(v) != Keyword::None) {
    t.kind = TimelineScope::Kind::Names;
    for (const auto& i : commaItems(v)) t.names.push_back(i ? convertCustomIdent(s, *i) : AtomicString());
  }
  if (s.takeComputedValueInvalid()) t = TimelineScope();
  s.style().setTimelineScope(std::move(t));
}

// --- UI ---

void applyValueTouchAction(StyleResolverState& s, const css::CSSValue& v) {
  uint8_t bits = 0;
  for (const auto& i : flat(v)) {
    switch (kwOf(i)) {
      case Keyword::Auto: bits = kTouchAuto; break;
      case Keyword::None: bits = kTouchNone; break;
      case Keyword::Manipulation: bits = kTouchManipulation; break;
      case Keyword::PanX: bits |= kTouchPanX; break;
      case Keyword::PanY: bits |= kTouchPanY; break;
      case Keyword::PanLeft: bits |= kTouchPanLeft; break;
      case Keyword::PanRight: bits |= kTouchPanRight; break;
      case Keyword::PanUp: bits |= kTouchPanUp; break;
      case Keyword::PanDown: bits |= kTouchPanDown; break;
      case Keyword::PinchZoom: bits |= kTouchPinchZoom; break;
      default: s.markComputedValueInvalid();
    }
  }
  if (s.takeComputedValueInvalid()) bits = kTouchAuto;
  s.style().setTouchAction(bits);
}

// cursor: [<url> [<x> <y>]?,]* <keyword> (Basic UI 4 §6.1); image URLs absolute, hotspots integers.
void applyValueCursor(StyleResolverState& s, const css::CSSValue& v) {
  CursorList c;
  Vec items = commaItems(v);
  for (size_t i = 0; i < items.size(); ++i) {
    const Ref& item = items[i];
    if (!item) { s.markComputedValueInvalid(); break; }
    if (i + 1 == items.size() && item->kind() == Kind::Keyword) {
      c.keyword = kwOf(item);
      break;
    }
    if (i + 1 == items.size() && item->is<css::CSSCustomIdentValue>()) {   // -webkit-grab and friends
      const String name = item->to<css::CSSCustomIdentValue>().value().string();
      c.keyword = name == String("-webkit-grab") ? Keyword::Grab : name == String("-webkit-grabbing") ? Keyword::Grabbing
                  : name == String("-webkit-zoom-in") ? Keyword::ZoomIn : Keyword::ZoomOut;
      break;
    }
    CursorImage img;
    Vec parts = flat(*item);
    img.image = computeImage(s, *parts[0]);
    if (parts.size() == 3) {
      img.hotspot = {static_cast<float>(std::trunc(numberFrom(s, *parts[1]))), static_cast<float>(std::trunc(numberFrom(s, *parts[2])))};
    }
    c.images.push_back(std::move(img));
  }
  if (s.takeComputedValueInvalid()) c = s.parentStyle() ? s.parentStyle()->cursor() : CursorList();
  s.style().setCursor(std::move(c));
}
void applyInitialCursor(StyleResolverState& s) { s.style().setCursor(CursorList()); }
void applyInheritCursor(StyleResolverState& s) { s.style().setCursor(s.parentStyle() ? s.parentStyle()->cursor() : CursorList()); }

namespace {
AutoColor convertAutoColor(StyleResolverState& s, const CSSValue& v) {
  AutoColor c;
  if (keywordOf(v) != Keyword::Auto) c.isAuto = false, c.color = convertColor(s, v);
  return c;
}
}  // namespace

void applyValueCaretColor(StyleResolverState& s, const css::CSSValue& v) {
  AutoColor c = convertAutoColor(s, v);
  if (s.takeComputedValueInvalid()) c = s.parentStyle() ? s.parentStyle()->caretColor() : AutoColor();
  s.style().setCaretColor(std::move(c));
}
void applyValueAccentColor(StyleResolverState& s, const css::CSSValue& v) {
  AutoColor c = convertAutoColor(s, v);
  if (s.takeComputedValueInvalid()) c = s.parentStyle() ? s.parentStyle()->accentColor() : AutoColor();
  s.style().setAccentColor(std::move(c));
}
void applyValueScrollbarColor(StyleResolverState& s, const css::CSSValue& v) {
  ScrollbarColor c;
  if (keywordOf(v) != Keyword::Auto) {
    Vec it = flat(v);
    if (it.size() != 2) s.markComputedValueInvalid();
    else c.isAuto = false, c.thumb = convertColor(s, *it[0]), c.track = convertColor(s, *it[1]);
  }
  if (s.takeComputedValueInvalid()) c = s.parentStyle() ? s.parentStyle()->scrollbarColor() : ScrollbarColor();
  s.style().setScrollbarColor(std::move(c));
}

// color-scheme: normal | [light | dark | <custom-ident>]+ && only? (Color Adjust 1 §2).
void applyValueColorScheme(StyleResolverState& s, const css::CSSValue& v) {
  ColorSchemeList c;
  if (keywordOf(v) != Keyword::Normal) {
    for (const auto& i : flat(v)) {
      if (kwOf(i) == Keyword::Only || (i && i->is<css::CSSCustomIdentValue>() && i->to<css::CSSCustomIdentValue>().value() == AtomicString("only"))) c.only = true;
      else if (i && i->is<css::CSSCustomIdentValue>()) c.schemes.push_back(i->to<css::CSSCustomIdentValue>().value());
      else if (kwOf(i) != Keyword::Invalid) c.schemes.push_back(AtomicString::fromUtf8(css::keywordName(kwOf(i))));
      else s.markComputedValueInvalid();
    }
  }
  if (s.takeComputedValueInvalid()) c = s.parentStyle() ? s.parentStyle()->colorScheme() : ColorSchemeList();
  s.style().setColorScheme(std::move(c));
}

// dynamic-range-limit: standard | no-limit | constrained | dynamic-range-limit-mix(<limit> <pct>, ...) (Color HDR 1):
// the mix's percentages are normalized to sum to 1.
void applyValueDynamicRangeLimit(StyleResolverState& s, const css::CSSValue& v) {
  float amount[3] = {0, 0, 0};   // standard, constrained, no-limit
  auto add = [&](Keyword k, float a) {
    switch (k) {
      case Keyword::Standard: amount[0] += a; break;
      case Keyword::Constrained: amount[1] += a; break;
      case Keyword::NoLimit: amount[2] += a; break;
      default: s.markComputedValueInvalid();
    }
  };
  if (v.is<css::CSSFunctionValue>()) {
    for (const auto& arg : v.to<css::CSSFunctionValue>().items()) {
      Vec lp = arg ? flat(*arg) : Vec{};
      if (lp.size() != 2) { s.markComputedValueInvalid(); break; }
      float pct = numberFrom(s, *lp[1]);
      if (pct < 0) { s.markComputedValueInvalid(); break; }
      add(kwOf(lp[0]), pct);
    }
    float total = amount[0] + amount[1] + amount[2];
    if (total <= 0) s.markComputedValueInvalid();
    else for (float& a : amount) a /= total;
  } else {
    add(keywordOf(v), 1);
  }
  DynamicRangeLimit d{amount[0], amount[1], amount[2]};
  if (s.takeComputedValueInvalid()) d = s.parentStyle() ? s.parentStyle()->dynamicRangeLimit() : DynamicRangeLimit();
  s.style().setDynamicRangeLimit(d);
}

}  // namespace web::style::builder
