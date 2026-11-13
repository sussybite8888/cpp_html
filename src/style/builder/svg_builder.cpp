// Custom appliers ("converter": "custom" fields) of the svg property group (docs/design/style.md §2.1): specified
// css::CSSValue -> the typed values of style/types/svg.h (SVG 2 §13 painting, §9 geometry properties, Fill and Stroke 3).
// The values arrive in the normal forms of properties/svg_parsers.cpp and of the generic grammar engine (<paint>,
// marker references). Owned by props-svg.
#include <algorithm>
#include <cmath>

#include "css/values/calc.h"
#include "css/values/color_value.h"
#include "style/builder/converters.h"
#include "style/style_resolver.h"
#include "style/types/svg.h"

namespace web::style::builder {

namespace {

using css::CSSValue;
using css::Keyword;
using Kind = css::CSSValue::Kind;
using Sep = css::CSSValueList::Separator;

// LayoutUnit's range: Chrome clamps a computed length there (calc(infinity * 1px) reads 3.35544e+07px).
constexpr double kMaxLength = 33554431.0;

// The computed URL of a <url> (Chrome keeps same-document references as written and makes the others absolute).
String urlOf(const CSSValue& v) {
  const auto& u = v.to<css::CSSURLValue>();
  if (u.specified().isEmpty() || u.isFragmentOnly()) return u.specified();
  return u.resolved().toString();
}

// <length-percentage> | <number> (a unitless number is a user unit, i.e. px: SVG 2 §8.3 presentation attribute
// syntax, which Chrome applies to these properties in every mode). `nonNegative` clamps a negative length that a
// math function produced (the range check of a literal is the parser's).
Length svgLength(StyleResolverState& s, const CSSValue& v, bool nonNegative) {
  Length l;
  if (v.kind() == Kind::Numeric && v.to<css::CSSNumericValue>().unit() == css::Unit::Number) {
    auto px = css::CSSNumericValue::create(v.to<css::CSSNumericValue>().value(), css::Unit::Px);
    l = convertLength(s, *px);
  } else {
    l = convertLength(s, v);
  }
  if (l.isFixed()) {
    double px = std::isnan(l.value()) ? 0.0 : std::clamp(static_cast<double>(l.value()), nonNegative ? 0.0 : -kMaxLength, kMaxLength);
    return Length::fixed(static_cast<float>(px));
  }
  if (l.isPercent() && nonNegative && l.value() < 0) return Length::percent(0);
  return l;
}

// <'opacity'> (Color 4 §?, Masking 1): a <number> or <percentage> (as a fraction), clamped to [0, 1] at computed-value
// time; a math function that folds to a bare percentage (calc(50% + 25%) is 0.75) needs no percentage base.
float convertAlpha(StyleResolverState& s, const CSSValue& v) {
  double a;
  RefPtr<const css::CalcNode> simple;
  if (v.kind() == Kind::Calc && (simple = css::simplify(v.to<css::CSSCalcValue>().root())) &&
      simple->op() == css::CalcOp::Leaf && simple->unit() == css::Unit::Percentage)
    a = simple->value() / 100;
  else
    a = convertNumber(s, v);
  return static_cast<float>(std::clamp(std::isnan(a) ? 1.0 : a, 0.0, 1.0));
}

SVGPaint convertPaint(StyleResolverState& s, const CSSValue& v) {
  switch (keywordOf(v)) {
    case Keyword::None: return SVGPaint::none();
    case Keyword::ContextFill: return SVGPaint::contextFill();
    case Keyword::ContextStroke: return SVGPaint::contextStroke();
    default: break;
  }
  if (v.kind() == Kind::URL) return SVGPaint::uri(urlOf(v));
  if (v.kind() == Kind::List && v.to<css::CSSValueList>().size() == 2 && v.to<css::CSSValueList>().items()[0] &&
      v.to<css::CSSValueList>().items()[0]->kind() == Kind::URL) {
    const auto& items = v.to<css::CSSValueList>().items();
    String url = urlOf(*items[0]);
    if (keywordOf(*items[1]) == Keyword::None) return SVGPaint::uriWithNone(url);
    return SVGPaint::uriWithColor(url, convertColor(s, *items[1]));
  }
  return SVGPaint::color(convertColor(s, v));
}

std::optional<String> convertMarker(const CSSValue& v, bool& ok) {
  ok = true;
  if (keywordOf(v) == Keyword::None) return std::nullopt;
  if (v.kind() == Kind::URL) return urlOf(v);
  ok = false;
  return std::nullopt;
}

}  // namespace

void applyValueFill(StyleResolverState& s, const CSSValue& v) {
  SVGPaint p = convertPaint(s, v);
  if (s.takeComputedValueInvalid()) p = SVGPaint::black();
  s.style().setFill(std::move(p));
}
void applyValueStroke(StyleResolverState& s, const CSSValue& v) {
  SVGPaint p = convertPaint(s, v);
  if (s.takeComputedValueInvalid()) p = SVGPaint::none();
  s.style().setStroke(std::move(p));
}

#define SVG_ALPHA_APPLIER(Name, setter)                                \
  void applyValue##Name(StyleResolverState& s, const CSSValue& v) {   \
    float a = convertAlpha(s, v);                                      \
    s.style().setter(s.takeComputedValueInvalid() ? 1.0f : a);         \
  }
