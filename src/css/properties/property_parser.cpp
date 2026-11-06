// Property value parsing dispatch (css.md §6): CSS-wide keywords (Cascade 5 §7.3), substitution functions kept
// as unparsed values (Variables 1 §3, Values 5 attr()/if(), Mixins @function calls), registered hand-written
// parsers, then the generic grammar engine (values/value_grammar.h) with the per-property quirks of CSS Quirks
// §3.1-§3.2 and the anchor()/anchor-size()/calc-size() permissions of Anchor Positioning 1 §3.2/§4.1 and
// Values 5 §10.1.
#include "css/properties/property_parser.h"

#include <cstring>
#include <string>
#include <vector>

#include "base/string_utils.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_registry.h"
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

bool nameIn(std::string_view name, std::initializer_list<const char*> names) {
  for (const char* n : names)
    if (name == n) return true;
  return false;
}

bool startsWith(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }

// CSS Quirks §3.1 "the unitless length quirk".
bool unitlessQuirkProperty(std::string_view n) {
  return nameIn(n, {"background-position", "background-position-x", "background-position-y", "border-spacing",
                    "bottom", "clip", "font-size", "height", "left", "letter-spacing", "max-height", "max-width",
                    "min-height", "min-width", "right", "text-indent", "top", "vertical-align", "width",
                    "word-spacing", "-webkit-border-horizontal-spacing", "-webkit-border-vertical-spacing",
                    "border", "border-top", "border-right", "border-bottom", "border-left", "border-width",
                    "background"}) ||
         startsWith(n, "margin") || startsWith(n, "padding") ||
         (startsWith(n, "border-") && n.size() > 6 && n.substr(n.size() - 6) == "-width" &&
          n.find("block") == std::string_view::npos && n.find("inline") == std::string_view::npos);
}

// CSS Quirks §3.2 "the hashless hex color quirk".
bool hashlessQuirkProperty(std::string_view n) {
  return nameIn(n, {"background-color", "border-color", "border-top-color", "border-right-color",
                    "border-bottom-color", "border-left-color", "color", "background", "border", "border-top",
                    "border-right", "border-bottom", "border-left"});
}

bool sizingProperty(std::string_view n) {
  return nameIn(n, {"width", "height", "min-width", "min-height", "max-width", "max-height", "block-size",
                    "inline-size", "min-block-size", "min-inline-size", "max-block-size", "max-inline-size",
                    "flex-basis"});
}

bool insetProperty(std::string_view n) {
  return nameIn(n, {"top", "right", "bottom", "left"}) || startsWith(n, "inset-");
}

}  // namespace

GrammarParseOptions grammarOptionsFor(PropertyId id) {
  std::string_view n = propertyName(id);
  GrammarParseOptions o;
  o.unitlessQuirk = unitlessQuirkProperty(n);
  o.hashlessQuirk = hashlessQuirkProperty(n);
  o.allowAnchor = insetProperty(n);
  o.allowAnchorSize = insetProperty(n) || sizingProperty(n) || (startsWith(n, "margin-") && n != "margin-trim");
  o.allowCalcSize = sizingProperty(n);
  return o;
}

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

// attr(ns|name) (a namespaced attribute name) is invalid at parse time, as in Chrome: the declaration is dropped.
static bool hasNamespacedAttr(TokenRange r) {
  for (const Token* t = r.begin(); t < r.end(); ++t) {
    if (t->type != TokenType::Function || !identEquals(t->value, "attr")) continue;
    int depth = 0;
    for (const Token* a = t + 1; a < r.end(); ++a) {
      if (a->opensBlock()) ++depth;
      else if (a->type == TokenType::RightParen || a->type == TokenType::RightBracket || a->type == TokenType::RightBrace) {
        if (depth-- == 0) break;
      } else if (depth == 0 && a->type == TokenType::Comma) break;
      else if (depth == 0 && a->isDelim('|')) return true;
    }
  }
  return false;
}

