// Math functions, wave-0 stub owned by css-values: the CalcNode tree and a
// direct evaluator/serializer for the arithmetic and comparison nodes; no
// parser yet (parseMathFunction returns null so math functions stay
// unparsed values), simplify() is the identity.
#include "css/values/calc.h"

#include <algorithm>
#include <cmath>

#include "css/om/serialize.h"

namespace web::css {

// Values 4 §10.9.1 "determine the type of a calculation" for a leaf.
CalcType CalcType::forUnit(Unit u) {
  CalcType t;
  switch (categoryOf(u)) {
    case UnitCategory::Length: t.exponents[kLength] = 1; break;
    case UnitCategory::Angle: t.exponents[kAngle] = 1; break;
    case UnitCategory::Time: t.exponents[kTime] = 1; break;
    case UnitCategory::Frequency: t.exponents[kFrequency] = 1; break;
    case UnitCategory::Resolution: t.exponents[kResolution] = 1; break;
    case UnitCategory::Flex: t.exponents[kFlex] = 1; break;
    case UnitCategory::Percent: t.exponents[kPercent] = 1; break;
    case UnitCategory::Number: break;
    case UnitCategory::Other: t.valid = false; break;
  }
  return t;
}

RefPtr<const CalcNode> CalcNode::leaf(double value, Unit unit) {
  RefPtr<CalcNode> n = adoptRef(new CalcNode());
  n->op_ = CalcOp::Leaf;
  n->value_ = value;
  n->unit_ = unit;
  n->type_ = CalcType::forUnit(unit);
  return n;
}

RefPtr<const CalcNode> CalcNode::create(CalcOp op, std::vector<RefPtr<const CalcNode>> children,
                                        RoundingStrategy rounding, RefPtr<const CSSValue> extra) {
  RefPtr<CalcNode> n = adoptRef(new CalcNode());
  n->op_ = op;
  n->rounding_ = rounding;
  n->children_ = std::move(children);
  n->extra_ = std::move(extra);
  // Sums and comparisons take their operands' (matching) type; products add
  // exponents (§10.9.1 "add two types" / "multiply two types").
  if (!n->children_.empty()) n->type_ = n->children_[0]->type();
  if (op == CalcOp::Product) {
    for (size_t i = 1; i < n->children_.size(); ++i)
      for (size_t b = 0; b < CalcType::kBaseCount; ++b) n->type_.exponents[b] += n->children_[i]->type().exponents[b];
  } else if (op == CalcOp::Invert && !n->children_.empty()) {
    for (auto& e : n->type_.exponents) e = static_cast<int8_t>(-e);
  }
  return n;
}

String CSSCalcValue::cssText() const { return serializeCalc(*root_); }
bool CSSCalcValue::equals(const CSSValue& o) const { return o.is<CSSCalcValue>() && o.cssText() == cssText(); }

RefPtr<const CSSCalcValue> parseMathFunction(TokenRange&, const CalcParseOptions&, const ParserContext&) {
  return nullptr;
}

RefPtr<const CalcNode> simplify(const CalcNode& n) { return RefPtr<const CalcNode>(&n); }

namespace {

const char* functionName(CalcOp op) {
  switch (op) {
    case CalcOp::Min: return "min";
    case CalcOp::Max: return "max";
    case CalcOp::Clamp: return "clamp";
    case CalcOp::Round: return "round";
    case CalcOp::Mod: return "mod";
    case CalcOp::Rem: return "rem";
    case CalcOp::Sin: return "sin";
    case CalcOp::Cos: return "cos";
    case CalcOp::Tan: return "tan";
    case CalcOp::Asin: return "asin";
    case CalcOp::Acos: return "acos";
    case CalcOp::Atan: return "atan";
    case CalcOp::Atan2: return "atan2";
    case CalcOp::Pow: return "pow";
    case CalcOp::Sqrt: return "sqrt";
    case CalcOp::Hypot: return "hypot";
    case CalcOp::Log: return "log";
    case CalcOp::Exp: return "exp";
    case CalcOp::Abs: return "abs";
    case CalcOp::Sign: return "sign";
    case CalcOp::Progress: return "progress";
    case CalcOp::Anchor: return "anchor";
    case CalcOp::AnchorSize: return "anchor-size";
    case CalcOp::SiblingIndex: return "sibling-index";
    case CalcOp::SiblingCount: return "sibling-count";
    case CalcOp::CalcSize: return "calc-size";
    default: return nullptr;
  }
}

void serializeNode(const CalcNode& n, StringBuilder& b, bool top) {
  switch (n.op()) {
    case CalcOp::Leaf:
      if (top) b.append("calc(");
      b.append(serializeNumber(n.value()));
      b.appendLatin1(unitName(n.unit()));
      if (top) b.append(u')');
      return;
    case CalcOp::Constant: b.append(serializeNumber(n.value())); return;
    case CalcOp::SizeKeyword: b.append("size"); return;
    case CalcOp::Sum:
    case CalcOp::Product: {
      b.append(top ? "calc(" : "(");
      for (size_t i = 0; i < n.children().size(); ++i) {
        const CalcNode& c = *n.children()[i];
        if (i) {
          bool neg = c.op() == CalcOp::Negate, inv = c.op() == CalcOp::Invert;
          if (n.op() == CalcOp::Sum) {
            b.append(neg ? " - " : " + ");
          } else {
            b.append(inv ? " / " : " * ");
          }
          if ((neg || inv) && !c.children().empty()) {
            serializeNode(*c.children()[0], b, false);
            continue;
          }
        }
        serializeNode(c, b, false);
      }
      b.append(u')');
      return;
    }
    case CalcOp::Negate:
      b.append("(-1 * ");
      if (!n.children().empty()) serializeNode(*n.children()[0], b, false);
      b.append(u')');
      return;
    case CalcOp::Invert:
      b.append("(1 / ");
      if (!n.children().empty()) serializeNode(*n.children()[0], b, false);
      b.append(u')');
      return;
    default: {
      const char* name = functionName(n.op());
      b.append(name ? name : "calc");
      b.append(u'(');
      for (size_t i = 0; i < n.children().size(); ++i) {
        if (i) b.append(", ");
        serializeNode(*n.children()[i], b, false);
      }
      b.append(u')');
      return;
    }
  }
}

double canonicalLeaf(const CalcNode& n, const CalcResolver& r) {
  if (n.unit() == Unit::Percentage) {
    auto base = r.percentageBase();
    return base ? n.value() * *base / 100.0 : NAN;
  }
  if (isAbsolute(n.unit()) || categoryOf(n.unit()) == UnitCategory::Number) return toCanonical(n.value(), n.unit());
  if (categoryOf(n.unit()) == UnitCategory::Length) return r.lengthToPx(n.value(), n.unit());
  return n.value();
}

}  // namespace

String serializeCalc(const CalcNode& n) {
  StringBuilder b;
  serializeNode(n, b, true);
  return b.releaseString();
}

// Direct evaluation (Values 4 §10.11 for the nodes wave 0 can build).
double evaluateCalc(const CalcNode& n, const CalcResolver& r) {
  const auto& c = n.children();
  auto arg = [&](size_t i) { return i < c.size() ? evaluateCalc(*c[i], r) : NAN; };
  switch (n.op()) {
    case CalcOp::Leaf: return canonicalLeaf(n, r);
    case CalcOp::Constant: return n.value();
    case CalcOp::Sum: {
      double s = 0;
      for (size_t i = 0; i < c.size(); ++i) s += arg(i);
      return s;
    }
    case CalcOp::Product: {
      double p = 1;
      for (size_t i = 0; i < c.size(); ++i) p *= arg(i);
      return p;
    }
    case CalcOp::Negate: return -arg(0);
    case CalcOp::Invert: return 1.0 / arg(0);
    case CalcOp::Min:
    case CalcOp::Max: {
      if (c.empty()) return NAN;
      double v = arg(0);
      for (size_t i = 1; i < c.size(); ++i) v = n.op() == CalcOp::Min ? std::min(v, arg(i)) : std::max(v, arg(i));
      return v;
    }
    case CalcOp::Clamp: return std::max(arg(0), std::min(arg(1), arg(2)));
    case CalcOp::Abs: return std::fabs(arg(0));
    case CalcOp::Sign: {
      double v = arg(0);
      return v > 0 ? 1 : v < 0 ? -1 : v;
    }
    case CalcOp::Sqrt: return std::sqrt(arg(0));
    case CalcOp::Pow: return std::pow(arg(0), arg(1));
    case CalcOp::Exp: return std::exp(arg(0));
    case CalcOp::Hypot: {
      double s = 0;
      for (size_t i = 0; i < c.size(); ++i) s += arg(i) * arg(i);
      return std::sqrt(s);
    }
    case CalcOp::SiblingIndex: return r.siblingIndex();
    case CalcOp::SiblingCount: return r.siblingCount();
    case CalcOp::Anchor:
    case CalcOp::AnchorSize: {
      auto v = r.anchor(n);
      return v ? *v : NAN;
    }
    default: return NAN;
  }
}

}  // namespace web::css
