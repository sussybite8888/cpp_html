// Math functions (CSS Values 4 §10, Values 5 §10-§11): parsing (§10.1, §10.8), type checking (§10.9 with CSS
// Typed OM §4.2 type arithmetic), simplification (§10.10), serialization (§10.13) and evaluation (§10.11).
//
// Chrome parity (tests/probes/css-values): Blink keeps math as binary operations, so
//  * a product with a dimension divisor (`10px / 1px`) or with two non-number factors (`1px * 45deg`) is never
//    folded into a single value nor flattened into an enclosing product, and serializes parenthesized when nested;
//  * a product nested in a sum always serializes in parentheses (`calc(1px + (1em * sibling-index()))`);
//  * product factors are ordered number, numeric values, other nodes, divisors (`calc(1px * sign(1em))`);
//  * a top-level trigonometric or exponential function serializes inside calc() (`calc(atan2(1px, 1em))`);
//  * progress() is clamped to [0, 1] and round()'s B may be omitted only for <number> arguments.
#include "css/values/calc.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "base/string_utils.h"
#include "css/om/serialize.h"
#include "css/properties/property_registry.h"

namespace web::css {

namespace {

constexpr double kPi = 3.14159265358979323846;
// Blink's kMaxExpressionDepth: 100 nested math functions or parentheses parse, 101 do not (the outermost function
// is depth 0). It also bounds the recursion of simplification and serialization on hostile input.
constexpr int kMaxCalcDepth = 99;
// Chrome has no term limit (calc() with 20000 terms parses); the node budget only stops pathological inputs, and each
// node consumes at least one token, so memory stays proportional to the input.
constexpr int kMaxCalcNodes = 1 << 20;

int baseFor(UnitCategory c) {
  switch (c) {
    case UnitCategory::Length: return CalcType::kLength;
    case UnitCategory::Angle: return CalcType::kAngle;
    case UnitCategory::Time: return CalcType::kTime;
    case UnitCategory::Frequency: return CalcType::kFrequency;
    case UnitCategory::Resolution: return CalcType::kResolution;
    case UnitCategory::Flex: return CalcType::kFlex;
    case UnitCategory::Percent: return CalcType::kPercent;
    default: return -1;
  }
}

void applyPercentHint(CalcType& t, CalcType::Base hint) {
  if (hint != CalcType::kPercent) {
    t.exponents[hint] = static_cast<int8_t>(t.exponents[hint] + t.exponents[CalcType::kPercent]);
    t.exponents[CalcType::kPercent] = 0;
  }
  t.percentHint = hint;
}

}  // namespace

// Values 4 §10.9.1 "determine the type of a calculation" for a leaf.
CalcType CalcType::forUnit(Unit u) {
  CalcType t;
  UnitCategory c = categoryOf(u);
  if (c == UnitCategory::Other) return invalid();
  int b = baseFor(c);
  if (b >= 0) t.exponents[b] = 1;
  return t;
}

// CSS Typed OM §4.2 "add two types".
CalcType CalcType::add(const CalcType& a0, const CalcType& b0) {
  if (!a0.valid || !b0.valid) return invalid();
  CalcType a = a0, b = b0;
  if (a.percentHint && b.percentHint && *a.percentHint != *b.percentHint) return invalid();
  if (a.percentHint && !b.percentHint) applyPercentHint(b, *a.percentHint);
  if (b.percentHint && !a.percentHint) applyPercentHint(a, *b.percentHint);
  if (a.exponents == b.exponents) return a;
  bool percent = a.exponents[kPercent] || b.exponents[kPercent];
  bool other = false;
  for (int i = 0; i < kPercent; ++i) other = other || a.exponents[i] || b.exponents[i];
  if (percent && other) {
    for (int h = 0; h < kPercent; ++h) {
      CalcType pa = a, pb = b;
      applyPercentHint(pa, static_cast<Base>(h));
      applyPercentHint(pb, static_cast<Base>(h));
      if (pa.exponents == pb.exponents) return pa;
    }
  }
  return invalid();
}

// CSS Typed OM §4.2 "multiply two types".
CalcType CalcType::multiply(const CalcType& a0, const CalcType& b0) {
  if (!a0.valid || !b0.valid) return invalid();
  CalcType a = a0, b = b0;
  if (a.percentHint && b.percentHint && *a.percentHint != *b.percentHint) return invalid();
  if (a.percentHint && !b.percentHint) applyPercentHint(b, *a.percentHint);
  if (b.percentHint && !a.percentHint) applyPercentHint(a, *b.percentHint);
  for (int i = 0; i < kBaseCount; ++i) {
    int e = a.exponents[i] + b.exponents[i];
    if (e > 64 || e < -64) return invalid();
    a.exponents[i] = static_cast<int8_t>(e);
  }
  return a;
}

CalcType CalcType::inverted() const {
  CalcType t = *this;
  for (auto& e : t.exponents) e = static_cast<int8_t>(-e);
  return t;
}

bool CalcType::isNumber() const {
  if (!valid || percentHint) return false;
  for (int8_t e : exponents)
    if (e) return false;
  return true;
}

bool CalcType::matches(UnitCategory cat, bool allowPercent) const {
  if (!valid) return false;
  if (cat == UnitCategory::Number) return isNumber();
  int b = baseFor(cat);
  if (b < 0) return false;
  for (int i = 0; i < kBaseCount; ++i)
    if (exponents[i] != (i == b ? 1 : 0)) return false;
  if (cat == UnitCategory::Percent) return !percentHint;
  return !percentHint || (*percentHint == b && allowPercent);
}

RefPtr<const CalcNode> CalcNode::leaf(double value, Unit unit) {
  RefPtr<CalcNode> n = adoptRef(new CalcNode());
  n->op_ = CalcOp::Leaf;
  n->value_ = value;
  n->unit_ = unit == Unit::Integer ? Unit::Number : unit;
  n->type_ = CalcType::forUnit(unit);
  return n;
}

// The type of each operation (Values 4 §10.9.1, Values 5 §10.1 for progress() and the tree-counting functions).
RefPtr<const CalcNode> CalcNode::create(CalcOp op, std::vector<RefPtr<const CalcNode>> children,
                                        RoundingStrategy rounding, RefPtr<const CSSValue> extra) {
  RefPtr<CalcNode> n = adoptRef(new CalcNode());
  n->op_ = op;
  n->rounding_ = rounding;
  n->children_ = std::move(children);
  n->extra_ = std::move(extra);
  const auto& c = n->children_;
  for (const auto& child : c)
    if (!child) return n->type_ = CalcType::invalid(), n;
  auto addAll = [&] {
    CalcType t = c.empty() ? CalcType::invalid() : c[0]->type();
    for (size_t i = 1; i < c.size(); ++i) t = CalcType::add(t, c[i]->type());
    return t;
  };
  CalcType number;
  CalcType angle = CalcType::forUnit(Unit::Deg);
  CalcType length = CalcType::forUnit(Unit::Px);
  switch (op) {
    case CalcOp::Leaf: break;
    case CalcOp::Sum: case CalcOp::Min: case CalcOp::Max: case CalcOp::Clamp: case CalcOp::Hypot:
    case CalcOp::Round: case CalcOp::Mod: case CalcOp::Rem:
      n->type_ = addAll();
      break;
    case CalcOp::Product: {
      CalcType t = c.empty() ? CalcType::invalid() : c[0]->type();
      for (size_t i = 1; i < c.size(); ++i) t = CalcType::multiply(t, c[i]->type());
      n->type_ = t;
      break;
    }
    case CalcOp::Negate: case CalcOp::Abs:
      n->type_ = c.size() == 1 ? c[0]->type() : CalcType::invalid();
      break;
    case CalcOp::Invert:
      n->type_ = c.size() == 1 ? c[0]->type().inverted() : CalcType::invalid();
      break;
    case CalcOp::Sin: case CalcOp::Cos: case CalcOp::Tan:
      n->type_ = c.size() == 1 && (c[0]->type().isNumber() || c[0]->type().matches(UnitCategory::Angle, false))
                     ? number : CalcType::invalid();
      break;
    case CalcOp::Asin: case CalcOp::Acos: case CalcOp::Atan:
      n->type_ = c.size() == 1 && c[0]->type().isNumber() ? angle : CalcType::invalid();
      break;
    case CalcOp::Atan2:
      n->type_ = c.size() == 2 && addAll().valid ? angle : CalcType::invalid();
      break;
    case CalcOp::Pow: case CalcOp::Sqrt: case CalcOp::Log: case CalcOp::Exp: {
      bool ok = !c.empty();
      for (const auto& child : c) ok = ok && child->type().isNumber();
      n->type_ = ok ? number : CalcType::invalid();
      break;
    }
    case CalcOp::Sign: case CalcOp::Progress:
      n->type_ = !c.empty() && addAll().valid ? number : CalcType::invalid();
      break;
    case CalcOp::SiblingIndex: case CalcOp::SiblingCount: case CalcOp::Constant:
      n->type_ = number;
      break;
    case CalcOp::Anchor: case CalcOp::AnchorSize: case CalcOp::SizeKeyword:
      n->type_ = length;
      break;
    case CalcOp::CalcSize:
      n->type_ = c.empty() ? CalcType::invalid() : c.back()->type();
      break;
  }
  return n;
}

bool CalcNode::equals(const CalcNode& o) const {
  if (op_ != o.op_ || rounding_ != o.rounding_ || children_.size() != o.children_.size()) return false;
  if (op_ == CalcOp::Leaf && (unit_ != o.unit_ || !(value_ == o.value_ || (std::isnan(value_) && std::isnan(o.value_)))))
    return false;
  if (!valuesEqual(extra_.get(), o.extra_.get())) return false;
  for (size_t i = 0; i < children_.size(); ++i)
    if (!children_[i]->equals(*o.children_[i])) return false;
  return true;
}

String CSSCalcValue::cssText() const { return serializeCalc(*root_); }
bool CSSCalcValue::equals(const CSSValue& o) const {
  return o.is<CSSCalcValue>() && o.to<CSSCalcValue>().root_->equals(*root_);
}

// ---------------------------------------------------------------------------------------------------------------
// Parsing (Values 4 §10.1 grammar, §10.8 syntax: '+' and '-' need white space on both sides).

namespace {

struct MathName { const char* name; CalcOp op; };
// calc() and -webkit-calc() map to Leaf: they only group their argument.
constexpr MathName kMathNames[] = {
    {"calc", CalcOp::Leaf}, {"-webkit-calc", CalcOp::Leaf}, {"min", CalcOp::Min}, {"max", CalcOp::Max},
    {"clamp", CalcOp::Clamp}, {"round", CalcOp::Round}, {"mod", CalcOp::Mod}, {"rem", CalcOp::Rem},
    {"sin", CalcOp::Sin}, {"cos", CalcOp::Cos}, {"tan", CalcOp::Tan}, {"asin", CalcOp::Asin},
    {"acos", CalcOp::Acos}, {"atan", CalcOp::Atan}, {"atan2", CalcOp::Atan2}, {"pow", CalcOp::Pow},
    {"sqrt", CalcOp::Sqrt}, {"hypot", CalcOp::Hypot}, {"log", CalcOp::Log}, {"exp", CalcOp::Exp},
    {"abs", CalcOp::Abs}, {"sign", CalcOp::Sign}, {"progress", CalcOp::Progress}, {"anchor", CalcOp::Anchor},
    {"anchor-size", CalcOp::AnchorSize}, {"sibling-index", CalcOp::SiblingIndex},
    {"sibling-count", CalcOp::SiblingCount}, {"calc-size", CalcOp::CalcSize}};

std::optional<CalcOp> mathOp(StringView name) {
  for (const MathName& m : kMathNames)
    if (identEquals(name, m.name)) return m.op;
  return std::nullopt;
}

const char* opName(CalcOp op) {
  for (const MathName& m : kMathNames)
    if (m.op == op && op != CalcOp::Leaf) return m.name;
  return nullptr;
}

// Splits function arguments at top-level commas (each trimmed).
std::vector<TokenRange> splitArgs(TokenRange r) {
  std::vector<TokenRange> out;
  const Token* start = r.begin();
  while (!r.atEnd()) {
    if (r.peek().type == TokenType::Comma) {
      out.push_back(TokenRange(r.base(), start, r.begin()).trimmed());
      r.consume();
      start = r.begin();
      continue;
    }
    r.consumeComponentValue();
  }
  out.push_back(TokenRange(r.base(), start, r.end()).trimmed());
  return out;
}

class CalcParser {
 public:
  CalcParser(const ParserContext& ctx, const CalcParseOptions& o) : ctx_(ctx), opts_(o) {}
  RefPtr<const CalcNode> function(const Token& fn, TokenRange args, bool top);

