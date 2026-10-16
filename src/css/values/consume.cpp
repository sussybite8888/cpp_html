// Basic-type consumers (CSS Values 4 §4-§7), wave-0 subset owned by
// css-values: plain tokens only (no math functions), no <image>/<position>.
#include "css/values/consume.h"

#include <cmath>

#include "base/string_utils.h"
#include "css/properties/property_registry.h"
#include "css/values/color_parser.h"

namespace web::css::consume {

namespace {

bool inRange(double v, const ValueRange& r) { return v >= r.min && v <= r.max && (!r.integer || v == std::floor(v)); }

const Token* peekNonWS(TokenRange& r) {
  r.consumeWhitespace();
  return r.atEnd() ? nullptr : &r.peek();
}

RefPtr<const CSSValue> dimension(TokenRange& range, const ParserContext& ctx, ValueRange vr, UnitCategory cat,
                                 bool allowUnitless) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t) return nullptr;
  if (t->type == TokenType::Dimension) {
    auto unit = unitFromName(t->unit);
    if (!unit || categoryOf(*unit) != cat) return nullptr;
    if (*unit == Unit::QuirkyEm && !ctx.isUA()) return nullptr;
    if (!inRange(t->number, vr)) return nullptr;
    r.consume();
    range = r;
    return CSSNumericValue::create(t->number, *unit);
  }
  // CSS Values 4 §6: unitless zero is a length; quirks allow any unitless number.
  if (t->type == TokenType::Number && (t->number == 0 || allowUnitless) && cat == UnitCategory::Length &&
      inRange(t->number, vr)) {
    r.consume();
    range = r;
    return CSSNumericValue::create(t->number, Unit::Px);
  }
  return nullptr;
}

}  // namespace

RefPtr<const CSSValue> number(TokenRange& range, const ParserContext&, ValueRange vr) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::Number || !inRange(t->number, vr)) return nullptr;
  r.consume();
  range = r;
  return CSSNumericValue::create(t->number, t->numericKind == NumericKind::Integer && vr.integer ? Unit::Integer : Unit::Number);
}

RefPtr<const CSSValue> integer(TokenRange& range, const ParserContext& ctx, ValueRange vr) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::Number || t->numericKind != NumericKind::Integer || !inRange(t->number, vr))
    return nullptr;
  r.consume();
  range = r;
  return CSSNumericValue::create(t->number, Unit::Integer);
}

RefPtr<const CSSValue> percentage(TokenRange& range, const ParserContext&, ValueRange vr) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::Percentage || !inRange(t->number, vr)) return nullptr;
  r.consume();
  range = r;
  return CSSNumericValue::create(t->number, Unit::Percentage);
}

RefPtr<const CSSValue> length(TokenRange& range, const ParserContext& ctx, ValueRange vr, UnitlessQuirk q) {
  return dimension(range, ctx, vr, UnitCategory::Length, q == UnitlessQuirk::Allow && ctx.quirks());
}

RefPtr<const CSSValue> lengthPercentage(TokenRange& range, const ParserContext& ctx, ValueRange vr, UnitlessQuirk q,
                                        AnchorPolicy) {
  if (auto v = length(range, ctx, vr, q)) return v;
  return percentage(range, ctx, vr);
}

RefPtr<const CSSValue> angle(TokenRange& range, const ParserContext& ctx, ValueRange vr) {
  return dimension(range, ctx, vr, UnitCategory::Angle, false);
}

RefPtr<const CSSValue> time(TokenRange& range, const ParserContext& ctx, ValueRange vr) {
  return dimension(range, ctx, vr, UnitCategory::Time, false);
}

RefPtr<const CSSValue> resolution(TokenRange& range, const ParserContext& ctx) {
  return dimension(range, ctx, ValueRange{0, INFINITY, false}, UnitCategory::Resolution, false);
}

RefPtr<const CSSValue> ident(TokenRange& range, std::initializer_list<Keyword> allowed) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::Ident) return nullptr;
  Keyword k = keywordFromName(t->value);
  if (k == Keyword::Invalid) return nullptr;
  if (allowed.size()) {
    bool ok = false;
    for (Keyword a : allowed) ok = ok || a == k;
    if (!ok) return nullptr;
  }
  r.consume();
  range = r;
  return CSSKeywordValue::get(k);
}

RefPtr<const CSSValue> customIdent(TokenRange& range, std::initializer_list<Keyword> excluded) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::Ident) return nullptr;
  if (cssWideKeywordFromName(t->value) || identEquals(t->value, "default")) return nullptr;
  Keyword k = keywordFromName(t->value);
  for (Keyword e : excluded)
    if (e == k && k != Keyword::Invalid) return nullptr;
  r.consume();
  range = r;
  return CSSCustomIdentValue::create(AtomicString(t->value));
}

RefPtr<const CSSValue> dashedIdent(TokenRange& range) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::Ident || t->value.size() < 3 || t->value[0] != '-' || t->value[1] != '-')
    return nullptr;
  r.consume();
  range = r;
  return CSSCustomIdentValue::create(AtomicString(t->value));
}

RefPtr<const CSSValue> string(TokenRange& range) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::String) return nullptr;
  r.consume();
  range = r;
  return CSSStringValue::create(String(t->value));
}

// CSS Values 4 §4.5: url(...) token or url("...") function.
RefPtr<const CSSValue> url(TokenRange& range, const ParserContext& ctx) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t) return nullptr;
  if (t->type == TokenType::Url) {
    r.consume();
    range = r;
    return CSSURLValue::create(String(t->value), ctx.baseURL);
  }
  if (t->type == TokenType::Function && identEquals(t->value, "url")) {
    TokenRange args = r.consumeBlock();
    args.consumeWhitespace();
    const Token& s = args.consumeIncludingWhitespace();
    if (s.type != TokenType::String || !args.atEnd()) return nullptr;
    range = r;
    return CSSURLValue::create(String(s.value), ctx.baseURL);
  }
  return nullptr;
}

RefPtr<const CSSValue> color(TokenRange& range, const ParserContext& ctx, bool quirkyHashless) {
  return parseColor(range, ctx, quirkyHashless);
}

RefPtr<const CSSValue> image(TokenRange& range, const ParserContext& ctx) { return nullptr; }

RefPtr<const CSSValue> position(TokenRange& range, const ParserContext& ctx, UnitlessQuirk) { return nullptr; }

RefPtr<const CSSValue> commaList(TokenRange& range, const std::function<RefPtr<const CSSValue>(TokenRange&)>& item) {
  TokenRange r = range;
  CSSValueVector items;
  while (true) {
    auto v = item(r);
    if (!v) return nullptr;
    items.push_back(std::move(v));
    r.consumeWhitespace();
    if (r.peek().type != TokenType::Comma) break;
    r.consume();
  }
  range = r;
  return CSSValueList::create(CSSValueList::Separator::Comma, std::move(items));
}

}  // namespace web::css::consume
