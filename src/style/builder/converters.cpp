// StyleBuilderConverter functions (CSS Values 4 §4-§10, CSS Color 4 §4 and §15, docs/design/style.md §5). Created by
// w0-style; owned by style-cascade.
#include "style/builder/converters.h"

#include <cmath>

#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "css/values/image_value.h"
#include "style/computed/computed_value.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"

namespace web::style::builder {

namespace {

bool calcHasPercent(const css::CalcNode& n) {
  if (n.op() == css::CalcOp::Leaf) return n.unit() == css::Unit::Percentage;
  for (const auto& c : n.children()) {
    if (c && calcHasPercent(*c)) return true;
  }
  return false;
}

// Anchor functions and calc-size() need layout; they stay in the computed expression.
bool calcNeedsLayout(const css::CalcNode& n) {
  if (n.op() == css::CalcOp::Anchor || n.op() == css::CalcOp::AnchorSize || n.op() == css::CalcOp::CalcSize ||
      n.op() == css::CalcOp::SizeKeyword) {
    return true;
  }
  for (const auto& c : n.children()) {
    if (c && calcNeedsLayout(*c)) return true;
  }
  return false;
}

// CSS Values 4 §10.12 (computed value of a math function): relative lengths become px leaves, other absolute units
// their canonical unit, sibling-index()/sibling-count() their values.
RefPtr<const css::CalcNode> absolutize(const css::CalcNode& n, const CSSToLengthConversionData& conv) {
  if (n.op() == css::CalcOp::Leaf) {
    const css::UnitCategory cat = css::categoryOf(n.unit());
    if (cat == css::UnitCategory::Length && n.unit() != css::Unit::Px) {
      return css::CalcNode::leaf(conv.lengthToPx(n.value(), n.unit()), css::Unit::Px);
    }
    return RefPtr<const css::CalcNode>(&n);
  }
  if (n.op() == css::CalcOp::SiblingIndex) return css::CalcNode::leaf(conv.siblingIndex(), css::Unit::Number);
  if (n.op() == css::CalcOp::SiblingCount) return css::CalcNode::leaf(conv.siblingCount(), css::Unit::Number);
  std::vector<RefPtr<const css::CalcNode>> children;
  children.reserve(n.children().size());
  for (const auto& c : n.children()) children.push_back(c ? absolutize(*c, conv) : nullptr);
  return css::CalcNode::create(n.op(), std::move(children), n.rounding(), n.extra());
}

bool mentionsCurrentColor(const css::CSSValue& v, int depth = 0) {
  if (depth > 32) return false;
  if (v.isKeyword(css::Keyword::Currentcolor)) return true;
  if (v.kind() != css::CSSValue::Kind::Color) return false;
  const css::CSSColor& c = v.to<css::CSSColorValue>().color();
  if (c.form == css::CSSColor::Form::CurrentColor) return true;
  for (const auto& op : c.operands) {
    if (op && mentionsCurrentColor(*op, depth + 1)) return true;
  }
  return false;
}

// CSS Color Adjust 1 §2: the used color scheme of the element (light-dark() and system colors): dark when
// color-scheme allows dark and the environment prefers it, or allows only dark.
bool usedDarkScheme(StyleResolverState& s) {
  RefPtr<const css::CSSValue> scheme = computedValueForProperty(css::PropertyId::ColorScheme, s.style().style(), {});
  if (!scheme) return false;
  bool light = false, dark = false;
  auto visit = [&](const css::CSSValue& v) {
    if (v.isKeyword(css::Keyword::Light)) light = true;
    if (v.isKeyword(css::Keyword::Dark)) dark = true;
  };
  if (scheme->kind() == css::CSSValue::Kind::List) {
    for (const auto& item : scheme->to<css::CSSValueList>().items()) {
      if (item) visit(*item);
    }
  } else {
    visit(*scheme);
  }
  if (!dark) return false;
  if (!light) return true;
  return s.engine().mediaEnvironment().colorScheme == css::MediaEnvironment::ColorScheme::Dark;
}

css::Unit canonicalUnit(css::UnitCategory cat) {
  switch (cat) {
    case css::UnitCategory::Length: return css::Unit::Px;
    case css::UnitCategory::Angle: return css::Unit::Deg;
    case css::UnitCategory::Time: return css::Unit::S;
    case css::UnitCategory::Frequency: return css::Unit::Hz;
    case css::UnitCategory::Resolution: return css::Unit::Dppx;
    case css::UnitCategory::Percent: return css::Unit::Percentage;
    case css::UnitCategory::Flex: return css::Unit::Fr;
    default: return css::Unit::Number;
  }
}

std::optional<css::UnitCategory> calcCategory(const css::CSSCalcValue& calc) {
  const css::CalcType t = calc.type();
  for (css::UnitCategory c : {css::UnitCategory::Number, css::UnitCategory::Length, css::UnitCategory::Angle,
                              css::UnitCategory::Time, css::UnitCategory::Frequency, css::UnitCategory::Resolution,
                              css::UnitCategory::Flex, css::UnitCategory::Percent}) {
    if (t.matches(c, false)) return c;
  }
  return std::nullopt;
}

}  // namespace

css::Keyword keywordOf(const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::Keyword) return v.to<css::CSSKeywordValue>().keyword();
  if (v.kind() == css::CSSValue::Kind::List) {
    const auto& items = v.to<css::CSSValueList>().items();
    if (items.size() == 1 && items[0]) return keywordOf(*items[0]);
  }
  return css::Keyword::Invalid;
}

