// Basic-type consumers (CSS Values 4 §4-§10, CSS Quirks §3.1 unitless lengths), <position>, <ratio>,
// <easing-function>, <family-name>, <line-names>, <urange>.
#include "css/values/consume.h"

#include <cmath>

#include "base/string_utils.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/color_parser.h"
#include "css/values/image_value.h"

namespace web::css::consume {

namespace {

bool inRange(double v, const ValueRange& r) { return v >= r.min && v <= r.max && (!r.integer || v == std::floor(v)); }

const Token* peekNonWS(TokenRange& r) {
  r.consumeWhitespace();
  return r.atEnd() ? nullptr : &r.peek();
}

bool isDashed(StringView s) { return s.size() > 2 && s[0] == '-' && s[1] == '-'; }

}  // namespace

// Values 4 §5-§7 numeric literals and §10 math functions.
RefPtr<const CSSValue> numeric(TokenRange& range, const ParserContext& ctx, uint32_t cats, const NumericOptions& o) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t) return nullptr;
  auto accept = [&](RefPtr<const CSSValue> v) {
    r.consume();
    range = r;
    return v;
  };
  switch (t->type) {
    case TokenType::Number: {
      if (o.integer && t->numericKind != NumericKind::Integer) break;
      if ((cats & categoryBit(UnitCategory::Number)) && inRange(t->number, o.range))
        return accept(CSSNumericValue::create(t->number, o.integer ? Unit::Integer : Unit::Number));
      // Values 4 §6: unitless zero is a <length>; quirks allow any unitless length (Quirks §3.1).
      if ((cats & categoryBit(UnitCategory::Length)) && (t->number == 0 || o.unitless) && inRange(t->number, o.range))
        return accept(CSSNumericValue::create(t->number, Unit::Px));
      if (o.zeroAngle && t->number == 0 && (cats & categoryBit(UnitCategory::Angle)))
        return accept(CSSNumericValue::create(0, Unit::Deg));
      break;
    }
    case TokenType::Percentage:
      if ((cats & categoryBit(UnitCategory::Percent)) && inRange(t->number, o.range))
        return accept(CSSNumericValue::create(t->number, Unit::Percentage));
      break;
    case TokenType::Dimension: {
      auto unit = unitFromName(t->unit);
      if (!unit || (*unit == Unit::QuirkyEm && !ctx.isUA())) break;
      if ((cats & categoryBit(categoryOf(*unit))) && inRange(t->number, o.range))
        return accept(CSSNumericValue::create(t->number, *unit));
      break;
    }
    case TokenType::Function: {
      if (!isMathFunctionName(t->value)) break;
      ValueRange vr = o.range;
      vr.integer = vr.integer || o.integer;
      CalcParseOptions opts{cats & ~categoryBit(UnitCategory::Percent), vr, (cats & categoryBit(UnitCategory::Percent)) != 0,
                            o.anchor, o.calcSize, o.anchorSize};
      if (cats & categoryBit(UnitCategory::Percent)) opts.acceptedCategories |= categoryBit(UnitCategory::Percent);
      TokenRange c = range;
      if (auto v = parseMathFunction(c, opts, ctx)) {
        range = c;
        return v;
      }
      break;
    }
    default: break;
  }
  return nullptr;
}

RefPtr<const CSSValue> number(TokenRange& range, const ParserContext& ctx, ValueRange vr) {
  NumericOptions o;
  o.range = vr;
  return numeric(range, ctx, categoryBit(UnitCategory::Number), o);
}

RefPtr<const CSSValue> integer(TokenRange& range, const ParserContext& ctx, ValueRange vr) {
  NumericOptions o;
  o.range = vr;
  o.integer = true;
  return numeric(range, ctx, categoryBit(UnitCategory::Number), o);
}

RefPtr<const CSSValue> percentage(TokenRange& range, const ParserContext& ctx, ValueRange vr) {
  NumericOptions o;
  o.range = vr;
  return numeric(range, ctx, categoryBit(UnitCategory::Percent), o);
}

RefPtr<const CSSValue> length(TokenRange& range, const ParserContext& ctx, ValueRange vr, UnitlessQuirk q) {
  NumericOptions o;
  o.range = vr;
  o.unitless = q == UnitlessQuirk::Allow && ctx.quirks();
  return numeric(range, ctx, categoryBit(UnitCategory::Length), o);
}