namespace {

RefPtr<const CSSValue> unparsed(TokenRange r, const ParserContext& ctx, bool refs) {
  return CSSUnparsedValue::create(TokenizedText::owning(r), r, refs, ctx.baseURL);
}

// UA sheets: -internal-auto-base(<auto value>, <base-appearance value>) stays a function for style (Blink
// css_parsing_utils ConsumeInternalAutoBase), each argument a value of the property.
RefPtr<const CSSValue> internalAutoBase(PropertyId id, TokenRange r, const ParserContext& ctx) {
  TokenRange args = r.consumeBlock();
  r.consumeWhitespace();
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

bool containsAutoBase(TokenRange r) {
  for (const Token* t = r.begin(); t < r.end(); ++t)
    if (t->type == TokenType::Function && identEquals(t->value, "-internal-auto-base")) return true;
  return false;
}

// UA shorthands: `-internal-auto-base(A, B)` as the whole value gives each longhand -internal-auto-base(a, b) of
// its own parts; nested inside a value (`1px solid -internal-auto-base(...)`) it is kept for style unparsed.
bool expandAutoBase(PropertyId id, TokenRange r, const ParserContext& ctx, bool important,
                    std::vector<CSSPropertyValue>& out) {
  std::span<const PropertyId> longhands = longhandsOf(id);
  TokenRange c = r;
  bool whole = c.peek().type == TokenType::Function && identEquals(c.peek().value, "-internal-auto-base");
  TokenRange args = whole ? c.consumeBlock() : TokenRange();
  c.consumeWhitespace();
  std::vector<TokenRange> parts;
  if (whole && c.atEnd()) {
    const Token* start = args.begin();
    while (!args.atEnd()) {
      if (args.peek().type == TokenType::Comma) {
        parts.push_back(TokenRange(args.base(), start, args.begin()).trimmed());
        args.consume();
        start = args.begin();
      } else {
        args.consumeComponentValue();
      }
    }
    parts.push_back(TokenRange(args.base(), start, args.end()).trimmed());
  }
  std::vector<CSSPropertyValue> a, b;
  if (parts.size() == 2 && parseDeclarationValue(id, AtomicString(), parts[0], important, ctx, a) &&
      parseDeclarationValue(id, AtomicString(), parts[1], important, ctx, b) && a.size() == longhands.size() &&
      b.size() == longhands.size()) {
    for (size_t i = 0; i < longhands.size(); ++i)
      out.push_back({longhands[i], AtomicString(), CSSFunctionValue::create(FunctionName::InternalAutoBase, {a[i].value, b[i].value}),
                     important, false});
    return true;
  }
  auto pending = CSSPendingSubstitutionValue::create(id, CSSUnparsedValue::create(TokenizedText::owning(r), r, false, ctx.baseURL));
  for (PropertyId l : longhands) out.push_back({l, AtomicString(), pending, important, false});
  return true;
}

}  // namespace

// css.md §6 parse order.
RefPtr<const CSSValue> parseLonghandValue(PropertyId id, TokenRange value, const ParserContext& ctx) {
  TokenRange r = value.trimmed();
  if (r.atEnd() || id == PropertyId::Invalid || id == PropertyId::Variable) return nullptr;
  if (r.size() == 1 && r.peek().type == TokenType::Ident) {
    if (auto wide = cssWideKeywordFromName(r.peek().value)) return RefPtr<const CSSValue>(&CSSWideKeywordValue::get(*wide));
  }
  if (containsSubstitutionFunction(r)) return hasNamespacedAttr(r) ? nullptr : unparsed(r, ctx, true);
  // `__qem` (the quirky em of UA sheets' `0__qem` margins) is rejected outside UA mode, as Chrome does
  // (CSSParserContext::IsUASheetBehavior gate in the CSS parser), so CSS.supports('margin-left', '1__qem') is false.
  if (!ctx.isUA()) {
    for (const Token* t = r.begin(); t < r.end(); ++t)
      if (t->type == TokenType::Dimension && identEquals(t->unit, "__qem")) return nullptr;
  }
  if (LonghandParser p = PropertyParserRegistry::instance().longhand(id)) {
    TokenRange c = r;
    RefPtr<const CSSValue> v = p(c, ctx);
    c.consumeWhitespace();
    return v && c.atEnd() ? v : nullptr;
  }
  if (ctx.isUA() && r.peek().type == TokenType::Function && identEquals(r.peek().value, "-internal-auto-base"))
    return internalAutoBase(id, r, ctx);
  const ValueGrammar* g = grammarForProperty(id);
  if (!g || !g->valid()) return nullptr;
  return normalizeLonghandValue(id, g->parse(r, ctx, grammarOptionsFor(id)));
}

RefPtr<const CSSValue> normalizeLonghandValue(PropertyId id, RefPtr<const CSSValue> v) {
  // Blink's <baseline-position> normal form: `first baseline` is `baseline` (align-items: first baseline -> baseline).
  if (v && v->is<CSSValueList>() && v->to<CSSValueList>().size() == 2 && v->to<CSSValueList>().items()[0] &&
      v->to<CSSValueList>().items()[0]->isKeyword(Keyword::First) && v->to<CSSValueList>().items()[1] &&
      v->to<CSSValueList>().items()[1]->isKeyword(Keyword::Baseline) &&
      (id == PropertyId::AlignItems || id == PropertyId::AlignSelf || id == PropertyId::AlignContent ||
       id == PropertyId::JustifyItems || id == PropertyId::JustifySelf || id == PropertyId::JustifyContent))
    return CSSKeywordValue::get(Keyword::Baseline);
  return v;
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
    if (hasNamespacedAttr(r)) return false;
    auto pending = CSSUnparsedValue::create(TokenizedText::owning(r), r, true, ctx.baseURL);
    all = CSSPendingSubstitutionValue::create(id, std::move(pending));
  }
  if (all) {
    for (PropertyId l : longhands) out.push_back({l, AtomicString(), all, important, false});
    return true;
  }
  size_t mark = out.size();
  if (ctx.isUA() && containsAutoBase(r)) return expandAutoBase(id, r, ctx, important, out);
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
  return false;
}

// CSS Conditional 3 §6.1 / CSSOM: CSS.supports(property, value) parses `value` as the property's value (the
// value must be a valid <declaration-value>; parseDeclarationValue checks it). `!important` is not part of a
// value and makes it invalid.
bool supportsDeclaration(StringView property, StringView value) {
  PropertyId id = parsablePropertyId(property, false);
  if (id == PropertyId::Invalid) return false;
  RefPtr<const TokenizedText> text = TokenizedText::tokenize(value);
  TokenRange r = text->range();
  std::vector<CSSPropertyValue> out;
  return parseDeclarationValue(id, AtomicString(property), r, false, ParserContext{}, out);
}

}  // namespace web::css