std::optional<double> evaluateCalc(StyleResolverState& s, const css::CSSCalcValue& calc) {
  if (calcHasPercent(calc.root()) || calcNeedsLayout(calc.root())) return std::nullopt;
  double v = css::evaluateCalc(calc.root(), s.lengthConversion());
  if (std::isnan(v)) v = 0;  // CSS Values 4 §10.9: NaN in a top-level calculation censors to 0
  v = std::clamp(v, calc.range().min, calc.range().max);
  if (calc.range().integer) v = std::round(v);  // §10.9: <integer> contexts round to the nearest integer
  return v;
}

std::optional<double> lengthToPx(StyleResolverState& s, const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::Numeric) {
    const auto& n = v.to<css::CSSNumericValue>();
    if (css::categoryOf(n.unit()) == css::UnitCategory::Length) return s.lengthConversion().lengthToPx(n.value(), n.unit());
    // Unitless zero (CSS Values 4 §6) and quirks-mode unitless lengths (Quirks §3.3) arrive as numbers.
    if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return n.value() * s.lengthConversion().zoom();
    return std::nullopt;
  }
  if (v.kind() == css::CSSValue::Kind::Calc) {
    const auto& calc = v.to<css::CSSCalcValue>();
    if (!calc.type().matches(css::UnitCategory::Length, false) && !calc.type().isNumber()) return std::nullopt;
    return evaluateCalc(s, calc);
  }
  return std::nullopt;
}

// CSS Values 4 §5-§6 and Sizing 3 §3.1: lengths compute to absolute px, percentages stay, math functions with
// percentages keep a px + % expression.
Length convertLength(StyleResolverState& s, const css::CSSValue& v) {
  if (auto px = lengthToPx(s, v)) {
    Length l = Length::fixed(static_cast<float>(*px));
    if (v.kind() == css::CSSValue::Kind::Numeric && v.to<css::CSSNumericValue>().unit() == css::Unit::QuirkyEm) {
      l.setQuirky(true);
    }
    return l;
  }
  if (v.kind() == css::CSSValue::Kind::Numeric && v.to<css::CSSNumericValue>().unit() == css::Unit::Percentage) {
    return Length::percent(static_cast<float>(v.to<css::CSSNumericValue>().value()));
  }
  if (v.kind() == css::CSSValue::Kind::Calc) {
    const auto& calc = v.to<css::CSSCalcValue>();
    RefPtr<const css::CalcNode> abs = css::simplify(*absolutize(calc.root(), s.lengthConversion()));
    if (abs && abs->op() == css::CalcOp::Leaf && abs->unit() == css::Unit::Percentage) {
      return Length::percent(static_cast<float>(std::clamp(abs->value(), calc.range().min, calc.range().max)));
    }
    return Length::calculated(CalculationValue::create(abs ? abs : absolutize(calc.root(), s.lengthConversion()),
                                                       calc.range()));
  }
  switch (keywordOf(v)) {
    case css::Keyword::Auto: return Length::autoLength();
    case css::Keyword::MinContent: return Length::keyword(Length::Type::MinContent);
    case css::Keyword::MaxContent: return Length::keyword(Length::Type::MaxContent);
    case css::Keyword::FitContent: return Length::keyword(Length::Type::FitContent);
    case css::Keyword::Stretch: case css::Keyword::WebkitFillAvailable: return Length::keyword(Length::Type::Stretch);
    case css::Keyword::Content: return Length::keyword(Length::Type::Content);
    case css::Keyword::None: return Length::keyword(Length::Type::None);
    case css::Keyword::Normal: return Length::keyword(Length::Type::Normal);
    default: break;
  }
  s.markComputedValueInvalid();
  return Length::autoLength();
}