 private:
  RefPtr<const CalcNode> wholeSum(TokenRange r);
  RefPtr<const CalcNode> sum(TokenRange& r);
  RefPtr<const CalcNode> product(TokenRange& r);
  RefPtr<const CalcNode> value(TokenRange& r);
  RefPtr<const CalcNode> anchorFunction(CalcOp op, TokenRange args);
  RefPtr<const CalcNode> calcSize(TokenRange args, bool top);
  bool budget() { return ++nodes_ <= kMaxCalcNodes && depth_ <= kMaxCalcDepth; }

  const ParserContext& ctx_;
  const CalcParseOptions& opts_;
  int depth_ = 0, nodes_ = 0;
  bool sizeKeyword_ = false;   // inside calc-size()'s calculation
};

RefPtr<const CalcNode> CalcParser::wholeSum(TokenRange r) {
  r = r.trimmed();
  if (r.atEnd()) return nullptr;
  auto n = sum(r);
  r.consumeWhitespace();
  return n && r.atEnd() ? n : nullptr;
}

RefPtr<const CalcNode> CalcParser::sum(TokenRange& r) {
  auto first = product(r);
  if (!first) return nullptr;
  std::vector<RefPtr<const CalcNode>> terms{first};
  while (true) {
    TokenRange save = r;
    bool ws = r.peek().type == TokenType::Whitespace;
    r.consumeWhitespace();
    const Token& t = r.peek();
    if (!ws || !(t.isDelim('+') || t.isDelim('-'))) {
      r = save;
      break;
    }
    bool minus = t.isDelim('-');
    r.consume();
    if (r.peek().type != TokenType::Whitespace) return nullptr;
    r.consumeWhitespace();
    auto rhs = product(r);
    if (!rhs || !budget()) return nullptr;
    terms.push_back(minus ? CalcNode::create(CalcOp::Negate, {rhs}) : rhs);
  }
  return terms.size() == 1 ? first : CalcNode::create(CalcOp::Sum, std::move(terms));
}

RefPtr<const CalcNode> CalcParser::product(TokenRange& r) {
  auto first = value(r);
  if (!first) return nullptr;
  std::vector<RefPtr<const CalcNode>> factors{first};
  while (true) {
    TokenRange save = r;
    r.consumeWhitespace();
    const Token& t = r.peek();
    if (!t.isDelim('*') && !t.isDelim('/')) {
      r = save;
      break;
    }
    bool divide = t.isDelim('/');
    r.consume();
    r.consumeWhitespace();
    auto rhs = value(r);
    if (!rhs || !budget()) return nullptr;
    factors.push_back(divide ? CalcNode::create(CalcOp::Invert, {rhs}) : rhs);
  }
  return factors.size() == 1 ? first : CalcNode::create(CalcOp::Product, std::move(factors));
}

RefPtr<const CalcNode> CalcParser::value(TokenRange& r) {
  if (!budget()) return nullptr;
  const Token& t = r.peek();
  switch (t.type) {
    case TokenType::Number: r.consume(); return CalcNode::leaf(t.number, Unit::Number);
    case TokenType::Percentage: r.consume(); return CalcNode::leaf(t.number, Unit::Percentage);
    case TokenType::Dimension: {
      auto unit = unitFromName(t.unit);
      if (!unit || (*unit == Unit::QuirkyEm && !ctx_.isUA())) return nullptr;
      r.consume();
      return CalcNode::leaf(t.number, *unit);
    }
    case TokenType::Ident: {
      // Values 4 §10.7.1 <calc-keyword>, ASCII case-insensitive.
      double v;
      if (identEquals(t.value, "e")) v = std::exp(1.0);
      else if (identEquals(t.value, "pi")) v = kPi;
      else if (identEquals(t.value, "infinity")) v = INFINITY;
      else if (identEquals(t.value, "-infinity")) v = -INFINITY;
      else if (identEquals(t.value, "nan")) v = NAN;
      else if (sizeKeyword_ && identEquals(t.value, "size")) { r.consume(); return CalcNode::create(CalcOp::SizeKeyword, {}); }
      else return nullptr;
      r.consume();
      return CalcNode::leaf(v, Unit::Number);
    }
    case TokenType::LeftParen: {
      TokenRange inner = r.consumeBlock();
      ++depth_;
      auto n = wholeSum(inner);
      --depth_;
      return n;
    }
    case TokenType::Function: {
      TokenRange copy = r;
      const Token& fn = copy.peek();
      TokenRange args = copy.consumeBlock();
      ++depth_;
      auto n = function(fn, args, false);
      --depth_;
      if (n) r = copy;
      return n;
    }
    default: return nullptr;
  }
}

RefPtr<const CalcNode> CalcParser::function(const Token& fn, TokenRange args, bool top) {
  auto op = mathOp(fn.value);
  if (!op || depth_ > kMaxCalcDepth) return nullptr;
  args = args.trimmed();
  if (*op == CalcOp::Leaf) return wholeSum(args);
  if (*op == CalcOp::Anchor || *op == CalcOp::AnchorSize) return anchorFunction(*op, args);
  if (*op == CalcOp::CalcSize) return calcSize(args, top);
  if (*op == CalcOp::SiblingIndex || *op == CalcOp::SiblingCount)
    return args.atEnd() ? CalcNode::create(*op, {}) : nullptr;
  std::vector<TokenRange> parts = args.atEnd() ? std::vector<TokenRange>{} : splitArgs(args);
  RoundingStrategy rounding = RoundingStrategy::Nearest;
  if (*op == CalcOp::Round && !parts.empty() && parts[0].size() == 1 && parts[0].peek().type == TokenType::Ident) {
    StringView s = parts[0].peek().value;
    if (identEquals(s, "nearest")) rounding = RoundingStrategy::Nearest;
    else if (identEquals(s, "up")) rounding = RoundingStrategy::Up;
    else if (identEquals(s, "down")) rounding = RoundingStrategy::Down;
    else if (identEquals(s, "to-zero")) rounding = RoundingStrategy::ToZero;
    else goto noStrategy;
    parts.erase(parts.begin());
  }
noStrategy:
  std::vector<RefPtr<const CalcNode>> kids;
  std::vector<bool> none;
  for (TokenRange& p : parts) {
    if (*op == CalcOp::Clamp && p.size() == 1 && p.peek().type == TokenType::Ident && identEquals(p.peek().value, "none")) {
      none.push_back(true);
      kids.push_back(nullptr);
      continue;
    }
    auto k = wholeSum(p);
    if (!k) return nullptr;
    none.push_back(false);
    kids.push_back(std::move(k));
  }
  size_t n = kids.size();
  auto arity = [&](size_t lo, size_t hi) { return n >= lo && n <= hi; };
  switch (*op) {
    case CalcOp::Min: case CalcOp::Max: case CalcOp::Hypot: if (!arity(1, SIZE_MAX)) return nullptr; break;
    case CalcOp::Clamp: {
      if (n != 3 || none[1]) return nullptr;
      // Values 4 §10.3: clamp(none, V, MAX) is min(V, MAX), clamp(MIN, V, none) is max(MIN, V).
      if (none[0] && none[2]) return kids[1];
      if (none[0]) return CalcNode::create(CalcOp::Min, {kids[1], kids[2]});
      if (none[2]) return CalcNode::create(CalcOp::Max, {kids[0], kids[1]});
      break;
    }
    case CalcOp::Round:
      if (n == 1 && kids[0]->type().isNumber()) kids.push_back(CalcNode::leaf(1, Unit::Number));
      else if (n != 2) return nullptr;
      break;
    case CalcOp::Mod: case CalcOp::Rem: case CalcOp::Atan2: case CalcOp::Pow: if (n != 2) return nullptr; break;
    case CalcOp::Log: if (!arity(1, 2)) return nullptr; break;
    case CalcOp::Progress: if (n != 3) return nullptr; break;
    default: if (n != 1) return nullptr; break;
  }
  auto node = CalcNode::create(*op, std::move(kids), rounding);
  return node->type().valid ? node : nullptr;
}

// CSS Anchor Positioning 1 §3.2 anchor( <anchor-name>? && <anchor-side>, <length-percentage>? ) and §4.1
// anchor-size( [ <anchor-name> || <anchor-size> ]? , <length-percentage>? ).
RefPtr<const CalcNode> CalcParser::anchorFunction(CalcOp op, TokenRange args) {
  if (op == CalcOp::Anchor ? !opts_.allowAnchor : !opts_.allowAnchorSize) return nullptr;
  std::vector<TokenRange> parts = splitArgs(args);
  if (parts.size() > 2) return nullptr;
  CSSValueVector items;
  RefPtr<const CSSValue> name, side;
  for (TokenRange r = parts[0]; !r.atEnd(); r.consumeWhitespace()) {
    const Token& t = r.peek();
    if (t.type == TokenType::Ident && t.value.size() > 2 && t.value[0] == '-' && t.value[1] == '-' && !name) {
      name = CSSCustomIdentValue::create(AtomicString(t.value));
      r.consume();
      continue;
    }
    if (side) return nullptr;
    if (op == CalcOp::Anchor && t.type == TokenType::Percentage) {
      side = CSSNumericValue::create(t.number, Unit::Percentage);
      r.consume();
      continue;
    }
    if (op == CalcOp::Anchor && t.type == TokenType::Function) {
      TokenRange c = r;
      auto pct = parseMathFunction(c, {1u << static_cast<int>(UnitCategory::Percent), {}}, ctx_);
      if (!pct) return nullptr;
      side = pct;
      r = c;
      continue;
    }
    if (t.type != TokenType::Ident) return nullptr;
    static const char* const kSides[] = {"inside", "outside", "top", "left", "right", "bottom", "start", "end",
                                         "self-start", "self-end", "center"};
    static const char* const kSizes[] = {"width", "height", "block", "inline", "self-block", "self-inline"};
    bool ok = false;
    if (op == CalcOp::Anchor) {
      for (const char* s : kSides) ok = ok || identEquals(t.value, s);
    } else {
      for (const char* s : kSizes) ok = ok || identEquals(t.value, s);
    }
    Keyword k = keywordFromName(t.value);
    if (!ok || k == Keyword::Invalid) return nullptr;
    side = CSSKeywordValue::get(k);
    r.consume();
  }
  if (op == CalcOp::Anchor && !side) return nullptr;
  if (name) items.push_back(name);
  if (side) items.push_back(side);
  std::vector<RefPtr<const CalcNode>> kids;
  if (parts.size() == 2) {
    auto fb = wholeSum(parts[1]);
    if (!fb || !fb->type().matches(UnitCategory::Length, true)) {
      if (!fb || !fb->type().matches(UnitCategory::Percent, false)) return nullptr;
    }
    kids.push_back(fb);
  }
  return CalcNode::create(op, std::move(kids), RoundingStrategy::Nearest,
                          CSSValueList::create(CSSValueList::Separator::Space, std::move(items)));
}

// CSS Values 5 §10.1 calc-size( <calc-size-basis>, <calc-sum> ): a top-level function only (a nested calc-size()
// may be the basis); `size` in the calculation refers to the basis.
RefPtr<const CalcNode> CalcParser::calcSize(TokenRange args, bool top) {
  if (!top || !opts_.allowCalcSize) return nullptr;
  std::vector<TokenRange> parts = splitArgs(args);
  if (parts.size() != 2) return nullptr;
  std::vector<RefPtr<const CalcNode>> kids;
  RefPtr<const CSSValue> basis;
  TokenRange b = parts[0];
  if (b.size() == 1 && b.peek().type == TokenType::Ident) {
    static const char* const kBasis[] = {"auto", "min-content", "max-content", "fit-content", "stretch", "any",
                                         "-webkit-fill-available"};
    bool ok = false;
    for (const char* s : kBasis) ok = ok || identEquals(b.peek().value, s);
    Keyword k = keywordFromName(b.peek().value);
    if (!ok || k == Keyword::Invalid) return nullptr;
    basis = CSSKeywordValue::get(k);
  } else if (b.size() >= 1 && b.peek().type == TokenType::Function && identEquals(b.peek().value, "calc-size")) {
    TokenRange c = b;
    const Token& fn = c.peek();
    TokenRange inner = c.consumeBlock();
    c.consumeWhitespace();
    auto nested = c.atEnd() ? calcSize(inner, true) : nullptr;
    if (!nested) return nullptr;
    kids.push_back(nested);
    (void)fn;
  } else {
    auto k = wholeSum(b);
    if (!k || !(k->type().matches(UnitCategory::Length, true) || k->type().matches(UnitCategory::Percent, false)))
      return nullptr;
    kids.push_back(k);
  }
  sizeKeyword_ = true;
  auto calc = wholeSum(parts[1]);
  sizeKeyword_ = false;
  if (!calc) return nullptr;
  kids.push_back(calc);
  return CalcNode::create(CalcOp::CalcSize, std::move(kids), RoundingStrategy::Nearest, std::move(basis));
}

}  // namespace

bool isMathFunctionName(StringView name) { return mathOp(name).has_value(); }

RefPtr<const CSSCalcValue> parseMathFunction(TokenRange& range, const CalcParseOptions& opts, const ParserContext& ctx) {
  TokenRange r = range;
  r.consumeWhitespace();
  const Token& fn = r.peek();
  if (fn.type != TokenType::Function || !isMathFunctionName(fn.value)) return nullptr;
  TokenRange args = r.consumeBlock();
  CalcParser p(ctx, opts);
  RefPtr<const CalcNode> root = p.function(fn, args, true);
  if (!root || !root->type().valid) return nullptr;
  bool ok = false;
  for (int c = 0; c <= static_cast<int>(UnitCategory::Flex) && !ok; ++c)
    if (opts.acceptedCategories & (1u << c)) ok = root->type().matches(static_cast<UnitCategory>(c), opts.allowPercent);
  if (!ok) return nullptr;
  range = r;
  return CSSCalcValue::create(simplify(*root), opts.range);
}

// ---------------------------------------------------------------------------------------------------------------
// Simplification (Values 4 §10.10).

namespace {

Unit canonicalUnit(Unit u) {
  switch (categoryOf(u)) {
    case UnitCategory::Length: return isAbsolute(u) ? Unit::Px : u;
    case UnitCategory::Angle: return Unit::Deg;
    case UnitCategory::Time: return Unit::S;
    case UnitCategory::Frequency: return Unit::Hz;
    case UnitCategory::Resolution: return Unit::Dppx;
    default: return u;
  }
}

RefPtr<const CalcNode> canonicalLeaf(const CalcNode& n) {
  Unit c = canonicalUnit(n.unit());
  if (c == n.unit() || n.unit() == Unit::X) return RefPtr<const CalcNode>(&n);
  return CalcNode::leaf(toCanonical(n.value(), n.unit()), c);
}

bool isTypedDivision(const CalcNode& n) {
  return n.op() == CalcOp::Invert && !n.children()[0]->type().isNumber();
}

// A product Blink keeps as one operation: it divides by a dimension or multiplies two non-number factors.
bool isOpaqueProduct(const CalcNode& n) {
  if (n.op() != CalcOp::Product) return false;
  int nonNumber = 0;
  for (const auto& c : n.children()) {
    if (isTypedDivision(*c)) return true;
    if (!c->type().isNumber()) ++nonNumber;
  }
  return nonNumber > 1;
}

int unitOrder(const CalcNode& n) {
  if (n.op() != CalcOp::Leaf) return 3;
  if (n.unit() == Unit::Number) return 0;
  return n.unit() == Unit::Percentage ? 1 : 2;
}

double roundTo(double a, double b, RoundingStrategy s) {
  // Values 4 §10.4.1.
  if (b == 0 || std::isnan(a) || std::isnan(b)) return NAN;
  if (std::isinf(a)) return std::isinf(b) ? NAN : a;
  if (std::isinf(b)) {
    switch (s) {
      case RoundingStrategy::Up: return a > 0 ? INFINITY : (a == 0 ? a : -0.0);
      case RoundingStrategy::Down: return a < 0 ? -INFINITY : (a == 0 ? a : 0.0);
      default: return a < 0 || std::signbit(a) ? -0.0 : 0.0;
    }
  }
  double q = a / b, lower = std::floor(q) * b, upper = std::ceil(q) * b;
  if (lower > upper) std::swap(lower, upper);
  switch (s) {
    case RoundingStrategy::Up: return upper;
    case RoundingStrategy::Down: return lower;
    case RoundingStrategy::ToZero: return std::fabs(lower) < std::fabs(upper) ? lower : upper;
    case RoundingStrategy::Nearest: return (a - lower) < (upper - a) ? lower : upper;
  }
  return NAN;
}

// Values 4 §10.5-§10.7 (and Values 5 progress()) on canonical values.
double applyOp(CalcOp op, const std::vector<double>& v, RoundingStrategy rounding) {
  auto rad = [](double deg) { return deg * kPi / 180; };
  auto deg = [](double r) { return r * 180 / kPi; };
  switch (op) {
    case CalcOp::Min: { double m = v[0]; for (double x : v) m = std::isnan(x) || std::isnan(m) ? NAN : std::min(m, x); return m; }
    case CalcOp::Max: { double m = v[0]; for (double x : v) m = std::isnan(x) || std::isnan(m) ? NAN : std::max(m, x); return m; }
    case CalcOp::Clamp: return std::isnan(v[0]) || std::isnan(v[1]) || std::isnan(v[2]) ? NAN : std::max(v[0], std::min(v[1], v[2]));
    case CalcOp::Round: return roundTo(v[0], v[1], rounding);
    case CalcOp::Mod: {
      if (v[1] == 0 || std::isinf(v[0])) return NAN;
      if (std::isinf(v[1])) return (v[0] < 0) == (v[1] < 0) || v[0] == 0 ? v[0] : NAN;
      return v[0] - v[1] * std::floor(v[0] / v[1]);
    }
    case CalcOp::Rem: {
      if (v[1] == 0 || std::isinf(v[0])) return NAN;
      if (std::isinf(v[1])) return v[0];
      return std::fmod(v[0], v[1]);
    }
    case CalcOp::Sin: return std::sin(rad(v[0]));
    case CalcOp::Cos: return std::cos(rad(v[0]));
    case CalcOp::Tan: {
      double r = std::fmod(v[0], 360);
      if (r == 90 || r == -270) return INFINITY;
      if (r == -90 || r == 270) return -INFINITY;
      return std::tan(rad(v[0]));
    }
    case CalcOp::Asin: return deg(std::asin(v[0]));
    case CalcOp::Acos: return deg(std::acos(v[0]));
    case CalcOp::Atan: return deg(std::atan(v[0]));
    case CalcOp::Atan2: return deg(std::atan2(v[0], v[1]));
    case CalcOp::Pow: return std::pow(v[0], v[1]);
    case CalcOp::Sqrt: return std::sqrt(v[0]);
    case CalcOp::Hypot: { double s = 0; for (double x : v) s = std::hypot(s, x); return s; }
    case CalcOp::Log: return v.size() == 2 ? std::log(v[0]) / std::log(v[1]) : std::log(v[0]);
    case CalcOp::Exp: return std::exp(v[0]);
    case CalcOp::Abs: return std::fabs(v[0]);
    case CalcOp::Sign: return v[0] > 0 ? 1 : v[0] < 0 ? -1 : v[0];
    case CalcOp::Progress: {
      double d = v[2] - v[1];
      double p = d == 0 ? 0 : (v[0] - v[1]) / d;
      return std::isnan(p) ? p : std::clamp(p, 0.0, 1.0);
    }
    default: return NAN;
  }
}

// The unit of an operation's result when every argument is a leaf of `argUnit`.
Unit resultUnit(CalcOp op, Unit argUnit) {
  switch (op) {
    case CalcOp::Sin: case CalcOp::Cos: case CalcOp::Tan: case CalcOp::Pow: case CalcOp::Sqrt: case CalcOp::Log:
    case CalcOp::Exp: case CalcOp::Sign: case CalcOp::Progress:
      return Unit::Number;
    case CalcOp::Asin: case CalcOp::Acos: case CalcOp::Atan: case CalcOp::Atan2: return Unit::Deg;
    default: return argUnit;
  }
}

RefPtr<const CalcNode> negate(const RefPtr<const CalcNode>& n) {
  if (n->op() == CalcOp::Leaf) return CalcNode::leaf(-n->value(), n->unit());
  if (n->op() == CalcOp::Negate) return n->children()[0];
  if (n->op() == CalcOp::Sum) {
    std::vector<RefPtr<const CalcNode>> terms;
    for (const auto& c : n->children()) terms.push_back(negate(c));
    return CalcNode::create(CalcOp::Sum, std::move(terms));
  }
  if (n->op() == CalcOp::Product && !isOpaqueProduct(*n) && n->children()[0]->isNumberLeaf()) {
    auto kids = n->children();
    kids[0] = CalcNode::leaf(-kids[0]->value(), Unit::Number);
    if (kids[0]->value() == 1 && kids.size() == 2) return kids[1];
    return CalcNode::create(CalcOp::Product, std::move(kids));
  }
  return CalcNode::create(CalcOp::Negate, {n});
}

RefPtr<const CalcNode> simplifySum(std::vector<RefPtr<const CalcNode>> in) {
  std::vector<RefPtr<const CalcNode>> flat;
  for (auto& c : in) {
    if (c->op() == CalcOp::Sum) flat.insert(flat.end(), c->children().begin(), c->children().end());
    else flat.push_back(c);
  }
  std::vector<RefPtr<const CalcNode>> out;
  for (auto& c : flat) {
    bool merged = false;
    if (c->op() == CalcOp::Leaf) {
      for (auto& o : out) {
        if (o->op() == CalcOp::Leaf && o->unit() == c->unit()) {
          o = CalcNode::leaf(o->value() + c->value(), o->unit());
          merged = true;
          break;
        }
      }
    }
    if (!merged) out.push_back(c);
  }
  // §10.13 order: number, percentage, dimensions by unit name, then other nodes as written.
  std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
    int oa = unitOrder(*a), ob = unitOrder(*b);
    if (oa != ob) return oa < ob;
    if (oa == 2) return unitName(a->unit()) < unitName(b->unit());
    return false;
  });
  if (out.size() == 1) return out[0];
  return CalcNode::create(CalcOp::Sum, std::move(out));
}

