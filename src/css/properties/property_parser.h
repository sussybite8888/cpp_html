// Property value parsing: dispatch to registered hand-written parsers,
// CSS-wide keywords, var() capture and shorthand expansion (css.md §6).
#pragma once

#include <vector>

#include "base/atomic_string.h"
#include "css/om/property_value_set.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/css_value.h"
#include "css/values/value_grammar.h"
#include "generated/css/property_ids.h"

namespace web::css {

using LonghandParser = RefPtr<const CSSValue> (*)(TokenRange& range, const ParserContext& ctx);
using ShorthandParser = bool (*)(TokenRange& range, const ParserContext& ctx, bool important,
                                 std::vector<CSSPropertyValue>& out);
using ShorthandSerializer = String (*)(PropertyId shorthand, const CSSPropertyValueSet& set);

class PropertyParserRegistry {
 public:
  static PropertyParserRegistry& instance();   // first call runs every register*Parsers() below
  void setLonghand(PropertyId, LonghandParser);
  void setShorthand(PropertyId, ShorthandParser, ShorthandSerializer serializer = nullptr);
  LonghandParser longhand(PropertyId) const;
  ShorthandParser shorthand(PropertyId) const;
  ShorthandSerializer serializer(PropertyId) const;

 private:
  PropertyParserRegistry();
  std::vector<LonghandParser> longhands_;
  std::vector<ShorthandParser> shorthands_;
  std::vector<ShorthandSerializer> serializers_;
};

void registerBoxParsers(PropertyParserRegistry&);              // properties/box_parsers.cpp
void registerBackgroundBorderParsers(PropertyParserRegistry&); // properties/backgrounds_parsers.cpp
void registerFontTextParsers(PropertyParserRegistry&);         // properties/fonts_text_parsers.cpp
void registerLayoutParsers(PropertyParserRegistry&);           // properties/layout_parsers.cpp
void registerEffectsParsers(PropertyParserRegistry&);          // properties/effects_parsers.cpp
void registerSVGPropertyParsers(PropertyParserRegistry&);      // properties/svg_parsers.cpp

// Order: CSS-wide keyword alone; any var()/env()/attr()/if()/--custom-function() -> CSSUnparsedValue;
// registered parser; generic grammar. The whole range must be consumed. Null when invalid.
RefPtr<const CSSValue> parseLonghandValue(PropertyId, TokenRange value, const ParserContext&);
// Appends the declaration's values to `out` (every longhand of a shorthand). False when invalid.
bool parseDeclarationValue(PropertyId, const AtomicString& customName, TokenRange value, bool important,
                           const ParserContext&, std::vector<CSSPropertyValue>& out);
RefPtr<const CSSUnparsedValue> parseCustomPropertyValue(TokenRange, const ParserContext&);
bool supportsDeclaration(StringView property, StringView value);   // CSS.supports(property, value)
// CSS Syntax 3 §8.2 <declaration-value>: no bad-string/bad-url token or unmatched ')' ']' '}' anywhere, no
// top-level ';' or '!'. parseDeclarationValue applies it to every value.
bool isValidDeclarationValue(TokenRange);
String serializeShorthandValue(PropertyId shorthand, const CSSPropertyValueSet&);

// The generic grammar switches for a property: quirks (CSS Quirks §3.1-§3.2), anchor(), anchor-size(), calc-size().
GrammarParseOptions grammarOptionsFor(PropertyId);
// Blink normal forms the generic grammar does not produce (`first baseline` -> `baseline` in the alignment
// properties); applied to longhand values and to <'longhand'> components of shorthands.
RefPtr<const CSSValue> normalizeLonghandValue(PropertyId, RefPtr<const CSSValue>);
// The property's initial value parsed from its definition (null when the definition's text is not a value).
RefPtr<const CSSValue> initialValueOf(PropertyId);

// True when the range contains var(), env(), attr(), if() or a dashed (custom) function call anywhere.
bool containsSubstitutionFunction(TokenRange);
// properties/generic_shorthands.cpp: pattern-based expansion used when no ShorthandParser is registered.
bool expandShorthandGeneric(PropertyId shorthand, TokenRange value, const ParserContext&, bool important,
                            std::vector<CSSPropertyValue>& out);

}  // namespace web::css
