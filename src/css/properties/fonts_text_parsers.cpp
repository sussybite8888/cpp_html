// Hand-written parsers of the fonts and text property group (css.md §6, CSS Fonts 4, CSS Text 3/4, CSS Text
// Decoration 3/4, CSS Inline 3), owned by props-fonts-text. Properties whose value grammar Chrome 156 restricts
// (the probe tests/probes/props-fonts-text/chrome.json records each case) use a Chrome-specific grammar compiled
// here; properties with normal forms the grammar engine cannot produce (keyword order of font-variant-*, feature
// tags, text-shadow, text-emphasis, ...) have their own parser; `font`, `font-variant` and `font-synthesis` have
// shorthand parsers and serializers. Everything else keeps the generic grammar path of property_parser.cpp.
#include <algorithm>
#include <cmath>
#include <string>

#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/consume.h"
#include "css/values/value_grammar.h"

namespace web::css {

namespace {

RefPtr<const CSSValue> kwv(Keyword k) { return CSSKeywordValue::get(k); }
using Sep = CSSValueList::Separator;

RefPtr<const CSSValue> spaceListOf(CSSValueVector items) {
  if (items.size() == 1) return items[0];
  return CSSValueList::create(Sep::Space, std::move(items));
}

void finish(TokenRange& r) { r = TokenRange(r.base(), r.end(), r.end()); }

std::string lowerName(StringView v) {
  std::string out;
  for (size_t i = 0; i < v.size(); ++i) {
    char16_t c = v[i];
    if (c >= 0x80) return std::string();
    out.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c));
  }
  return out;
}

Keyword keywordOfToken(const Token& t) {
  if (t.type != TokenType::Ident) return Keyword::Invalid;
  std::string n = lowerName(t.value);
  return n.empty() ? Keyword::Invalid : keywordFromName(std::string_view(n));
}

// Parses the whole remaining range with a grammar (the property's generic options: quirks, anchors).
RefPtr<const CSSValue> runGrammar(const ValueGrammar& g, PropertyId id, TokenRange& r, const ParserContext& ctx) {
  RefPtr<const CSSValue> v = g.parse(r, ctx, grammarOptionsFor(id));
  if (v) finish(r);
  return v;
}

#define WEB_GRAMMAR_PARSER(Name, SYNTAX)                                                                 \
  RefPtr<const CSSValue> parse##Name(TokenRange& r, const ParserContext& ctx) {                          \
    static const RefPtr<const ValueGrammar> g = ValueGrammar::compile(SYNTAX);                           \
    return runGrammar(*g, PropertyId::Name, r, ctx);                                                     \
  }

// ---------------------------------------------------------------------------------------------------------------
// Chrome-specific grammars (CSS.supports rows of the probe)
// ---------------------------------------------------------------------------------------------------------------

WEB_GRAMMAR_PARSER(TextTransform, "none | capitalize | uppercase | lowercase | math-auto")
WEB_GRAMMAR_PARSER(WhiteSpaceCollapse, "collapse | preserve | preserve-breaks | break-spaces")
WEB_GRAMMAR_PARSER(TextAlignLast, "auto | start | end | left | right | center | justify")
WEB_GRAMMAR_PARSER(TextAutospace, "normal | no-autospace")
WEB_GRAMMAR_PARSER(TextOverflow, "clip | ellipsis")
WEB_GRAMMAR_PARSER(TextCombineUpright, "none | all")
WEB_GRAMMAR_PARSER(TextSpacingTrim, "normal | space-all | space-first | trim-start")
WEB_GRAMMAR_PARSER(TextWrapStyle, "auto | balance | stable | pretty")
WEB_GRAMMAR_PARSER(TextWrapMode, "wrap | nowrap")
WEB_GRAMMAR_PARSER(RubyPosition, "over | under")
WEB_GRAMMAR_PARSER(DominantBaseline,
                   "auto | alphabetic | middle | central | mathematical | ideographic | hanging | text-before-edge | "
                   "text-after-edge")
WEB_GRAMMAR_PARSER(TextDecorationThickness, "auto | from-font | <length-percentage>")
WEB_GRAMMAR_PARSER(TabSize, "<number [0,\xe2\x88\x9e]> | <length [0,\xe2\x88\x9e]>")
WEB_GRAMMAR_PARSER(TextSizeAdjust, "auto | none | <percentage [0,\xe2\x88\x9e]>")
WEB_GRAMMAR_PARSER(FontSynthesisStyle, "auto | none")
WEB_GRAMMAR_PARSER(MathStyle, "normal | compact")
WEB_GRAMMAR_PARSER(MathShift, "normal | compact")
WEB_GRAMMAR_PARSER(WebkitTextCombine, "none | horizontal")

// baseline-shift and alignment-baseline take Chrome's SVG keywords; UA style (and vertical-align's expansion) also
// holds top/center/bottom resp. text-top/text-bottom/-webkit-baseline-middle, so computed values re-parse.
RefPtr<const CSSValue> parseBaselineShift(TokenRange& r, const ParserContext& ctx) {
  static const RefPtr<const ValueGrammar> author = ValueGrammar::compile("sub | super | baseline | <length-percentage>");
  static const RefPtr<const ValueGrammar> ua =
      ValueGrammar::compile("sub | super | baseline | top | center | bottom | <length-percentage>");
  TokenRange c = r.trimmed();
  if (c.size() == 1 && c.peek().type == TokenType::Number && c.peek().number == 0) {
    finish(r);
    return CSSNumericValue::create(0, Unit::Number);  // Chrome keeps the unitless zero
  }
  return runGrammar(ctx.isUA() ? *ua : *author, PropertyId::BaselineShift, r, ctx);
}
RefPtr<const CSSValue> parseAlignmentBaseline(TokenRange& r, const ParserContext& ctx) {
  static const RefPtr<const ValueGrammar> author = ValueGrammar::compile(
      "auto | baseline | alphabetic | middle | central | mathematical | ideographic | hanging | before-edge | "
      "after-edge | text-before-edge | text-after-edge");
  static const RefPtr<const ValueGrammar> ua = ValueGrammar::compile(
      "auto | baseline | alphabetic | middle | central | mathematical | ideographic | hanging | before-edge | "
      "after-edge | text-before-edge | text-after-edge | text-top | text-bottom | -webkit-baseline-middle");
  return runGrammar(ctx.isUA() ? *ua : *author, PropertyId::AlignmentBaseline, r, ctx);
}

// CSS Color 4: `-webkit-focus-ring-color` is a UA-sheet value in Chrome (rejected in author style).
RefPtr<const CSSValue> parseColor(TokenRange& r, const ParserContext& ctx) {
  static const RefPtr<const ValueGrammar> g = ValueGrammar::compile("<color> | -internal-quirk-inherit");
  if (!ctx.isUA()) {
    TokenRange c = r.trimmed();
    if (c.size() == 1 && c.peek().type == TokenType::Ident && identEquals(c.peek().value, "-webkit-focus-ring-color")) return nullptr;
  }
  return runGrammar(*g, PropertyId::Color, r, ctx);
}

// CSS Text 4: `distribute` is a legacy alias of inter-character.
RefPtr<const CSSValue> parseTextJustify(TokenRange& r, const ParserContext&) {
  TokenRange c = r.trimmed();
  if (c.size() != 1 || c.peek().type != TokenType::Ident) return nullptr;
  if (identEquals(c.peek().value, "distribute")) {
    finish(r);
    return kwv(Keyword::InterCharacter);
  }
  Keyword k = keywordOfToken(c.peek());
  if (k != Keyword::Auto && k != Keyword::None && k != Keyword::InterWord && k != Keyword::InterCharacter) return nullptr;
  finish(r);
  return kwv(k);
}

// ruby-overhang: Chrome serializes `none` as `spaces`.
RefPtr<const CSSValue> parseRubyOverhang(TokenRange& r, const ParserContext&) {
  TokenRange c = r.trimmed();
  if (c.size() != 1 || c.peek().type != TokenType::Ident) return nullptr;
  Keyword k = keywordOfToken(c.peek());
  if (k == Keyword::None || k == Keyword::Spaces) k = Keyword::Spaces;
  else if (k != Keyword::Auto) return nullptr;
  finish(r);
  return kwv(k);
}

