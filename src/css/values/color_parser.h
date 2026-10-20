// <color> parsing (CSS Color 4/5): named colors, hex, rgb()/rgba(), hsl()/hsla(), hwb(), lab(), lch(), oklab(), oklch(),
// color(), color-mix(), light-dark(), contrast-color(), relative color syntax (`rgb(from red r g b)`), system colors,
// currentcolor and transparent, with `none` components and calc()/math functions as component values.
#pragma once

#include "base/string.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/color_value.h"

namespace web::css {

// Consumes one <color> at the cursor (leading whitespace skipped). Null (and
// the cursor unchanged) when the tokens are not a color. `quirkyHashless`
// accepts quirks-mode hashless hex ("ff0000", 3- or 6-digit numbers/dimensions). The result serializes like Chrome
// (CSSColor::SerializeMode::Chrome) and lab/lch/oklab/oklch components are clamped as Chrome clamps them.
RefPtr<const CSSColorValue> parseColor(TokenRange&, const ParserContext&, bool quirkyHashless);
// The context-free entry point (conformance harnesses): the same grammar, but the result serializes per CSS Color 4 §15
// exactly (CSSColor::SerializeMode::Spec) and keeps out-of-range lab()/lch()/oklab()/oklch() components as written.
RefPtr<const CSSColorValue> parseColor(TokenRange&, const ParserContext&);

// Parses a whole string that must be exactly one <color> (surrounding whitespace allowed): canvas fillStyle, SVG and
// presentation attributes, `CSS.supports`. Null when it is not one.
RefPtr<const CSSColorValue> parseColorText(StringView text, const ParserContext& = ParserContext{},
                                           bool quirkyHashless = false);

}  // namespace web::css