RefPtr<const CalcNode> simplifyProduct(std::vector<RefPtr<const CalcNode>> in) {
  std::vector<RefPtr<const CalcNode>> flat;
  for (auto& c : in) {
    if (c->op() == CalcOp::Product && !isOpaqueProduct(*c)) flat.insert(flat.end(), c->children().begin(), c->children().end());
    else flat.push_back(c);
  }
  double k = 1;
  bool sawNumber = false;
  std::vector<RefPtr<const CalcNode>> rest;
  for (auto& c : flat) {
    if (c->isNumberLeaf()) {
      k *= c->value();
      sawNumber = true;
    } else {
      rest.push_back(c);
    }
  }
  if (rest.empty()) return CalcNode::leaf(k, Unit::Number);
  bool typedDivision = false;
  int nonNumber = 0;
  for (auto& c : rest) {
    typedDivision = typedDivision || isTypedDivision(*c);
    if (!c->type().isNumber()) ++nonNumber;
  }
  if (!typedDivision && rest.size() == 1) {
    const auto& only = rest[0];
    if (only->op() == CalcOp::Leaf) return CalcNode::leaf(only->value() * k, only->unit());
    if (only->op() == CalcOp::Sum) {
      bool allLeaves = true;
      for (const auto& t : only->children()) allLeaves = allLeaves && t->op() == CalcOp::Leaf;
      if (allLeaves) {
        std::vector<RefPtr<const CalcNode>> terms;
        for (const auto& t : only->children()) terms.push_back(CalcNode::leaf(t->value() * k, t->unit()));
        return simplifySum(std::move(terms));
      }
    }
    if (!sawNumber || k == 1) return only;
  }
  (void)nonNumber;
  std::stable_sort(rest.begin(), rest.end(), [](const auto& a, const auto& b) {
    auto rank = [](const CalcNode& n) { return n.op() == CalcOp::Invert ? 4 : unitOrder(n); };
    return rank(*a) < rank(*b);
  });
  if (sawNumber && !(k == 1 && !rest.empty())) rest.insert(rest.begin(), CalcNode::leaf(k, Unit::Number));
  if (rest.size() == 1) return rest[0];
  return CalcNode::create(CalcOp::Product, std::move(rest));
}

}  // namespace

