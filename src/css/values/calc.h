// Math functions (CSS Values 4 §10, Values 5 additions): the CalcNode tree,
// its type, simplification, serialization and evaluation. Owned later by
// css-values; wave 0 parses no math function (parseMathFunction returns null).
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
  bool operator==(const CalcType&) const = default;
};

class CalcNode final : public RefCounted<CalcNode> {
 public:
  static RefPtr<const CalcNode> leaf(double value, Unit unit);
  static RefPtr<const CalcNode> create(CalcOp op, std::vector<RefPtr<const CalcNode>> children,
                                       RoundingStrategy rounding = RoundingStrategy::Nearest,
                                       RefPtr<const CSSValue> extra = nullptr);
  CalcOp op() const { return op_; }
  double value() const { return value_; }
  Unit unit() const { return unit_; }
  RoundingStrategy rounding() const { return rounding_; }
  const std::vector<RefPtr<const CalcNode>>& children() const { return children_; }
  const CalcType& type() const { return type_; }
  RefPtr<const CSSValue> extra() const { return extra_; }      // anchor()/anchor-size() name, side, fallback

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
                          bool allowAnchor = false; bool allowCalcSize = false; };
// acceptedCategories is a bit set of (1 << UnitCategory).
RefPtr<const CSSCalcValue> parseMathFunction(TokenRange&, const CalcParseOptions&, const ParserContext&);
RefPtr<const CalcNode> simplify(const CalcNode&);              // §10.10 with context-free conversions only
String serializeCalc(const CalcNode&);                         // §10.13

class CalcResolver {                                            // implemented by style and layout
 public:
  virtual ~CalcResolver() = default;
  virtual double lengthToPx(double value, Unit unit) const = 0;       // relative units
  virtual std::optional<double> percentageBase() const = 0;          // null = percentages unresolvable
  virtual std::optional<double> anchor(const CalcNode&) const { return std::nullopt; }
  virtual double siblingIndex() const { return 1; }
  virtual double siblingCount() const { return 1; }
};
double evaluateCalc(const CalcNode&, const CalcResolver&);     // canonical unit result, clamped by the caller

}  // namespace web::css
