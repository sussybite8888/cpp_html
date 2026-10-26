// Reusable basic-type consumers for hand-written property parsers (CSS Values
// 4 §4-§7). Each consumes from the cursor (leading whitespace skipped) and on
// failure returns null with the range unchanged. Math functions are accepted
// wherever a numeric type is (Values 4 §10).
#pragma once

#include <functional>
#include <initializer_list>

#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/color_value.h"
#include "css/values/css_value.h"
#include "css/values/units.h"

namespace web::css::consume {

enum class UnitlessQuirk : uint8_t { Forbid, Allow };   // quirks mode unitless lengths (CSS Quirks §3.1)
enum class AnchorPolicy : uint8_t { Forbid, Allow };    // anchor()/anchor-size() inside math functions

RefPtr<const CSSValue> number(TokenRange&, const ParserContext&, ValueRange = {});
RefPtr<const CSSValue> integer(TokenRange&, const ParserContext&, ValueRange = {});
RefPtr<const CSSValue> percentage(TokenRange&, const ParserContext&, ValueRange = {});
RefPtr<const CSSValue> length(TokenRange&, const ParserContext&, ValueRange = {},
                              UnitlessQuirk = UnitlessQuirk::Forbid);
RefPtr<const CSSValue> lengthPercentage(TokenRange&, const ParserContext&, ValueRange = {},
                                        UnitlessQuirk = UnitlessQuirk::Forbid, AnchorPolicy = AnchorPolicy::Forbid);
RefPtr<const CSSValue> angle(TokenRange&, const ParserContext&, ValueRange = {});
RefPtr<const CSSValue> time(TokenRange&, const ParserContext&, ValueRange = {});
RefPtr<const CSSValue> resolution(TokenRange&, const ParserContext&);
// One of the listed keywords (any keyword when the list is empty).
RefPtr<const CSSValue> ident(TokenRange&, std::initializer_list<Keyword> allowed = {});
// <custom-ident> (CSS Values 4 §4.2): not a CSS-wide keyword, not "default", not in `excluded`.
RefPtr<const CSSValue> customIdent(TokenRange&, std::initializer_list<Keyword> excluded = {});
RefPtr<const CSSValue> dashedIdent(TokenRange&);
RefPtr<const CSSValue> string(TokenRange&);
RefPtr<const CSSValue> url(TokenRange&, const ParserContext&);
RefPtr<const CSSValue> color(TokenRange&, const ParserContext&, bool quirkyHashless = false);
RefPtr<const CSSValue> image(TokenRange&, const ParserContext&);
RefPtr<const CSSValue> position(TokenRange&, const ParserContext&, UnitlessQuirk = UnitlessQuirk::Forbid);
// item (',' item)*; null when any item fails.
RefPtr<const CSSValue> commaList(TokenRange&, const std::function<RefPtr<const CSSValue>(TokenRange&)>& item);

// --- extensions (css-values) ---------------------------------------------------------------------------------------

// Any numeric type: `categories` is a bit set of (1 << UnitCategory) (Number, Percent, Length, ...). A literal
// outside `range` is rejected; a math function keeps the range for computed-value clamping.
struct NumericOptions {
  ValueRange range;
  bool integer = false;          // <integer>: integer tokens only (math functions are rounded later)
  bool unitless = false;         // unitless lengths (quirks) and unitless zero angles are the caller's choice
  bool zeroAngle = false;        // <zero> where an <angle> is also allowed: 0 becomes 0deg
  bool anchor = false, anchorSize = false, calcSize = false;
};
RefPtr<const CSSValue> numeric(TokenRange&, const ParserContext&, uint32_t categories, const NumericOptions& = {});
constexpr uint32_t categoryBit(UnitCategory c) { return 1u << static_cast<unsigned>(c); }

// <position> (CSS Values 4 §9.1, Backgrounds 3 §3.6 for <bg-position>): the result is always a CSSPairValue
// (x, y) that never coalesces; single keywords gain `center` ("left" -> "left center", "top" -> "center top"),
// keyword pairs are ordered x then y, and keyword+offset halves are CSSPairValues ("left 10px").
enum class PositionSyntax : uint8_t { Position /* 1, 2 or 4 values */, BgPosition /* also 3 values */,
                                      OneOrTwo /* 1 or 2 values */ };
RefPtr<const CSSValue> position(TokenRange&, const ParserContext&, PositionSyntax, UnitlessQuirk = UnitlessQuirk::Forbid);
// <ratio> (Values 4 §7.4): CSSRatioValue; a lone number n is n / 1. Math functions fold when context-free.
RefPtr<const CSSValue> ratio(TokenRange&, const ParserContext&);
// <easing-function> (CSS Easing 2 §2-§4) with Chrome's normal forms: steps(n, end|jump-end) -> steps(n),
// linear() stops get explicit input positions.
RefPtr<const CSSValue> easingFunction(TokenRange&, const ParserContext&);
// <family-name> (CSS Fonts 4 §4.2): a string, or identifiers joined by single spaces (serialized as a string when
// more than one, as Chrome does). Generic family keywords are not family names.
RefPtr<const CSSValue> familyName(TokenRange&);
// <line-names> '[' <custom-ident>* ']' (Grid 2 §7.2) as CSSGridLineNamesValue.
RefPtr<const CSSValue> lineNames(TokenRange&);
// <counter-style-name>: a <custom-ident> other than none; predefined style names stay keywords.
RefPtr<const CSSValue> counterStyleName(TokenRange&);
// <urange> (CSS Syntax 3 §7.1) as CSSUnicodeRangeValue.
RefPtr<const CSSValue> unicodeRange(TokenRange&);

}  // namespace web::css::consume
