// css-parsing-tests conformance runner (tests/data/css-parsing-tests, 2021 CSS
// Syntax 3 CRD shapes; README.rst there documents the JSON representation).
//
//   css_parsing_runner <corpus-dir> [--min-pass N] [--min-pass-file F] [--suite name]... [--verbose]
//
// Every *.json suite is a flat array of (input, expected) pairs. The runner
// drives css::TokenizedText, the css/parser algorithms, parseAnPlusB and
// parseColor, builds the suite's expected JSON shape with its own
// ParserHandler, and compares with JsonValue equality. Prints
// "css-<suite>: pass/total (pct%)" per suite, then "css-syntax" (all
// non-color suites), "css-color" and "css: overall". --min-pass-file reads
// tests/conformance/css_parsing/threshold.txt: one "<suite> >= pct" line per
// suite plus "syntax", "color" and "overall" (framework/threshold.h); a
// missing key is a usage error (exit 2). Exit 1 when a floor is not met.
//
// The corpus predates the 2023 nesting changes and keeps untrimmed
// declaration values and 2-character match tokens ("~=", "||"); the runner
// reconstructs those shapes from the token stream (whitespace around values,
// adjacent delims), which the engine itself never needs.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "base/string_utils.h"
#include "base/utf.h"
#include "css/selectors/selector.h"   // NthData (an_plus_b.h) needs the complete SelectorList
#include "css/parser/parser.h"
#include "css/parser/tokenizer.h"
#include "css/values/color_parser.h"
#include "framework/threshold.h"

using namespace web;
using namespace web::css;

namespace {

std::string utf8(StringView s) { return String(s).toUtf8(); }

// The numeric part of a numeric token as written ("+.5e3" of "+.5e3px").
std::string numberRepr(const TokenizedText& text, const Token& t) {
  StringView s = text.sourceText(t);
  size_t i = 0;
  auto digits = [&] { while (i < s.size() && isASCIIDigit(s[i])) ++i; };
  if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
  digits();
  if (i + 1 < s.size() && s[i] == '.' && isASCIIDigit(s[i + 1])) { ++i; digits(); }
  if (i + 1 < s.size() && (s[i] == 'e' || s[i] == 'E')) {
    size_t j = i + 1;
    if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
    if (j < s.size() && isASCIIDigit(s[j])) { i = j; digits(); }
  }
  return utf8(s.substr(0, i));
}

class Converter {
 public:
  explicit Converter(const TokenizedText& t) : text_(t) {}

  JsonValue list(TokenRange r) {
    JsonValue out = JsonValue::array();
    while (!r.atEnd()) {
      const Token& t = r.peek();
      out.push(one(r));
      if (const char* e = eofError(t)) out.push(JsonValue(JsonValue::Array{"error", e}));
    }
    return out;
  }

  // The corpus reports tokenizer parse errors for strings and urls cut off by EOF; recover them from the source.
  const char* eofError(const Token& t) const {
    if (t.offset + t.length != text_.source().length() || (t.type != TokenType::String && t.type != TokenType::Url)) return nullptr;
    StringView s = text_.sourceText(t);
    char16_t close = t.type == TokenType::Url ? u')' : s[0];
    size_t slashes = 0;
    while (s.size() >= slashes + 2 && s[s.size() - 2 - slashes] == '\\') ++slashes;
    bool closed = s.size() >= 2 && s.back() == close && slashes % 2 == 0;
    return closed ? nullptr : t.type == TokenType::Url ? "eof-in-url" : "eof-in-string";
  }

