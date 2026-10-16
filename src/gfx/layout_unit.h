// LayoutUnit: fixed-point layout coordinate with 1/64 px resolution, the same
// representation Blink uses. Layout stores every geometric result as a
// LayoutUnit so that rounding behaves like Chrome's (sub-pixel positions are
// kept, accumulated error is bounded, and pixel snapping happens at paint).
//
// Arithmetic saturates instead of overflowing. Conversions from float round
// toward zero (truncation) exactly as Blink's LayoutUnit(float) does;
// fromFloatCeil/fromFloatFloor/fromFloatRound are available for callers
// that need a specific rounding direction.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <ostream>

namespace web::gfx {

class LayoutUnit {
 public:
  static constexpr int kFractionalBits = 6;
  static constexpr int kFixedPointDenominator = 1 << kFractionalBits;
  static constexpr int32_t kRawMax = std::numeric_limits<int32_t>::max();
  static constexpr int32_t kRawMin = std::numeric_limits<int32_t>::min();

  constexpr LayoutUnit() : value_(0) {}
  constexpr explicit LayoutUnit(int v) : value_(saturate(static_cast<int64_t>(v) * kFixedPointDenominator)) {}
  constexpr explicit LayoutUnit(unsigned v) : value_(saturate(static_cast<int64_t>(v) * kFixedPointDenominator)) {}
  constexpr explicit LayoutUnit(int64_t v) : value_(saturate(v * kFixedPointDenominator)) {}
  explicit LayoutUnit(float v) : value_(clampFloat(v * kFixedPointDenominator)) {}
  explicit LayoutUnit(double v) : value_(clampFloat(v * kFixedPointDenominator)) {}

  static constexpr LayoutUnit fromRawValue(int32_t raw) {
    LayoutUnit u;
    u.value_ = raw;
    return u;
  }
  static LayoutUnit fromFloatCeil(float v) { return fromRawValue(clampFloat(std::ceil(v * kFixedPointDenominator))); }
  static LayoutUnit fromFloatFloor(float v) { return fromRawValue(clampFloat(std::floor(v * kFixedPointDenominator))); }
  static LayoutUnit fromFloatRound(float v) { return fromRawValue(clampFloat(std::round(v * kFixedPointDenominator))); }
  static constexpr LayoutUnit max() { return fromRawValue(kRawMax); }
  static constexpr LayoutUnit min() { return fromRawValue(kRawMin); }
  static constexpr LayoutUnit epsilon() { return fromRawValue(1); }
  // Blink's "nearly max" used for infinite available sizes.
  static constexpr LayoutUnit nearlyMax() { return fromRawValue(kRawMax - kFixedPointDenominator / 2); }

  constexpr int32_t rawValue() const { return value_; }
  constexpr int toInt() const { return value_ / kFixedPointDenominator; }  // truncates toward zero
  constexpr float toFloat() const { return static_cast<float>(value_) / kFixedPointDenominator; }
  constexpr double toDouble() const { return static_cast<double>(value_) / kFixedPointDenominator; }
  int round() const { return (value_ + (value_ >= 0 ? kFixedPointDenominator / 2 : -kFixedPointDenominator / 2)) / kFixedPointDenominator; }
  int floor() const { return value_ >= 0 ? value_ / kFixedPointDenominator : -((-value_ + kFixedPointDenominator - 1) / kFixedPointDenominator); }
  int ceil() const { return value_ >= 0 ? (value_ + kFixedPointDenominator - 1) / kFixedPointDenominator : -((-value_) / kFixedPointDenominator); }
  constexpr bool hasFraction() const { return value_ % kFixedPointDenominator != 0; }
  LayoutUnit fraction() const { return fromRawValue(value_ - floor() * kFixedPointDenominator); }
  constexpr LayoutUnit abs() const { return fromRawValue(value_ < 0 ? -value_ : value_); }
  constexpr bool mightBeSaturated() const { return value_ == kRawMax || value_ == kRawMin; }
  LayoutUnit clampNegativeToZero() const { return value_ < 0 ? LayoutUnit() : *this; }
  LayoutUnit clampIndefiniteToZero() const { return value_ == -1 * kFixedPointDenominator ? LayoutUnit() : *this; }