RefPtr<const CSSValue> lengthPercentage(TokenRange& range, const ParserContext& ctx, ValueRange vr, UnitlessQuirk q,
                                        AnchorPolicy a) {
  NumericOptions o;
  o.range = vr;
  o.unitless = q == UnitlessQuirk::Allow && ctx.quirks();
  o.anchor = o.anchorSize = a == AnchorPolicy::Allow;
  return numeric(range, ctx, categoryBit(UnitCategory::Length) | categoryBit(UnitCategory::Percent), o);
}

RefPtr<const CSSValue> angle(TokenRange& range, const ParserContext& ctx, ValueRange vr) {
  NumericOptions o;
  o.range = vr;
  return numeric(range, ctx, categoryBit(UnitCategory::Angle), o);
}

RefPtr<const CSSValue> time(TokenRange& range, const ParserContext& ctx, ValueRange vr) {
  NumericOptions o;
  o.range = vr;
  return numeric(range, ctx, categoryBit(UnitCategory::Time), o);
}

RefPtr<const CSSValue> resolution(TokenRange& range, const ParserContext& ctx) {
  NumericOptions o;
  o.range = ValueRange{0, INFINITY, false};
  return numeric(range, ctx, categoryBit(UnitCategory::Resolution), o);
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
  if (!t || t->type != TokenType::Ident || !isDashed(t->value)) return nullptr;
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

// CSS Values 4 §4.5: url(...) token or url("...") function (request modifiers are not supported by Chrome).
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

RefPtr<const CSSValue> image(TokenRange& range, const ParserContext& ctx) { return parseImage(range, ctx); }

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

// --- <position> -------------------------------------------------------------------------------------------------

namespace {

enum class Axis : uint8_t { None, X, Y, Center };

struct PosPart {
  RefPtr<const CSSValue> value;
  Keyword keyword = Keyword::Invalid;
  Axis axis = Axis::None;   // None for a <length-percentage>
};

Axis axisOf(Keyword k) {
  switch (k) {
    case Keyword::Left: case Keyword::Right: return Axis::X;
    case Keyword::Top: case Keyword::Bottom: return Axis::Y;
    case Keyword::Center: return Axis::Center;
    default: return Axis::None;
  }
}

RefPtr<const CSSValue> pair(RefPtr<const CSSValue> a, RefPtr<const CSSValue> b) {
  return CSSPairValue::create(std::move(a), std::move(b), false);
}

// Values 4 §9.1: interprets the first n parts; null when they are not a valid position.
RefPtr<const CSSValue> interpretPosition(const std::vector<PosPart>& p, size_t n) {
  auto kw = [&](size_t i) { return p[i].axis != Axis::None; };
  RefPtr<const CSSValue> center = CSSKeywordValue::get(Keyword::Center);
  if (n == 1) {
    if (p[0].axis == Axis::Y) return pair(center, p[0].value);
    return pair(p[0].value, center);
  }
  if (n == 2) {
    const PosPart& a = p[0];
    const PosPart& b = p[1];
    if (!kw(0) && !kw(1)) return pair(a.value, b.value);
    if (!kw(0)) return b.axis == Axis::X ? nullptr : pair(a.value, b.value);
    if (!kw(1)) return a.axis == Axis::Y ? nullptr : pair(a.value, b.value);
    if (a.axis == b.axis && a.axis != Axis::Center) return nullptr;
    if (a.axis == Axis::Y || b.axis == Axis::X) return pair(b.value, a.value);
    return pair(a.value, b.value);
  }
  // 3 and 4 values: keyword offset pairs; an offset never follows center.
  std::vector<std::pair<const PosPart*, const PosPart*>> groups;   // keyword, optional offset
  for (size_t i = 0; i < n;) {
    if (!kw(i)) return nullptr;
    const PosPart* off = i + 1 < n && !kw(i + 1) ? &p[i + 1] : nullptr;
    if (off && p[i].axis == Axis::Center) return nullptr;
    groups.push_back({&p[i], off});
    i += off ? 2 : 1;
  }
  if (groups.size() != 2) return nullptr;
  if (n == 4 && (!groups[0].second || !groups[1].second)) return nullptr;
  Axis a0 = groups[0].first->axis, a1 = groups[1].first->axis;
  if (a0 == a1 && a0 != Axis::Center) return nullptr;
  if (a0 == Axis::Center && a1 == Axis::Center) return nullptr;
  auto value = [&](const std::pair<const PosPart*, const PosPart*>& g) {
    return g.second ? pair(g.first->value, g.second->value) : g.first->value;
  };
  bool swap = a0 == Axis::Y || a1 == Axis::X;
  return swap ? pair(value(groups[1]), value(groups[0])) : pair(value(groups[0]), value(groups[1]));
}

}  // namespace

RefPtr<const CSSValue> position(TokenRange& range, const ParserContext& ctx, PositionSyntax syntax, UnitlessQuirk q) {
  TokenRange r = range;
  std::vector<PosPart> parts;
  std::vector<TokenRange> after;
  while (parts.size() < 4) {
    TokenRange c = r;
    const Token* t = peekNonWS(c);
    if (!t) break;
    PosPart part;
    if (t->type == TokenType::Ident) {
      Keyword k = keywordFromName(t->value);
      if (axisOf(k) == Axis::None) break;
      c.consume();
      part.value = CSSKeywordValue::get(k);
      part.keyword = k;
      part.axis = axisOf(k);
    } else if (!(part.value = lengthPercentage(c, ctx, {}, q))) {
      break;
    }
    parts.push_back(std::move(part));
    after.push_back(c);
    r = c;
  }
  size_t maxN = syntax == PositionSyntax::OneOrTwo ? 2 : 4;
  for (size_t n = std::min(parts.size(), maxN); n >= 1; --n) {
    if (n == 3 && syntax != PositionSyntax::BgPosition) continue;
    if (auto v = interpretPosition(parts, n)) {
      range = after[n - 1];
      return v;
    }
  }
  return nullptr;
}

RefPtr<const CSSValue> position(TokenRange& range, const ParserContext& ctx, UnitlessQuirk q) {
  return position(range, ctx, PositionSyntax::Position, q);
}

// --- <ratio> ----------------------------------------------------------------------------------------------------

RefPtr<const CSSValue> ratio(TokenRange& range, const ParserContext& ctx) {
  TokenRange r = range;
  bool mathA = false, mathB = false;
  auto num = [&](TokenRange& c, bool& math) -> std::optional<double> {
    auto v = number(c, ctx, ValueRange{0, INFINITY, false});
    if (!v) return std::nullopt;
    if (v->is<CSSNumericValue>()) return v->to<CSSNumericValue>().value();
    auto x = evaluateContextFree(v->to<CSSCalcValue>().root());
    if (!x) return std::nullopt;
    math = true;
    return std::max(0.0, *x);
  };
  auto a = num(r, mathA);
  if (!a) return nullptr;
  double b = 1;
  TokenRange c = r;
  c.consumeWhitespace();
  if (c.peek().isDelim('/')) {
    c.consume();
    auto d = num(c, mathB);
    if (!d) return nullptr;
    b = *d;
    r = c;
  }
  range = r;
  return CSSRatioValue::create(*a, b, mathA, mathB);
}

// --- <easing-function> (CSS Easing 2) ---------------------------------------------------------------------------

namespace {

std::optional<double> plainNumber(TokenRange& r, const ParserContext& ctx, ValueRange vr, bool integerOnly) {
  auto v = integerOnly ? integer(r, ctx, vr) : number(r, ctx, vr);
  if (!v) return std::nullopt;
  if (v->is<CSSNumericValue>()) return v->to<CSSNumericValue>().value();
  auto x = evaluateContextFree(v->to<CSSCalcValue>().root());
  if (!x) return std::nullopt;
  double d = std::clamp(*x, vr.min, vr.max);
  return integerOnly ? std::round(d) : d;
}

bool commaNext(TokenRange& r) {
  r.consumeWhitespace();
  if (r.peek().type != TokenType::Comma) return false;
  r.consume();
  return true;
}

// Easing 2 §3.1.2: missing input progress values are filled in.
RefPtr<const CSSValue> linearEasing(TokenRange args, const ParserContext& ctx) {
  struct Stop { double out; std::optional<double> in; };
  std::vector<Stop> stops;
  while (true) {
    std::optional<double> out;
    std::vector<double> ins;
    for (int part = 0; part < 3; ++part) {
      args.consumeWhitespace();
      if (args.atEnd() || args.peek().type == TokenType::Comma) break;
      TokenRange c = args;
      if (!out) {
        if (auto v = plainNumber(c, ctx, {}, false)) {
          out = v;
          args = c;
          continue;
        }
      }
      if (ins.size() < 2) {
        if (auto p = percentage(c, ctx)) {
          double pv = p->is<CSSNumericValue>() ? p->to<CSSNumericValue>().value() : NAN;
          if (std::isnan(pv)) return nullptr;
          ins.push_back(pv);
          args = c;
          continue;
        }
      }
      return nullptr;
    }
    if (!out) return nullptr;
    if (ins.empty()) stops.push_back({*out, std::nullopt});
    for (double in : ins) stops.push_back({*out, in});
    if (args.atEnd()) break;
    if (!commaNext(args) || args.atEnd()) return nullptr;
  }
  if (stops.size() < 2) return nullptr;
  if (!stops.front().in) stops.front().in = 0;
  if (!stops.back().in) stops.back().in = 100;
  double maxIn = *stops.front().in;
  for (auto& s : stops)
    if (s.in) s.in = maxIn = std::max(maxIn, *s.in);
  for (size_t i = 0; i < stops.size();) {
    if (stops[i].in) { ++i; continue; }
    size_t j = i;
    while (!stops[j].in) ++j;
    double a = *stops[i - 1].in, b = *stops[j].in;
    for (size_t k = i; k < j; ++k) stops[k].in = a + (b - a) * double(k - i + 1) / double(j - i + 1);
    i = j;
  }
  CSSValueVector items;
  for (const auto& s : stops)
    items.push_back(CSSValueList::create(CSSValueList::Separator::Space,
                                         {CSSNumericValue::create(s.out, Unit::Number),
                                          CSSNumericValue::create(*s.in, Unit::Percentage)}));
  return CSSFunctionValue::create(FunctionName::Linear, std::move(items));
}

}  // namespace

RefPtr<const CSSValue> easingFunction(TokenRange& range, const ParserContext& ctx) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t) return nullptr;
  if (t->type == TokenType::Ident) {
    auto v = ident(r, {Keyword::Linear, Keyword::Ease, Keyword::EaseIn, Keyword::EaseOut, Keyword::EaseInOut,
                       Keyword::StepStart, Keyword::StepEnd});
    if (v) range = r;
    return v;
  }
  if (t->type != TokenType::Function) return nullptr;
  StringView name = t->value;
  TokenRange args = r.consumeBlock();
  RefPtr<const CSSValue> out;
  if (identEquals(name, "cubic-bezier")) {
    // Easing 2 §3.2: x1 and x2 in [0, 1].
    CSSValueVector items;
    for (int i = 0; i < 4; ++i) {
      if (i && !commaNext(args)) return nullptr;
      auto v = plainNumber(args, ctx, i % 2 ? ValueRange{} : ValueRange{0, 1, false}, false);
      if (!v) return nullptr;
      items.push_back(CSSNumericValue::create(*v, Unit::Number));
    }
    args.consumeWhitespace();
    if (!args.atEnd()) return nullptr;
    out = CSSFunctionValue::create(FunctionName::CubicBezier, std::move(items));
  } else if (identEquals(name, "steps")) {
    // Easing 2 §3.3: steps(<integer>, <step-position>?); jump-none needs at least 2 steps.
    auto n = plainNumber(args, ctx, ValueRange{1, INFINITY, false}, true);
    if (!n) return nullptr;
    CSSValueVector items{CSSNumericValue::create(*n, Unit::Integer)};
    if (commaNext(args)) {
      auto pos = ident(args, {Keyword::JumpStart, Keyword::JumpEnd, Keyword::JumpNone, Keyword::JumpBoth,
                              Keyword::Start, Keyword::End});
      if (!pos) return nullptr;
      Keyword k = pos->to<CSSKeywordValue>().keyword();
      if (k == Keyword::JumpNone && *n < 2) return nullptr;
      if (k != Keyword::End && k != Keyword::JumpEnd) items.push_back(pos);
    }
    args.consumeWhitespace();
    if (!args.atEnd()) return nullptr;
    out = CSSFunctionValue::create(FunctionName::Steps, std::move(items));
  } else if (identEquals(name, "linear")) {
    out = linearEasing(args, ctx);
  }
  if (out) range = r;
  return out;
}