  // One component value at the cursor (README "Component values").
  JsonValue one(TokenRange& r) {
    const Token& t = r.peek();
    auto arr = [](std::initializer_list<JsonValue> items) { return JsonValue(JsonValue::Array(items)); };
    auto block = [&](const char* kind, const std::string* name) {
      JsonValue a = JsonValue::array();
      a.push(kind);
      if (name) a.push(*name);
      JsonValue inside = list(r.consumeBlock());
      for (JsonValue& v : inside.asArray()) a.push(std::move(v));
      return a;
    };
    const char* numType = t.numericKind == NumericKind::Integer ? "integer" : "number";
    switch (t.type) {
      case TokenType::Function: {
        std::string name = utf8(t.value);
        return block("function", &name);
      }
      case TokenType::LeftParen: return block("()", nullptr);
      case TokenType::LeftBracket: return block("[]", nullptr);
      case TokenType::LeftBrace: return block("{}", nullptr);
      default: break;
    }
    r.consume();
    switch (t.type) {
      case TokenType::Ident: return arr({"ident", utf8(t.value)});
      case TokenType::AtKeyword: return arr({"at-keyword", utf8(t.value)});
      case TokenType::Hash: return arr({"hash", utf8(t.value), t.hashType == HashType::Id ? "id" : "unrestricted"});
      case TokenType::String: return arr({"string", utf8(t.value)});
      case TokenType::BadString: return arr({"error", "bad-string"});
      case TokenType::Url: return arr({"url", utf8(t.value)});
      case TokenType::BadUrl: return arr({"error", "bad-url"});
      case TokenType::Number: return arr({"number", numberRepr(text_, t), t.number, numType});
      case TokenType::Percentage: return arr({"percentage", numberRepr(text_, t), t.number, numType});
      case TokenType::Dimension: return arr({"dimension", numberRepr(text_, t), t.number, numType, utf8(t.unit)});
      case TokenType::UnicodeRange: return arr({"unicode-range", static_cast<double>(t.urangeStart), static_cast<double>(t.urangeEnd)});
      case TokenType::Whitespace: return JsonValue(" ");
      case TokenType::CDO: return JsonValue("<!--");
      case TokenType::CDC: return JsonValue("-->");
      case TokenType::Colon: return JsonValue(":");
      case TokenType::Semicolon: return JsonValue(";");
      case TokenType::Comma: return JsonValue(",");
      case TokenType::RightParen: return arr({"error", ")"});
      case TokenType::RightBracket: return arr({"error", "]"});
      case TokenType::RightBrace: return arr({"error", "}"});
      case TokenType::Delim: {
        // The corpus keeps CSS 2.1 match tokens: "~=" "|=" "^=" "$=" "*=" and "||".
        const Token& n = r.peek();
        bool adjacent = n.type == TokenType::Delim && n.offset == t.offset + t.length;
        if (adjacent && n.delim == '=' && std::strchr("~|^$*", static_cast<int>(t.delim))) {
          r.consume();
          return JsonValue(std::string(1, static_cast<char>(t.delim)) + "=");
        }
        if (adjacent && t.delim == '|' && n.delim == '|') {
          r.consume();
          return JsonValue("||");
        }
        std::u16string s;
        appendUtf16(s, t.delim);
        return JsonValue(utf8(s));
      }
      default: return JsonValue();
    }
  }

 private:
  const TokenizedText& text_;
};

// Builds README "Rules and declarations" shapes; at-rule and qualified-rule blocks stay raw.
class JsonHandler final : public ParserHandler {
 public:
  explicit JsonHandler(const TokenizedText& t) : conv_(t) {}
  AtRuleBlock startAtRule(StringView name, TokenRange prelude, bool, bool) override {
    pending_ = JsonValue(JsonValue::Array{"at-rule", utf8(name), conv_.list(prelude), JsonValue()});
    return AtRuleBlock::Ignore;
  }
  void endAtRule() override { out.push(std::move(pending_)); }
  bool startQualifiedRule(TokenRange prelude, bool) override {
    pending_ = JsonValue(JsonValue::Array{"qualified rule", conv_.list(prelude)});
    qualified_ = true;
    return false;
  }
  void endQualifiedRule() override {}
  void ignoredBlock(TokenRange contents) override {
    if (qualified_) {
      pending_.push(conv_.list(contents));
      out.push(std::move(pending_));
      qualified_ = false;
    } else {
      pending_.asArray()[3] = conv_.list(contents);
    }
  }
  void declaration(StringView name, TokenRange value, bool important, uint32_t) override {
    // The corpus keeps the whitespace after ':' and before '!important' (and trailing whitespace).
    const Token* b = value.begin();
    const Token* e = value.end();
    while (b > value.base() && b[-1].type == TokenType::Whitespace) --b;
    while (e->type == TokenType::Whitespace) ++e;
    out.push(JsonValue(JsonValue::Array{"declaration", utf8(name), conv_.list(TokenRange(value.base(), b, e)), important}));
  }
  void parseError(uint32_t, const char* what) override { out.push(JsonValue(JsonValue::Array{"error", what})); }
  JsonValue out = JsonValue::array();