// text-align: start | end | left | right | center | justify | -webkit-left | -webkit-right | -webkit-center |
// -webkit-auto | -webkit-match-parent (kept as an identifier: the keyword table has no entry) | -internal-center
// (UA sheets).
RefPtr<const CSSValue> parseTextAlignAll(TokenRange& r, const ParserContext& ctx) {
  TokenRange c = r.trimmed();
  if (c.size() != 1 || c.peek().type != TokenType::Ident) return nullptr;
  if (identEquals(c.peek().value, "-webkit-match-parent")) {
    finish(r);
    return CSSCustomIdentValue::create(AtomicString("-webkit-match-parent"));
  }
  switch (keywordOfToken(c.peek())) {
    case Keyword::Start: case Keyword::End: case Keyword::Left: case Keyword::Right: case Keyword::Center:
    case Keyword::Justify: case Keyword::WebkitLeft: case Keyword::WebkitRight: case Keyword::WebkitCenter:
    case Keyword::WebkitAuto: {
      Keyword k = keywordOfToken(c.peek());
      finish(r);
      return kwv(k);
    }
    case Keyword::InternalCenter: case Keyword::MatchParent:  // UA sheets (html.css uses match-parent)
      if (!ctx.isUA()) return nullptr;
      finish(r);
      return kwv(keywordOfToken(c.peek()));
    default: return nullptr;
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Keyword-set helpers
// ---------------------------------------------------------------------------------------------------------------

// The whole range as identifiers (known keywords), or nullopt.
std::optional<std::vector<Keyword>> identKeywords(TokenRange r) {
  std::vector<Keyword> out;
  r.consumeWhitespace();
  while (!r.atEnd()) {
    Keyword k = keywordOfToken(r.peek());
    if (k == Keyword::Invalid) return std::nullopt;
    out.push_back(k);
    r.consume();
    r.consumeWhitespace();
  }
  if (out.empty()) return std::nullopt;
  return out;
}

// Group indexes of the keywords of font-variant-ligatures / numeric / east-asian (each group may appear once).
int ligatureGroup(Keyword k) {
  switch (k) {
    case Keyword::CommonLigatures: case Keyword::NoCommonLigatures: return 0;
    case Keyword::DiscretionaryLigatures: case Keyword::NoDiscretionaryLigatures: return 1;
    case Keyword::HistoricalLigatures: case Keyword::NoHistoricalLigatures: return 2;
    case Keyword::Contextual: case Keyword::NoContextual: return 3;
    default: return -1;
  }
}
int numericGroup(Keyword k) {
  switch (k) {
    case Keyword::LiningNums: case Keyword::OldstyleNums: return 0;
    case Keyword::ProportionalNums: case Keyword::TabularNums: return 1;
    case Keyword::DiagonalFractions: case Keyword::StackedFractions: return 2;
    case Keyword::Ordinal: return 3;
    case Keyword::SlashedZero: return 4;
    default: return -1;
  }
}
int eastAsianGroup(Keyword k) {
  switch (k) {
    case Keyword::Jis78: case Keyword::Jis83: case Keyword::Jis90: case Keyword::Jis04: case Keyword::Simplified:
    case Keyword::Traditional: return 0;
    case Keyword::FullWidth: case Keyword::ProportionalWidth: return 1;
    case Keyword::Ruby: return 2;
    default: return -1;
  }
}
bool isCapsKeyword(Keyword k) {
  switch (k) {
    case Keyword::SmallCaps: case Keyword::AllSmallCaps: case Keyword::PetiteCaps: case Keyword::AllPetiteCaps:
    case Keyword::Unicase: case Keyword::TitlingCaps: return true;
    default: return false;
  }
}

// `keywords` all in groups of `groupOf`, no group twice: the keywords as a value (input order, or sorted by group).
RefPtr<const CSSValue> keywordSetValue(const std::vector<Keyword>& keywords, int (*groupOf)(Keyword), bool sortByGroup) {
  std::vector<std::pair<int, Keyword>> items;
  unsigned seen = 0;
  for (Keyword k : keywords) {
    int g = groupOf(k);
    if (g < 0 || (seen & (1u << g))) return nullptr;
    seen |= 1u << g;
    items.push_back({g, k});
  }
  if (items.empty()) return nullptr;
  if (sortByGroup) std::stable_sort(items.begin(), items.end(), [](auto& a, auto& b) { return a.first < b.first; });
  CSSValueVector out;
  for (auto& it : items) out.push_back(kwv(it.second));
  return spaceListOf(std::move(out));
}

RefPtr<const CSSValue> parseKeywordSet(TokenRange& r, int (*groupOf)(Keyword), bool sortByGroup) {
  auto k = identKeywords(r);
  if (!k) return nullptr;
  if (k->size() == 1 && (*k)[0] == Keyword::Normal) {
    finish(r);
    return kwv(Keyword::Normal);
  }
  RefPtr<const CSSValue> v = keywordSetValue(*k, groupOf, sortByGroup);
  if (v) finish(r);
  return v;
}

RefPtr<const CSSValue> parseFontVariantLigatures(TokenRange& r, const ParserContext&) {
  auto k = identKeywords(r);
  if (!k) return nullptr;
  if (k->size() == 1 && ((*k)[0] == Keyword::Normal || (*k)[0] == Keyword::None)) {
    finish(r);
    return kwv((*k)[0]);
  }
  RefPtr<const CSSValue> v = keywordSetValue(*k, ligatureGroup, false);
  if (v) finish(r);
  return v;
}
RefPtr<const CSSValue> parseFontVariantNumeric(TokenRange& r, const ParserContext&) { return parseKeywordSet(r, numericGroup, false); }
RefPtr<const CSSValue> parseFontVariantEastAsian(TokenRange& r, const ParserContext&) { return parseKeywordSet(r, eastAsianGroup, true); }

// ---------------------------------------------------------------------------------------------------------------
// font-variant-alternates (CSS Fonts 4 §6.5): the functions in Chrome's serialization order.
// ---------------------------------------------------------------------------------------------------------------

int alternateRank(const CSSValue& v) {
  if (v.kind() == CSSValue::Kind::Keyword) return 1;  // historical-forms
  switch (v.to<CSSFunctionValue>().name()) {
    case FunctionName::Stylistic: return 0;
    case FunctionName::Styleset: return 2;
    case FunctionName::CharacterVariant: return 3;
    case FunctionName::Swash: return 4;
    case FunctionName::Ornaments: return 5;
    default: return 6;  // annotation
  }
}

// One alternates component: historical-forms or stylistic()/swash()/ornaments()/annotation() with one <ident>, or
// styleset()/character-variant() with a comma list of idents. Null when invalid.
RefPtr<const CSSValue> parseAlternateComponent(TokenRange& r) {
  const Token& t = r.peek();
  if (t.type == TokenType::Ident) {
    if (!identEquals(t.value, "historical-forms")) return nullptr;
    r.consume();
    return kwv(Keyword::HistoricalForms);
  }
  if (t.type != TokenType::Function) return nullptr;
  FunctionName name;
  bool list = false;
  if (identEquals(t.value, "stylistic")) name = FunctionName::Stylistic;
  else if (identEquals(t.value, "swash")) name = FunctionName::Swash;
  else if (identEquals(t.value, "ornaments")) name = FunctionName::Ornaments;
  else if (identEquals(t.value, "annotation")) name = FunctionName::Annotation;
  else if (identEquals(t.value, "styleset")) name = FunctionName::Styleset, list = true;
  else if (identEquals(t.value, "character-variant")) name = FunctionName::CharacterVariant, list = true;
  else return nullptr;
  TokenRange args = r.consumeBlock();
  CSSValueVector idents;
  while (true) {
    args.consumeWhitespace();
    if (args.peek().type != TokenType::Ident) return nullptr;
    idents.push_back(CSSCustomIdentValue::create(AtomicString(String(args.peek().value))));
    args.consume();
    args.consumeWhitespace();
    if (args.atEnd()) break;
    if (!list || args.peek().type != TokenType::Comma) return nullptr;
    args.consume();
  }
  return CSSFunctionValue::create(name, std::move(idents), Sep::Comma);
}

RefPtr<const CSSValue> alternatesFromComponents(std::vector<RefPtr<const CSSValue>> parts) {
  unsigned seen = 0;
  std::vector<RefPtr<const CSSValue>> unique;
  for (auto& p : parts) {
    int rank = alternateRank(*p);
    if (seen & (1u << rank)) {
      if (rank == 1) continue;  // historical-forms twice is accepted (and collapsed)
      return nullptr;
    }
    seen |= 1u << rank;
    unique.push_back(p);
  }
  std::stable_sort(unique.begin(), unique.end(), [](auto& a, auto& b) { return alternateRank(*a) < alternateRank(*b); });
  CSSValueVector out(unique.begin(), unique.end());
  return spaceListOf(std::move(out));
}

RefPtr<const CSSValue> parseFontVariantAlternates(TokenRange& r, const ParserContext&) {
  TokenRange c = r;
  c.consumeWhitespace();
  if (c.peek().type == TokenType::Ident && identEquals(c.peek().value, "normal")) {
    c.consume();
    c.consumeWhitespace();
    if (!c.atEnd()) return nullptr;
    finish(r);
    return kwv(Keyword::Normal);
  }
  std::vector<RefPtr<const CSSValue>> parts;
  while (!c.atEnd()) {
    RefPtr<const CSSValue> p = parseAlternateComponent(c);
    if (!p) return nullptr;
    parts.push_back(p);
    c.consumeWhitespace();
  }
  if (parts.empty()) return nullptr;
  RefPtr<const CSSValue> v = alternatesFromComponents(std::move(parts));
  if (v) finish(r);
  return v;
}

// ---------------------------------------------------------------------------------------------------------------
// font-feature-settings / font-variation-settings (CSS Fonts 4 §7)
// ---------------------------------------------------------------------------------------------------------------

// <opentype-tag>: a string of exactly four printable ASCII characters.
bool isTag(const String& s) {
  if (s.length() != 4) return false;
  for (size_t i = 0; i < 4; ++i) {
    if (s[i] < 0x20 || s[i] > 0x7E) return false;
  }
  return true;
}

// Returns the settings list: each entry the tag string, then the value unless it is the default 1.
RefPtr<const CSSValue> parseTagList(TokenRange& r, const ParserContext& ctx, bool features) {
  TokenRange c = r;
  c.consumeWhitespace();
  if (c.peek().type == TokenType::Ident && identEquals(c.peek().value, "normal")) {
    c.consume();
    c.consumeWhitespace();
    if (!c.atEnd()) return nullptr;
    finish(r);
    return kwv(Keyword::Normal);
  }
  CSSValueVector items;
  while (true) {
    c.consumeWhitespace();
    if (c.peek().type != TokenType::String || !isTag(String(c.peek().value))) return nullptr;
    CSSValueVector entry{CSSStringValue::create(String(c.peek().value))};
    c.consume();
    c.consumeWhitespace();
    if (features) {
      RefPtr<const CSSValue> value;
      bool isDefault = false;
      if (c.peek().type == TokenType::Ident) {
        if (identEquals(c.peek().value, "on")) isDefault = true;
        else if (identEquals(c.peek().value, "off")) value = CSSNumericValue::create(0, Unit::Integer);
        else return nullptr;
        c.consume();
      } else if (auto n = consume::integer(c, ctx, {})) {
        if (n->is<CSSNumericValue>()) {
          double d = std::clamp(n->to<CSSNumericValue>().value(), -2147483648.0, 2147483647.0);
          if (d == 1) isDefault = true;
          else value = CSSNumericValue::create(d, Unit::Integer);
        } else {
          value = n;  // calc()
        }
      } else {
        isDefault = true;  // no value given
      }
      if (value && !isDefault) entry.push_back(value);
    } else {
      auto n = consume::number(c, ctx, {});
      if (!n) return nullptr;
      entry.push_back(n);
    }
    items.push_back(spaceListOf(std::move(entry)));
    c.consumeWhitespace();
    if (c.atEnd()) break;
    if (c.peek().type != TokenType::Comma) return nullptr;
    c.consume();
  }
  finish(r);
  return CSSValueList::create(Sep::Comma, std::move(items));
}
RefPtr<const CSSValue> parseFontFeatureSettings(TokenRange& r, const ParserContext& ctx) { return parseTagList(r, ctx, true); }
RefPtr<const CSSValue> parseFontVariationSettings(TokenRange& r, const ParserContext& ctx) { return parseTagList(r, ctx, false); }

// font-language-override: normal | <string> (one to four printable ASCII characters).
RefPtr<const CSSValue> parseFontLanguageOverride(TokenRange& r, const ParserContext&) {
  TokenRange c = r.trimmed();
  if (c.size() != 1) return nullptr;
  const Token& t = c.peek();
  if (t.type == TokenType::Ident && identEquals(t.value, "normal")) {
    finish(r);
    return kwv(Keyword::Normal);
  }
  if (t.type != TokenType::String || t.value.size() < 1 || t.value.size() > 4) return nullptr;
  for (size_t i = 0; i < t.value.size(); ++i) {
    if (t.value[i] < 0x20 || t.value[i] > 0x7E) return nullptr;
  }
  finish(r);
  return CSSStringValue::create(String(t.value));
}

// font-palette: the generic grammar, except that palette-mix() needs two palettes.
RefPtr<const CSSValue> parseFontPalette(TokenRange& r, const ParserContext& ctx) {
  static const RefPtr<const ValueGrammar> g = ValueGrammar::compile(
      "normal | light | dark | <dashed-ident> | palette-mix(<color-interpolation-method>, "
      "[ [ normal | light | dark | <dashed-ident> ] && <percentage [0,100]>? ]#{2})");
  return runGrammar(*g, PropertyId::FontPalette, r, ctx);
}

// font-size-adjust: none | [ ex-height | cap-height | ch-width | ic-width | ic-height ]? [ from-font | <number [0,inf]> ];
// the default metric prints bare.
RefPtr<const CSSValue> parseFontSizeAdjust(TokenRange& r, const ParserContext& ctx) {
  static const RefPtr<const ValueGrammar> g = ValueGrammar::compile(
      "none | [ ex-height | cap-height | ch-width | ic-width | ic-height ]? [ from-font | <number [0,\xe2\x88\x9e]> ]");
  RefPtr<const CSSValue> v = runGrammar(*g, PropertyId::FontSizeAdjust, r, ctx);
  if (v && v->is<CSSValueList>()) {
    const auto& l = v->to<CSSValueList>();
    if (l.size() == 2 && l.items()[0] && l.items()[0]->isKeyword(Keyword::ExHeight)) return l.items()[1];
  }
  return v;
}

// ---------------------------------------------------------------------------------------------------------------
// font-family (CSS Fonts 4 §2.1)
// ---------------------------------------------------------------------------------------------------------------

bool isPlainIdentifierText(const String& n) {
  if (n.isEmpty()) return false;
  size_t i = n[0] == '-' ? 1 : 0;
  if (i >= n.length()) return false;
  auto start = [](char16_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80; };
  if (!start(n[i])) return false;
  for (size_t k = i; k < n.length(); ++k) {
    char16_t c = n[k];
    if (!(start(c) || (c >= '0' && c <= '9') || c == '-')) return false;
  }
  return true;
}

bool isGenericFamilyName(const String& s) {
  static const char* const kGenerics[] = {"serif", "sans-serif", "monospace", "cursive", "fantasy", "system-ui",
                                          "math", "emoji", "fangsong", "ui-serif", "ui-sans-serif", "ui-monospace",
                                          "ui-rounded"};
  for (const char* g : kGenerics) {
    if (s == String(g)) return true;
  }
  return false;
}

// One family: a <string>, or a run of identifiers (joined by single spaces). A lone identifier that is a generic
// family keyword is the keyword; a string that is a plain identifier prints bare unless it names a generic family.
RefPtr<const CSSValue> parseOneFamily(TokenRange& c) {
  const Token& t = c.peek();
  if (t.type == TokenType::String) {
    String s(t.value);
    c.consume();
    if (isPlainIdentifierText(s) && !isGenericFamilyName(s)) return CSSCustomIdentValue::create(AtomicString(s));
    return CSSStringValue::create(s);
  }
  if (t.type != TokenType::Ident) return nullptr;
  std::vector<String> words;
  while (c.peek().type == TokenType::Ident) {
    if (cssWideKeywordFromName(c.peek().value) || identEquals(c.peek().value, "default")) return nullptr;
    words.push_back(String(c.peek().value));
    c.consume();
    c.consumeWhitespace();
  }
  if (words.size() == 1) {
    std::string ascii = lowerName(words[0].view());
    if (!ascii.empty() && isGenericFamilyName(String(ascii.c_str()))) {
      return kwv(keywordFromName(std::string_view(ascii)));
    }
    if (!isPlainIdentifierText(words[0])) return CSSStringValue::create(words[0]);
    return CSSCustomIdentValue::create(AtomicString(words[0]));
  }
  StringBuilder b;
  for (size_t i = 0; i < words.size(); ++i) {
    if (i) b.append(u' ');
    b.append(words[i]);
  }
  return CSSStringValue::create(b.toString());
}

RefPtr<const CSSValue> parseFontFamily(TokenRange& r, const ParserContext&) {
  TokenRange c = r;
  CSSValueVector families;
  while (true) {
    c.consumeWhitespace();
    RefPtr<const CSSValue> f = parseOneFamily(c);
    if (!f) return nullptr;
    families.push_back(std::move(f));
    c.consumeWhitespace();
    if (c.atEnd()) break;
    if (c.peek().type != TokenType::Comma) return nullptr;
    c.consume();
  }
  finish(r);
  return CSSValueList::create(Sep::Comma, std::move(families));
}

// ---------------------------------------------------------------------------------------------------------------
// font-style (CSS Fonts 4 §2.4)
// ---------------------------------------------------------------------------------------------------------------

// <angle [-90deg,90deg]> as Chrome takes it for oblique: deg, rad and turn (no grad, no unitless zero) or a math
// function.
RefPtr<const CSSValue> parseObliqueAngle(TokenRange& c, const ParserContext& ctx) {
  const Token& t = c.peek();
  if (t.type == TokenType::Number) return nullptr;
  if (t.type == TokenType::Dimension && identEquals(t.unit, "grad")) return nullptr;
  TokenRange probe = c;
  RefPtr<const CSSValue> a = consume::angle(probe, ctx, {});
  if (!a) return nullptr;
  if (a->is<CSSNumericValue>()) {
    const auto& n = a->to<CSSNumericValue>();
    double deg = toCanonical(n.value(), n.unit());
    if (deg < -90 || deg > 90) return nullptr;
  }
  c = probe;
  return a;
}

RefPtr<const CSSValue> parseFontStyle(TokenRange& r, const ParserContext& ctx) {
  TokenRange c = r;
  c.consumeWhitespace();
  Keyword k = keywordOfToken(c.peek());
  if (k != Keyword::Normal && k != Keyword::Italic && k != Keyword::Oblique) return nullptr;
  c.consume();
  c.consumeWhitespace();
  RefPtr<const CSSValue> result = kwv(k);
  if (k == Keyword::Oblique && !c.atEnd()) {
    RefPtr<const CSSValue> a = parseObliqueAngle(c, ctx);
    if (!a) return nullptr;
    c.consumeWhitespace();
    // `oblique 0deg` is `normal` (Chrome).
    if (a->is<CSSNumericValue>() && a->to<CSSNumericValue>().value() == 0) result = kwv(Keyword::Normal);
    else result = CSSValueList::create(Sep::Space, {kwv(Keyword::Oblique), a});
  }
  if (!c.atEnd()) return nullptr;
  finish(r);
  return result;
}

// ---------------------------------------------------------------------------------------------------------------
// text-indent, text-shadow, text-emphasis-*, hyphenate-limit-chars, text-box-edge, initial-letter
// ---------------------------------------------------------------------------------------------------------------

// <length-percentage> && hanging? && each-line?: printed as the length, hanging, each-line.
RefPtr<const CSSValue> parseTextIndent(TokenRange& r, const ParserContext& ctx) {
  TokenRange c = r;
  RefPtr<const CSSValue> length;
  bool hanging = false, eachLine = false;
  while (true) {
    c.consumeWhitespace();
    if (c.atEnd()) break;
    if (c.peek().type == TokenType::Ident) {
      Keyword k = keywordOfToken(c.peek());
      if (k == Keyword::Hanging && !hanging) hanging = true;
      else if (k == Keyword::EachLine && !eachLine) eachLine = true;
      else return nullptr;
      c.consume();
      continue;
    }
    if (length) return nullptr;
    length = consume::lengthPercentage(c, ctx, {}, grammarOptionsFor(PropertyId::TextIndent).unitlessQuirk ? consume::UnitlessQuirk::Allow : consume::UnitlessQuirk::Forbid);
    if (!length) return nullptr;
  }
  if (!length) return nullptr;
  CSSValueVector items{length};
  if (hanging) items.push_back(kwv(Keyword::Hanging));
  if (eachLine) items.push_back(kwv(Keyword::EachLine));
  finish(r);
  return spaceListOf(std::move(items));
}

// <color>? && <length>{2,3}: [color?, x, y, blur?] (color first, as Chrome prints).
RefPtr<const CSSValue> parseTextShadow(TokenRange& r, const ParserContext& ctx) {
  TokenRange c = r;
  c.consumeWhitespace();
  if (c.peek().type == TokenType::Ident && identEquals(c.peek().value, "none")) {
    c.consume();
    c.consumeWhitespace();
    if (!c.atEnd()) return nullptr;
    finish(r);
    return kwv(Keyword::None);
  }
  CSSValueVector shadows;
  while (true) {
    c.consumeWhitespace();
    RefPtr<const CSSValue> color;
    CSSValueVector lengths;
    bool colorLast = false;
    while (true) {
      c.consumeWhitespace();
      if (c.atEnd() || c.peek().type == TokenType::Comma) break;
      if (!color) {
        TokenRange probe = c;
        if (auto col = consume::color(probe, ctx)) {
          // The color is the first or the last component, never between the lengths.
          if (lengths.size() == 1) return nullptr;
          colorLast = !lengths.empty();
          color = col;
          c = probe;
          continue;
        }
      }
      if (lengths.size() >= 3 || colorLast) return nullptr;
      auto len = consume::length(c, ctx, lengths.size() == 2 ? ValueRange{0, INFINITY, false} : ValueRange{});
      if (!len) return nullptr;
      lengths.push_back(len);
    }
    if (lengths.size() < 2) return nullptr;
    CSSValueVector entry;
    if (color) entry.push_back(color);
    for (auto& l : lengths) entry.push_back(l);
    shadows.push_back(spaceListOf(std::move(entry)));
    if (c.atEnd()) break;
    c.consume();  // the comma
  }
  finish(r);
  return CSSValueList::create(Sep::Comma, std::move(shadows));
}

// text-emphasis-style: none | [ filled | open ] || [ dot | circle | double-circle | triangle | sesame ] | <string>;
// printed fill first.
RefPtr<const CSSValue> parseTextEmphasisStyle(TokenRange& r, const ParserContext&) {
  TokenRange c = r.trimmed();
  if (c.size() == 1 && c.peek().type == TokenType::String) {
    RefPtr<const CSSValue> v = CSSStringValue::create(String(c.peek().value));
    finish(r);
    return v;
  }
  auto k = identKeywords(c);
  if (!k) return nullptr;
  if (k->size() == 1 && (*k)[0] == Keyword::None) {
    finish(r);
    return kwv(Keyword::None);
  }
  Keyword fill = Keyword::Invalid, shape = Keyword::Invalid;
  for (Keyword w : *k) {
    if (w == Keyword::Filled || w == Keyword::Open) {
      if (fill != Keyword::Invalid) return nullptr;
      fill = w;
    } else if (w == Keyword::Dot || w == Keyword::Circle || w == Keyword::DoubleCircle || w == Keyword::Triangle ||
               w == Keyword::Sesame) {
      if (shape != Keyword::Invalid) return nullptr;
      shape = w;
    } else {
      return nullptr;
    }
  }
  CSSValueVector items;
  if (fill != Keyword::Invalid) items.push_back(kwv(fill));
  if (shape != Keyword::Invalid) items.push_back(kwv(shape));
  finish(r);
  return spaceListOf(std::move(items));
}

// text-emphasis-position: [ over | under ] && [ right | left ]? (either order); printed vertical side first.
RefPtr<const CSSValue> parseTextEmphasisPosition(TokenRange& r, const ParserContext&) {
  auto k = identKeywords(r);
  if (!k || k->size() > 2) return nullptr;
  Keyword vertical = Keyword::Invalid, side = Keyword::Invalid;
  for (Keyword w : *k) {
    if (w == Keyword::Over || w == Keyword::Under) {
      if (vertical != Keyword::Invalid) return nullptr;
      vertical = w;
    } else if (w == Keyword::Left || w == Keyword::Right) {
      if (side != Keyword::Invalid) return nullptr;
      side = w;
    } else {
      return nullptr;
    }
  }
  if (vertical == Keyword::Invalid) return nullptr;
  CSSValueVector items{kwv(vertical)};
  if (side != Keyword::Invalid) items.push_back(kwv(side));
  finish(r);
  return spaceListOf(std::move(items));
}

// hyphenate-limit-chars: [ auto | <integer [1,inf]> ]{1,3}.
RefPtr<const CSSValue> parseHyphenateLimitChars(TokenRange& r, const ParserContext& ctx) {
  TokenRange c = r;
  CSSValueVector items;
  while (true) {
    c.consumeWhitespace();
    if (c.atEnd()) break;
    if (items.size() == 3) return nullptr;
    if (c.peek().type == TokenType::Ident) {
      if (!identEquals(c.peek().value, "auto")) return nullptr;
      c.consume();
      items.push_back(kwv(Keyword::Auto));
    } else {
      auto n = consume::integer(c, ctx, ValueRange{1, INFINITY, true});
      if (!n) return nullptr;
      items.push_back(n);
    }
  }
  if (items.empty()) return nullptr;
  finish(r);
  return spaceListOf(std::move(items));
}

// text-box-edge: auto | [ text | cap | ex ] [ text | alphabetic ]?; `text text` is `text`.
RefPtr<const CSSValue> parseTextBoxEdge(TokenRange& r, const ParserContext&) {
  auto k = identKeywords(r);
  if (!k || k->size() > 2) return nullptr;
  if (k->size() == 1 && (*k)[0] == Keyword::Auto) {
    finish(r);
    return kwv(Keyword::Auto);
  }
  Keyword over = (*k)[0];
  if (over != Keyword::Text && over != Keyword::Cap && over != Keyword::Ex) return nullptr;
  if (k->size() == 1) {
    if (over != Keyword::Text) return nullptr;  // a lone cap/ex is not valid in Chrome
    finish(r);
    return kwv(over);
  }
  Keyword under = (*k)[1];
  if (under != Keyword::Text && under != Keyword::Alphabetic) return nullptr;
  finish(r);
  if (over == Keyword::Text && under == Keyword::Text) return kwv(Keyword::Text);
  return CSSValueList::create(Sep::Space, {kwv(over), kwv(under)});
}

// initial-letter: normal | <number [1,inf]> [ <integer [1,inf]> | drop | raise ]?.
RefPtr<const CSSValue> parseInitialLetter(TokenRange& r, const ParserContext& ctx) {
  TokenRange c = r;
  c.consumeWhitespace();
  if (c.peek().type == TokenType::Ident && identEquals(c.peek().value, "normal")) {
    c.consume();
    c.consumeWhitespace();
    if (!c.atEnd()) return nullptr;
    finish(r);
    return kwv(Keyword::Normal);
  }
  auto size = consume::number(c, ctx, ValueRange{1, INFINITY, false});
  if (!size) return nullptr;
  CSSValueVector items{size};
  c.consumeWhitespace();
  if (!c.atEnd()) {
    if (c.peek().type == TokenType::Ident) {
      Keyword k = keywordOfToken(c.peek());
      if (k != Keyword::Drop && k != Keyword::Raise) return nullptr;
      c.consume();
      items.push_back(kwv(k));
    } else {
      auto sink = consume::integer(c, ctx, ValueRange{1, INFINITY, true});
      if (!sink) return nullptr;
      items.push_back(sink);
    }
    c.consumeWhitespace();
    if (!c.atEnd()) return nullptr;
  }
  finish(r);
  return spaceListOf(std::move(items));
}

// ---------------------------------------------------------------------------------------------------------------
// Shorthand helpers
// ---------------------------------------------------------------------------------------------------------------

const RefPtr<const CSSValue>& initialWide() {
  static const RefPtr<const CSSValue> v(&CSSWideKeywordValue::get(CSSWideKeyword::Initial));
  return v;
}

CSSPropertyValue entry(PropertyId id, RefPtr<const CSSValue> v, bool important, bool implicit = false) {
  CSSPropertyValue p;
  p.id = id;
  p.value = std::move(v);
  p.important = important;
  p.implicit = implicit;
  return p;
}

// CSS-wide keywords and var() pending values shared by every longhand: the shorthand serializes to that text.
bool sharedWideValue(PropertyId shorthand, const std::vector<const CSSPropertyValue*>& v, String* out) {
  bool wide = false, pending = false;
  for (const CSSPropertyValue* p : v) {
    wide |= p->value->kind() == CSSValue::Kind::CSSWide && !p->implicit;
    pending |= p->value->kind() == CSSValue::Kind::PendingSubstitution || p->value->kind() == CSSValue::Kind::Unparsed;
  }
  if (!wide && !pending) return false;
  for (const CSSPropertyValue* p : v) {
    if (!p->value->equals(*v[0]->value)) {
      *out = String::emptyString();
      return true;
    }
  }
  if (v[0]->value->kind() == CSSValue::Kind::PendingSubstitution) {
    const auto& ps = v[0]->value->to<CSSPendingSubstitutionValue>();
    *out = ps.shorthand() == shorthand ? ps.shorthandValue().cssText() : String::emptyString();
  } else {
    *out = v[0]->value->kind() == CSSValue::Kind::Unparsed ? String::emptyString() : v[0]->value->cssText();
  }
  return true;
}

bool isInitialEntry(PropertyId id, const CSSPropertyValue& p) {
  if (p.value->kind() == CSSValue::Kind::CSSWide) return p.implicit;
  RefPtr<const CSSValue> init = initialValueOf(id);
  return init && (init->equals(*p.value) || init->cssText() == p.value->cssText());
}

// ---------------------------------------------------------------------------------------------------------------
// font-synthesis (CSS Fonts 4 §5.5): none | [ weight || style || small-caps ]
// ---------------------------------------------------------------------------------------------------------------

constexpr PropertyId kSynthesisLonghands[] = {PropertyId::FontSynthesisWeight, PropertyId::FontSynthesisStyle,
                                              PropertyId::FontSynthesisSmallCaps};

bool parseFontSynthesis(TokenRange& r, const ParserContext&, bool important, std::vector<CSSPropertyValue>& out) {
  auto k = identKeywords(r);
  if (!k) return false;
  bool on[3] = {false, false, false};
  if (k->size() == 1 && (*k)[0] == Keyword::None) {
    // all off
  } else {
    for (Keyword w : *k) {
      int i = w == Keyword::Weight ? 0 : w == Keyword::Style ? 1 : w == Keyword::SmallCaps ? 2 : -1;
      if (i < 0 || on[i]) return false;
      on[i] = true;
    }
  }
  for (int i = 0; i < 3; ++i) out.push_back(entry(kSynthesisLonghands[i], kwv(on[i] ? Keyword::Auto : Keyword::None), important));
  // font-synthesis-position (CSS Fonts 5, not shipped by Chrome 156) is part of the registry's longhand set.
  out.push_back(entry(PropertyId::FontSynthesisPosition, kwv(k->size() == 1 && (*k)[0] == Keyword::None ? Keyword::None : Keyword::Auto), important));
  finish(r);
  return true;
}

String serializeFontSynthesis(PropertyId shorthand, const CSSPropertyValueSet& set) {
  std::vector<const CSSPropertyValue*> v;
  for (PropertyId l : kSynthesisLonghands) {
    const CSSPropertyValue* p = set.find(l);
    if (!p || !p->value || (!v.empty() && p->important != v[0]->important)) return String::emptyString();
    v.push_back(p);
  }
  String shared;
  if (sharedWideValue(shorthand, v, &shared)) return shared;
  static const char* const kNames[3] = {"weight", "style", "small-caps"};
  StringBuilder b;
  for (int i = 0; i < 3; ++i) {
    if (v[i]->value->isKeyword(Keyword::Auto)) {
      if (b.length()) b.append(u' ');
      b.appendLatin1(kNames[i]);
    } else if (!v[i]->value->isKeyword(Keyword::None)) {
      return String::emptyString();
    }
  }
  return b.length() ? b.toString() : String("none");
}

// ---------------------------------------------------------------------------------------------------------------
// font-variant (CSS Fonts 4 §6.11)
// ---------------------------------------------------------------------------------------------------------------

constexpr PropertyId kVariantLonghands[] = {PropertyId::FontVariantLigatures, PropertyId::FontVariantCaps,
                                            PropertyId::FontVariantAlternates, PropertyId::FontVariantNumeric,
                                            PropertyId::FontVariantEastAsian, PropertyId::FontVariantPosition,
                                            PropertyId::FontVariantEmoji};

bool parseFontVariant(TokenRange& r, const ParserContext&, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> values[7];
  TokenRange c = r;
  c.consumeWhitespace();
  std::vector<Keyword> ligs, nums, east;
  std::vector<RefPtr<const CSSValue>> alts;
  Keyword caps = Keyword::Invalid, position = Keyword::Invalid, emoji = Keyword::Invalid;
  bool single = false;
  if (c.peek().type == TokenType::Ident) {
    Keyword k = keywordOfToken(c.peek());
    if (k == Keyword::Normal || k == Keyword::None) {
      TokenRange probe = c;
      probe.consume();
      probe.consumeWhitespace();
      if (probe.atEnd()) {
        single = true;
        if (k == Keyword::None) values[0] = kwv(Keyword::None);
        c = probe;
      }
    }
  }
  while (!single && !c.atEnd()) {
    if (c.peek().type == TokenType::Function) {
      RefPtr<const CSSValue> a = parseAlternateComponent(c);
      if (!a) return false;
      alts.push_back(a);
    } else {
      Keyword k = keywordOfToken(c.peek());
      c.consume();
      if (ligatureGroup(k) >= 0) ligs.push_back(k);
      else if (isCapsKeyword(k)) {
        if (caps != Keyword::Invalid) return false;
        caps = k;
      } else if (numericGroup(k) >= 0) nums.push_back(k);
      else if (eastAsianGroup(k) >= 0) east.push_back(k);
      else if (k == Keyword::HistoricalForms) alts.push_back(kwv(k));
      else if (k == Keyword::Sub || k == Keyword::Super) {
        if (position != Keyword::Invalid) return false;
        position = k;
      } else if (k == Keyword::Text || k == Keyword::Emoji || k == Keyword::Unicode) {
        if (emoji != Keyword::Invalid) return false;
        emoji = k;
      } else {
        return false;
      }
    }
    c.consumeWhitespace();
  }
  if (!single) {
    if (!ligs.empty() && !(values[0] = keywordSetValue(ligs, ligatureGroup, false))) return false;
    if (caps != Keyword::Invalid) values[1] = kwv(caps);
    if (!alts.empty() && !(values[2] = alternatesFromComponents(alts))) return false;
    if (!nums.empty() && !(values[3] = keywordSetValue(nums, numericGroup, false))) return false;
    if (!east.empty() && !(values[4] = keywordSetValue(east, eastAsianGroup, true))) return false;
    if (position != Keyword::Invalid) values[5] = kwv(position);
    if (emoji != Keyword::Invalid) values[6] = kwv(emoji);
    if (!ligs.empty() + !alts.empty() + !nums.empty() + !east.empty() + (caps != Keyword::Invalid) +
            (position != Keyword::Invalid) + (emoji != Keyword::Invalid) == 0) {
      return false;
    }
  }
  for (int i = 0; i < 7; ++i) out.push_back(entry(kVariantLonghands[i], values[i] ? values[i] : kwv(Keyword::Normal), important, !values[i]));
  finish(r);
  return true;
}

String serializeFontVariant(PropertyId shorthand, const CSSPropertyValueSet& set) {
  std::vector<const CSSPropertyValue*> v;
  for (PropertyId l : kVariantLonghands) {
    const CSSPropertyValue* p = set.find(l);
    if (!p || !p->value || (!v.empty() && p->important != v[0]->important)) return String::emptyString();
    v.push_back(p);
  }
  String shared;
  if (sharedWideValue(shorthand, v, &shared)) return shared;
  StringBuilder b;
  bool onlyLigaturesNone = v[0]->value->isKeyword(Keyword::None);
  for (int i = 0; i < 7; ++i) {
    if (v[i]->value->kind() == CSSValue::Kind::CSSWide) continue;  // implicit initial
    if (v[i]->value->isKeyword(Keyword::Normal)) continue;
    if (i > 0 && onlyLigaturesNone) return String::emptyString();
    if (b.length()) b.append(u' ');
    b.append(v[i]->value->cssText());
  }
  if (b.length() == 0) return String("normal");
  return b.toString();
}

// ---------------------------------------------------------------------------------------------------------------
// font (CSS Fonts 4 §2.7)
// ---------------------------------------------------------------------------------------------------------------

// Chrome 156's expansion order of the `font` shorthand.
constexpr PropertyId kFontLonghands[] = {
    PropertyId::FontStyle, PropertyId::FontVariantLigatures, PropertyId::FontVariantCaps, PropertyId::FontVariantNumeric,
    PropertyId::FontVariantEastAsian, PropertyId::FontVariantAlternates, PropertyId::FontVariantPosition,
    PropertyId::FontVariantEmoji, PropertyId::FontWeight, PropertyId::FontWidth, PropertyId::FontSize,
    PropertyId::LineHeight, PropertyId::FontFamily, PropertyId::FontOpticalSizing, PropertyId::FontSizeAdjust,
    PropertyId::FontKerning, PropertyId::FontFeatureSettings, PropertyId::FontVariationSettings,
    PropertyId::FontLanguageOverride};
constexpr size_t kFontLonghandCount = sizeof(kFontLonghands) / sizeof(kFontLonghands[0]);

size_t fontSlot(PropertyId id) {
  for (size_t i = 0; i < kFontLonghandCount; ++i) {
    if (kFontLonghands[i] == id) return i;
  }
  return kFontLonghandCount;
}

bool isWidthKeyword(Keyword k) {
  switch (k) {
    case Keyword::UltraCondensed: case Keyword::ExtraCondensed: case Keyword::Condensed: case Keyword::SemiCondensed:
    case Keyword::SemiExpanded: case Keyword::Expanded: case Keyword::ExtraExpanded: case Keyword::UltraExpanded: return true;
    default: return false;
  }
}

// The system font marker: font-family and font-size hold -internal-system-font(<keyword>), which the builder maps to
// the system font and the serializer prints back as the keyword.
RefPtr<const CSSValue> systemFontValue(Keyword k) {
  return CSSFunctionValue::createNamed(String("-internal-system-font"), {kwv(k)}, Sep::Comma);
}
const CSSFunctionValue* asSystemFont(const CSSValue* v) {
  if (v && v->is<CSSFunctionValue>() && v->to<CSSFunctionValue>().customName() == String("-internal-system-font")) {
    return &v->to<CSSFunctionValue>();
  }
  return nullptr;
}

bool parseFontShorthand(TokenRange& range, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> values[kFontLonghandCount];
  TokenRange c = range;
  c.consumeWhitespace();
  // System fonts: the keyword alone.
  if (c.peek().type == TokenType::Ident) {
    Keyword k = keywordOfToken(c.peek());
    static const Keyword kSystem[] = {Keyword::Caption, Keyword::Icon, Keyword::Menu, Keyword::MessageBox,
                                      Keyword::SmallCaption, Keyword::StatusBar, Keyword::WebkitSmallControl,
                                      Keyword::WebkitMiniControl, Keyword::WebkitControl};
    if (std::find(std::begin(kSystem), std::end(kSystem), k) != std::end(kSystem)) {
      TokenRange probe = c;
      probe.consume();
      probe.consumeWhitespace();
      if (!probe.atEnd()) return false;
      values[fontSlot(PropertyId::FontSize)] = systemFontValue(k);
      values[fontSlot(PropertyId::FontFamily)] = systemFontValue(k);
      for (size_t i = 0; i < kFontLonghandCount; ++i) {
        out.push_back(entry(kFontLonghands[i], values[i] ? values[i] : initialWide(), important, !values[i]));
      }
      finish(range);
      return true;
    }
  }
  // [ <'font-style'> || <font-variant-css2> || <'font-weight'> || <font-width-css3> ]?
  int normals = 0;
  for (int items = 0; items < 4; ++items) {
    c.consumeWhitespace();
    const Token& t = c.peek();
    if (t.type == TokenType::Ident) {
      Keyword k = keywordOfToken(t);
      if (k == Keyword::Normal) {
        c.consume();
        ++normals;
        continue;
      }
      if (k == Keyword::Italic || k == Keyword::Oblique) {
        if (values[fontSlot(PropertyId::FontStyle)]) return false;
        RefPtr<const CSSValue> style = kwv(k);
        c.consume();
        if (k == Keyword::Oblique) {
          TokenRange probe = c;
          probe.consumeWhitespace();
          if (RefPtr<const CSSValue> a = parseObliqueAngle(probe, ctx)) {
            c = probe;
            style = a->is<CSSNumericValue>() && a->to<CSSNumericValue>().value() == 0
                        ? kwv(Keyword::Normal)
                        : RefPtr<const CSSValue>(CSSValueList::create(Sep::Space, {kwv(Keyword::Oblique), a}));
          }
        }
        values[fontSlot(PropertyId::FontStyle)] = style;
        continue;
      }
      if (k == Keyword::SmallCaps) {
        if (values[fontSlot(PropertyId::FontVariantCaps)]) return false;
        values[fontSlot(PropertyId::FontVariantCaps)] = kwv(k);
        c.consume();
        continue;
      }
      if (k == Keyword::Bold || k == Keyword::Bolder || k == Keyword::Lighter) {
        if (values[fontSlot(PropertyId::FontWeight)]) return false;
        values[fontSlot(PropertyId::FontWeight)] = kwv(k);
        c.consume();
        continue;
      }
      if (isWidthKeyword(k)) {
        if (values[fontSlot(PropertyId::FontWidth)]) return false;
        values[fontSlot(PropertyId::FontWidth)] = kwv(k);
        c.consume();
        continue;
      }
      break;
    }
    if (t.type == TokenType::Number && t.number >= 1 && t.number <= 1000) {
      if (values[fontSlot(PropertyId::FontWeight)]) return false;
      values[fontSlot(PropertyId::FontWeight)] = CSSNumericValue::create(t.number, t.numericKind == NumericKind::Integer ? Unit::Integer : Unit::Number);
      c.consume();
      continue;
    }
    break;
  }
  // <'font-size'> [ / <'line-height'> ]? <'font-family'>#
  c.consumeWhitespace();
  if (c.atEnd()) return false;
  {
    TokenRange component = c.consumeComponentValue();
    RefPtr<const CSSValue> size = parseLonghandValue(PropertyId::FontSize, component, ctx);
    if (!size || size->kind() == CSSValue::Kind::CSSWide || size->kind() == CSSValue::Kind::Unparsed) return false;
    if (size->isKeyword(Keyword::Math)) return false;
    values[fontSlot(PropertyId::FontSize)] = size;
  }
  c.consumeWhitespace();
  if (c.peek().isDelim('/')) {
    c.consume();
    c.consumeWhitespace();
    if (c.atEnd()) return false;
    TokenRange component = c.consumeComponentValue();
    RefPtr<const CSSValue> lh = parseLonghandValue(PropertyId::LineHeight, component, ctx);
    if (!lh || lh->kind() == CSSValue::Kind::CSSWide || lh->kind() == CSSValue::Kind::Unparsed) return false;
    values[fontSlot(PropertyId::LineHeight)] = lh;
    c.consumeWhitespace();
  }
  if (c.atEnd()) return false;
  RefPtr<const CSSValue> family = parseFontFamily(c, ctx);
  if (!family) return false;
  c.consumeWhitespace();
  if (!c.atEnd()) return false;
  values[fontSlot(PropertyId::FontFamily)] = family;
  // `normal` stands for the prefix longhands left unset.
  (void)normals;
  for (size_t i = 0; i < kFontLonghandCount; ++i) {
    out.push_back(entry(kFontLonghands[i], values[i] ? values[i] : initialWide(), important, !values[i]));
  }
  finish(range);
  return true;
}

// Blink StylePropertySerializer::FontValue: the longhands the shorthand cannot express must be initial.
String serializeFont(PropertyId shorthand, const CSSPropertyValueSet& set) {
  std::vector<const CSSPropertyValue*> v;
  const CSSPropertyValue* bySlot[kFontLonghandCount] = {};
  for (size_t i = 0; i < kFontLonghandCount; ++i) {
    const CSSPropertyValue* p = set.find(kFontLonghands[i]);
    if (p && p->value) {
      if (!v.empty() && p->important != v[0]->important) return String::emptyString();
      v.push_back(p);
      bySlot[i] = p;
    } else if (kFontLonghands[i] != PropertyId::FontLanguageOverride) {
      return String::emptyString();
    }
  }
  String shared;
  if (sharedWideValue(shorthand, v, &shared)) return shared;
  auto slot = [&](PropertyId id) { return bySlot[fontSlot(id)]; };
  auto initial = [&](PropertyId id) { return !slot(id) || isInitialEntry(id, *slot(id)); };
  for (PropertyId id : {PropertyId::FontVariantLigatures, PropertyId::FontVariantNumeric, PropertyId::FontVariantEastAsian,
                        PropertyId::FontVariantAlternates, PropertyId::FontVariantPosition, PropertyId::FontVariantEmoji,
                        PropertyId::FontOpticalSizing, PropertyId::FontSizeAdjust, PropertyId::FontKerning,
                        PropertyId::FontFeatureSettings, PropertyId::FontVariationSettings, PropertyId::FontLanguageOverride}) {
    if (!initial(id)) return String::emptyString();
  }
  const CSSPropertyValue* size = slot(PropertyId::FontSize);
  const CSSPropertyValue* family = slot(PropertyId::FontFamily);
  if (size->value->kind() == CSSValue::Kind::CSSWide || family->value->kind() == CSSValue::Kind::CSSWide) return String::emptyString();
  if (!!asSystemFont(size->value.get()) != !!asSystemFont(family->value.get())) return String::emptyString();
  if (const CSSFunctionValue* system = asSystemFont(size->value.get())) {
    for (PropertyId id : {PropertyId::FontStyle, PropertyId::FontVariantCaps, PropertyId::FontWeight, PropertyId::FontWidth,
                          PropertyId::LineHeight}) {
      if (!initial(id)) return String::emptyString();
    }
    return system->items().empty() || !system->items()[0] ? String::emptyString() : system->items()[0]->cssText();
  }
  StringBuilder b;
  auto add = [&b](const String& s) {
    if (b.length()) b.append(u' ');
    b.append(s);
  };
  const CSSPropertyValue* style = slot(PropertyId::FontStyle);
  if (!isInitialEntry(PropertyId::FontStyle, *style)) {
    if (style->value->kind() == CSSValue::Kind::CSSWide) return String::emptyString();
    add(style->value->cssText());
  }
  const CSSPropertyValue* caps = slot(PropertyId::FontVariantCaps);
  if (!isInitialEntry(PropertyId::FontVariantCaps, *caps)) {
    if (!caps->value->isKeyword(Keyword::SmallCaps)) return String::emptyString();  // only small-caps is a CSS2.1 value
    add(String("small-caps"));
  }
  // The computed 400 and 100% are the keyword `normal` of the shorthand.
  auto numberIs = [](const CSSPropertyValue* p, double v, Unit unit) {
    return p->value->kind() == CSSValue::Kind::Numeric && p->value->to<CSSNumericValue>().value() == v &&
           (p->value->to<CSSNumericValue>().unit() == unit || (unit == Unit::Number && p->value->to<CSSNumericValue>().unit() == Unit::Integer));
  };
  const CSSPropertyValue* weight = slot(PropertyId::FontWeight);
  if (!isInitialEntry(PropertyId::FontWeight, *weight) && !numberIs(weight, 400, Unit::Number)) {
    if (weight->value->kind() == CSSValue::Kind::CSSWide) return String::emptyString();
    add(weight->value->cssText());
  }
  const CSSPropertyValue* width = slot(PropertyId::FontWidth);
  if (!isInitialEntry(PropertyId::FontWidth, *width) && !numberIs(width, 100, Unit::Percentage)) {
    if (width->value->kind() != CSSValue::Kind::Keyword) return String::emptyString();  // a percentage is not font-width-css3
    add(width->value->cssText());
  }
  add(size->value->cssText());
  const CSSPropertyValue* lh = slot(PropertyId::LineHeight);
  if (!isInitialEntry(PropertyId::LineHeight, *lh)) {
    if (lh->value->kind() == CSSValue::Kind::CSSWide) return String::emptyString();
    b.append(u' ');
    b.append(u'/');
    b.append(u' ');
    b.append(lh->value->cssText());
  }
  add(family->value->cssText());
  return b.toString();
}

// text-align is a longhand in Chrome (text-align-last stays independent): the shorthand sets text-align-all only.
bool parseTextAlignShorthand(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  RefPtr<const CSSValue> v = parseTextAlignAll(r, ctx);
  if (!v) return false;
  out.push_back(entry(PropertyId::TextAlignAll, v, important));
  return true;
}
String serializeTextAlign(PropertyId, const CSSPropertyValueSet& set) {
  const CSSPropertyValue* p = set.find(PropertyId::TextAlignAll);
  return p && p->value ? p->value->cssText() : String::emptyString();
}


// ---------------------------------------------------------------------------------------------------------------
// white-space, text-wrap, text-box, vertical-align (CSS Text 4 §3-§4, CSS Inline 3 §3-§4)
// ---------------------------------------------------------------------------------------------------------------

// The keyword of a longhand entry; implicit (omitted) components read as `initial`.
Keyword entryKeyword(const CSSPropertyValue* p, Keyword initial) {
  if (!p || !p->value || p->value->kind() == CSSValue::Kind::CSSWide) return initial;
  return p->value->kind() == CSSValue::Kind::Keyword ? p->value->to<CSSKeywordValue>().keyword() : Keyword::Invalid;
}

// white-space: normal | pre | pre-wrap | pre-line | nowrap | break-spaces | <'white-space-collapse'> || <'text-wrap-mode'>.
bool parseWhiteSpace(TokenRange& r, const ParserContext&, bool important, std::vector<CSSPropertyValue>& out) {
  auto k = identKeywords(r);
  if (!k) return false;
  Keyword collapse = Keyword::Invalid, mode = Keyword::Invalid;
  if (k->size() == 1) {
    switch ((*k)[0]) {
      case Keyword::Normal: collapse = Keyword::Collapse, mode = Keyword::Wrap; break;
      case Keyword::Pre: collapse = Keyword::Preserve, mode = Keyword::Nowrap; break;
      case Keyword::PreWrap: collapse = Keyword::Preserve, mode = Keyword::Wrap; break;
      case Keyword::PreLine: collapse = Keyword::PreserveBreaks, mode = Keyword::Wrap; break;
      case Keyword::Nowrap: collapse = Keyword::Collapse, mode = Keyword::Nowrap; break;
      case Keyword::BreakSpaces: collapse = Keyword::BreakSpaces, mode = Keyword::Wrap; break;
      case Keyword::Collapse: case Keyword::Preserve: case Keyword::PreserveBreaks: collapse = (*k)[0]; break;
      case Keyword::Wrap: mode = Keyword::Wrap; break;
      default: return false;
    }
  } else {
    for (Keyword w : *k) {
      const bool isCollapse = w == Keyword::Collapse || w == Keyword::Preserve || w == Keyword::PreserveBreaks || w == Keyword::BreakSpaces;
      const bool isMode = w == Keyword::Wrap || w == Keyword::Nowrap;
      if (isCollapse && collapse == Keyword::Invalid) collapse = w;
      else if (isMode && mode == Keyword::Invalid) mode = w;
      else return false;
    }
  }
  out.push_back(entry(PropertyId::WhiteSpaceCollapse, collapse != Keyword::Invalid ? kwv(collapse) : initialWide(), important, collapse == Keyword::Invalid));
  out.push_back(entry(PropertyId::TextWrapMode, mode != Keyword::Invalid ? kwv(mode) : initialWide(), important, mode == Keyword::Invalid));
  // white-space-trim (CSS Text 4 §3.3, not shipped by Chrome 156) is in the registry's longhand set: reset it.
  out.push_back(entry(PropertyId::WhiteSpaceTrim, initialWide(), important, true));
  finish(r);
  return true;
}

String serializeWhiteSpace(PropertyId shorthand, const CSSPropertyValueSet& set) {
  const CSSPropertyValue* c = set.find(PropertyId::WhiteSpaceCollapse);
  const CSSPropertyValue* m = set.find(PropertyId::TextWrapMode);
  if (!c || !m || !c->value || !m->value || c->important != m->important) return String::emptyString();
  String shared;
  if (sharedWideValue(shorthand, {c, m}, &shared)) return shared;
  const Keyword collapse = entryKeyword(c, Keyword::Collapse), mode = entryKeyword(m, Keyword::Wrap);
  if (collapse == Keyword::Invalid || mode == Keyword::Invalid) return String::emptyString();
  const bool wrap = mode == Keyword::Wrap;
  if (collapse == Keyword::Collapse) return String(wrap ? "normal" : "nowrap");
  if (collapse == Keyword::Preserve) return String(wrap ? "pre-wrap" : "pre");
  if (collapse == Keyword::PreserveBreaks && wrap) return String("pre-line");
  if (collapse == Keyword::BreakSpaces && wrap) return String("break-spaces");
  return String::fromUtf8(std::string(keywordName(collapse)) + " " + std::string(keywordName(mode)));
}

// text-wrap: <'text-wrap-mode'> || <'text-wrap-style'>.
bool parseTextWrap(TokenRange& r, const ParserContext&, bool important, std::vector<CSSPropertyValue>& out) {
  auto k = identKeywords(r);
  if (!k || k->size() > 2) return false;
  Keyword mode = Keyword::Invalid, style = Keyword::Invalid;
  for (Keyword w : *k) {
    if (w == Keyword::Wrap || w == Keyword::Nowrap) {
      if (mode != Keyword::Invalid) return false;
      mode = w;
    } else if (w == Keyword::Auto || w == Keyword::Balance || w == Keyword::Stable || w == Keyword::Pretty) {
      if (style != Keyword::Invalid) return false;
      style = w;
    } else {
      return false;
    }
  }
  out.push_back(entry(PropertyId::TextWrapMode, mode != Keyword::Invalid ? kwv(mode) : initialWide(), important, mode == Keyword::Invalid));
  out.push_back(entry(PropertyId::TextWrapStyle, style != Keyword::Invalid ? kwv(style) : initialWide(), important, style == Keyword::Invalid));
  finish(r);
  return true;
}

String serializeTextWrap(PropertyId shorthand, const CSSPropertyValueSet& set) {
  const CSSPropertyValue* m = set.find(PropertyId::TextWrapMode);
  const CSSPropertyValue* st = set.find(PropertyId::TextWrapStyle);
  if (!m || !st || !m->value || !st->value || m->important != st->important) return String::emptyString();
  String shared;
  if (sharedWideValue(shorthand, {m, st}, &shared)) return shared;
  const Keyword mode = entryKeyword(m, Keyword::Wrap), style = entryKeyword(st, Keyword::Auto);
  if (mode == Keyword::Invalid || style == Keyword::Invalid) return String::emptyString();
  if (mode == Keyword::Wrap) return style == Keyword::Auto ? String("wrap") : String::fromUtf8(std::string(keywordName(style)));
  if (style == Keyword::Auto) return String("nowrap");
  return String::fromUtf8("nowrap " + std::string(keywordName(style)));
}

// text-box: normal | <'text-box-trim'> || <'text-box-edge'>; an edge alone trims both sides.
RefPtr<const CSSValue> textBoxEdgeFrom(const std::vector<Keyword>& k) {
  if (k.empty() || k.size() > 2) return nullptr;
  if (k.size() == 1 && k[0] == Keyword::Auto) return kwv(Keyword::Auto);
  if (k[0] != Keyword::Text && k[0] != Keyword::Cap && k[0] != Keyword::Ex) return nullptr;
  if (k.size() == 1) return k[0] == Keyword::Text ? kwv(Keyword::Text) : nullptr;
  if (k[1] != Keyword::Text && k[1] != Keyword::Alphabetic) return nullptr;
  if (k[0] == Keyword::Text && k[1] == Keyword::Text) return kwv(Keyword::Text);
  return CSSValueList::create(Sep::Space, {kwv(k[0]), kwv(k[1])});
}

bool parseTextBox(TokenRange& r, const ParserContext&, bool important, std::vector<CSSPropertyValue>& out) {
  auto k = identKeywords(r);
  if (!k) return false;
  Keyword trim = Keyword::Invalid;
  std::vector<Keyword> edge;
  RefPtr<const CSSValue> edgeValue;
  if (k->size() == 1 && (*k)[0] == Keyword::Normal) {
    trim = Keyword::None;
    edgeValue = kwv(Keyword::Auto);
  } else {
    for (Keyword w : *k) {
      if (w == Keyword::TrimStart || w == Keyword::TrimEnd || w == Keyword::TrimBoth || (w == Keyword::None && trim == Keyword::Invalid)) {
        if (trim != Keyword::Invalid) return false;
        trim = w;
      } else {
        edge.push_back(w);
      }
    }
    if (!edge.empty() && !(edgeValue = textBoxEdgeFrom(edge))) return false;
    if (trim == Keyword::Invalid) trim = Keyword::TrimBoth;
  }
  out.push_back(entry(PropertyId::TextBoxTrim, kwv(trim), important));
  out.push_back(entry(PropertyId::TextBoxEdge, edgeValue ? edgeValue : kwv(Keyword::Auto), important));
  finish(r);
  return true;
}

String serializeTextBox(PropertyId shorthand, const CSSPropertyValueSet& set) {
  const CSSPropertyValue* t = set.find(PropertyId::TextBoxTrim);
  const CSSPropertyValue* e = set.find(PropertyId::TextBoxEdge);
  if (!t || !e || !t->value || !e->value || t->important != e->important) return String::emptyString();
  String shared;
  if (sharedWideValue(shorthand, {t, e}, &shared)) return shared;
  const Keyword trim = entryKeyword(t, Keyword::None);
  if (trim == Keyword::Invalid) return String::emptyString();
  const bool autoEdge = e->value->kind() == CSSValue::Kind::CSSWide || e->value->isKeyword(Keyword::Auto);
  if (autoEdge) return trim == Keyword::None ? String("normal") : String::fromUtf8(std::string(keywordName(trim)));
  String edge = e->value->cssText();
  if (trim == Keyword::TrimBoth) return edge;
  return String::fromUtf8(std::string(keywordName(trim)) + " " + edge.toUtf8());
}

// vertical-align: baseline | sub | super | text-top | text-bottom | middle | top | bottom | -webkit-baseline-middle |
// <length-percentage>, stored in alignment-baseline (the keywords of the baseline table) and baseline-shift (the
// raise/lower keywords and lengths), as Chrome's vertical-align cannot be told apart from the pair.
bool parseVerticalAlign(TokenRange& r, const ParserContext& ctx, bool important, std::vector<CSSPropertyValue>& out) {
  static const RefPtr<const ValueGrammar> g = ValueGrammar::compile(
      "baseline | sub | super | text-top | text-bottom | middle | top | bottom | -webkit-baseline-middle | <length-percentage>");
  RefPtr<const CSSValue> v = g->parse(r, ctx, grammarOptionsFor(PropertyId::VerticalAlign));
  if (!v) return false;
  // `baseline` is the initial pair (alignment-baseline auto, baseline-shift 0); an explicit zero length is told apart
  // from it by alignment-baseline: baseline, because Chrome prints it as `0px`.
  Keyword baseline = Keyword::Auto;
  RefPtr<const CSSValue> shift;
  switch (v->kind() == CSSValue::Kind::Keyword ? v->to<CSSKeywordValue>().keyword() : Keyword::Invalid) {
    case Keyword::Baseline: break;
    case Keyword::Sub: case Keyword::Super: case Keyword::Top: case Keyword::Bottom:
      shift = v;
      break;
    case Keyword::TextTop: case Keyword::TextBottom: case Keyword::Middle: case Keyword::WebkitBaselineMiddle:
      baseline = v->to<CSSKeywordValue>().keyword();
      break;
    default:
      shift = v;
      if (v->is<CSSNumericValue>() && v->to<CSSNumericValue>().value() == 0 &&
          categoryOf(v->to<CSSNumericValue>().unit()) != UnitCategory::Percent) {
        baseline = Keyword::Baseline;
      }
      break;
  }
  out.push_back(entry(PropertyId::AlignmentBaseline, kwv(baseline), important));
  out.push_back(entry(PropertyId::BaselineShift, shift ? shift : kwv(Keyword::Baseline), important));
  finish(r);
  return true;
}

String serializeVerticalAlign(PropertyId shorthand, const CSSPropertyValueSet& set) {
  const CSSPropertyValue* a = set.find(PropertyId::AlignmentBaseline);
  const CSSPropertyValue* b = set.find(PropertyId::BaselineShift);
  if (!a || !b || !a->value || !b->value || a->important != b->important) return String::emptyString();
  String shared;
  if (sharedWideValue(shorthand, {a, b}, &shared)) return shared;
  const Keyword base = entryKeyword(a, Keyword::Auto);
  const bool autoBase = base == Keyword::Auto, baselineBase = base == Keyword::Baseline;
  auto baseText = [&]() { return String::fromUtf8(std::string(keywordName(base))); };
  if (b->value->kind() == CSSValue::Kind::CSSWide) return autoBase || baselineBase ? String("baseline") : baseText();
  const CSSValue& shift = *b->value;
  const Keyword sk = shift.kind() == CSSValue::Kind::Keyword ? shift.to<CSSKeywordValue>().keyword() : Keyword::Invalid;
  if (sk == Keyword::Sub || sk == Keyword::Super || sk == Keyword::Top || sk == Keyword::Bottom) {
    return autoBase || baselineBase ? shift.cssText() : String::emptyString();
  }
  const bool numericZero = shift.kind() == CSSValue::Kind::Numeric && shift.to<CSSNumericValue>().value() == 0 &&
                           categoryOf(shift.to<CSSNumericValue>().unit()) != UnitCategory::Percent;
  if (sk == Keyword::Baseline || numericZero) {
    // The initial pair declared through the longhands (auto, 0px) is not a vertical-align declaration.
    if (autoBase && numericZero) return String::emptyString();
    if (baselineBase && numericZero) return shift.cssText();
    return autoBase || baselineBase ? String("baseline") : baseText();
  }
  return autoBase || baselineBase ? shift.cssText() : String::emptyString();
}

// The `||` shorthands whose components Chrome omits only when they were implicit.
String serializeImplicitOmitting(PropertyId shorthand, const CSSPropertyValueSet& set) {
  std::vector<const CSSPropertyValue*> v;
  for (PropertyId l : longhandsOf(shorthand)) {
    const CSSPropertyValue* p = set.find(l);
    if (!p || !p->value || (!v.empty() && p->important != v[0]->important)) return String::emptyString();
    v.push_back(p);
  }
  String shared;
  if (sharedWideValue(shorthand, v, &shared)) return shared;
  StringBuilder b;
  for (const CSSPropertyValue* p : v) {
    if (p->implicit || p->value->kind() == CSSValue::Kind::CSSWide) continue;
    if (b.length()) b.append(u' ');
    b.append(p->value->cssText());
  }
  return b.toString();
}

// text-decoration: line, thickness, style, color in that order, each omitted at its initial value; `none` if all are.
String serializeTextDecoration(PropertyId shorthand, const CSSPropertyValueSet& set) {
  std::vector<const CSSPropertyValue*> v;
  for (PropertyId l : longhandsOf(shorthand)) {
    const CSSPropertyValue* p = set.find(l);
    if (!p || !p->value || (!v.empty() && p->important != v[0]->important)) return String::emptyString();
    v.push_back(p);
  }
  String shared;
  if (sharedWideValue(shorthand, v, &shared)) return shared;
  StringBuilder b;
  for (const CSSPropertyValue* p : v) {
    if (isInitialEntry(p->id, *p)) continue;
    if (b.length()) b.append(u' ');
    b.append(p->value->cssText());
  }
  return b.length() ? b.toString() : String("none");
}


// UA sheets: `-internal-auto-base(<auto value>, <base-appearance value>)` as the whole value stays a function whose
// arguments are values of the property (property_parser.cpp does this for properties without a registered parser).
template <PropertyId ID, LonghandParser P>
RefPtr<const CSSValue> uaAware(TokenRange& r, const ParserContext& ctx) {
  if (ctx.isUA()) {
    TokenRange c = r.trimmed();
    if (c.peek().type == TokenType::Function && identEquals(c.peek().value, "-internal-auto-base")) {
      TokenRange args = c.consumeBlock();
      c.consumeWhitespace();
      if (!c.atEnd()) return nullptr;
      CSSValueVector items;
      while (!args.atEnd()) {
        const Token* start = args.begin();
        while (!args.atEnd() && args.peek().type != TokenType::Comma) args.consumeComponentValue();
        TokenRange item = TokenRange(args.base(), start, args.begin()).trimmed();
        if (!args.atEnd()) args.consume();
        RefPtr<const CSSValue> v = item.atEnd() ? nullptr : parseLonghandValue(ID, item, ctx);
        if (!v) return nullptr;
        items.push_back(std::move(v));
      }
      if (items.size() != 2) return nullptr;
      finish(r);
      return CSSFunctionValue::create(FunctionName::InternalAutoBase, std::move(items));
    }
  }
  return P(r, ctx);
}

}  // namespace

void registerFontTextParsers(PropertyParserRegistry& reg) {
  // Chrome-specific grammars.
  reg.setLonghand(PropertyId::TextTransform, &uaAware<PropertyId::TextTransform, &parseTextTransform>);
  reg.setLonghand(PropertyId::WhiteSpaceCollapse, &uaAware<PropertyId::WhiteSpaceCollapse, &parseWhiteSpaceCollapse>);
  reg.setLonghand(PropertyId::TextAlignLast, &uaAware<PropertyId::TextAlignLast, &parseTextAlignLast>);
  reg.setLonghand(PropertyId::TextAutospace, &uaAware<PropertyId::TextAutospace, &parseTextAutospace>);
  reg.setLonghand(PropertyId::TextOverflow, &uaAware<PropertyId::TextOverflow, &parseTextOverflow>);
  reg.setLonghand(PropertyId::TextCombineUpright, &uaAware<PropertyId::TextCombineUpright, &parseTextCombineUpright>);
  reg.setLonghand(PropertyId::TextSpacingTrim, &uaAware<PropertyId::TextSpacingTrim, &parseTextSpacingTrim>);
  reg.setLonghand(PropertyId::TextWrapStyle, &uaAware<PropertyId::TextWrapStyle, &parseTextWrapStyle>);
  reg.setLonghand(PropertyId::TextWrapMode, &uaAware<PropertyId::TextWrapMode, &parseTextWrapMode>);
  reg.setLonghand(PropertyId::RubyPosition, &uaAware<PropertyId::RubyPosition, &parseRubyPosition>);
  reg.setLonghand(PropertyId::BaselineShift, &uaAware<PropertyId::BaselineShift, &parseBaselineShift>);
  reg.setLonghand(PropertyId::AlignmentBaseline, &uaAware<PropertyId::AlignmentBaseline, &parseAlignmentBaseline>);
  reg.setLonghand(PropertyId::DominantBaseline, &uaAware<PropertyId::DominantBaseline, &parseDominantBaseline>);
  reg.setLonghand(PropertyId::TextDecorationThickness, &uaAware<PropertyId::TextDecorationThickness, &parseTextDecorationThickness>);
  reg.setLonghand(PropertyId::TabSize, &uaAware<PropertyId::TabSize, &parseTabSize>);
  reg.setLonghand(PropertyId::TextSizeAdjust, &uaAware<PropertyId::TextSizeAdjust, &parseTextSizeAdjust>);
  reg.setLonghand(PropertyId::MathStyle, &uaAware<PropertyId::MathStyle, &parseMathStyle>);
  reg.setLonghand(PropertyId::MathShift, &uaAware<PropertyId::MathShift, &parseMathShift>);
  reg.setLonghand(PropertyId::WebkitTextCombine, &uaAware<PropertyId::WebkitTextCombine, &parseWebkitTextCombine>);
  reg.setLonghand(PropertyId::Color, &uaAware<PropertyId::Color, &parseColor>);
  reg.setLonghand(PropertyId::TextJustify, &uaAware<PropertyId::TextJustify, &parseTextJustify>);
  reg.setLonghand(PropertyId::FontSynthesisStyle, &uaAware<PropertyId::FontSynthesisStyle, &parseFontSynthesisStyle>);
  reg.setLonghand(PropertyId::RubyOverhang, &uaAware<PropertyId::RubyOverhang, &parseRubyOverhang>);
  reg.setLonghand(PropertyId::TextAlignAll, &uaAware<PropertyId::TextAlignAll, &parseTextAlignAll>);
  // Fonts.
  reg.setLonghand(PropertyId::FontFamily, &uaAware<PropertyId::FontFamily, &parseFontFamily>);
  reg.setLonghand(PropertyId::FontStyle, &uaAware<PropertyId::FontStyle, &parseFontStyle>);
  reg.setLonghand(PropertyId::FontVariantLigatures, &uaAware<PropertyId::FontVariantLigatures, &parseFontVariantLigatures>);
  reg.setLonghand(PropertyId::FontVariantNumeric, &uaAware<PropertyId::FontVariantNumeric, &parseFontVariantNumeric>);
  reg.setLonghand(PropertyId::FontVariantEastAsian, &uaAware<PropertyId::FontVariantEastAsian, &parseFontVariantEastAsian>);
  reg.setLonghand(PropertyId::FontVariantAlternates, &uaAware<PropertyId::FontVariantAlternates, &parseFontVariantAlternates>);
  reg.setLonghand(PropertyId::FontFeatureSettings, &uaAware<PropertyId::FontFeatureSettings, &parseFontFeatureSettings>);
  reg.setLonghand(PropertyId::FontVariationSettings, &uaAware<PropertyId::FontVariationSettings, &parseFontVariationSettings>);
  reg.setLonghand(PropertyId::FontLanguageOverride, &uaAware<PropertyId::FontLanguageOverride, &parseFontLanguageOverride>);
  reg.setLonghand(PropertyId::FontPalette, &uaAware<PropertyId::FontPalette, &parseFontPalette>);
  reg.setLonghand(PropertyId::FontSizeAdjust, &uaAware<PropertyId::FontSizeAdjust, &parseFontSizeAdjust>);
  // Text.
  reg.setLonghand(PropertyId::TextIndent, &uaAware<PropertyId::TextIndent, &parseTextIndent>);
  reg.setLonghand(PropertyId::TextShadow, &uaAware<PropertyId::TextShadow, &parseTextShadow>);
  reg.setLonghand(PropertyId::TextEmphasisStyle, &uaAware<PropertyId::TextEmphasisStyle, &parseTextEmphasisStyle>);
  reg.setLonghand(PropertyId::TextEmphasisPosition, &uaAware<PropertyId::TextEmphasisPosition, &parseTextEmphasisPosition>);
  reg.setLonghand(PropertyId::HyphenateLimitChars, &uaAware<PropertyId::HyphenateLimitChars, &parseHyphenateLimitChars>);
  reg.setLonghand(PropertyId::TextBoxEdge, &uaAware<PropertyId::TextBoxEdge, &parseTextBoxEdge>);
  reg.setLonghand(PropertyId::InitialLetter, &uaAware<PropertyId::InitialLetter, &parseInitialLetter>);
  // Shorthands.
  reg.setShorthand(PropertyId::Font, &parseFontShorthand, &serializeFont);
  reg.setShorthand(PropertyId::FontVariant, &parseFontVariant, &serializeFontVariant);
  reg.setShorthand(PropertyId::FontSynthesis, &parseFontSynthesis, &serializeFontSynthesis);
  reg.setShorthand(PropertyId::TextAlign, &parseTextAlignShorthand, &serializeTextAlign);
  reg.setShorthand(PropertyId::WhiteSpace, &parseWhiteSpace, &serializeWhiteSpace);
  reg.setShorthand(PropertyId::TextWrap, &parseTextWrap, &serializeTextWrap);
  reg.setShorthand(PropertyId::TextBox, &parseTextBox, &serializeTextBox);
  reg.setShorthand(PropertyId::VerticalAlign, &parseVerticalAlign, &serializeVerticalAlign);
  reg.setShorthand(PropertyId::TextEmphasis, nullptr, &serializeImplicitOmitting);
  reg.setShorthand(PropertyId::WebkitTextStroke, nullptr, &serializeImplicitOmitting);
  reg.setShorthand(PropertyId::TextDecoration, nullptr, &serializeTextDecoration);
}

}  // namespace web::css
