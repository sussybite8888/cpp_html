// Property value parsing dispatch (css.md §6). The value step after the
// registered parsers is a wave-0 stand-in for the grammar engine (css-values
// replaces stubValue with ValueGrammar): single keywords that the property's
// grammar text mentions, lengths, percentages, numbers, colors, and in UA
// sheets -internal-auto-base(); anything else is kept as an unparsed value.
#include "css/properties/property_parser.h"

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/string_utils.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_registry.h"
#include "css/values/color_parser.h"
#include "css/values/consume.h"
#include "css/values/value_grammar.h"

namespace web::css {

PropertyParserRegistry::PropertyParserRegistry()
    : longhands_(kPropertyCount), shorthands_(kPropertyCount), serializers_(kPropertyCount) {}

PropertyParserRegistry& PropertyParserRegistry::instance() {
  static PropertyParserRegistry* registry = [] {
    auto* r = new PropertyParserRegistry();
    registerBoxParsers(*r);
    registerBackgroundBorderParsers(*r);
    registerFontTextParsers(*r);
    registerLayoutParsers(*r);
    registerEffectsParsers(*r);
    registerSVGPropertyParsers(*r);
    return r;
  }();
  return *registry;
}

void PropertyParserRegistry::setLonghand(PropertyId id, LonghandParser p) { longhands_[static_cast<size_t>(id)] = p; }
void PropertyParserRegistry::setShorthand(PropertyId id, ShorthandParser p, ShorthandSerializer s) {
  shorthands_[static_cast<size_t>(id)] = p;
  serializers_[static_cast<size_t>(id)] = s;
}
LonghandParser PropertyParserRegistry::longhand(PropertyId id) const { return longhands_[static_cast<size_t>(id)]; }
ShorthandParser PropertyParserRegistry::shorthand(PropertyId id) const { return shorthands_[static_cast<size_t>(id)]; }
ShorthandSerializer PropertyParserRegistry::serializer(PropertyId id) const {
  return serializers_[static_cast<size_t>(id)];
}

namespace {

// What a value definition mentions, following <production> and <'property'> references.
struct GrammarFacts {
  std::unordered_set<uint16_t> keywords;
  bool length = false, percentage = false, number = false, integer = false, color = false;
};

void collectFacts(std::string_view syntax, GrammarFacts& f, std::unordered_set<std::string>& seen, int depth) {
  if (depth > 24) return;
  for (size_t i = 0; i < syntax.size();) {
    char c = syntax[i];
    if (c == '<') {
      size_t end = syntax.find('>', i);
      if (end == std::string_view::npos) return;
      std::string name(syntax.substr(i + 1, end - i - 1));
      i = end + 1;
      if (size_t sp = name.find(' '); sp != std::string::npos) name.resize(sp);   // "<length [0,inf]>"
      if (name.size() > 2 && name.front() == '\'') {
        std::string prop = name.substr(1, name.size() - 2);
        if (!seen.insert(prop).second) continue;
        PropertyId id = propertyIdFromName(std::string_view(prop));
        if (id != PropertyId::Invalid && propertyMeta(id).grammar) collectFacts(propertyMeta(id).grammar, f, seen, depth + 1);
        continue;
      }
      if (name == "length" || name == "length-percentage") f.length = true;
      if (name == "percentage" || name == "length-percentage" || name == "number-percentage") f.percentage = true;
      if (name == "number" || name == "alpha-value" || name == "number-percentage") f.number = true;
      if (name == "integer") f.integer = true;
      if (name == "color") f.color = true;
      if (!seen.insert(name).second) continue;
      if (const ValueGrammar* g = grammarForProduction("<" + name + ">")) collectFacts(g->syntax(), f, seen, depth + 1);
      continue;
    }
    if (isASCIIAlpha(static_cast<unsigned char>(c)) || c == '-') {
      size_t start = i;
      while (i < syntax.size() && (isASCIIAlphanumeric(static_cast<unsigned char>(syntax[i])) || syntax[i] == '-')) ++i;
      if (i < syntax.size() && syntax[i] == '(') continue;   // a function name
      Keyword k = keywordFromName(toASCIILowerString(syntax.substr(start, i - start)));
      if (k != Keyword::Invalid) f.keywords.insert(static_cast<uint16_t>(k));
      continue;
    }
    ++i;
  }
}

const GrammarFacts& factsFor(PropertyId id) {
  static std::unordered_map<uint16_t, GrammarFacts> cache;
  auto [it, inserted] = cache.try_emplace(static_cast<uint16_t>(id));
  if (inserted && propertyMeta(id).grammar) {
    std::unordered_set<std::string> seen;
    collectFacts(propertyMeta(id).grammar, it->second, seen, 0);
  }
  return it->second;
}

RefPtr<const CSSValue> unparsed(TokenRange r, const ParserContext& ctx, bool refs) {
  return CSSUnparsedValue::create(TokenizedText::owning(r), r, refs, ctx.baseURL);
}

// Wave-0 value step (replaced by the generic grammar engine in css-values).
RefPtr<const CSSValue> stubValue(PropertyId id, TokenRange r, const ParserContext& ctx) {
  const GrammarFacts& f = factsFor(id);
  const Token& t = r.peek();
  if (ctx.isUA() && t.type == TokenType::Function && identEquals(t.value, "-internal-auto-base")) {
    // UA sheets: -internal-auto-base(<auto value>, <base-appearance value>) stays a function for style.
    TokenRange args = r.consumeBlock();
    if (!r.atEnd()) return nullptr;
    CSSValueVector items;
    while (!args.atEnd()) {
      const Token* start = args.begin();
      while (!args.atEnd() && args.peek().type != TokenType::Comma) args.consumeComponentValue();
      TokenRange item = TokenRange(args.base(), start, args.begin()).trimmed();
      if (!args.atEnd()) args.consume();
      RefPtr<const CSSValue> v = item.atEnd() ? nullptr : parseLonghandValue(id, item, ctx);
      if (!v) return nullptr;
      items.push_back(std::move(v));
    }
    if (items.size() != 2) return nullptr;
    return CSSFunctionValue::create(FunctionName::InternalAutoBase, std::move(items));
  }
  if (r.size() == 1) {
    TokenRange one = r;
    if (t.type == TokenType::Ident) {
      Keyword k = keywordFromName(t.value);
      if (k != Keyword::Invalid && f.keywords.count(static_cast<uint16_t>(k))) return CSSKeywordValue::get(k);
    }
    if (f.color) {
      if (auto c = parseColor(one, ctx, false)) return c;
    }
    if (f.integer) {
      if (auto v = consume::integer(one, ctx)) return v;
    }
    if (f.number) {
      if (auto v = consume::number(one, ctx)) return v;
    }
    if (f.length) {
      if (auto v = consume::length(one, ctx)) return v;
    }
    if (f.percentage) {
      if (auto v = consume::percentage(one, ctx)) return v;
    }
  }
  return unparsed(r, ctx, false);
}

}  // namespace

bool containsSubstitutionFunction(TokenRange r) {
  for (const Token* t = r.begin(); t < r.end(); ++t) {
    if (t->type != TokenType::Function) continue;
    StringView n = t->value;
    if (identEquals(n, "var") || identEquals(n, "env") || identEquals(n, "attr") || identEquals(n, "if") ||
        (n.size() > 2 && n[0] == '-' && n[1] == '-'))
      return true;
  }
  return false;
}

// css.md §6 parse order.
RefPtr<const CSSValue> parseLonghandValue(PropertyId id, TokenRange value, const ParserContext& ctx) {
  TokenRange r = value.trimmed();
  if (r.atEnd() || id == PropertyId::Invalid) return nullptr;
  if (r.size() == 1 && r.peek().type == TokenType::Ident) {
    if (auto wide = cssWideKeywordFromName(r.peek().value)) return RefPtr<const CSSValue>(&CSSWideKeywordValue::get(*wide));
  }
  if (containsSubstitutionFunction(r)) return unparsed(r, ctx, true);
  if (LonghandParser p = PropertyParserRegistry::instance().longhand(id)) {
    TokenRange c = r;
    RefPtr<const CSSValue> v = p(c, ctx);
    c.consumeWhitespace();
    return v && c.atEnd() ? v : nullptr;
  }
  if (const ValueGrammar* g = grammarForProperty(id)) {
    if (auto v = g->parse(r, ctx)) return v;
  }
  return stubValue(id, r, ctx);
}

RefPtr<const CSSUnparsedValue> parseCustomPropertyValue(TokenRange value, const ParserContext& ctx) {
  TokenRange r = value.trimmed();
  return CSSUnparsedValue::create(TokenizedText::owning(r), r, containsSubstitutionFunction(r), ctx.baseURL);
}

// CSS Syntax 3 §8.2 <declaration-value> (also the value of a custom property, CSS Variables 1 §2). Chrome 155
// rejects each excluded token even inside a block ("--x: [a)]", "--x: (a \"b\n)") but accepts ';' and '!' inside
// one ("--x: (a;b)", "--x: {a!b}"): tests/probes/w0-css/declaration_value.chrome.json.
bool isValidDeclarationValue(TokenRange r) {
  for (TokenRange top = r; !top.atEnd();) {
    const Token& t = top.peek();
    if (t.type == TokenType::Semicolon || t.isDelim('!')) return false;
    top.consumeComponentValue();
  }
  // A closing token is matched when an opener in the range pairs with it (Token::blockEnd); any other is stray.
  const Token* b = r.begin();
  std::vector<bool> matched(r.size(), false);
  for (const Token* t = b; t < r.end(); ++t) {
    if (t->type == TokenType::BadString || t->type == TokenType::BadUrl) return false;
    if (!t->opensBlock()) continue;
    const Token* close = r.base() + t->blockEnd;
    if (close > t && close < r.end()) matched[static_cast<size_t>(close - b)] = true;
  }
  for (const Token* t = b; t < r.end(); ++t) {
    bool closer = t->type == TokenType::RightParen || t->type == TokenType::RightBracket || t->type == TokenType::RightBrace;
    if (closer && !matched[static_cast<size_t>(t - b)]) return false;
  }
  return true;
}

// css.md §6 shorthand expansion.
bool parseDeclarationValue(PropertyId id, const AtomicString& customName, TokenRange value, bool important,
                           const ParserContext& ctx, std::vector<CSSPropertyValue>& out) {
  TokenRange r = value.trimmed();
  if (!isValidDeclarationValue(r)) return false;
  if (id == PropertyId::Variable) {
    out.push_back({id, customName, parseCustomPropertyValue(r, ctx), important, false});
    return true;
  }
  if (id == PropertyId::Invalid || r.atEnd()) return false;
  if (!isShorthand(id)) {
    RefPtr<const CSSValue> v = parseLonghandValue(id, r, ctx);
    if (!v) return false;
    out.push_back({id, AtomicString(), std::move(v), important, false});
    return true;
  }
  std::span<const PropertyId> longhands = longhandsOf(id);
  RefPtr<const CSSValue> all;
  if (r.size() == 1 && r.peek().type == TokenType::Ident) {
    if (auto wide = cssWideKeywordFromName(r.peek().value)) all = RefPtr<const CSSValue>(&CSSWideKeywordValue::get(*wide));
  }
  if (!all && containsSubstitutionFunction(r)) {
    auto pending = CSSUnparsedValue::create(TokenizedText::owning(r), r, true, ctx.baseURL);
    all = CSSPendingSubstitutionValue::create(id, std::move(pending));
  }
  if (all) {
    for (PropertyId l : longhands) out.push_back({l, AtomicString(), all, important, false});
    return true;
  }
  size_t mark = out.size();
  if (ShorthandParser p = PropertyParserRegistry::instance().shorthand(id)) {
    TokenRange c = r;
    bool ok = p(c, ctx, important, out);
    c.consumeWhitespace();
    ok = ok && c.atEnd();
    if (!ok) out.resize(mark);
    return ok;
  }
  if (expandShorthandGeneric(id, r, ctx, important, out)) return true;
  out.resize(mark);
  if (longhands.empty()) return false;   // `all` takes only CSS-wide keywords
  // Wave-0 stand-in for the shorthand grammars (css-values): keep the value unparsed on every longhand, like
  // the var() case but without references, so it serializes back and later packages can interpret it.
  auto pending = CSSPendingSubstitutionValue::create(id, CSSUnparsedValue::create(TokenizedText::owning(r), r, false, ctx.baseURL));
  for (PropertyId l : longhands) out.push_back({l, AtomicString(), pending, important, false});
  return true;
}

bool supportsDeclaration(StringView property, StringView value) {
  PropertyId id = parsablePropertyId(property, false);
  if (id == PropertyId::Invalid) return false;
  RefPtr<const TokenizedText> text = TokenizedText::tokenize(value);
  TokenRange r = text->range();
  // CSS Conditional 3 §6.1: the value must be a valid <declaration-value> (parseDeclarationValue checks it).
  std::vector<CSSPropertyValue> out;
  return parseDeclarationValue(id, AtomicString(property), r, false, ParserContext{}, out);
}

}  // namespace web::css
