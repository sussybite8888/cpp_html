// StyleBuilderConverter functions: specified css::CSSValue -> computed field values (CSS Values 4 §4-§10, docs/design/
// style.md §5). Created by w0-style; later owned by style-cascade. A converter that meets a value it cannot compute
// calls StyleResolverState::markComputedValueInvalid() and the generated applier applies `unset`.
#pragma once

#include <algorithm>
#include <optional>

#include "css/values/css_value.h"
#include "style/computed_style.h"
#include "style/style_types.h"

namespace web::style {

class StyleResolverState;

namespace builder {

css::Keyword keywordOf(const css::CSSValue&);  // Invalid unless a keyword (or a one-item list of one)
template <class T>
T clampTo(T v, double lo, double hi) {
  return static_cast<T>(std::clamp(static_cast<double>(v), lo, hi));
}

Length convertLength(StyleResolverState&, const css::CSSValue&);         // <length-percentage>
Length convertLengthOrAuto(StyleResolverState&, const css::CSSValue&);   // auto | <length-percentage>
Length convertLengthSizing(StyleResolverState&, const css::CSSValue&);   // + min/max/fit-content, stretch
Length convertLengthMaxSizing(StyleResolverState&, const css::CSSValue&);  // + none
LengthSize convertLengthSize(StyleResolverState&, const css::CSSValue&);
// thin/medium/thick = 1/3/5 px; values > 0 and < 1 become 1 device px, larger values floor to device px (Chrome).
float convertBorderWidth(StyleResolverState&, const css::CSSValue&);
StyleColor convertColor(StyleResolverState&, const css::CSSValue&, bool forVisited = false);
RefPtr<StyleImage> convertImage(StyleResolverState&, const css::CSSValue&);
float convertNumber(StyleResolverState&, const css::CSSValue&);   // percentages become fractions (opacity)
int convertInteger(StyleResolverState&, const css::CSSValue&);
std::optional<int> convertIntegerOrAuto(StyleResolverState&, const css::CSSValue&);
double convertTime(StyleResolverState&, const css::CSSValue&);    // seconds
double convertAngle(StyleResolverState&, const css::CSSValue&);   // degrees
AtomicString convertCustomIdent(StyleResolverState&, const css::CSSValue&);
String convertString(StyleResolverState&, const css::CSSValue&);
StyleValueRef convertValue(StyleResolverState&, const css::CSSValue&);  // computeGenericValue as a field value
template <class E>
E convertKeyword(const css::CSSValue& v) {  // generated tables
  return enumFromKeyword<E>(keywordOf(v)).value_or(E{});
}

// A length in px (zoom applied) for a <length> numeric or math value; nullopt for anything else.
std::optional<double> lengthToPx(StyleResolverState&, const css::CSSValue&);
// The computed form of a value stored generically (style.md §2.1): relative lengths absolutized to px, math
// functions without percentages evaluated, colors resolved (currentcolor kept), URLs already absolute.
RefPtr<const css::CSSValue> computeGenericValue(StyleResolverState&, const css::CSSValue&);

}  // namespace builder
}  // namespace web::style