 private:
  Converter conv_;
  JsonValue pending_;
  bool qualified_ = false;
};

RefPtr<const TokenizedText> tokenize(const std::string& s) {
  return TokenizedText::tokenize(utf8ToUtf16(s), TokenizerOptions{true});
}

JsonValue firstOr(const JsonValue& items, JsonValue fallback) { return items.size() ? items[0] : fallback; }

JsonValue runCase(const std::string& suite, const JsonValue& input) {
  if (suite == "stylesheet_bytes") {
    std::string bytes;
    const std::string& raw = input.get("css_bytes").asString();
    for (size_t i = 0; i < raw.size();) bytes.push_back(static_cast<char>(decodeUtf8(raw, i) & 0xFF));
    std::string used;
    String text = decodeStylesheet(ByteSpan(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()),
                                   input.get("protocol_encoding").asString(std::string()),
                                   input.get("environment_encoding").asString(std::string()), &used);
    auto t = TokenizedText::tokenize(text.view(), TokenizerOptions{true});
    JsonHandler h(*t);
    parseStylesheet(*t, h);
    return JsonValue(JsonValue::Array{h.out, toASCIILowerString(used)});
  }
  auto t = tokenize(input.asString());
  JsonHandler h(*t);
  Converter conv(*t);
  if (suite == "component_value_list") return conv.list(t->range());
  if (suite == "one_component_value") {
    TokenRange r = t->range().trimmed();
    if (r.atEnd()) return JsonValue(JsonValue::Array{"error", "empty"});
    JsonValue v = conv.one(r);
    return r.trimmed().atEnd() ? v : JsonValue(JsonValue::Array{"error", "extra-input"});
  }
  if (suite == "declaration_list") return parseDeclarationList(t->range(), h), h.out;
  if (suite == "blocks_contents") return parseBlockContents(t->range(), h), h.out;
  if (suite == "rule_list") return parseRuleList(t->range(), h, false), h.out;
  if (suite == "stylesheet") return parseStylesheet(*t, h), h.out;
  if (suite == "one_declaration") return parseSingleDeclaration(t->range(), h), firstOr(h.out, JsonValue());
  if (suite == "one_rule") return parseSingleRule(t->range(), h), firstOr(h.out, JsonValue());
  if (suite == "An+B") {
    TokenRange r = t->range();
    auto nth = parseAnPlusB(r);
    r.consumeWhitespace();
    if (!nth || !r.atEnd()) return JsonValue();
    return JsonValue(JsonValue::Array{nth->a, nth->b});
  }
  if (suite.rfind("color_", 0) == 0) {
    TokenRange r = t->range();
    auto color = parseColor(r, ParserContext{});
    r.consumeWhitespace();
    if (!color || !r.atEnd()) return JsonValue();
    return JsonValue(color->cssText().toUtf8());
  }
  return JsonValue("<unknown suite>");
}

struct Tally {
  int pass = 0, total = 0;
  double pct() const { return total ? 100.0 * pass / total : 0; }
  void add(const Tally& o) { pass += o.pass; total += o.total; }
};

const char* const kSuites[] = {"component_value_list", "one_component_value", "declaration_list", "blocks_contents",
                               "one_declaration", "one_rule", "rule_list", "stylesheet", "stylesheet_bytes", "An+B",
                               "color_keywords_3", "color_keywords_4", "color_hexadecimal_3", "color_hexadecimal_4",
                               "color_hsl_3", "color_hsl_4", "color_hwb_4", "color_function_4", "color_functions_5",
                               "color_lab_4", "color_lch_4", "color_oklab_4", "color_oklch_4"};

}  // namespace

