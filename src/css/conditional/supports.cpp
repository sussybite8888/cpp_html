// <supports-condition> evaluation (CSS Conditional 3 §6.1, 4 §5, 5 §5) and
// Blink's UA-only blink-feature() test.
#include "css/conditional/supports.h"

#include <algorithm>
#include <cstring>
#include <string>

#include "base/string_utils.h"
#include "css/parser/parser.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/selectors/selector_parser.h"

namespace web::css {

#include "generated/css/blink_features.inc"

bool blinkFeatureEnabled(StringView name) {
  std::string n;
  for (char16_t c : name) {
    if (c >= 0x80) return false;
    n.push_back(static_cast<char>(c));
  }
  const auto* end = kBlinkFeatures + kBlinkFeatureCount;
  const auto* it = std::lower_bound(kBlinkFeatures, end, n, [](const auto& e, const std::string& k) { return std::strcmp(e.name, k.c_str()) < 0; });
  return it != end && n == it->name && it->enabled;
}

namespace {

bool isIdent(const Token& t, std::string_view lower) { return t.type == TokenType::Ident && identEquals(t.value, lower); }

class DeclarationProbe final : public ParserHandler {
 public:
  explicit DeclarationProbe(const ParserContext& c) : ctx_(c) {}
  AtRuleBlock startAtRule(StringView, TokenRange, bool, bool) override { return AtRuleBlock::Ignore; }
  void endAtRule() override {}
  bool startQualifiedRule(TokenRange, bool) override { return false; }
  void endQualifiedRule() override {}
  void declaration(StringView name, TokenRange value, bool important, uint32_t) override {
    PropertyId id = parsablePropertyId(name, ctx_.isUA());
    std::vector<CSSPropertyValue> out;
    supported = id != PropertyId::Invalid && parseDeclarationValue(id, AtomicString(name), value, important, ctx_, out);
  }
  bool supported = false;

 private:
  const ParserContext& ctx_;
};

// Chrome 155: font-format() and font-tech() keywords the font stack handles.
bool listed(StringView v, std::initializer_list<std::string_view> names) {
  for (std::string_view n : names)
    if (identEquals(v, n)) return true;
  return false;
}

// ARCHITECTURE.md §2.4: <supports-in-parens> nests at most this deep (the CSS block-nesting cap); a deeper one
// is <general-enclosed> (false) instead of recursing. Deliberate deviation: Chrome 155 has no limit
// (tests/probes/w0-css/deep_nesting.chrome.json).
constexpr int kMaxConditionNesting = 256;

std::optional<bool> condition(TokenRange r, const ParserContext& ctx, int depth);

// <supports-in-parens> = ( <supports-condition> ) | <supports-feature> | <general-enclosed>.
std::optional<bool> inParens(TokenRange& r, const ParserContext& ctx, int depth) {
  const Token& t = r.peek();
  if (t.type == TokenType::Function) {
    StringView name = t.value;
    TokenRange args = r.consumeBlock().trimmed();
    if (identEquals(name, "selector")) {
      SelectorParserContext sc{ctx.mode, ctx.namespaces, false, false, false, true};
      // selector( <complex-selector> ): one selector, not a list (Chrome rejects `selector(a, b)`).
      RefPtr<const SelectorList> list = parseSelectorList(args, sc);
      return list && list->size() == 1;
    }
    if (identEquals(name, "font-format") || identEquals(name, "font-tech")) {
      if (args.size() != 1 || args.peek().type != TokenType::Ident) return false;
      StringView v = args.peek().value;
      if (identEquals(name, "font-format")) return listed(v, {"collection", "opentype", "truetype", "woff", "woff2"});
      return listed(v, {"features-opentype", "features-aat", "color-colrv0", "color-colrv1", "color-sbix",
                        "color-cbdt", "variations", "palettes"});
    }
    if (identEquals(name, "blink-feature") && ctx.isUA()) {
      return args.size() == 1 && args.peek().type == TokenType::Ident && blinkFeatureEnabled(args.peek().value);
    }
    return false;   // <general-enclosed>
  }
  if (t.type != TokenType::LeftParen) return std::nullopt;
  TokenRange inside = r.consumeBlock().trimmed();
  if (depth >= kMaxConditionNesting) return false;   // too deep: <general-enclosed>
  const Token& first = inside.peek();
  if (first.type == TokenType::LeftParen || first.type == TokenType::Function || isIdent(first, "not")) {
    if (auto v = condition(inside, ctx, depth + 1)) return v;
    return false;
  }
  if (first.type == TokenType::Ident) {   // <supports-decl>
    DeclarationProbe probe(ctx);
    if (parseSingleDeclaration(inside, probe)) return probe.supported;
  }
  return false;   // <general-enclosed>
}

std::optional<bool> condition(TokenRange r, const ParserContext& ctx, int depth) {
  r = r.trimmed();
  if (isIdent(r.peek(), "not")) {
    r.consumeIncludingWhitespace();
    auto v = inParens(r, ctx, depth);
    r.consumeWhitespace();
    if (!v || !r.atEnd()) return std::nullopt;
    return !*v;
  }
  auto v = inParens(r, ctx, depth);
  if (!v) return std::nullopt;
  bool result = *v;
  r.consumeWhitespace();
  std::optional<bool> isAnd;
  while (!r.atEnd()) {
    bool a = isIdent(r.peek(), "and");
    if ((!a && !isIdent(r.peek(), "or")) || (isAnd && *isAnd != a) || r.peek(1).type != TokenType::Whitespace)
      return std::nullopt;
    isAnd = a;
    r.consumeIncludingWhitespace();
    auto next = inParens(r, ctx, depth);
    if (!next) return std::nullopt;
    result = a ? (result && *next) : (result || *next);
    r.consumeWhitespace();
  }
  return result;
}

}  // namespace

std::optional<bool> parseSupportsCondition(TokenRange r, const ParserContext& ctx) { return condition(r, ctx, 0); }

bool evaluateSupports(TokenRange r, const ParserContext& ctx) { return condition(r, ctx, 0).value_or(false); }

bool supportsConditionText(StringView text) {
  RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(text);
  ParserContext ctx;
  if (auto v = condition(tokens->range(), ctx, 0)) return *v;
  // CSSOM §9 CSS.supports(conditionText): retry as if wrapped in parentheses.
  StringBuilder b;
  b.append(u'(');
  b.append(text);
  b.append(u')');
  RefPtr<const TokenizedText> wrapped = TokenizedText::tokenize(b.view());
  return condition(wrapped->range(), ctx, 0).value_or(false);
}

}  // namespace web::css
