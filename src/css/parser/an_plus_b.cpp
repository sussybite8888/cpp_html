// CSS Syntax 3 §6.2 "parse the <an+b> type" (Blink's token-level algorithm,
// CSSSelectorParser::ConsumeANPlusB).
#include "css/parser/an_plus_b.h"

#include <cmath>
#include <limits>

#include "base/string_utils.h"
#include "css/selectors/selector.h"

namespace web::css {

bool NthData::matchesIndex(int index) const {
  if (a == 0) return index == b;
  long long diff = static_cast<long long>(index) - b;
  if (a > 0) return diff >= 0 && diff % a == 0;
  return diff <= 0 && (-diff) % (-static_cast<long long>(a)) == 0;
}

namespace {

int clampInt(double v) {
  if (v >= std::numeric_limits<int>::max()) return std::numeric_limits<int>::max();
  if (v <= std::numeric_limits<int>::min()) return std::numeric_limits<int>::min();
  return static_cast<int>(v);
}

bool isInteger(const Token& t) { return t.numericKind == NumericKind::Integer; }

// "n", "n-" or "n-<digits>" after an optional leading '-' was stripped.
// kind: 0 = "n", 1 = "n-", 2 = "n-<digits>" (digits in *b, negated).
bool classifyN(StringView s, int& kind, int& b) {
  if (s.empty() || (s[0] != 'n' && s[0] != 'N')) return false;
  if (s.size() == 1) {
    kind = 0;
    return true;
  }
  if (s[1] != '-') return false;
  if (s.size() == 2) {
    kind = 1;
    return true;
  }
  double v = 0;
  for (size_t i = 2; i < s.size(); ++i) {
    if (!isASCIIDigit(s[i])) return false;
    v = v * 10 + (s[i] - '0');
  }
  kind = 2;
  b = -clampInt(v);
  return true;
}

}  // namespace

std::optional<NthData> parseAnPlusB(TokenRange& range) {
  TokenRange r = range;
  r.consumeWhitespace();
  NthData out;
  const Token& t = r.peek();
  StringView nPart;
  bool haveN = false;

  if (t.type == TokenType::Ident && equalIgnoringASCIICase(t.value, u"odd")) {
    r.consume();
    range = r;
    return NthData{2, 1, nullptr};
  }
  if (t.type == TokenType::Ident && equalIgnoringASCIICase(t.value, u"even")) {
    r.consume();
    range = r;
    return NthData{2, 0, nullptr};
  }
  if (t.type == TokenType::Number) {
    if (!isInteger(t)) return std::nullopt;
    r.consume();
    range = r;
    return NthData{0, clampInt(t.number), nullptr};
  }
  if (t.type == TokenType::Dimension) {
    if (!isInteger(t)) return std::nullopt;
    out.a = clampInt(t.number);
    nPart = t.unit;
    haveN = true;
    r.consume();
  } else if (t.type == TokenType::Ident) {
    StringView s = t.value;
    out.a = 1;
    if (!s.empty() && s[0] == '-') {
      out.a = -1;
      s = s.substr(1);
    }
    nPart = s;
    haveN = true;
    r.consume();
  } else if (t.isDelim('+')) {
    const Token& n = r.peek(1);
    if (n.type != TokenType::Ident || (!n.value.empty() && n.value[0] == '-')) return std::nullopt;
    out.a = 1;
    nPart = n.value;
    haveN = true;
    r.consume();
    r.consume();
  }
  if (!haveN) return std::nullopt;

  int kind = 0, b = 0;
  if (!classifyN(nPart, kind, b)) return std::nullopt;
  if (kind == 2) {
    out.b = b;
    range = r;
    return out;
  }
  if (kind == 1) {
    // "n-" <signless-integer>
    TokenRange rr = r;
    rr.consumeWhitespace();
    const Token& num = rr.peek();
    if (num.type != TokenType::Number || !isInteger(num) || num.hasSign) return std::nullopt;
    rr.consume();
    out.b = -clampInt(num.number);
    range = rr;
    return out;
  }
  // "n" [ <signed-integer> | ['+' | '-'] <signless-integer> ]?
  TokenRange rr = r;
  rr.consumeWhitespace();
  const Token& next = rr.peek();
  if (next.type == TokenType::Number && isInteger(next) && next.hasSign) {
    rr.consume();
    out.b = clampInt(next.number);
    range = rr;
    return out;
  }
  if (next.isDelim('+') || next.isDelim('-')) {
    int sign = next.isDelim('-') ? -1 : 1;
    rr.consume();
    rr.consumeWhitespace();
    const Token& num = rr.peek();
    if (num.type != TokenType::Number || !isInteger(num) || num.hasSign) return std::nullopt;
    rr.consume();
    out.b = sign * clampInt(num.number);
    range = rr;
    return out;
  }
  out.b = 0;
  range = r;
  return out;
}

}  // namespace web::css
