// Math functions (CSS Values 4 §10, Values 5 additions): the CalcNode tree,
// its type (§10.9), simplification (§10.10), serialization (§10.13) and
// evaluation (§10.11).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/values/css_value.h"
#include "css/values/units.h"

namespace web::css {

enum class CalcOp : uint8_t { Leaf, Sum, Product, Negate, Invert, Min, Max, Clamp, Round, Mod, Rem, Sin, Cos, Tan,
  Asin, Acos, Atan, Atan2, Pow, Sqrt, Hypot, Log, Exp, Abs, Sign, Progress, Anchor, AnchorSize, SiblingIndex,
  SiblingCount, CalcSize, Constant /* e, pi, infinity, -infinity, NaN */, SizeKeyword /* calc-size() "size" */ };
enum class RoundingStrategy : uint8_t { Nearest, Up, Down, ToZero };

// Values 4 §10.9.1 type: exponents per base type + percent hint.
struct CalcType {
  enum Base : uint8_t { kLength, kAngle, kTime, kFrequency, kResolution, kFlex, kPercent, kBaseCount };
  std::array<int8_t, kBaseCount> exponents{};
  std::optional<Base> percentHint;
  bool valid = true;
  static CalcType forUnit(Unit);
  static CalcType invalid() { CalcType t; t.valid = false; return t; }
  // CSS Typed OM §4.2 "add two types" / "multiply two types" (invalid when they cannot be combined).
  static CalcType add(const CalcType&, const CalcType&);
  static CalcType multiply(const CalcType&, const CalcType&);
  CalcType inverted() const;
  bool isNumber() const;     // every exponent 0, no percent hint
  // Values 4 §10.9.1 "matches": `cat` (Length, Angle, ..., Number) or Percent alone; with allowPercent a
  // percent hint equal to `cat` also matches (<length-percentage> and friends).
  bool matches(UnitCategory cat, bool allowPercent) const;
  bool operator==(const CalcType&) const = default;
};

class CalcNode final : public RefCounted<CalcNode> {
 public:
  static RefPtr<const CalcNode> leaf(double value, Unit unit);
  // children may be empty (sibling-index(), size); the node's type is derived from op and children.
  static RefPtr<const CalcNode> create(CalcOp op, std::vector<RefPtr<const CalcNode>> children,
                                       RoundingStrategy rounding = RoundingStrategy::Nearest,
                                       RefPtr<const CSSValue> extra = nullptr);
  CalcOp op() const { return op_; }
  double value() const { return value_; }
  Unit unit() const { return unit_; }
  RoundingStrategy rounding() const { return rounding_; }
  const std::vector<RefPtr<const CalcNode>>& children() const { return children_; }
  const CalcType& type() const { return type_; }
  // anchor(): space list [<dashed-ident>?, side]; anchor-size(): space list [<dashed-ident>?, <anchor-size>?];
  // calc-size(): the basis keyword when the basis is not a calculation (children are then [calculation]).
  RefPtr<const CSSValue> extra() const { return extra_; }
  bool isNumericLeaf() const { return op_ == CalcOp::Leaf; }
  bool isNumberLeaf() const { return op_ == CalcOp::Leaf && (unit_ == Unit::Number || unit_ == Unit::Integer); }
  bool equals(const CalcNode&) const;

 private:
  CalcOp op_ = CalcOp::Leaf;
  double value_ = 0;
  Unit unit_ = Unit::Number;
  RoundingStrategy rounding_ = RoundingStrategy::Nearest;
  std::vector<RefPtr<const CalcNode>> children_;
  CalcType type_;
  RefPtr<const CSSValue> extra_;
};

class CSSCalcValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Calc;
  static RefPtr<const CSSCalcValue> create(RefPtr<const CalcNode> root, ValueRange range) {
    return makeRef<CSSCalcValue>(std::move(root), range);
  }
  const CalcNode& root() const { return *root_; }
  CalcType type() const { return root_->type(); }
  ValueRange range() const { return range_; }
  String cssText() const override;
  bool equals(const CSSValue& o) const override;
  CSSCalcValue(RefPtr<const CalcNode> r, ValueRange range) : CSSValue(kKind), root_(std::move(r)), range_(range) {}

 private:
  RefPtr<const CalcNode> root_;
  ValueRange range_;
};

struct CalcParseOptions { uint32_t acceptedCategories; ValueRange range; bool allowPercent = true;
                          bool allowAnchor = false; bool allowCalcSize = false;
                          bool allowAnchorSize = false;   // anchor-size() (sizing, inset and margin properties)
};
// acceptedCategories is a bit set of (1 << UnitCategory). Consumes one math function at the cursor (leading
// whitespace skipped); null and the cursor unchanged when it is not one, or its type does not match.
RefPtr<const CSSCalcValue> parseMathFunction(TokenRange&, const CalcParseOptions&, const ParserContext&);
bool isMathFunctionName(StringView);                           // calc, min, ..., sibling-index (ASCII case-insensitive)
RefPtr<const CalcNode> simplify(const CalcNode&);              // §10.10 with context-free conversions only
String serializeCalc(const CalcNode&);                         // §10.13
// The value of a calculation that needs no context (no relative units, percentages, anchors or sibling
// functions), in canonical units; nullopt otherwise.
std::optional<double> evaluateContextFree(const CalcNode&);

class CalcResolver {                                            // implemented by style and layout
 public:
  virtual ~CalcResolver() = default;
  virtual double lengthToPx(double value, Unit unit) const = 0;       // relative units
  virtual std::optional<double> percentageBase() const = 0;          // null = percentages unresolvable
  virtual std::optional<double> anchor(const CalcNode&) const { return std::nullopt; }
  virtual double siblingIndex() const { return 1; }
  virtual double siblingCount() const { return 1; }
  virtual std::optional<double> calcSizeBasis() const { return std::nullopt; }   // calc-size() "size"
};
double evaluateCalc(const CalcNode&, const CalcResolver&);     // canonical unit result, clamped by the caller

}  // namespace web::css