// --- names ------------------------------------------------------------------------------------------------------

RefPtr<const CSSValue> familyName(TokenRange& range) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t) return nullptr;
  if (t->type == TokenType::String) {
    // Chrome serializes a quoted family name that is a single identifier without quotes ('a' -> a); generic
    // family names and CSS-wide keywords stay strings, so they keep their meaning.
    StringView s = t->value;
    bool ident = !s.empty() && s[0] != '-' && !isASCIIDigit(s[0]) && !cssWideKeywordFromName(s) &&
                 !identEquals(s, "default");
    for (char16_t c : s) ident = ident && (isASCIIAlphanumeric(c) || c == '-' || c == '_' || c >= 0x80);
    static const char* const kGenericNames[] = {"serif", "sans-serif", "cursive", "fantasy", "monospace", "system-ui",
                                                "math", "emoji", "fangsong"};
    for (const char* g : kGenericNames) ident = ident && !identEquals(s, g);
    r.consume();
    range = r;
    if (ident) return CSSCustomIdentValue::create(AtomicString(s));
    return CSSStringValue::create(String(s));
  }
  StringBuilder b;
  size_t count = 0;
  while (true) {
    TokenRange c = r;
    const Token* id = peekNonWS(c);
    if (!id || id->type != TokenType::Ident) break;
    // CSS Fonts 4 §4.2: a CSS-wide keyword, `default` or a generic family cannot start the name.
    if (count == 0) {
      if (cssWideKeywordFromName(id->value) || identEquals(id->value, "default")) return nullptr;
      static const char* const kGeneric[] = {"serif", "sans-serif", "cursive", "fantasy", "monospace", "system-ui",
                                             "math", "ui-serif", "ui-sans-serif", "ui-monospace", "ui-rounded"};
      for (const char* g : kGeneric)
        if (identEquals(id->value, g)) {
          TokenRange next = c;
          next.consume();
          const Token* more = peekNonWS(next);
          if (!more || more->type != TokenType::Ident) return nullptr;
        }
    }
    if (count) b.append(u' ');
    b.append(id->value);
    c.consume();
    r = c;
    ++count;
  }
  if (!count) return nullptr;
  range = r;
  String s = b.releaseString();
  if (count > 1) return CSSStringValue::create(s);
  return CSSCustomIdentValue::create(AtomicString(s.view()));
}

