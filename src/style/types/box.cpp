// Helpers of the box value types (style/types/box.h).
#include "style/types/box.h"

#include <algorithm>
#include <cmath>

#include "css/values/calc.h"
#include "style/computed_style.h"

namespace web::style {

double clampLengthPx(double px) {
  if (std::isnan(px)) return 0;
  return px > kMaxLengthPx ? kMaxLengthPx : px < -kMaxLengthPx ? -kMaxLengthPx : px;
}

std::optional<int64_t> integerValueOf(const css::CSSValue& v) {
  auto round = [](double d) -> std::optional<int64_t> {
    if (std::isnan(d)) return 0;
    return static_cast<int64_t>(std::llround(std::clamp(d, -2147483648.0, 2147483647.0)));
  };
  switch (v.kind()) {
    case css::CSSValue::Kind::Numeric: {
      const auto& n = v.to<css::CSSNumericValue>();
      if (n.unit() == css::Unit::Number || n.unit() == css::Unit::Integer) return round(n.value());
      return std::nullopt;
    }
    case css::CSSValue::Kind::Calc: {
      const auto& calc = v.to<css::CSSCalcValue>();
      if (auto d = css::evaluateContextFree(calc.root())) return round(std::clamp(*d, calc.range().min, calc.range().max));
      return std::nullopt;
    }
    case css::CSSValue::Kind::Other:
      if (const auto* i = dynamic_cast<const CSSIntegerValue*>(&v)) return i->value();
      return std::nullopt;
    default:
      return std::nullopt;
  }
}

namespace {

void visitItems(const css::CSSValue* v, const auto& fn) {
  if (!v) return;
  if (v->kind() == css::CSSValue::Kind::List) {
    for (const auto& item : v->to<css::CSSValueList>().items()) visitItems(item.get(), fn);
    return;
  }
  fn(*v);
}

}  // namespace

// CSS Containment 2 §3.4-§3.5: `strict` = size layout paint style, `content` = layout paint style.
ContainFlags containFlagsFromValue(const css::CSSValue* value) {
  ContainFlags f;
  visitItems(value, [&](const css::CSSValue& v) {
    if (v.kind() != css::CSSValue::Kind::Keyword) return;
    switch (v.to<css::CSSKeywordValue>().keyword()) {
      case css::Keyword::Strict: f.size = f.layout = f.style = f.paint = true; break;
      case css::Keyword::Content: f.layout = f.style = f.paint = true; break;
      case css::Keyword::Size: f.size = true; break;
      case css::Keyword::InlineSize: f.inlineSize = true; break;
      case css::Keyword::Layout: f.layout = true; break;
      case css::Keyword::Style: f.style = true; break;
      case css::Keyword::Paint: f.paint = true; break;
      default: break;
    }
  });
  return f;
}

// CSS Containment 2 §4.1: content-visibility: auto applies layout, style and paint containment (and size containment
// while skipped); hidden applies size as well.
ContainFlags containFlags(const ComputedStyle& style) {
  ContainFlags f = containFlagsFromValue(style.genericValue(css::PropertyId::Contain));
  switch (style.contentVisibility()) {
    case EContentVisibility::Auto: f.layout = f.style = f.paint = true; break;
    case EContentVisibility::Hidden: f.size = f.layout = f.style = f.paint = true; break;
    case EContentVisibility::Visible: break;
  }
  return f;
}

namespace {

// One term of a <ratio>: a number, or a math function that needs no context.
std::optional<double> ratioTerm(const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::Numeric) return v.to<css::CSSNumericValue>().value();
  if (v.kind() == css::CSSValue::Kind::Calc) return css::evaluateContextFree(v.to<css::CSSCalcValue>().root());
  return std::nullopt;
}

void collectRatio(const css::CSSValue& v, AspectRatio& r) {
  if (v.isKeyword(css::Keyword::Auto)) {
    r.hasAuto = true;
  } else if (v.kind() == css::CSSValue::Kind::Ratio) {
    const auto& ratio = v.to<css::CSSRatioValue>();
    r.width = ratio.numerator();
    r.height = ratio.denominator();
    r.hasRatio = true;
  } else if (v.kind() == css::CSSValue::Kind::List) {
    const auto& list = v.to<css::CSSValueList>();
    if (list.separator() == css::CSSValueList::Separator::Slash && list.size() == 2 && list.items()[0] && list.items()[1]) {
      auto w = ratioTerm(*list.items()[0]);
      auto h = ratioTerm(*list.items()[1]);
      if (w && h) { r.width = *w; r.height = *h; r.hasRatio = true; }
    } else {
      for (const auto& item : list.items()) if (item) collectRatio(*item, r);
    }
  } else if (auto n = ratioTerm(v)) {
    r.width = *n;
    r.height = 1;
    r.hasRatio = true;
  }
}

}  // namespace

// CSS Sizing 4 §4.1: a degenerate ratio (a zero or infinite term) is "no preferred ratio".
AspectRatio aspectRatioOf(const ComputedStyle& style) {
  AspectRatio r;
  if (const css::CSSValue* v = style.genericValue(css::PropertyId::AspectRatio)) collectRatio(*v, r);
  else r.hasAuto = true;  // the initial value
  r.hasRatio = r.hasRatio && std::isfinite(r.width) && std::isfinite(r.height) && r.width > 0 && r.height > 0;
  return r;
}

bool isListItemDisplay(const ComputedStyle& style) {
  return style.display() == EDisplay::ListItem || style.displayForm() == EDisplayForm::InlineListItem ||
         style.displayForm() == EDisplayForm::FlowRootListItem ||
         style.displayForm() == EDisplayForm::InlineFlowRootListItem;
}

}  // namespace web::style