Length convertLengthOrAuto(StyleResolverState& s, const css::CSSValue& v) { return convertLength(s, v); }
Length convertLengthSizing(StyleResolverState& s, const css::CSSValue& v) { return convertLength(s, v); }
Length convertLengthMaxSizing(StyleResolverState& s, const css::CSSValue& v) { return convertLength(s, v); }

LengthSize convertLengthSize(StyleResolverState& s, const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::Pair) {
    const auto& p = v.to<css::CSSPairValue>();
    return {convertLength(s, p.first()), convertLength(s, p.second())};
  }
  Length l = convertLength(s, v);
  return {l, l};
}

// CSS Backgrounds 3 §3.2 <line-width>; Blink StyleBuilderConverter::ConvertBorderWidth snapping.
float convertBorderWidth(StyleResolverState& s, const css::CSSValue& v) {
  double px;
  switch (keywordOf(v)) {
    case css::Keyword::Thin: px = 1; break;
    case css::Keyword::Medium: px = 3; break;
    case css::Keyword::Thick: px = 5; break;
    default: {
      auto len = lengthToPx(s, v);
      if (!len) {
        s.markComputedValueInvalid();
        return 0;
      }
      px = *len;
    }
  }
  const double zoom = s.lengthConversion().zoom();
  if (keywordOf(v) != css::Keyword::Invalid) px *= zoom;
  const double dsf = std::max(1e-3, s.engine().mediaEnvironment().devicePixelRatio);
  if (px > 0 && px * dsf < 1) return static_cast<float>(1 / dsf);
  return static_cast<float>(std::floor(std::max(0.0, px) * dsf) / dsf);
}

// CSS Color 4 §4.4 / §14 / §15: computed colors are absolute (in the space the color computes to), except
// currentcolor (kept so it inherits as a keyword) and mixes or relative colors that reference it (kept unresolved
// until used-value time, as Chrome).
StyleColor convertColor(StyleResolverState& s, const css::CSSValue& v, bool forVisited) {
  (void)forVisited;  // :visited never matches
  switch (keywordOf(v)) {
    case css::Keyword::Currentcolor: return StyleColor::currentColor();
    case css::Keyword::Transparent: return StyleColor::absolute(gfx::Color::transparent());
    default: break;
  }
  if (v.kind() != css::CSSValue::Kind::Color) {
    s.markComputedValueInvalid();
    return StyleColor::currentColor();
  }
  const css::CSSColor& c = v.to<css::CSSColorValue>().color();
  if (c.form == css::CSSColor::Form::CurrentColor) return StyleColor::currentColor();
  if (c.form != css::CSSColor::Form::Absolute && mentionsCurrentColor(v)) {
    return StyleColor::unresolvedMix(UnresolvedColor::create(RefPtr<const css::CSSValue>(&v)));
  }
  css::ColorResolveContext ctx;
  ctx.darkColorScheme = usedDarkScheme(s);
  css::CSSColor computed = css::computeColor(c, ctx);
  gfx::Color paint = css::resolveColor(computed, ctx);
  if (computed.space == gfx::CssColorSpace::Srgb && computed.legacySyntax && !computed.noneMask) {
    return StyleColor::absolute(paint);
  }
  return StyleColor::absolute(paint, css::CSSColorValue::create(computed));
}

RefPtr<StyleImage> convertImage(StyleResolverState& s, const css::CSSValue& v) {
  if (keywordOf(v) == css::Keyword::None) return nullptr;
  return s.imageLoader().load(v, s.style().style());
}

float convertNumber(StyleResolverState& s, const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::Numeric) {
    const auto& n = v.to<css::CSSNumericValue>();
    if (n.unit() == css::Unit::Percentage) return static_cast<float>(n.value() / 100);
    if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return static_cast<float>(n.value());
  } else if (v.kind() == css::CSSValue::Kind::Calc) {
    const auto& calc = v.to<css::CSSCalcValue>();
    double r = css::evaluateCalc(calc.root(), s.lengthConversion());
    if (calcHasPercent(calc.root())) r /= 100;
    return static_cast<float>(std::isnan(r) ? 0 : std::clamp(r, calc.range().min, calc.range().max));
  }
  s.markComputedValueInvalid();
  return 0;
}

int convertInteger(StyleResolverState& s, const css::CSSValue& v) {
  return static_cast<int>(std::lround(std::clamp<double>(convertNumber(s, v), -2147483648.0, 2147483647.0)));
}

