// Descriptor validation and normalization for the at-rules whose blocks are not property declarations (CSS Fonts 4
// @font-face / @font-feature-values / @font-palette-values, CSS Counter Styles 3 @counter-style, CSS Properties and
// Values 1 @property, CSS View Transitions 2 @view-transition) plus the prelude checks they share. The result of
// a descriptor is its Chrome-normalized text (the specified-value serialization CSSOM prints); a declaration that
// does not match its descriptor's grammar is dropped, as in Blink.
#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "base/atomic_string.h"
#include "base/string.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"

namespace web::css {

struct NormalizedDescriptor {
  AtomicString name;   // the stored name (aliases resolved: font-width -> font-stretch)
  String text;         // the normalized value
};

// `atRule` is the lowercase at-keyword without '@' (or "styleset", "swash", ... for an @font-feature-values block).
// nullopt: unknown descriptor, `!important`, or a value outside the grammar.
std::optional<NormalizedDescriptor> normalizeDescriptor(std::string_view atRule, StringView name, TokenRange value,
                                                        bool important, const ParserContext&);
// The order the rule's cssText lists descriptors in, or empty for "declaration order, a repeat moves to the end".
std::span<const std::string_view> descriptorOrder(std::string_view atRule);

// @counter-style <counter-style-name> (Counter Styles 3 §3: not none, a CSS-wide keyword or a predefined style).
bool validCounterStyleRuleName(StringView);
// @keyframes <keyframes-name> (CSS Animations 1 §3: <custom-ident> or <string>, not none or a CSS-wide keyword).
bool validKeyframesName(StringView, bool isString);
// @font-feature-values <family-name># (Fonts 4 §6.9): the normalized comma list, or null when invalid.
String normalizeFontFamilyList(TokenRange);
// @font-face src / font-tech() / font-format() keyword sets (shared with @supports).
bool isKnownFontFormat(StringView);
bool isKnownFontTech(StringView);

// @property (Properties and Values 1 §2.1): the registration is valid when `syntax` parses, `inherits` is true or
// false and `initial-value` is present, matches the syntax and is computationally independent (unless the syntax
// is `*`).
bool validPropertySyntax(StringView syntax);
bool validPropertyInitialValue(StringView syntax, TokenRange value, const ParserContext&);

// A feature-values block descriptor's value (the integers after `name:`), per feature type.
std::optional<String> normalizeFeatureValues(std::string_view type, TokenRange value);

// Properties @position-try accepts (Anchor Positioning 1 §5.2).
bool allowedInPositionTry(std::string_view propertyName);

}  // namespace web::css