RefPtr<const CalcNode> simplify(const CalcNode& n) {
  if (n.op() == CalcOp::Leaf) return canonicalLeaf(n);
  std::vector<RefPtr<const CalcNode>> kids;
  kids.reserve(n.children().size());
  for (const auto& c : n.children()) kids.push_back(simplify(*c));
  switch (n.op()) {
    case CalcOp::Sum: return simplifySum(std::move(kids));
    case CalcOp::Product: return simplifyProduct(std::move(kids));
    case CalcOp::Negate: return negate(kids[0]);
    case CalcOp::Invert:
      if (kids[0]->isNumberLeaf()) return CalcNode::leaf(1 / kids[0]->value(), Unit::Number);
      if (kids[0]->op() == CalcOp::Invert) return kids[0]->children()[0];
      return CalcNode::create(CalcOp::Invert, std::move(kids));
    case CalcOp::Min: case CalcOp::Max: case CalcOp::Clamp: case CalcOp::Round: case CalcOp::Mod: case CalcOp::Rem:
    case CalcOp::Sin: case CalcOp::Cos: case CalcOp::Tan: case CalcOp::Asin: case CalcOp::Acos: case CalcOp::Atan:
    case CalcOp::Atan2: case CalcOp::Pow: case CalcOp::Sqrt: case CalcOp::Hypot: case CalcOp::Log: case CalcOp::Exp:
    case CalcOp::Abs: case CalcOp::Sign: case CalcOp::Progress: {
      // Every argument a context-free leaf of one canonical unit: compute now (Chrome keeps min(1em, 2em),
      // round(down, 10.5em, 1em) and percentages as written).
      bool ok = !kids.empty();
      for (const auto& k : kids) ok = ok && k->op() == CalcOp::Leaf && k->unit() == kids[0]->unit();
      ok = ok && (kids[0]->unit() == Unit::Number || isAbsolute(kids[0]->unit()));
      if (ok) {
        std::vector<double> v;
        for (const auto& k : kids) v.push_back(k->value());
        // Trigonometric functions of a <number> take radians (Values 4 §10.6); angles are canonical degrees.
        if ((n.op() == CalcOp::Sin || n.op() == CalcOp::Cos || n.op() == CalcOp::Tan) && kids[0]->unit() == Unit::Number)
          v[0] = v[0] * 180 / kPi;
        return CalcNode::leaf(applyOp(n.op(), v, n.rounding()), resultUnit(n.op(), kids[0]->unit()));
      }
      return CalcNode::create(n.op(), std::move(kids), n.rounding(), n.extra());
    }
    default: return CalcNode::create(n.op(), std::move(kids), n.rounding(), n.extra());
  }
}

