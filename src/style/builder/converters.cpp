// StyleBuilderConverter functions (CSS Values 4 §4-§10, CSS Color 4 §4, docs/design/style.md §5). Created by w0-style;
// later owned by style-cascade.
#include "style/builder/converters.h"

#include <cmath>

#include "css/values/calc.h"
#include "css/values/color_value.h"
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

// CSS Values 4 §10.12 (computed value of a math function): relative lengths become px leaves.
RefPtr<const css::CalcNode> absolutize(const css::CalcNode& n, const CSSToLengthConversionData& conv) {
  if (n.op() == css::CalcOp::Leaf) {
    if (css::categoryOf(n.unit()) == css::UnitCategory::Length && n.unit() != css::Unit::Px) {
      return css::CalcNode::leaf(conv.lengthToPx(n.value(), n.unit()), css::Unit::Px);
    }
    return RefPtr<const css::CalcNode>(&n);
  }
  std::vector<RefPtr<const css::CalcNode>> children;
  children.reserve(n.children().size());
  for (const auto& c : n.children()) children.push_back(c ? absolutize(*c, conv) : nullptr);
  return css::CalcNode::create(n.op(), std::move(children), n.rounding(), n.extra());
}

bool mentionsCurrentColor(const css::CSSValue& v) {
  if (v.isKeyword(css::Keyword::Currentcolor)) return true;
  if (v.kind() != css::CSSValue::Kind::Color) return false;
  const css::CSSColor& c = v.to<css::CSSColorValue>().color();
  if (c.form == css::CSSColor::Form::CurrentColor) return true;
  for (const auto& op : c.operands) {
    if (op && mentionsCurrentColor(*op)) return true;
  }
  return false;
}

bool darkScheme(StyleResolverState& s) {
  return s.engine().mediaEnvironment().colorScheme == css::MediaEnvironment::ColorScheme::Dark;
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
    if (calcHasPercent(calc.root())) return std::nullopt;
    double px = css::evaluateCalc(calc.root(), s.lengthConversion());
    if (std::isnan(px)) px = 0;  // §10.9: NaN censors to 0
    return std::clamp(px, calc.range().min, calc.range().max);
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
    return Length::calculated(CalculationValue::create(absolutize(calc.root(), s.lengthConversion()), calc.range()));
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
  const double dsf = std::max(1e-3, s.engine().mediaEnvironment().devicePixelRatio);
  if (px > 0 && px * dsf < 1) return static_cast<float>(1 / dsf);
  return static_cast<float>(std::floor(std::max(0.0, px) * dsf) / dsf);
}

// CSS Color 4 §4.4 / §14: computed colors are absolute, except currentcolor (kept so it inherits as a keyword) and
// mixes or relative colors that reference it (kept unresolved until used-value time, as Chrome).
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
  ctx.darkColorScheme = darkScheme(s);
  return StyleColor::absolute(css::resolveColor(c, ctx));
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
  if (v.kind() == css::CSSValue::Kind::Numeric && css::categoryOf(v.to<css::CSSNumericValue>().unit()) == css::UnitCategory::Time) {
    return css::toCanonical(v.to<css::CSSNumericValue>().value(), v.to<css::CSSNumericValue>().unit());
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

RefPtr<const css::CSSValue> computeGenericValue(StyleResolverState& s, const css::CSSValue& v) {
  switch (v.kind()) {
    case css::CSSValue::Kind::Numeric: {
      const auto& n = v.to<css::CSSNumericValue>();
      if (css::categoryOf(n.unit()) == css::UnitCategory::Length && n.unit() != css::Unit::Px) {
        return css::CSSNumericValue::create(s.lengthConversion().lengthToPx(n.value(), n.unit()), css::Unit::Px);
      }
      if (css::isAbsolute(n.unit()) && css::categoryOf(n.unit()) != css::UnitCategory::Length &&
          css::categoryOf(n.unit()) != css::UnitCategory::Number) {
        // Angles, times, frequencies and resolutions compute to their canonical unit (Values 4 §7).
        double canonical = css::toCanonical(n.value(), n.unit());
        css::Unit unit = css::categoryOf(n.unit()) == css::UnitCategory::Angle ? css::Unit::Deg
                         : css::categoryOf(n.unit()) == css::UnitCategory::Time ? css::Unit::S
                         : css::categoryOf(n.unit()) == css::UnitCategory::Frequency ? css::Unit::Hz
                                                                                      : css::Unit::Dppx;
        return css::CSSNumericValue::create(canonical, unit);
      }
      return RefPtr<const css::CSSValue>(&v);
    }
    case css::CSSValue::Kind::Calc:
      if (auto px = lengthToPx(s, v)) return css::CSSNumericValue::create(*px, css::Unit::Px);
      return RefPtr<const css::CSSValue>(&v);
    case css::CSSValue::Kind::Color: {
      StyleColor c = convertColor(s, v);
      if (s.takeComputedValueInvalid() || !c.isAbsolute()) return RefPtr<const css::CSSValue>(&v);
      return css::CSSColorValue::create(css::CSSColor::fromSrgb(c.absoluteColor()));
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