  constexpr LayoutUnit operator-() const { return fromRawValue(saturate(-static_cast<int64_t>(value_))); }
  constexpr LayoutUnit operator+(LayoutUnit o) const { return fromRawValue(saturate(static_cast<int64_t>(value_) + o.value_)); }
  constexpr LayoutUnit operator-(LayoutUnit o) const { return fromRawValue(saturate(static_cast<int64_t>(value_) - o.value_)); }
  constexpr LayoutUnit operator*(LayoutUnit o) const {
    return fromRawValue(saturate((static_cast<int64_t>(value_) * o.value_) / kFixedPointDenominator));
  }
  constexpr LayoutUnit operator/(LayoutUnit o) const {
    return fromRawValue(saturate(o.value_ == 0 ? (value_ >= 0 ? kRawMax : kRawMin)
                                               : (static_cast<int64_t>(value_) * kFixedPointDenominator) / o.value_));
  }
  constexpr LayoutUnit operator*(int o) const { return fromRawValue(saturate(static_cast<int64_t>(value_) * o)); }
  constexpr LayoutUnit operator/(int o) const { return fromRawValue(o == 0 ? kRawMax : value_ / o); }
  LayoutUnit operator*(float o) const { return LayoutUnit(toFloat() * o); }
  LayoutUnit operator/(float o) const { return LayoutUnit(toFloat() / o); }
  LayoutUnit operator*(double o) const { return LayoutUnit(toDouble() * o); }
  LayoutUnit operator/(double o) const { return LayoutUnit(toDouble() / o); }
  LayoutUnit& operator+=(LayoutUnit o) { return *this = *this + o; }
  LayoutUnit& operator-=(LayoutUnit o) { return *this = *this - o; }
  LayoutUnit& operator*=(LayoutUnit o) { return *this = *this * o; }
  LayoutUnit& operator/=(LayoutUnit o) { return *this = *this / o; }
  LayoutUnit& operator*=(float o) { return *this = *this * o; }
  LayoutUnit& operator/=(float o) { return *this = *this / o; }
  LayoutUnit& operator++() { return *this += LayoutUnit(1); }

  constexpr auto operator<=>(const LayoutUnit&) const = default;
  constexpr bool operator==(const LayoutUnit&) const = default;
  constexpr bool operator==(int v) const { return *this == LayoutUnit(v); }
  constexpr auto operator<=>(int v) const { return *this <=> LayoutUnit(v); }

 private:
  static constexpr int32_t saturate(int64_t v) {
    return v > kRawMax ? kRawMax : (v < kRawMin ? kRawMin : static_cast<int32_t>(v));
  }
  static int32_t clampFloat(double scaled) {
    if (std::isnan(scaled)) return 0;
    if (scaled >= static_cast<double>(kRawMax)) return kRawMax;
    if (scaled <= static_cast<double>(kRawMin)) return kRawMin;
    return static_cast<int32_t>(scaled);  // truncation toward zero
  }
  int32_t value_;
};

inline LayoutUnit operator*(int a, LayoutUnit b) { return b * a; }
inline LayoutUnit operator*(float a, LayoutUnit b) { return b * a; }
inline LayoutUnit operator*(double a, LayoutUnit b) { return b * a; }
inline LayoutUnit operator+(int a, LayoutUnit b) { return LayoutUnit(a) + b; }
inline LayoutUnit operator-(int a, LayoutUnit b) { return LayoutUnit(a) - b; }
inline float operator+(float a, LayoutUnit b) { return a + b.toFloat(); }
inline float operator-(float a, LayoutUnit b) { return a - b.toFloat(); }
inline LayoutUnit operator+(LayoutUnit a, int b) { return a + LayoutUnit(b); }
inline LayoutUnit operator-(LayoutUnit a, int b) { return a - LayoutUnit(b); }
inline float operator+(LayoutUnit a, float b) { return a.toFloat() + b; }
inline float operator-(LayoutUnit a, float b) { return a.toFloat() - b; }

inline LayoutUnit layoutMin(LayoutUnit a, LayoutUnit b) { return a < b ? a : b; }
inline LayoutUnit layoutMax(LayoutUnit a, LayoutUnit b) { return a > b ? a : b; }
inline LayoutUnit layoutClamp(LayoutUnit v, LayoutUnit lo, LayoutUnit hi) { return layoutMin(layoutMax(v, lo), hi); }

// Pixel snapping helpers (Blink's snapSizeToPixel/snappedIntRect semantics).
inline int snapSizeToPixel(LayoutUnit size, LayoutUnit location) {
  LayoutUnit fraction = location.fraction();
  int result = (fraction + size).round() - fraction.round();
  if (result == 0 && size.rawValue() != 0) return size.rawValue() > 0 ? 1 : -1;  // never snap non-zero to zero
  return result;
}

// "Indefinite" sentinel used by layout for auto/unknown sizes (-1px).
constexpr LayoutUnit kIndefiniteSize = LayoutUnit::fromRawValue(-LayoutUnit::kFixedPointDenominator);

inline std::ostream& operator<<(std::ostream& os, LayoutUnit u) { return os << u.toFloat(); }

}  // namespace web::gfx

namespace std {
template <>
struct hash<web::gfx::LayoutUnit> {
  size_t operator()(web::gfx::LayoutUnit u) const { return std::hash<int32_t>()(u.rawValue()); }
};
}  // namespace std
