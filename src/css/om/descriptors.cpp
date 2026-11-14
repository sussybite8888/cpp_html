#include "css/om/descriptors.h"

#include <cmath>
#include <string>
#include <vector>

#include "base/string_utils.h"
#include "css/om/serialize.h"
#include "css/parser/tokenizer.h"
#include "css/values/consume.h"
#include "css/values/value_grammar.h"

namespace web::css {

namespace {

bool isIdent(const Token& t, std::string_view lower) { return t.type == TokenType::Ident && identEquals(t.value, lower); }

bool anyOf(StringView v, std::initializer_list<std::string_view> names) {
  for (std::string_view n : names)
    if (identEquals(v, n)) return true;
  return false;
}

bool isCSSWide(StringView v) { return anyOf(v, {"initial", "inherit", "unset", "revert", "revert-layer", "default"}); }

bool isGenericFamily(StringView v) {
  return anyOf(v, {"serif", "sans-serif", "cursive", "fantasy", "monospace", "system-ui", "emoji", "math", "fangsong",
                   "ui-serif", "ui-sans-serif", "ui-monospace", "ui-rounded"});
}

// Comma-separated top-level items (empty items are kept so callers can reject them).
std::vector<TokenRange> splitCommas(TokenRange r) {
  std::vector<TokenRange> out;
  r = r.trimmed();
  while (true) {
    const Token* start = r.begin();
    while (!r.atEnd() && r.peek().type != TokenType::Comma) r.consumeComponentValue();
    out.push_back(TokenRange(r.base(), start, r.begin()).trimmed());
    if (r.atEnd()) return out;
    r.consume();
  }
}

// A plain integer token (no unit, no exponent form check needed: the tokenizer marks Integer).
std::optional<long> integerToken(const Token& t) {
  if (t.type != TokenType::Number || t.numericKind != NumericKind::Integer || std::fabs(t.number) > 1e9) return std::nullopt;
  return static_cast<long>(t.number);
}

// <family-name> (Fonts 4 §2.1.1): a string, or a sequence of identifiers joined by single spaces. A lone generic
// family or CSS-wide keyword is not a name. Serializes as an identifier when the name is one, else as a string.
std::optional<String> familyName(TokenRange& r) {
  r.consumeWhitespace();
  const Token& first = r.peek();
  if (first.type == TokenType::String) {
    String name(r.consume().value);
    bool plain = serializeIdentifier(name.view()) == name && !isGenericFamily(name.view()) && !isCSSWide(name.view()) && !name.isEmpty();
    r.consumeWhitespace();
    return plain ? name : serializeString(name.view());
  }
  if (first.type != TokenType::Ident) return std::nullopt;
  std::vector<String> words;
  while (r.peek().type == TokenType::Ident) {
    words.emplace_back(r.consume().value);
    r.consumeWhitespace();
  }
  if (words.size() == 1 && (isGenericFamily(words[0].view()) || isCSSWide(words[0].view()))) return std::nullopt;
  if (words.size() == 1) return serializeIdentifier(words[0].view());
  StringBuilder b;
  for (size_t i = 0; i < words.size(); ++i) {
    if (i) b.append(u' ');
    b.append(words[i]);
  }
  return serializeString(b.releaseString().view());
}

std::optional<String> familyNameOnly(TokenRange r) {
  auto name = familyName(r);
  return name && r.trimmed().atEnd() ? name : std::nullopt;
}

// <symbol> (Counter Styles 3 §2.1): a string or an identifier (images are not accepted by Chrome).
std::optional<String> symbol(TokenRange& r) {
  const Token& t = r.peek();
  if (t.type == TokenType::String) {
    String s = serializeString(t.value);
    r.consumeIncludingWhitespace();
    return s;
  }
  if (t.type == TokenType::Ident && !isCSSWide(t.value)) {
    String s = serializeIdentifier(t.value);
    r.consumeIncludingWhitespace();
    return s;
  }
  return std::nullopt;
}

String numberText(double v) { return serializeNumber(v); }

String join(const std::vector<String>& parts, const char* sep) {
  StringBuilder b;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (i) b.append(sep);
    b.append(parts[i]);
  }
  return b.releaseString();
}

// --- @font-face ---------------------------------------------------------------------------------

std::optional<String> fontFaceSrc(TokenRange value) {
  std::vector<TokenRange> items;
  for (TokenRange item : splitCommas(value))
    if (!item.atEnd()) items.push_back(item);   // Blink skips empty list items (`src: ,url(a),`)
  if (items.empty()) return std::nullopt;
  // CSS Fonts 4 4.3.1 / Blink: a component that fails to parse (bad url, unknown format()/tech(), stray token) is dropped
  // and the rest of the list survives; the descriptor is invalid only when no component is left.
  auto component = [](TokenRange it) -> std::optional<String> {
    StringBuilder b;
    if (it.peek().type == TokenType::Function && identEquals(it.peek().value, "local")) {
      TokenRange args = it.consumeBlock();
      auto name = familyNameOnly(args);
      it.consumeWhitespace();
      if (!name || !it.atEnd()) return std::nullopt;
      // local() always serializes its name as a string.
      String raw = name->startsWith(u"\"") ? *name : serializeString(name->view());
      b.append("local(");
      b.append(raw);
      b.append(u')');
    } else {
      String url;
      const Token& t = it.peek();
      if (t.type == TokenType::Url) {
        url = serializeURL(t.value);
        it.consumeIncludingWhitespace();
      } else if (t.type == TokenType::Function && identEquals(t.value, "url")) {
        TokenRange args = it.consumeBlock().trimmed();
        it.consumeWhitespace();
        if (args.size() != 1 || args.peek().type != TokenType::String) return std::nullopt;
        url = serializeURL(args.peek().value);
      } else {
        return std::nullopt;
      }
      b.append(url);
      bool sawFormat = false, sawTech = false;
      while (!it.atEnd()) {
        const Token& f = it.peek();
        if (f.type != TokenType::Function) return std::nullopt;
        bool isFormat = identEquals(f.value, "format"), isTech = identEquals(f.value, "tech");
        if ((!isFormat && !isTech) || (isFormat && sawFormat) || (isTech && sawTech) || (isFormat && sawTech)) return std::nullopt;
        TokenRange args = it.consumeBlock().trimmed();
        it.consumeWhitespace();
        if (isFormat) {
          sawFormat = true;
          if (args.size() != 1 || (args.peek().type != TokenType::String && args.peek().type != TokenType::Ident)) return std::nullopt;
          if (!isKnownFontFormat(args.peek().value)) return std::nullopt;
          b.append(" format(");
          // An identifier is lowercased, a string keeps the case it was written in.
          b.append(serializeString(args.peek().type == TokenType::Ident ? String(args.peek().value).toLowerASCII().view() : args.peek().value));
          b.append(u')');
        } else {
          sawTech = true;
          std::vector<String> techs;
          for (TokenRange tech : splitCommas(args)) {
            if (tech.size() != 1 || tech.peek().type != TokenType::Ident || !isKnownFontTech(tech.peek().value)) return std::nullopt;
            techs.push_back(String(tech.peek().value).toLowerASCII());
          }
          b.append(" tech(");
          b.append(join(techs, ", "));
          b.append(u')');
        }
      }
    }
    return b.releaseString();
  };
  std::vector<String> out;
  for (TokenRange it : items)
    if (auto c = component(it)) out.push_back(std::move(*c));
  if (out.empty()) return std::nullopt;
  return join(out, ", ");
}

std::optional<String> unicodeRange(TokenRange value) {
  value = value.trimmed();
  if (value.atEnd()) return std::nullopt;
  // The stylesheet is tokenized without <urange> tokens (they only exist after `unicode-range:`): re-tokenize the
  // descriptor's source text with them enabled.
  RefPtr<const TokenizedText> owner = TokenizedText::owning(value);
  if (!owner) return std::nullopt;
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(owner->sourceText(*value.begin(), *(value.end() - 1)), TokenizerOptions{.unicodeRanges = true});
  std::vector<String> out;
  for (TokenRange it : splitCommas(tokens->range())) {
    if (it.size() != 1 || it.peek().type != TokenType::UnicodeRange) return std::nullopt;
    const Token& t = it.peek();
    if (t.urangeStart > t.urangeEnd || t.urangeEnd > 0x10FFFF) return std::nullopt;
    char buf[32];
    if (t.urangeStart == t.urangeEnd) std::snprintf(buf, sizeof buf, "U+%X", t.urangeStart);
    else std::snprintf(buf, sizeof buf, "U+%X-%X", t.urangeStart, t.urangeEnd);
    out.push_back(String(buf));
  }
  return out.empty() ? std::nullopt : std::optional<String>(join(out, ", "));
}

// Runs `parse` over the whole range of numbers/keywords: font-weight, font-stretch, font-style share this shape.
// Fonts 4 section 4.2 `font-weight` descriptor: <font-weight-absolute>{1,2}, where the number may be a math function
// (Chrome: `calc(100 + 200)` is accepted and serialized as the resolved `calc(300)`).
std::optional<String> fontWeight(TokenRange r, const ParserContext& ctx) {
  r = r.trimmed();
  if (r.size() == 1 && r.peek().type == TokenType::Ident) {
    if (isIdent(r.peek(), "normal")) return String("normal");
    if (isIdent(r.peek(), "bold")) return String("bold");
    return std::nullopt;
  }
  std::vector<String> nums;
  while (!r.atEnd() && nums.size() < 3) {
    if (r.peek().type == TokenType::Function) {
      ValueRange range;
      range.min = 1;
      range.max = 1000;
      RefPtr<const CSSValue> v = consume::number(r, ctx, range);
      if (!v) return std::nullopt;
      r.consumeWhitespace();
      nums.push_back(v->cssText());
      continue;
    }
    const Token& t = r.consumeIncludingWhitespace();
    if (t.type != TokenType::Number || t.number < 1 || t.number > 1000) return std::nullopt;
    nums.push_back(numberText(t.number));
  }
  if (!r.atEnd() || nums.empty() || nums.size() > 2) return std::nullopt;
  return join(nums, " ");
}

std::optional<String> fontStretch(TokenRange r) {
  r = r.trimmed();
  if (r.size() == 1 && r.peek().type == TokenType::Ident) {
    StringView v = r.peek().value;
    if (anyOf(v, {"normal", "ultra-condensed", "extra-condensed", "condensed", "semi-condensed", "semi-expanded", "expanded",
                  "extra-expanded", "ultra-expanded"}))
      return String(v).toLowerASCII();
    return std::nullopt;
  }
  std::vector<String> nums;
  while (!r.atEnd() && nums.size() < 3) {
    const Token& t = r.consumeIncludingWhitespace();
    if (t.type != TokenType::Percentage || t.number < 0) return std::nullopt;
    nums.push_back(numberText(t.number) + "%");
  }
  if (!r.atEnd() || nums.empty() || nums.size() > 2) return std::nullopt;
  return join(nums, " ");
}

// `oblique` takes one or two angles; Blink checks the number against [-90, 90] whatever the unit and prints the unit as
// written, except that a lone `0deg` is just `normal`.
std::optional<String> fontStyle(TokenRange r) {
  r = r.trimmed();
  const Token& first = r.consumeIncludingWhitespace();
  if (first.type != TokenType::Ident) return std::nullopt;
  if (anyOf(first.value, {"normal", "italic"})) return r.atEnd() ? std::optional<String>(String(first.value).toLowerASCII()) : std::nullopt;
  if (!isIdent(first, "oblique")) return std::nullopt;
  if (r.atEnd()) return String("oblique");
  std::vector<String> angles;
  std::vector<double> numbers;
  while (!r.atEnd() && angles.size() < 3) {
    const Token& t = r.consumeIncludingWhitespace();
    if (t.type != TokenType::Dimension || !anyOf(t.unit, {"deg", "grad", "rad", "turn"}) || t.number < -90 || t.number > 90) return std::nullopt;
    angles.push_back(numberText(t.number) + String(t.unit).toLowerASCII());
    numbers.push_back(t.number);
  }
  if (!r.atEnd() || angles.size() > 2) return std::nullopt;
  if (angles.size() == 1 && numbers[0] == 0 && angles[0].endsWith(u"deg")) return String("normal");
  return String("oblique ") + join(angles, " ");
}

std::optional<String> keywordFrom(TokenRange r, std::initializer_list<std::string_view> allowed) {
  r = r.trimmed();
  if (r.size() != 1 || r.peek().type != TokenType::Ident || !anyOf(r.peek().value, allowed)) return std::nullopt;
  return String(r.peek().value).toLowerASCII();
}

// <feature-tag-value> = <string> [<integer [0,∞]> | on | off]?  (Fonts 4 §7.1 font-feature-settings): the value 1
// is the default and not printed.
std::optional<String> featureSettings(TokenRange value, bool variation) {
  if (auto n = keywordFrom(value, {"normal"})) return n;
  std::vector<String> out;
  for (TokenRange it : splitCommas(value)) {
    const Token& tag = it.consumeIncludingWhitespace();
    if (tag.type != TokenType::String || tag.value.size() != 4) return std::nullopt;
    for (char16_t c : tag.value)
      if (c < 0x20 || c > 0x7E) return std::nullopt;
    String text = serializeString(tag.value);
    if (variation) {
      double number = 1;   // an omitted value is 1
      if (!it.atEnd()) {
        const Token& v = it.consumeIncludingWhitespace();
        if (v.type != TokenType::Number || !it.atEnd()) return std::nullopt;
        number = v.number;
      }
      text = text + " " + numberText(number);
    } else if (!it.atEnd()) {
      const Token& v = it.consumeIncludingWhitespace();
      if (!it.atEnd()) return std::nullopt;
      long n = 1;
      if (isIdent(v, "on")) n = 1;
      else if (isIdent(v, "off")) n = 0;
      else if (auto i = integerToken(v)) n = *i;
      else return std::nullopt;
      if (n != 1) text = text + " " + String(std::to_string(n).c_str());
    }
    out.push_back(std::move(text));
  }
  return out.empty() ? std::nullopt : std::optional<String>(join(out, ", "));
}

// <percentage [0,∞]> (math functions allowed, serialized as css-values does), optionally `normal`.
std::optional<String> percentageDescriptor(TokenRange r, bool allowNormal, const ParserContext& ctx) {
  r = r.trimmed();
  if (allowNormal)
    if (auto n = keywordFrom(r, {"normal"})) return n;
  ValueRange range;
  range.min = 0;
  RefPtr<const CSSValue> v = consume::percentage(r, ctx, range);
  r.consumeWhitespace();
  if (!v || !r.atEnd()) return std::nullopt;
  return v->cssText();
}

// --- @counter-style ---------------------------------------------------------------------------

bool counterStyleName(TokenRange& r, String& out, bool allowNone) {
  const Token& t = r.peek();
  if (t.type != TokenType::Ident || isCSSWide(t.value) || (!allowNone && isIdent(t, "none"))) return false;
  out = serializeIdentifier(t.value);
  r.consumeIncludingWhitespace();
  return true;
}

std::optional<String> counterStyleDescriptor(std::string_view name, TokenRange value) {
  value = value.trimmed();
  if (name == "system") {
    const Token& kw = value.consumeIncludingWhitespace();
    if (kw.type != TokenType::Ident) return std::nullopt;
    if (anyOf(kw.value, {"cyclic", "numeric", "alphabetic", "symbolic", "additive"})) return value.atEnd() ? std::optional<String>(String(kw.value).toLowerASCII()) : std::nullopt;
    if (identEquals(kw.value, "fixed")) {
      long first = 1;
      if (!value.atEnd()) {
        auto i = integerToken(value.consumeIncludingWhitespace());
        if (!i || !value.atEnd()) return std::nullopt;
        first = *i;
      }
      return String("fixed ") + String(std::to_string(first).c_str());
    }
    if (identEquals(kw.value, "extends")) {
      String n;
      if (!counterStyleName(value, n, false) || !value.atEnd()) return std::nullopt;
      return String("extends ") + n;
    }
    return std::nullopt;
  }
  if (name == "symbols") {
    std::vector<String> parts;
    while (!value.atEnd()) {
      auto s = symbol(value);
      if (!s) return std::nullopt;
      parts.push_back(*s);
    }
    return parts.empty() ? std::nullopt : std::optional<String>(join(parts, " "));
  }
  if (name == "additive-symbols") {
    std::vector<String> out;
    long previous = -1;
    for (TokenRange it : splitCommas(value)) {
      std::optional<long> weight;
      std::optional<String> sym;
      for (int k = 0; k < 2 && !it.atEnd(); ++k) {
        if (it.peek().type == TokenType::Number && !weight) {
          weight = integerToken(it.consumeIncludingWhitespace());
          if (!weight || *weight < 0) return std::nullopt;
        } else if (!sym) {
          sym = symbol(it);
          if (!sym) return std::nullopt;
        }
      }
      if (!weight || !sym || !it.atEnd()) return std::nullopt;
      if (previous >= 0 && *weight >= previous) return std::nullopt;   // strictly descending weights
      previous = *weight;
      out.push_back(String(std::to_string(*weight).c_str()) + " " + *sym);
    }
    return join(out, ", ");
  }
  if (name == "negative") {
    auto a = symbol(value);
    if (!a) return std::nullopt;
    if (value.atEnd()) return a;
    auto b = symbol(value);
    return b && value.atEnd() ? std::optional<String>(*a + " " + *b) : std::nullopt;
  }
  if (name == "prefix" || name == "suffix") {
    auto s = symbol(value);
    return s && value.atEnd() ? s : std::nullopt;
  }
  if (name == "range") {
    if (auto a = keywordFrom(value, {"auto"})) return a;
    std::vector<String> out;
    for (TokenRange it : splitCommas(value)) {
      const Token& lo = it.consumeIncludingWhitespace();
      const Token& hi = it.consumeIncludingWhitespace();
      bool loInf = isIdent(lo, "infinite"), hiInf = isIdent(hi, "infinite");
      auto loN = integerToken(lo), hiN = integerToken(hi);
      if ((!loInf && !loN) || (!hiInf && !hiN) || !it.atEnd()) return std::nullopt;
      if (!loInf && !hiInf && *loN > *hiN) return std::nullopt;   // lower <= upper
      out.push_back((loInf ? String("infinite") : String(std::to_string(*loN).c_str())) + " " +
                    (hiInf ? String("infinite") : String(std::to_string(*hiN).c_str())));
    }
    return out.empty() ? std::nullopt : std::optional<String>(join(out, ", "));
  }
  if (name == "pad") {
    std::optional<long> length;
    std::optional<String> sym;
    for (int k = 0; k < 2 && !value.atEnd(); ++k) {
      if (value.peek().type == TokenType::Number && !length) {
        length = integerToken(value.consumeIncludingWhitespace());
        if (!length || *length < 0) return std::nullopt;
      } else if (!sym) {
        sym = symbol(value);
        if (!sym) return std::nullopt;
      }
    }
    if (!length || !sym || !value.atEnd()) return std::nullopt;
    return String(std::to_string(*length).c_str()) + " " + *sym;
  }
  if (name == "fallback") {
    String n;
    return counterStyleName(value, n, false) && value.atEnd() ? std::optional<String>(n) : std::nullopt;
  }
  if (name == "speak-as") {
    if (auto k = keywordFrom(value, {"auto", "bullets", "numbers", "words", "spell-out"})) return k;
    String n;
    return counterStyleName(value, n, false) && value.atEnd() ? std::optional<String>(n) : std::nullopt;
  }
  return std::nullopt;
}

// --- @property --------------------------------------------------------------------------------------

struct SyntaxComponent {
  std::string type;     // "length", ...; empty for a literal identifier
  String ident;         // the literal
  char multiplier = 0;  // '+' or '#'
};

bool knownSyntaxType(const std::string& t) {
  static const char* const kTypes[] = {"length", "number", "percentage", "length-percentage", "color", "image", "url", "integer",
                                       "angle", "time", "resolution", "transform-function", "custom-ident", "transform-list", "string"};
  for (const char* k : kTypes)
    if (t == k) return true;
  return false;
}

// CSS Properties and Values 1 §5.1 syntax strings: `*`, or components joined by `|`.
bool parseSyntax(StringView text, bool& universal, std::vector<SyntaxComponent>& comps) {
  universal = false;
  size_t b = 0, e = text.size();
  auto isWs = [](char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; };
  while (b < e && isWs(text[b])) ++b;
  while (e > b && isWs(text[e - 1])) --e;
  if (b == e) return false;
  StringView s = text.substr(b, e - b);
  if (s == u"*") {
    universal = true;
    return true;
  }
  size_t pos = 0;
  while (true) {
    while (pos < s.size() && isWs(s[pos])) ++pos;
    SyntaxComponent c;
    if (pos < s.size() && s[pos] == '<') {
      size_t close = s.find(u'>', pos);
      if (close == StringView::npos) return false;
      for (size_t i = pos + 1; i < close; ++i) {
        if (s[i] >= 0x80) return false;
        c.type.push_back(static_cast<char>(s[i]));
      }
      if (!knownSyntaxType(c.type)) return false;
      pos = close + 1;
      if (pos < s.size() && (s[pos] == '+' || s[pos] == '#')) {
        c.multiplier = static_cast<char>(s[pos++]);
        if (c.type == "transform-list") return false;
      }
    } else {
      size_t start = pos;
      while (pos < s.size() && s[pos] != '|' && !isWs(s[pos])) ++pos;
      if (pos == start) return false;
      StringView word = s.substr(start, pos - start);
      // <custom-ident>: not a CSS-wide keyword and a valid identifier.
      if (isCSSWide(word) || word[0] == '<' || word[0] == '*') return false;
      c.ident = String(word);
      for (char16_t ch : word)
        if (!(ch == '-' || ch == '_' || ch >= 0x80 || (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'))) return false;
      if (word[0] >= '0' && word[0] <= '9') return false;
    }
    comps.push_back(std::move(c));
    while (pos < s.size() && isWs(s[pos])) ++pos;
    if (pos == s.size()) return true;
    if (s[pos] != '|') return false;
    ++pos;
    if (pos == s.size()) return false;
  }
}

// Properties and Values 1 §2.1: the initial value cannot depend on anything but itself. Chrome rejects font-relative
// and container units, var()/env()/attr() and a CSS-wide keyword as the whole value; viewport units are fine.
bool computationallyIndependent(TokenRange value) {
  value = value.trimmed();
  if (value.size() == 1 && value.peek().type == TokenType::Ident && isCSSWide(value.peek().value)) return false;
  for (const Token* t = value.begin(); t != value.end(); ++t) {
    if (t->type == TokenType::Function && anyOf(t->value, {"var", "env", "attr", "if"})) return false;
    if (t->type == TokenType::Dimension &&
        anyOf(t->unit, {"em", "rem", "ex", "rex", "cap", "rcap", "ch", "rch", "ic", "ric", "lh", "rlh", "cqw", "cqh", "cqi", "cqb", "cqmin", "cqmax"}))
      return false;
  }
  return true;
}

// --- feature values ---------------------------------------------------------------------------------

}  // namespace

bool isKnownFontFormat(StringView v) {
  String lower = String(v).toLowerASCII();
  v = lower.view();
  return anyOf(v, {"collection", "embedded-opentype", "opentype", "svg", "truetype", "woff", "woff2", "opentype-variations",
                   "truetype-variations", "woff-variations", "woff2-variations"});
}

bool isKnownFontTech(StringView v) {
  return anyOf(v, {"features-opentype", "features-aat", "color-colrv0", "color-colrv1", "color-sbix", "color-cbdt", "variations", "palettes"});
}

bool validCounterStyleRuleName(StringView name) {
  return !anyOf(name, {"none", "decimal", "disc", "circle", "square", "disclosure-open", "disclosure-closed"}) && !isCSSWide(name);
}

bool validKeyframesName(StringView name, bool isString) {
  if (isString) return true;
  return !anyOf(name, {"none", "initial", "inherit", "unset", "default"});
}

String normalizeFontFamilyList(TokenRange r) {
  std::vector<String> out;
  for (TokenRange it : splitCommas(r)) {
    auto name = familyNameOnly(it);
    if (!name) return String();
    out.push_back(*name);
  }
  return out.empty() ? String() : join(out, ", ");
}

bool validPropertySyntax(StringView syntax) {
  bool universal;
  std::vector<SyntaxComponent> comps;
  return parseSyntax(syntax, universal, comps);
}

bool validPropertyInitialValue(StringView syntax, TokenRange value, const ParserContext& ctx) {
  bool universal;
  std::vector<SyntaxComponent> comps;
  if (!parseSyntax(syntax, universal, comps)) return false;
  value = value.trimmed();
  if (universal) return true;
  if (value.atEnd() || !computationallyIndependent(value)) return false;
  // The syntax string is a value definition: `<length>+`, `a | <color>`, ... (idents are case-sensitive here).
  std::string def;
  for (size_t i = 0; i < comps.size(); ++i) {
    if (i) def += " | ";
    if (comps[i].type.empty()) def += comps[i].ident.toUtf8();
    else def += "<" + comps[i].type + ">" + (comps[i].multiplier ? std::string(1, comps[i].multiplier) : std::string());
  }
  RefPtr<const ValueGrammar> grammar = ValueGrammar::compile(def);
  if (!grammar || !grammar->valid() || !grammar->unresolvedReferences().empty()) return true;   // a type this engine cannot check
  if (!grammar->parse(value, ctx)) return false;
  // Literal identifiers match exactly (Properties and Values 1 §5: "ident ... case-sensitively").
  if (value.size() == 1 && value.peek().type == TokenType::Ident) {
    bool literalOnly = true, matchesLiteral = false;
    for (const SyntaxComponent& c : comps) {
      if (c.type.empty()) matchesLiteral |= c.ident == String(value.peek().value);
      else literalOnly = false;
    }
    if (literalOnly && !matchesLiteral) return false;
  }
  return true;
}

std::optional<String> normalizeFeatureValues(std::string_view type, TokenRange value) {
  value = value.trimmed();
  std::vector<String> nums;
  while (!value.atEnd()) {
    auto i = integerToken(value.consumeIncludingWhitespace());
    if (!i || *i < 0) return std::nullopt;
    nums.push_back(String(std::to_string(*i).c_str()));
  }
  size_t n = nums.size();
  if (type == "styleset") {
    if (n == 0 || n > 20) return std::nullopt;
  } else if (type == "character-variant") {
    if (n == 0 || n > 2) return std::nullopt;
  } else if (n != 1) {
    return std::nullopt;
  }
  return join(nums, " ");
}

bool allowedInPositionTry(std::string_view p) {
  static const char* const kExact[] = {"top", "left", "right", "bottom", "inset", "inset-block", "inset-block-start", "inset-block-end",
                                       "inset-inline", "inset-inline-start", "inset-inline-end", "margin", "margin-top", "margin-left",
                                       "margin-right", "margin-bottom", "margin-block", "margin-block-start", "margin-block-end",
                                       "margin-inline", "margin-inline-start", "margin-inline-end", "width", "height", "min-width",
                                       "min-height", "max-width", "max-height", "block-size", "inline-size", "min-block-size",
                                       "min-inline-size", "max-block-size", "max-inline-size", "align-self", "justify-self", "place-self",
                                       "position-anchor", "position-area"};
  for (const char* k : kExact)
    if (p == k) return true;
  return false;
}

std::span<const std::string_view> descriptorOrder(std::string_view atRule) {
  static constexpr std::string_view kCounter[] = {"system", "symbols", "additive-symbols", "negative", "prefix", "suffix", "pad", "range", "fallback", "speak-as"};
  static constexpr std::string_view kProperty[] = {"syntax", "inherits", "initial-value"};
  static constexpr std::string_view kPalette[] = {"font-family", "base-palette", "override-colors"};
  static constexpr std::string_view kTransition[] = {"navigation", "types"};
  if (atRule == "counter-style") return kCounter;
  if (atRule == "property") return kProperty;
  if (atRule == "font-palette-values") return kPalette;
  if (atRule == "view-transition") return kTransition;
  return {};
}

std::optional<NormalizedDescriptor> normalizeDescriptor(std::string_view atRule, StringView rawName, TokenRange value,
                                                        bool important, const ParserContext& ctx) {
  if (important) return std::nullopt;   // descriptors have no priority (Syntax 3 §5.4.6 + Fonts 4 §4)
  String lower = String(rawName).toLowerASCII();
  std::string name = lower.toUtf8();
  value = value.trimmed();
  auto done = [&](std::string_view stored, std::optional<String> text) -> std::optional<NormalizedDescriptor> {
    if (!text) return std::nullopt;
    return NormalizedDescriptor{AtomicString(String::fromLatin1(stored)), std::move(*text)};
  };
  if (value.atEnd() && atRule != "property") return std::nullopt;
  if (atRule == "font-face") {
    if (name == "font-family") return done(name, familyNameOnly(value));
    if (name == "src") return done(name, fontFaceSrc(value));
    if (name == "unicode-range") return done(name, unicodeRange(value));
    if (name == "font-weight") return done(name, fontWeight(value, ctx));
    if (name == "font-style") return done(name, fontStyle(value));
    if (name == "font-stretch" || name == "font-width") return done("font-stretch", fontStretch(value));
    if (name == "font-display") return done(name, keywordFrom(value, {"auto", "block", "swap", "fallback", "optional"}));
    if (name == "font-feature-settings") return done(name, featureSettings(value, false));
    if (name == "font-variation-settings") return done(name, featureSettings(value, true));
    if (name == "font-variant") return done(name, keywordFrom(value, {"normal", "small-caps"}));   // only the CSS2 values
    if (name == "size-adjust") return done(name, percentageDescriptor(value, false, ctx));
    if (name == "ascent-override" || name == "descent-override" || name == "line-gap-override") return done(name, percentageDescriptor(value, true, ctx));
    return std::nullopt;
  }
  if (atRule == "counter-style") return done(name, counterStyleDescriptor(name, value));
  if (atRule == "font-palette-values") {
    if (name == "font-family") {
      String list = normalizeFontFamilyList(value);
      return list.isEmpty() ? std::nullopt : done(name, list);
    }
    if (name == "base-palette") {
      if (auto k = keywordFrom(value, {"light", "dark"})) return done(name, k);
      if (value.size() == 1) {
        auto i = integerToken(value.peek());
        if (i && *i >= 0) return done(name, String(std::to_string(*i).c_str()));
      }
      return std::nullopt;
    }
    if (name == "override-colors") {
      std::vector<String> out;
      for (TokenRange it : splitCommas(value)) {
        auto index = integerToken(it.consumeIncludingWhitespace());
        if (!index || *index < 0) return std::nullopt;
        RefPtr<const CSSValue> color = consume::color(it, ctx);
        it.consumeWhitespace();
        if (!color || !it.atEnd() || color->cssText().equalsIgnoringASCIICase(u"currentcolor")) return std::nullopt;
        out.push_back(String(std::to_string(*index).c_str()) + " " + color->cssText());
      }
      return done(name, join(out, ", "));
    }
    return std::nullopt;
  }
  if (atRule == "view-transition") {
    if (name == "navigation") return done(name, keywordFrom(value, {"auto", "none"}));
    if (name == "types") {
      if (auto none = keywordFrom(value, {"none"})) return done(name, none);
      std::vector<String> idents;
      while (!value.atEnd()) {
        const Token& t = value.consumeIncludingWhitespace();
        if (t.type != TokenType::Ident || isCSSWide(t.value) || isIdent(t, "none")) return std::nullopt;
        idents.push_back(serializeIdentifier(t.value));
      }
      return idents.empty() ? std::nullopt : done(name, join(idents, " "));
    }
    return std::nullopt;
  }
  return std::nullopt;
}

}  // namespace web::css