std::optional<int> convertIntegerOrAuto(StyleResolverState& s, const css::CSSValue& v) {
  if (keywordOf(v) == css::Keyword::Auto) return std::nullopt;
  return convertInteger(s, v);
}

double convertTime(StyleResolverState& s, const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::Numeric &&
      css::categoryOf(v.to<css::CSSNumericValue>().unit()) == css::UnitCategory::Time) {
    return css::toCanonical(v.to<css::CSSNumericValue>().value(), v.to<css::CSSNumericValue>().unit());
  }
  if (v.kind() == css::CSSValue::Kind::Calc && v.to<css::CSSCalcValue>().type().matches(css::UnitCategory::Time, false)) {
    if (auto t = evaluateCalc(s, v.to<css::CSSCalcValue>())) return *t;
  }
  s.markComputedValueInvalid();
  return 0;
}

double convertAngle(StyleResolverState& s, const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::Numeric) {
    const auto& n = v.to<css::CSSNumericValue>();
    if (css::categoryOf(n.unit()) == css::UnitCategory::Angle) return css::toCanonical(n.value(), n.unit());
    if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return n.value();  // unitless zero
  }
  if (v.kind() == css::CSSValue::Kind::Calc && v.to<css::CSSCalcValue>().type().matches(css::UnitCategory::Angle, false)) {
    if (auto a = evaluateCalc(s, v.to<css::CSSCalcValue>())) return *a;
  }
  s.markComputedValueInvalid();
  return 0;
}

AtomicString convertCustomIdent(StyleResolverState& s, const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::CustomIdent) return v.to<css::CSSCustomIdentValue>().value();
  if (v.kind() == css::CSSValue::Kind::Keyword) return AtomicString::fromUtf8(css::keywordName(keywordOf(v)));
  s.markComputedValueInvalid();
  return AtomicString();
}

String convertString(StyleResolverState& s, const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::String) return v.to<css::CSSStringValue>().value();
  s.markComputedValueInvalid();
  return String();
}

StyleValueRef convertValue(StyleResolverState& s, const css::CSSValue& v) {
  return StyleValueRef(computeGenericValue(s, v));
}

bool takesLineWidth(css::PropertyId id) {
  static std::vector<int8_t>* cache = new std::vector<int8_t>(css::kPropertyCount, -1);
  int8_t& slot = (*cache)[static_cast<size_t>(id)];
  if (slot < 0) {
    const char* grammar = css::propertyMeta(id).grammar;
    slot = grammar && std::string_view(grammar).find("line-width") != std::string_view::npos;
  }
  return slot;
}

RefPtr<const css::CSSValue> computeLineWidthKeywords(css::PropertyId id, RefPtr<const css::CSSValue> v, float zoom) {
  if (!v || !takesLineWidth(id)) return v;
  auto map = [&](const css::CSSValue& x) -> RefPtr<const css::CSSValue> {
    switch (keywordOf(x)) {
      case css::Keyword::Thin: return css::CSSNumericValue::create(1 * zoom, css::Unit::Px);
      case css::Keyword::Medium: return css::CSSNumericValue::create(3 * zoom, css::Unit::Px);
      case css::Keyword::Thick: return css::CSSNumericValue::create(5 * zoom, css::Unit::Px);
      default: return nullptr;
    }
  };
  if (auto single = map(*v)) return single;
  if (v->kind() != css::CSSValue::Kind::List) return v;
  const auto& list = v->to<css::CSSValueList>();
  css::CSSValueVector items;
  bool changed = false;
  for (const auto& item : list.items()) {
    RefPtr<const css::CSSValue> m = item ? map(*item) : nullptr;
    changed |= m != nullptr;
    items.push_back(m ? m : item);
  }
  return changed ? css::CSSValueList::create(list.separator(), std::move(items)) : v;
}