SVG_ALPHA_APPLIER(FillOpacity, setFillOpacity)
SVG_ALPHA_APPLIER(StrokeOpacity, setStrokeOpacity)
SVG_ALPHA_APPLIER(StopOpacity, setStopOpacity)
SVG_ALPHA_APPLIER(FloodOpacity, setFloodOpacity)
#undef SVG_ALPHA_APPLIER

#define SVG_LENGTH_APPLIER(Name, setter, nonNegative, initial)        \
  void applyValue##Name(StyleResolverState& s, const CSSValue& v) {   \
    Length l = svgLength(s, v, nonNegative);                           \
    if (s.takeComputedValueInvalid()) l = initial;                     \
    s.style().setter(l);                                               \
  }
SVG_LENGTH_APPLIER(StrokeWidth, setStrokeWidth, true, Length::fixed(1))
SVG_LENGTH_APPLIER(StrokeDashoffset, setStrokeDashoffset, false, Length::fixed(0))
SVG_LENGTH_APPLIER(Cx, setCx, false, Length::fixed(0))
SVG_LENGTH_APPLIER(Cy, setCy, false, Length::fixed(0))
SVG_LENGTH_APPLIER(X, setX, false, Length::fixed(0))
SVG_LENGTH_APPLIER(Y, setY, false, Length::fixed(0))
SVG_LENGTH_APPLIER(R, setR, true, Length::fixed(0))
#undef SVG_LENGTH_APPLIER

// rx / ry: auto | <length-percentage> | <number> (SVG 2 §10.2, §10.3).
void applyValueRx(StyleResolverState& s, const CSSValue& v) {
  s.style().setRx(keywordOf(v) == Keyword::Auto ? Length::autoLength() : svgLength(s, v, true));
}
void applyValueRy(StyleResolverState& s, const CSSValue& v) {
  s.style().setRy(keywordOf(v) == Keyword::Auto ? Length::autoLength() : svgLength(s, v, true));
}

// stroke-dasharray: none | <dasharray> (SVG 2 §13.4); a negative length from a math function computes to 0.
void applyValueStrokeDasharray(StyleResolverState& s, const CSSValue& v) {
  StrokeDashArray out;
  if (keywordOf(v) != Keyword::None) {
    if (v.kind() == Kind::List && v.to<css::CSSValueList>().separator() == Sep::Comma) {
      for (const auto& item : v.to<css::CSSValueList>().items()) out.push_back(svgLength(s, *item, true));
    } else {
      out.push_back(svgLength(s, v, true));
    }
  }
  s.style().setStrokeDasharray(std::move(out));
}

void applyValueMarkerStart(StyleResolverState& s, const CSSValue& v) {
  bool ok;
  auto m = convertMarker(v, ok);
  s.style().setMarkerStart(ok ? std::move(m) : std::nullopt);
}
void applyValueMarkerMid(StyleResolverState& s, const CSSValue& v) {
  bool ok;
  auto m = convertMarker(v, ok);
  s.style().setMarkerMid(ok ? std::move(m) : std::nullopt);
}
void applyValueMarkerEnd(StyleResolverState& s, const CSSValue& v) {
  bool ok;
  auto m = convertMarker(v, ok);
  s.style().setMarkerEnd(ok ? std::move(m) : std::nullopt);
}

// paint-order: normal | [fill || stroke || markers]; the parser hands over `normal`, one keyword or a space list.
void applyValuePaintOrder(StyleResolverState& s, const CSSValue& v) {
  if (keywordOf(v) == Keyword::Normal) return s.style().setPaintOrder(PaintOrder());
  std::vector<PaintLayer> listed;
  auto add = [&](const CSSValue& k) {
    switch (keywordOf(k)) {
      case Keyword::Fill: listed.push_back(PaintLayer::Fill); break;
      case Keyword::Stroke: listed.push_back(PaintLayer::Stroke); break;
      case Keyword::Markers: listed.push_back(PaintLayer::Markers); break;
      default: break;
    }
  };
  if (v.kind() == Kind::List) {
    for (const auto& i : v.to<css::CSSValueList>().items()) if (i) add(*i);
  } else {
    add(v);
  }
  s.style().setPaintOrder(listed.empty() ? PaintOrder() : PaintOrder::fromListed(listed));
}

// d: none | path("<data>") (the parser normalized the data; relative commands become absolute at computed time).
void applyValueD(StyleResolverState& s, const CSSValue& v) {
  if (v.kind() == Kind::Function) {
    const auto& items = v.to<css::CSSFunctionValue>().items();
    if (!items.empty() && items.back() && items.back()->kind() == Kind::String)
      return s.style().setD(SVGPathData::fromNormalizedText(items.back()->to<css::CSSStringValue>().value()));
  }
  s.style().setD(SVGPathData());
}

}  // namespace web::style::builder
