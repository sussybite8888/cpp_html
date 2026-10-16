// Reusable basic-type consumers for hand-written property parsers (CSS Values
// 4 §4-§7). Each consumes from the cursor (leading whitespace skipped) and on
// failure returns null with the range unchanged. Owned later by css-values.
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

}  // namespace web::css::consume