RefPtr<const css::CSSValue> computeGenericValue(StyleResolverState& s, const css::CSSValue& v) {
  switch (v.kind()) {
    case css::CSSValue::Kind::Numeric: {
      const auto& n = v.to<css::CSSNumericValue>();
      const css::UnitCategory cat = css::categoryOf(n.unit());
      if (cat == css::UnitCategory::Length) {
        if (n.unit() == css::Unit::Px && s.lengthConversion().zoom() == 1) return RefPtr<const css::CSSValue>(&v);
        return css::CSSNumericValue::create(s.lengthConversion().lengthToPx(n.value(), n.unit()), css::Unit::Px);
      }
      if (cat == css::UnitCategory::Angle || cat == css::UnitCategory::Time || cat == css::UnitCategory::Frequency ||
          cat == css::UnitCategory::Resolution) {
        // CSS Values 4 §7: angles, times, frequencies and resolutions compute to their canonical unit.
        const css::Unit unit = canonicalUnit(cat);
        if (n.unit() == unit) return RefPtr<const css::CSSValue>(&v);
        return css::CSSNumericValue::create(css::toCanonical(n.value(), n.unit()), unit);
      }
      return RefPtr<const css::CSSValue>(&v);
    }
    case css::CSSValue::Kind::Calc: {
      const auto& calc = v.to<css::CSSCalcValue>();
      if (auto category = calcCategory(calc)) {
        if (auto value = evaluateCalc(s, calc)) {
          css::Unit unit = canonicalUnit(*category);
          if (*category == css::UnitCategory::Number && calc.range().integer) unit = css::Unit::Integer;
          return css::CSSNumericValue::create(*value, unit);
        }
      }
      // With percentages (or anchors): the lengths inside are absolutized and the expression simplified.
      RefPtr<const css::CalcNode> abs = absolutize(calc.root(), s.lengthConversion());
      RefPtr<const css::CalcNode> simple = css::simplify(*abs);
      return css::CSSCalcValue::create(simple ? simple : abs, calc.range());
    }
    case css::CSSValue::Kind::Color: {
      if (mentionsCurrentColor(v)) return RefPtr<const css::CSSValue>(&v);  // resolved at used-value time
      css::ColorResolveContext ctx;
      ctx.darkColorScheme = usedDarkScheme(s);
      return css::CSSColorValue::create(css::computeColor(v.to<css::CSSColorValue>().color(), ctx));
    }
    case css::CSSValue::Kind::URL: {
      // CSS Values 4 §4.5: the computed value of a <url> is the absolute URL.
      const auto& u = v.to<css::CSSURLValue>();
      if (u.isFragmentOnly() || !u.resolved().isValid()) return RefPtr<const css::CSSValue>(&v);
      String abs = u.resolved().toString();
      if (abs == u.specified()) return RefPtr<const css::CSSValue>(&v);
      return css::CSSURLValue::create(abs, u.resolved());
    }
    case css::CSSValue::Kind::Image: {
      const auto& img = v.to<css::CSSImageValue>();
      RefPtr<const css::CSSValue> url = computeGenericValue(s, img.url());
      if (url.get() == &img.url() || !url || url->kind() != css::CSSValue::Kind::URL) return RefPtr<const css::CSSValue>(&v);
      return css::CSSImageValue::create(RefPtr<const css::CSSURLValue>(&url->to<css::CSSURLValue>()), img.crossOrigin(),
                                        img.referrerPolicy());
    }
    case css::CSSValue::Kind::List: {
      const auto& list = v.to<css::CSSValueList>();
      css::CSSValueVector items;
      items.reserve(list.size());
      bool changed = false;
      for (const auto& item : list.items()) {
        items.push_back(item ? computeGenericValue(s, *item) : nullptr);
        changed |= items.back().get() != item.get();
      }
      if (!changed) return RefPtr<const css::CSSValue>(&v);
      return css::CSSValueList::create(list.separator(), std::move(items));
    }
    case css::CSSValue::Kind::Function: {
      const auto& fn = v.to<css::CSSFunctionValue>();
      css::CSSValueVector items;
      items.reserve(fn.items().size());
      bool changed = false;
      for (const auto& item : fn.items()) {
        items.push_back(item ? computeGenericValue(s, *item) : nullptr);
        changed |= items.back().get() != item.get();
      }
      if (!changed) return RefPtr<const css::CSSValue>(&v);
      if (fn.name() == css::FunctionName::Unknown) {
        return css::CSSFunctionValue::createNamed(fn.customName(), std::move(items), fn.separator());
      }
      return css::CSSFunctionValue::create(fn.name(), std::move(items), fn.separator());
    }
    case css::CSSValue::Kind::Pair: {
      const auto& p = v.to<css::CSSPairValue>();
      auto a = computeGenericValue(s, p.first());
      auto b = computeGenericValue(s, p.second());
      if (a.get() == &p.first() && b.get() == &p.second()) return RefPtr<const css::CSSValue>(&v);
      return css::CSSPairValue::create(std::move(a), std::move(b));
    }
    default:
      return RefPtr<const css::CSSValue>(&v);
  }
}

}  // namespace web::style::builder
