// @supports and CSS.supports() (CSS Conditional 3 §6, Conditional 4 §5,
// Conditional 5 §5 font-tech()/font-format()). Owned later by css-cssom-conditional.
#pragma once

#include <optional>

#include "base/string.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"

namespace web::css {

// property: value, selector(), font-tech(), font-format(), not/and/or, general enclosed;
// blink-feature(X) only when ctx.isUA(). False when the condition is invalid.
bool evaluateSupports(TokenRange condition, const ParserContext&);
// Like evaluateSupports, but nullopt when the condition does not match <supports-condition>
// (an @supports rule with such a prelude is dropped).
std::optional<bool> parseSupportsCondition(TokenRange condition, const ParserContext&);
// CSS.supports(conditionText): a condition, or a bare declaration as if wrapped in parentheses.
bool supportsConditionText(StringView text);
bool blinkFeatureEnabled(StringView name);   // generated css/blink_features.inc (Chrome 155 branch, status stable)

}  // namespace web::css
