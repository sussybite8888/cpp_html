// The number formatting engine of Intl.NumberFormat (ECMA-402 §15), shared
// with PluralRules (§16) and RelativeTimeFormat (§17): exact decimal values,
// the rounding of FormatNumericToString (§15.5.3) and the en-US patterns of
// PartitionNumberPattern (§15.5.4). Internal to src/js/intl.
#pragma once

#if CPP_HTML_ENABLE_JS

#include <optional>
#include <string>
#include <string_view>

#include "js/intl/intl_internal.h"

namespace web::js::intl {

// An exact decimal (-1)^negative × 0.d1d2…dn × 10^exponent: `digits` has no
// leading or trailing zeros and is empty for zero.
struct Decimal {
  enum class Kind : uint8_t { Finite, NaN, Infinity };
  Kind kind = Kind::Finite;
  bool negative = false;
  std::string digits;
  int exponent = 0;

  bool isFinite() const { return kind == Kind::Finite; }
  bool isZero() const { return kind == Kind::Finite && digits.empty(); }
  // floor(log10(|x|)) of a nonzero finite value.
  int magnitude() const { return exponent - 1; }
  bool isInteger() const { return digits.size() <= static_cast<size_t>(exponent > 0 ? exponent : 0) || digits.empty(); }
  void normalize();
  void scale(int powerOfTen) {
    if (!digits.empty()) exponent += powerOfTen;
  }
  static Decimal fromDouble(double value);
  // StringNumericLiteral (ECMA-262 §7.1.4.1.1) read exactly; NaN when the
  // string is not one.
  static Decimal fromString(std::string_view s);
  // A decimal integer string with an optional leading '-'.
  static Decimal fromIntegerString(std::string_view s);
  // Plain decimal notation ("-1234.5"), for diagnostics and plural rules.
  std::string toPlainString() const;
};

// ToIntlMathematicalValue (§15.5.16). Returns false with a pending exception.
bool toIntlMathematicalValue(JSContext* ctx, JSValueConst value, Decimal& out);

enum class RoundingMode : uint8_t { Ceil, Floor, Expand, Trunc, HalfCeil, HalfFloor, HalfExpand, HalfTrunc, HalfEven };
enum class RoundingType : uint8_t { FractionDigits, SignificantDigits, MorePrecision, LessPrecision };

struct DigitOptions {
  int minimumIntegerDigits = 1;
  int minimumFractionDigits = 0;
  int maximumFractionDigits = 3;
  int minimumSignificantDigits = 1;
  int maximumSignificantDigits = 21;
  int roundingIncrement = 1;
  RoundingMode roundingMode = RoundingMode::HalfExpand;
  RoundingType roundingType = RoundingType::FractionDigits;
  std::string roundingPriority = "auto";  // [[ComputedRoundingPriority]]
  bool stripIfInteger = false;            // trailingZeroDisplay "stripIfInteger"
};

// SetNumberFormatDigitOptions (§15.1.3). Returns false with a pending exception.
bool setDigitOptions(JSContext* ctx, JSValueConst options, int mnfdDefault, int mxfdDefault, bool compact,
                     DigitOptions& out);
const char* roundingModeName(RoundingMode mode);
// Adds minimumIntegerDigits ... trailingZeroDisplay to a resolvedOptions list.
void appendDigitOptions(JSContext* ctx, const DigitOptions& d, std::vector<std::pair<const char*, JSValue>>& props,
                        bool withIncrement);

// FormatNumericToString (§15.5.3): the rounded value and its digits.
struct RawNumber {
  Decimal rounded;
  std::string integer;   // at least minimumIntegerDigits digits, ungrouped
  std::string fraction;  // without the separator
};
RawNumber formatNumericToString(const DigitOptions& d, const Decimal& x);

// A formatted number split the way ICU's range formatter sees it: the
// pattern affixes around the number ("middle": sign, currency symbol,
// percent sign, compact suffix), the exponent ("inner") and a unit or
// currency long name ("outer", keyed by its unit so a range can collapse it).
struct FormattedNumber {
  Parts prefix;
  Parts number;
  Parts inner;
  Parts suffix;
  Parts outer;
  std::string outerKey;
  std::string pluralSource;  // the formatted digits plural rules see
  Parts all() const;
};

struct NumberFormatConfig {
  std::string locale = "en-US";
  std::string numberingSystem = "latn";
  std::string style = "decimal";  // decimal, percent, currency, unit
  std::string currency;           // uppercase ISO 4217
  std::string currencyDisplay = "symbol";
  std::string currencySign = "standard";
  std::string unit;
  std::string unitDisplay = "short";
  std::string notation = "standard";  // standard, scientific, engineering, compact
  std::string compactDisplay = "short";
  std::string useGrouping = "auto";  // always, auto, min2, false
  std::string signDisplay = "auto";
  DigitOptions digits;
};

// PartitionNumberPattern (§15.5.4) for en-US. `rangePlural` replaces the
// plural category of a long unit or currency name (formatRange).
FormattedNumber formatNumber(const NumberFormatConfig& config, const Decimal& x, const char* rangePlural = nullptr);
Parts formatNumberToParts(const NumberFormatConfig& config, const Decimal& x);
// PartitionNumberRangePattern (§15.5.21) with ICU's collapse and spacing.
Parts formatNumberRangeToParts(const NumberFormatConfig& config, const Decimal& x, const Decimal& y);

// The en unit pattern ("{0} km") of a well-formed unit identifier for a
// width and plural category; empty when unknown.
std::string unitPattern(std::string_view unit, std::string_view width, bool plural);
bool isWellFormedUnitIdentifier(std::string_view unit);
// The currency symbol / narrow symbol / long name for a plural category.
std::string currencySymbol(std::string_view code, bool narrow);
std::string currencyLongName(std::string_view code, bool plural);

}  // namespace web::js::intl

#endif  // CPP_HTML_ENABLE_JS
