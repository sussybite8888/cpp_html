// <color> parsing (CSS Color 4/5). Owned later by css-color.
#pragma once

#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/color_value.h"

namespace web::css {

// Consumes one <color> at the cursor (leading whitespace skipped). Null (and
// the cursor unchanged) when the tokens are not a color. `quirkyHashless`
// accepts quirks-mode hashless hex ("ff0000", 3- or 6-digit numbers/dimensions).
RefPtr<const CSSColorValue> parseColor(TokenRange&, const ParserContext&, bool quirkyHashless = false);

}  // namespace web::css