std::optional<double> evaluateContextFree(const CalcNode& n) {
  if (n.op() == CalcOp::Leaf) {
    if (n.unit() == Unit::Percentage || (categoryOf(n.unit()) != UnitCategory::Number && !isAbsolute(n.unit())))
      return std::nullopt;
    return toCanonical(n.value(), n.unit());
  }
  if (n.op() == CalcOp::Anchor || n.op() == CalcOp::AnchorSize || n.op() == CalcOp::SiblingIndex ||
      n.op() == CalcOp::SiblingCount || n.op() == CalcOp::CalcSize || n.op() == CalcOp::SizeKeyword)
    return std::nullopt;
  std::vector<double> v;
  for (const auto& c : n.children()) {
    auto x = evaluateContextFree(*c);
    if (!x) return std::nullopt;
    v.push_back(*x);
  }
  switch (n.op()) {
    case CalcOp::Sum: { double s = 0; for (double x : v) s += x; return s; }
    case CalcOp::Product: { double p = 1; for (double x : v) p *= x; return p; }
    case CalcOp::Negate: return -v[0];
    case CalcOp::Invert: return 1 / v[0];
    case CalcOp::Constant: return n.value();
    default:
      if ((n.op() == CalcOp::Sin || n.op() == CalcOp::Cos || n.op() == CalcOp::Tan) && n.children()[0]->type().isNumber())
        v[0] = v[0] * 180 / kPi;   // radians
      return applyOp(n.op(), v, n.rounding());
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Serialization (Values 4 §10.13, Chrome's forms noted at the top of the file).

namespace {

void serializeNode(const CalcNode& n, StringBuilder& b, bool nested);

void serializeLeaf(double v, Unit u, StringBuilder& b) {
  if (std::isfinite(v)) {
    b.append(serializeNumber(v));
    b.appendLatin1(unitName(u));
    return;
  }
  b.append(serializeNumber(v));   // infinity, -infinity, NaN
  if (u != Unit::Number) {
    b.append(" * 1");
    b.appendLatin1(unitName(u));
  }
}

void serializeArgs(const CalcNode& n, StringBuilder& b) {
  for (size_t i = 0; i < n.children().size(); ++i) {
    if (i) b.append(", ");
    serializeNode(*n.children()[i], b, false);
  }
}

void serializeNode(const CalcNode& n, StringBuilder& b, bool nested) {
  switch (n.op()) {
    case CalcOp::Leaf: serializeLeaf(n.value(), n.unit(), b); return;
    case CalcOp::Constant: b.append(serializeNumber(n.value())); return;
    case CalcOp::SizeKeyword: b.append("size"); return;
    case CalcOp::Sum: {
      if (nested) b.append(u'(');
      for (size_t i = 0; i < n.children().size(); ++i) {
        const CalcNode& c = *n.children()[i];
        if (i == 0) {
          serializeNode(c, b, true);
        } else if (c.op() == CalcOp::Negate) {
          b.append(" - ");
          serializeNode(*c.children()[0], b, true);
        } else if (c.op() == CalcOp::Leaf && (c.value() < 0 || (std::isinf(c.value()) && c.value() < 0))) {
          b.append(" - ");
          serializeLeaf(-c.value(), c.unit(), b);
        } else {
          b.append(" + ");
          serializeNode(c, b, true);
        }
      }
      if (nested) b.append(u')');
      return;
    }
    case CalcOp::Product: {
      if (nested) b.append(u'(');
      for (size_t i = 0; i < n.children().size(); ++i) {
        const CalcNode& c = *n.children()[i];
        if (i && c.op() == CalcOp::Invert) {
          b.append(" / ");
          serializeNode(*c.children()[0], b, true);
          continue;
        }
        if (i) b.append(" * ");
        serializeNode(c, b, true);
      }
      if (nested) b.append(u')');
      return;
    }
    case CalcOp::Negate:
      b.append("(-1 * ");
      serializeNode(*n.children()[0], b, true);
      b.append(u')');
      return;
    case CalcOp::Invert:
      b.append("(1 / ");
      serializeNode(*n.children()[0], b, true);
      b.append(u')');
      return;
    case CalcOp::Round: {
      b.append("round(");
      static const char* const kStrategies[] = {"", "up, ", "down, ", "to-zero, "};
      b.append(kStrategies[static_cast<int>(n.rounding())]);
      serializeArgs(n, b);
      b.append(u')');
      return;
    }
    case CalcOp::Anchor:
    case CalcOp::AnchorSize: {
      b.append(opName(n.op()));
      b.append(u'(');
      if (n.extra()) b.append(n.extra()->cssText());
      if (!n.children().empty()) {
        if (n.extra() && n.extra()->to<CSSValueList>().size()) b.append(", ");
        serializeNode(*n.children()[0], b, false);
      }
      b.append(u')');
      return;
    }
    case CalcOp::CalcSize: {
      b.append("calc-size(");
      if (n.extra()) {
        b.append(n.extra()->cssText());
      } else {
        serializeNode(*n.children()[0], b, false);
      }
      b.append(", ");
      serializeNode(*n.children().back(), b, false);
      b.append(u')');
      return;
    }
    default: {
      const char* name = opName(n.op());
      b.append(name ? name : "calc");
      b.append(u'(');
      serializeArgs(n, b);
      b.append(u')');
      return;
    }
  }
}

bool serializesAsFunction(CalcOp op) {
  switch (op) {
    case CalcOp::Min: case CalcOp::Max: case CalcOp::Clamp: case CalcOp::Round: case CalcOp::Mod: case CalcOp::Rem:
    case CalcOp::Hypot: case CalcOp::Abs: case CalcOp::Sign: case CalcOp::Progress: case CalcOp::Anchor:
    case CalcOp::AnchorSize: case CalcOp::CalcSize:
      return true;
    default: return false;
  }
}

}  // namespace

String serializeCalc(const CalcNode& n) {
  StringBuilder b;
  if (serializesAsFunction(n.op())) {
    serializeNode(n, b, false);
  } else {
    b.append("calc(");
    serializeNode(n, b, false);
    b.append(u')');
  }
  return b.releaseString();
}

// ---------------------------------------------------------------------------------------------------------------
// Evaluation (Values 4 §10.11): canonical units, percentages against the resolver's base.

namespace {
double leafValue(const CalcNode& n, const CalcResolver& r) {
  if (n.unit() == Unit::Percentage) {
    auto base = r.percentageBase();
    return base ? n.value() * *base / 100.0 : NAN;
  }
  if (isAbsolute(n.unit()) || categoryOf(n.unit()) == UnitCategory::Number) return toCanonical(n.value(), n.unit());
  if (categoryOf(n.unit()) == UnitCategory::Length) return r.lengthToPx(n.value(), n.unit());
  return n.value();
}
}  // namespace

double evaluateCalc(const CalcNode& n, const CalcResolver& r) {
  const auto& c = n.children();
  switch (n.op()) {
    case CalcOp::Leaf: return leafValue(n, r);
    case CalcOp::Constant: return n.value();
    case CalcOp::SizeKeyword: return r.calcSizeBasis().value_or(NAN);
    case CalcOp::SiblingIndex: return r.siblingIndex();
    case CalcOp::SiblingCount: return r.siblingCount();
    case CalcOp::Anchor:
    case CalcOp::AnchorSize: {
      if (auto v = r.anchor(n)) return *v;
      return c.empty() ? NAN : evaluateCalc(*c[0], r);
    }
    case CalcOp::CalcSize: return c.empty() ? NAN : evaluateCalc(*c.back(), r);
    default: break;
  }
  std::vector<double> v;
  v.reserve(c.size());
  for (const auto& child : c) v.push_back(evaluateCalc(*child, r));
  if (v.empty()) return NAN;
  if ((n.op() == CalcOp::Sin || n.op() == CalcOp::Cos || n.op() == CalcOp::Tan) && c[0]->type().isNumber())
    v[0] = v[0] * 180 / kPi;   // radians
  switch (n.op()) {
    case CalcOp::Sum: { double s = 0; for (double x : v) s += x; return s; }
    case CalcOp::Product: { double p = 1; for (double x : v) p *= x; return p; }
    case CalcOp::Negate: return -v[0];
    case CalcOp::Invert: return 1.0 / v[0];
    default: return applyOp(n.op(), v, n.rounding());
  }
}

}  // namespace web::css
