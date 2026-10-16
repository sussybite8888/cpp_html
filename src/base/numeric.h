// Numeric helpers: saturating casts, float comparison, rounding used by CSS
// and layout code. LayoutUnit (fixed-point 1/64 px) lives in gfx/layout_unit.h.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <type_traits>

namespace web {

template <typename To, typename From>
constexpr To clampTo(From v) {
  static_assert(std::is_arithmetic_v<To> && std::is_arithmetic_v<From>);
  if constexpr (std::is_floating_point_v<From> && std::is_integral_v<To>) {
    if (std::isnan(v)) return 0;
    if (v <= static_cast<From>(std::numeric_limits<To>::min())) return std::numeric_limits<To>::min();
    if (v >= static_cast<From>(std::numeric_limits<To>::max())) return std::numeric_limits<To>::max();
    return static_cast<To>(v);
  } else {
    using Common = std::common_type_t<To, From>;
    Common c = static_cast<Common>(v);
    if (c < static_cast<Common>(std::numeric_limits<To>::min())) return std::numeric_limits<To>::min();
    if (c > static_cast<Common>(std::numeric_limits<To>::max())) return std::numeric_limits<To>::max();
    return static_cast<To>(c);
  }
}

inline bool nearlyEqual(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }
inline bool nearlyZero(double a, double eps = 1e-6) { return std::fabs(a) <= eps; }

template <typename T>
constexpr T clamp(T v, T lo, T hi) {
  return v < lo ? lo : (v > hi ? hi : v);
}

// Rounds half away from zero (CSS serialization of numbers uses this).
inline double roundHalfAwayFromZero(double v) { return v < 0 ? -std::floor(-v + 0.5) : std::floor(v + 0.5); }

// Snaps a float coordinate to the device pixel grid the way Blink's
// pixel-snapping does (round to nearest; sizes snap so edges stay aligned).
inline int snapToPixel(double v) { return static_cast<int>(std::floor(v + 0.5)); }
inline int snapSizeToPixel(double size, double location) {
  return snapToPixel(location + size) - snapToPixel(location);
}

constexpr double kPi = 3.14159265358979323846;
constexpr double degreesToRadians(double d) { return d * kPi / 180.0; }
constexpr double radiansToDegrees(double r) { return r * 180.0 / kPi; }

}  // namespace web
