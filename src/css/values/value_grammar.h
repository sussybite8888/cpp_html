// Value definition syntax engine (CSS Values 4 §2): generic property parsing
// from the grammar text in the generated registry. Owned later by css-values.
#pragma once

#include <string>
#include <string_view>

#include "base/ref_counted.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/css_value.h"
#include "generated/css/property_ids.h"

namespace web::css {

class ValueGrammar final : public RefCounted<ValueGrammar> {
 public:
  // Compiles a value definition (Values 4 §2): keywords, <type>, <type [min,max]>, <'property'>,
  // named productions, juxtaposition, &&, ||, |, [ ], ?, *, +, #, {A}, {A,B}, {A,}, !, #?, function(...), "," "/".
  static RefPtr<const ValueGrammar> compile(std::string_view syntax, std::string* error = nullptr);
  // Matches the whole range (leading/trailing whitespace ignored). Null if no match.
  RefPtr<const CSSValue> parse(TokenRange, const ParserContext&) const;
  const std::string& syntax() const { return syntax_; }

 private:
  ValueGrammar() = default;
  std::string syntax_;
};

const ValueGrammar* grammarForProperty(PropertyId);          // from propertyMeta(id).grammar, cached
const ValueGrammar* grammarForProduction(std::string_view);   // from generated/css/value_productions.inc

}  // namespace web::css