int main(int argc, char** argv) {
  std::string dir, minPassFile;
  double minPass = -1;
  bool verbose = false;
  std::vector<std::string> suites;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--min-pass") && i + 1 < argc) minPass = std::atof(argv[++i]);
    else if (!std::strcmp(argv[i], "--min-pass-file") && i + 1 < argc) minPassFile = argv[++i];
    else if (!std::strcmp(argv[i], "--suite") && i + 1 < argc) suites.push_back(argv[++i]);
    else if (!std::strcmp(argv[i], "--verbose")) verbose = true;
    else if (argv[i][0] != '-' && dir.empty()) dir = argv[i];
    else {
      std::fprintf(stderr, "unknown option %s\n", argv[i]);
      return 2;
    }
  }
  if (dir.empty()) {
    std::fprintf(stderr, "usage: css_parsing_runner <corpus-dir> [--min-pass N] [--min-pass-file F] [--suite name]... [--verbose]\n");
    return 2;
  }
  if (suites.empty()) suites.assign(std::begin(kSuites), std::end(kSuites));
  std::map<std::string, double> floors;
  if (!minPassFile.empty() && !testing::readThresholdFile(minPassFile, floors)) {
    std::fprintf(stderr, "css_parsing_runner: cannot read %s\n", minPassFile.c_str());
    return 2;
  }
  int status = 0;
  auto check = [&](const std::string& key, const Tally& t) {
    std::printf("css-%s: %d/%d (%.2f%%)\n", key.c_str(), t.pass, t.total, t.pct());
    double floor = minPass;
    if (!minPassFile.empty()) {
      auto it = floors.find(key);
      if (it == floors.end()) {
        std::fprintf(stderr, "%s: no \"%s >= N\" line\n", minPassFile.c_str(), key.c_str());
        status = 2;
        return;
      }
      floor = std::max(floor, it->second);
    }
    if (!testing::meetsThreshold(t.pct(), floor)) {
      std::printf("css-%s: below threshold %.2f%%\n", key.c_str(), floor);
      if (status == 0) status = 1;
    }
  };
  Tally syntax, color;
  for (const std::string& suite : suites) {
    std::string path = dir + "/" + suite + ".json", err;
    std::optional<std::string> text = readTextFile(path);
    if (!text) {
      std::fprintf(stderr, "css_parsing_runner: cannot read %s\n", path.c_str());
      return 2;
    }
    auto json = JsonValue::parse(*text, &err);
    if (!json || !json->isArray()) {
      std::fprintf(stderr, "css_parsing_runner: %s: %s\n", path.c_str(), err.c_str());
      return 2;
    }
    Tally tally;
    for (size_t i = 0; i + 1 < json->size(); i += 2) {
      JsonValue actual = runCase(suite, (*json)[i]);
      bool ok = actual == (*json)[i + 1];
      tally.pass += ok;
      ++tally.total;
      if (!ok && verbose)
        std::printf("FAIL %s %s\n  expected %s\n  actual   %s\n", suite.c_str(), (*json)[i].serialize().c_str(),
                    (*json)[i + 1].serialize().c_str(), actual.serialize().c_str());
    }
    (suite.rfind("color_", 0) == 0 ? color : syntax).add(tally);
    check(suite, tally);
  }
  Tally overall = syntax;
  overall.add(color);
  check("syntax", syntax);
  check("color", color);
  check("overall", overall);
  return status;
}
