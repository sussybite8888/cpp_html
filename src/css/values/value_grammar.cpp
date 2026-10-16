// Value definition syntax engine, wave-0 stub owned by css-values: grammars
// are recorded but match nothing (properties fall back to the stub
// parseLonghandValue in properties/property_parser.cpp).
#include "css/values/value_grammar.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "css/properties/property_registry.h"

namespace web::css {

#include "generated/css/value_productions.inc"

RefPtr<const ValueGrammar> ValueGrammar::compile(std::string_view syntax, std::string* error) {
  RefPtr<ValueGrammar> g = adoptRef(new ValueGrammar());
  g->syntax_ = std::string(syntax);
  return g;
}

RefPtr<const CSSValue> ValueGrammar::parse(TokenRange, const ParserContext&) const { return nullptr; }

const ValueGrammar* grammarForProperty(PropertyId id) {
  static std::unordered_map<uint16_t, RefPtr<const ValueGrammar>> cache;
  auto& slot = cache[static_cast<uint16_t>(id)];
  if (!slot) {
    const char* grammar = propertyMeta(id).grammar;
    slot = ValueGrammar::compile(grammar ? grammar : "");
  }
  return slot.get();
}

const ValueGrammar* grammarForProduction(std::string_view name) {
  static std::unordered_map<std::string, RefPtr<const ValueGrammar>> cache;
  auto it = cache.find(std::string(name));
  if (it != cache.end()) return it->second.get();
  const auto* begin = std::begin(kValueProductions);
  const auto* end = std::end(kValueProductions);
  const auto* p = std::lower_bound(begin, end, name, [](const auto& e, std::string_view n) { return std::string_view(e.name) < n; });
  if (p == end || std::string_view(p->name) != name) return nullptr;
  RefPtr<const ValueGrammar> g = ValueGrammar::compile(p->syntax);
  const ValueGrammar* raw = g.get();
  cache.emplace(std::string(name), std::move(g));
  return raw;
}

}  // namespace web::css
