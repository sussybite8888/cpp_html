// Value definition syntax engine (CSS Values 4 §2): generic property parsing
// from the grammar text in the generated registry (css.md §5.4).
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/ref_counted.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/css_value.h"
#include "generated/css/property_ids.h"

namespace web::css {

struct GrammarNode;   // compiled form (value_grammar.cpp)

// Per-property switches for the generic parse (property_parser.cpp sets them from the property id).
struct GrammarParseOptions {
  bool unitlessQuirk = false;    // quirks mode unitless <length> at the top level (CSS Quirks §3.1)
  bool hashlessQuirk = false;    // quirks mode hashless <color> (CSS Quirks §3.2)
  bool allowAnchor = false;      // anchor() in math functions (inset properties)
  bool allowAnchorSize = false;  // anchor-size() (sizing, inset and margin properties)
  bool allowCalcSize = false;    // calc-size() (sizing properties)
};

// A <'longhand'> reference matched while parsing a shorthand's grammar (see ValueGrammar::parseCaptures).
struct GrammarCapture {
  PropertyId property;
  RefPtr<const CSSValue> value;
  TokenRange tokens;   // the tokens the reference matched (whitespace trimmed)
};

class ValueGrammar final : public RefCounted<ValueGrammar> {
 public:
  // Compiles a value definition (Values 4 §2): keywords, <type>, <type [min,max]>, <'property'>,
  // named productions, juxtaposition, &&, ||, |, [ ], ?, *, +, #, {A}, {A,B}, {A,}, !, #?, function(...), "," "/".
  // An unparsable definition compiles to a grammar that matches nothing (and sets *error).
  static RefPtr<const ValueGrammar> compile(std::string_view syntax, std::string* error = nullptr);
  // Matches the whole range (leading/trailing whitespace ignored). Null if no match.
  RefPtr<const CSSValue> parse(TokenRange, const ParserContext&) const;
  RefPtr<const CSSValue> parse(TokenRange, const ParserContext&, const GrammarParseOptions&) const;
  // As parse(), also reporting every <'property'> reference that matched (in match order). Used by
  // generic shorthand expansion.
  RefPtr<const CSSValue> parseCaptures(TokenRange, const ParserContext&, const GrammarParseOptions&,
                                       std::vector<GrammarCapture>& captures) const;
  const std::string& syntax() const { return syntax_; }
  bool valid() const { return root_ != nullptr; }
  const GrammarNode* root() const { return root_.get(); }
  // Names of <type>s and <'property'>s the definition references that resolve to nothing (tests, tooling).
  std::vector<std::string> unresolvedReferences() const;
  ~ValueGrammar() override;

 private:
  ValueGrammar() = default;
  RefPtr<const CSSValue> run(TokenRange, const ParserContext&, const GrammarParseOptions&,
                             std::vector<GrammarCapture>*) const;
  std::string syntax_;
  std::unique_ptr<GrammarNode> root_;
};

const ValueGrammar* grammarForProperty(PropertyId);          // from propertyMeta(id).grammar, cached
const ValueGrammar* grammarForProduction(std::string_view);   // from generated/css/value_productions.inc

}  // namespace web::css