RefPtr<const CSSValue> lineNames(TokenRange& range) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::LeftBracket) return nullptr;
  TokenRange inner = r.consumeBlock();
  std::vector<AtomicString> names;
  while (true) {
    inner.consumeWhitespace();
    if (inner.atEnd()) break;
    auto id = customIdent(inner, {Keyword::Span, Keyword::Auto});
    if (!id) return nullptr;
    names.push_back(id->to<CSSCustomIdentValue>().value());
  }
  range = r;
  return CSSGridLineNamesValue::create(std::move(names));
}

RefPtr<const CSSValue> counterStyleName(TokenRange& range) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::Ident || identEquals(t->value, "none")) return nullptr;
  Keyword k = keywordFromName(t->value);
  if (k != Keyword::Invalid && !cssWideKeywordFromName(t->value)) {
    r.consume();
    range = r;
    return CSSKeywordValue::get(k);
  }
  return customIdent(range);
}

RefPtr<const CSSValue> unicodeRange(TokenRange& range) {
  TokenRange r = range;
  const Token* t = peekNonWS(r);
  if (!t || t->type != TokenType::UnicodeRange) return nullptr;
  if (t->urangeStart > t->urangeEnd || t->urangeEnd > 0x10FFFF) return nullptr;
  r.consume();
  range = r;
  return CSSUnicodeRangeValue::create(t->urangeStart, t->urangeEnd);
}

}  // namespace web::css::consume
