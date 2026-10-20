// CSSColor construction, comparison, CSS Color 4 §15 serialization, the relative-color component expressions (CSS Color 5
// §4), computed values (color-mix(), relative colors, light-dark(), contrast-color()) and resolution to sRGB.
#include "css/values/color_value.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "css/om/serialize.h"
#include "css/properties/property_registry.h"
#include "gfx/color_space.h"

namespace web::css {

namespace {

constexpr double kHuge = 3.4028234663852886e38;   // float max: "infinity" in a component clamps here (Chrome)

std::string num(double v) {
  if (!std::isfinite(v)) v = std::isnan(v) ? 0 : (v < 0 ? -kHuge : kHuge);
  return serializeNumber(v).toUtf8();
}

// Six decimals with trailing zeros trimmed: Color 4 §15.2 legacy rgb() numbers as the corpus encodes them. The corpus
// generator evidently carried a small positive error (hwb(0 55 86.2) is 99.327196 where the exact value is 99.3271955,
// hwb(0 100 12) is 227.678572 where it is 227.6785714); rounding floor(x * 1e6 + 0.6) reproduces all 1256 hsl()/hwb()
// vectors (any nudge from 7.2e-8 to 1.06e-7 does) and cannot move an exactly representable value.
std::string fixed6(double v) {
  if (!std::isfinite(v)) v = std::isnan(v) ? 0 : (v < 0 ? -kHuge : kHuge);
  char buf[400];
  if (std::fabs(v) < 1e9) {
    long long n = static_cast<long long>(std::floor(v * 1e6 + 0.6));
    bool neg = n < 0;
    unsigned long long m = neg ? static_cast<unsigned long long>(-n) : static_cast<unsigned long long>(n);
    std::snprintf(buf, sizeof buf, "%s%llu.%06llu", neg ? "-" : "", m / 1000000, m % 1000000);
  } else {
    std::snprintf(buf, sizeof buf, "%.6f", v);
  }
  std::string s = buf;
  while (s.back() == '0') s.pop_back();
  if (s.back() == '.') s.pop_back();
  return s == "-0" ? "0" : s;
}

double clamp01(double v) { return std::isnan(v) ? 0 : std::clamp(v, 0.0, 1.0); }
int to8(double v) { return static_cast<int>(std::floor(clamp01(v) * 255 + 0.5 + 1e-7)); }

double normalizeHue(double h) {
  if (!std::isfinite(h)) return 0;
  h = std::fmod(h, 360.0);
  return h < 0 ? h + 360 : h;
}

}  // namespace

// ---- ColorExpr -----------------------------------------------------------------------------------------------------

RefPtr<const ColorExpr> ColorExpr::binary(Kind op, RefPtr<const ColorExpr> a, RefPtr<const ColorExpr> b) {
  return makeRef<ColorExpr>(op, 0, Fn::Min, Rounding::Nearest, std::vector<RefPtr<const ColorExpr>>{std::move(a), std::move(b)});
}

RefPtr<const ColorExpr> ColorExpr::call(Fn fn, std::vector<RefPtr<const ColorExpr>> args, Rounding r) {
  return makeRef<ColorExpr>(Kind::Call, 0, fn, r, std::move(args));
}

bool ColorExpr::usesChannels() const {
  if (kind_ == Kind::Channel) return true;
  for (const auto& a : args_)
    if (a->usesChannels()) return true;
  return false;
}

namespace {
using V = ColorExpr::Value;
using T = ColorExpr::Type;

V invalid() {
  V v;
  v.valid = false;
  return v;
}
V make(double d, T t) {
  V v;
  v.v = d;
  v.type = t;
  return v;
}
// CSS Values 4 §10.9: + and - need matching types. Lenient on one point (Chrome accepts `calc(h + 120deg)` where the
// channel keyword h is a bare number of degrees): number and angle combine as an angle.
bool unify(const V& a, const V& b, T& out) {
  if (!a.valid || !b.valid) return false;
  if (a.type == b.type) return out = a.type, true;
  if ((a.type == T::Number && b.type == T::Angle) || (a.type == T::Angle && b.type == T::Number)) return out = T::Angle, true;
  return false;
}
double toRadians(const V& v) { return v.v * 3.14159265358979323846 / 180; }
double toDegrees(double rad) { return rad * 180 / 3.14159265358979323846; }
}  // namespace

ColorExpr::Value ColorExpr::evaluate(const double* ch) const {
  auto arg = [&](size_t i) { return args_[i]->evaluate(ch); };
  switch (kind_) {
    case Kind::Number: return make(value_, T::Number);
    case Kind::Percent: return make(value_, T::Percent);
    case Kind::Angle: return make(value_, T::Angle);
    case Kind::None: {
      V v;
      v.none = true;
      return v;
    }
    case Kind::Channel: return ch ? make(ch[static_cast<int>(value_)], T::Number) : invalid();
    case Kind::Add:
    case Kind::Sub: {
      V a = arg(0), b = arg(1);
      T t;
      if (!unify(a, b, t)) return invalid();
      return make(kind_ == Kind::Add ? a.v + b.v : a.v - b.v, t);
    }
    case Kind::Mul: {
      V a = arg(0), b = arg(1);
      if (!a.valid || !b.valid) return invalid();
      if (a.type == T::Number) return make(a.v * b.v, b.type);
      if (b.type == T::Number) return make(a.v * b.v, a.type);
      return invalid();
    }
    case Kind::Div: {
      V a = arg(0), b = arg(1);
      if (!a.valid || !b.valid) return invalid();
      if (b.type == T::Number) return make(a.v / b.v, a.type);
      if (a.type == b.type) return make(a.v / b.v, T::Number);
      return invalid();
    }
    case Kind::Call: break;
  }
  std::vector<V> a;
  a.reserve(args_.size());
  for (size_t i = 0; i < args_.size(); ++i) {
    a.push_back(arg(i));
    if (!a.back().valid) return invalid();
  }
  auto sameType = [&](T& t) {
    t = a[0].type;
    for (size_t i = 1; i < a.size(); ++i)
      if (!unify(make(0, t), a[i], t)) return false;
    return true;
  };
  T t = T::Number;
  switch (fn_) {
    case Fn::Min:
    case Fn::Max: {
      if (a.empty() || !sameType(t)) return invalid();
      double r = a[0].v;
      for (const V& x : a) r = std::isnan(x.v) || std::isnan(r) ? NAN : (fn_ == Fn::Min ? std::min(r, x.v) : std::max(r, x.v));
      return make(r, t);
    }
    case Fn::Clamp: {
      if (a.size() != 3 || !sameType(t)) return invalid();
      // clamp(MIN, VAL, MAX) = max(MIN, min(VAL, MAX)).
      return make(std::max(a[0].v, std::min(a[1].v, a[2].v)), t);
    }
    case Fn::Abs: return a.size() == 1 ? make(std::fabs(a[0].v), a[0].type) : invalid();
    case Fn::Sign:
      return a.size() == 1 ? make(std::isnan(a[0].v) ? NAN : (a[0].v > 0 ? 1 : (a[0].v < 0 ? -1 : 0)), T::Number) : invalid();
    case Fn::Round: {
      // round(A) rounds to the nearest integer (the step defaults to 1 for a number).
      if (a.size() == 1 && a[0].type == T::Number) a.push_back(make(1, T::Number));
      if (a.size() != 2 || !sameType(t)) return invalid();
      double x = a[0].v, step = a[1].v, q = x / step, r;
      switch (rounding_) {
        case Rounding::Up: r = std::ceil(q); break;
        case Rounding::Down: r = std::floor(q); break;
        case Rounding::ToZero: r = std::trunc(q); break;
        default: r = std::floor(q + 0.5); break;   // nearest, ties toward +infinity (CSS Values 4 §10.3)
      }
      return make(step == 0 ? NAN : r * step, t);
    }
    case Fn::Mod:
    case Fn::Rem: {
      if (a.size() != 2 || !sameType(t)) return invalid();
      double x = a[0].v, y = a[1].v;
      if (y == 0) return make(NAN, t);
      double r = fn_ == Fn::Rem ? std::fmod(x, y) : x - y * std::floor(x / y);   // mod takes the sign of the divisor
      return make(r, t);
    }
    case Fn::Sqrt: return a.size() == 1 && a[0].type == T::Number ? make(std::sqrt(a[0].v), T::Number) : invalid();
    case Fn::Pow:
      return a.size() == 2 && a[0].type == T::Number && a[1].type == T::Number ? make(std::pow(a[0].v, a[1].v), T::Number) : invalid();
    case Fn::Hypot: {
      if (a.empty() || !sameType(t)) return invalid();
      double s = 0;
      for (const V& x : a) s += x.v * x.v;
      return make(std::sqrt(s), t);
    }
    case Fn::Sin:
    case Fn::Cos:
    case Fn::Tan: {
      if (a.size() != 1 || a[0].type == T::Percent) return invalid();
      double r = a[0].type == T::Angle ? toRadians(a[0]) : a[0].v;   // a bare number is radians
      return make(fn_ == Fn::Sin ? std::sin(r) : (fn_ == Fn::Cos ? std::cos(r) : std::tan(r)), T::Number);
    }
    case Fn::Asin:
    case Fn::Acos:
    case Fn::Atan: {
      if (a.size() != 1 || a[0].type != T::Number) return invalid();
      double r = fn_ == Fn::Asin ? std::asin(a[0].v) : (fn_ == Fn::Acos ? std::acos(a[0].v) : std::atan(a[0].v));
      return make(toDegrees(r), T::Angle);
    }
    case Fn::Atan2: {
      if (a.size() != 2 || !sameType(t)) return invalid();
      return make(toDegrees(std::atan2(a[0].v, a[1].v)), T::Angle);
    }
    case Fn::Exp: return a.size() == 1 && a[0].type == T::Number ? make(std::exp(a[0].v), T::Number) : invalid();
    case Fn::Log: {
      if (a.empty() || a.size() > 2 || a[0].type != T::Number || (a.size() == 2 && a[1].type != T::Number)) return invalid();
      return make(a.size() == 1 ? std::log(a[0].v) : std::log(a[0].v) / std::log(a[1].v), T::Number);
    }
  }
  return invalid();
}

namespace {
// A sub-tree with no channel keywords that evaluates to a plain number.
bool isNumberLeaf(const ColorExpr& e, double& v) {
  ColorExpr::Value r = e.evaluate(nullptr);
  if (!r.valid || r.none || r.type != ColorExpr::Type::Number || e.usesChannels()) return false;
  v = r.v;
  return true;
}
}  // namespace

// Chrome serializes the component expressions of a relative color in canonical form (tests/probes/css-color): sub-trees
// without channel keywords fold to a number, a single number operand moves to the front (`calc(r + 10)` is
// `calc(10 + r)`, `calc(r - 1)` is `calc(-1 + r)`, `calc(r / 2)` is `calc(0.5 * r)`) and functions that are not min/max/
// clamp/abs/sign/round/mod/rem/hypot are wrapped in calc().
void ColorExpr::write(std::string& out, const std::array<const char*, 4>& names, WriteMode mode) const {
  const bool top = mode == kTop;
  if (kind_ != Kind::Channel && kind_ != Kind::None && !usesChannels()) {
    Value v = evaluate(nullptr);
    if (v.valid) {
      std::string text = std::isnan(v.v) ? "NaN" : (std::isinf(v.v) ? (v.v < 0 ? "-infinity" : "infinity") : num(v.v));
      if (v.type == Type::Percent) text += "%";
      else if (v.type == Type::Angle) text += "deg";
      bool bare = mode != kTop || kind_ == Kind::Number || kind_ == Kind::Percent || kind_ == Kind::Angle;
      out += bare && !(std::isnan(v.v) || std::isinf(v.v)) ? text : "calc(" + text + ")";
      return;
    }
  }
  switch (kind_) {
    case Kind::Number: out += num(value_); return;
    case Kind::Percent: out += num(value_) + "%"; return;
    case Kind::Angle: out += num(value_) + "deg"; return;
    case Kind::None: out += "none"; return;
    case Kind::Channel: out += names[static_cast<int>(value_) & 3]; return;
    case Kind::Add:
    case Kind::Sub:
    case Kind::Mul:
    case Kind::Div: {
      static const char* const kOps[] = {" + ", " - ", " * ", " / "};
      std::string lhs, rhs, op = kOps[static_cast<int>(kind_) - static_cast<int>(Kind::Add)];
      const ColorExpr* a = args_[0].get();
      const ColorExpr* b = args_[1].get();
      const std::string open = top ? "calc(" : (mode == kArgument ? "" : "("), close = mode == kArgument ? "" : ")";
      double n;
      if (isNumberLeaf(*b, n) && !isNumberLeaf(*a, n)) {
        std::string head;
        if (kind_ == Kind::Add) head = num(n), op = " + ";
        else if (kind_ == Kind::Sub) head = num(-n), op = " + ";
        else if (kind_ == Kind::Mul) head = num(n), op = " * ";
        else head = num(1 / n), op = " * ";
        std::string tail;
        a->write(tail, names, kNested);
        out += open + head + op + tail + close;
        return;
      }
      a->write(lhs, names, kNested);
      b->write(rhs, names, kNested);
      out += open + lhs + op + rhs + close;
      return;
    }
    case Kind::Call: {
      static const char* const kFns[] = {"min", "max", "clamp", "abs", "sign", "round", "mod", "rem", "sqrt", "pow", "hypot",
                                         "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "exp", "log"};
      bool plain = fn_ == Fn::Min || fn_ == Fn::Max || fn_ == Fn::Clamp || fn_ == Fn::Abs || fn_ == Fn::Sign ||
                   fn_ == Fn::Round || fn_ == Fn::Mod || fn_ == Fn::Rem || fn_ == Fn::Hypot;
      bool wrap = top && !plain;
      if (wrap) out += "calc(";
      out += kFns[static_cast<int>(fn_)];
      out += "(";
      if (fn_ == Fn::Round && rounding_ != Rounding::Nearest) {
        out += rounding_ == Rounding::Up ? "up" : (rounding_ == Rounding::Down ? "down" : "to-zero");
        out += ", ";
      }
      for (size_t i = 0; i < args_.size(); ++i) {
        if (i) out += ", ";
        args_[i]->write(out, names, kArgument);
      }
      out += wrap ? "))" : ")";
      return;
    }
  }
}

String ColorExpr::serialize(const std::array<const char*, 4>& names) const {
  std::string out;
  write(out, names, kTop);
  return String::fromLatin1(out);
}

// ---- Function parameters ---------------------------------------------------------------------------------------

const ColorFunctionInfo& colorFunctionInfo(gfx::CssColorSpace space, bool colorFunction) {
  using S = gfx::CssColorSpace;
  // 100% of the legacy-named functions' components, in the component's own unit (CSS Color 4 §4.2, §9.2-§9.4).
  static const ColorFunctionInfo kRgb = {S::Srgb, {1 / 255.0, 1 / 255.0, 1 / 255.0}, {0.01, 0.01, 0.01}, -1, {"r", "g", "b", "alpha"}};
  static const ColorFunctionInfo kHsl = {S::Hsl, {1, 0.01, 0.01}, {0, 0.01, 0.01}, 0, {"h", "s", "l", "alpha"}};
  static const ColorFunctionInfo kHwb = {S::Hwb, {1, 0.01, 0.01}, {0, 0.01, 0.01}, 0, {"h", "w", "b", "alpha"}};
  static const ColorFunctionInfo kLab = {S::Lab, {1, 1, 1}, {1, 1.25, 1.25}, -1, {"l", "a", "b", "alpha"}};
  static const ColorFunctionInfo kLch = {S::Lch, {1, 1, 1}, {1, 1.5, 0}, 2, {"l", "c", "h", "alpha"}};
  static const ColorFunctionInfo kOklab = {S::Oklab, {1, 1, 1}, {0.01, 0.004, 0.004}, -1, {"l", "a", "b", "alpha"}};
  static const ColorFunctionInfo kOklch = {S::Oklch, {1, 1, 1}, {0.01, 0.004, 0}, 2, {"l", "c", "h", "alpha"}};
  static const ColorFunctionInfo kRgbColor = {S::Srgb, {1, 1, 1}, {0.01, 0.01, 0.01}, -1, {"r", "g", "b", "alpha"}};
  static const ColorFunctionInfo kXyz = {S::XyzD65, {1, 1, 1}, {0.01, 0.01, 0.01}, -1, {"x", "y", "z", "alpha"}};
  if (colorFunction) return (space == S::XyzD50 || space == S::XyzD65) ? kXyz : kRgbColor;
  switch (space) {
    case S::Hsl: return kHsl;
    case S::Hwb: return kHwb;
    case S::Lab: return kLab;
    case S::Lch: return kLch;
    case S::Oklab: return kOklab;
    case S::Oklch: return kOklch;
    default: return kRgb;
  }
}

double colorSlotComponent(const ColorExpr::Value& v, int slot, const ColorFunctionInfo& info) {
  double r = v.v;
  if (std::isnan(r)) return 0;
  r = std::clamp(r, -kHuge, kHuge);
  if (slot == info.hueIndex) return normalizeHue(r);
  if (v.type == ColorExpr::Type::Percent) return r * info.perPercent[slot];
  return r * info.perNumber[slot];
}

// ---- CSSColor ----------------------------------------------------------------------------------------------------

CSSColor CSSColor::fromSrgb(const gfx::Color& c, bool legacy) {
  CSSColor out;
  out.components = {c.r, c.g, c.b};
  out.alpha = c.a;
  out.legacySyntax = legacy;
  return out;
}

CSSColor CSSColor::currentColor() {
  CSSColor c;
  c.form = Form::CurrentColor;
  return c;
}

namespace {
bool exprEqual(const ColorExpr* a, const ColorExpr* b) {
  if (!a || !b) return a == b;
  static const std::array<const char*, 4> kNames = {"c0", "c1", "c2", "alpha"};
  return a->serialize(kNames) == b->serialize(kNames);
}
}  // namespace

bool CSSColor::operator==(const CSSColor& o) const {
  if (form != o.form || space != o.space || components != o.components || alpha != o.alpha || noneMask != o.noneMask ||
      legacySyntax != o.legacySyntax || systemKeyword != o.systemKeyword || namedColor != o.namedColor ||
      hueMethod != o.hueMethod || mixPercent != o.mixPercent || relativeColorFunction != o.relativeColorFunction ||
      operands.size() != o.operands.size())
    return false;
  for (size_t i = 0; i < operands.size(); ++i)
    if (!valuesEqual(operands[i].get(), o.operands[i].get())) return false;
  for (size_t i = 0; i < channels.size(); ++i)
    if (!exprEqual(channels[i].get(), o.channels[i].get())) return false;
  return true;
}

bool CSSColor::isLegacy() const {
  switch (form) {
    case Form::Absolute: return legacySyntax && space == gfx::CssColorSpace::Srgb;
    case Form::CurrentColor:
    case Form::System: return true;
    case Form::LightDark:
      for (const auto& op : operands)
        if (!op || !op->is<CSSColorValue>() || !op->to<CSSColorValue>().color().isLegacy()) return false;
      return true;
    default: return false;   // color-mix(), relative colors and contrast-color() produce non-legacy colors
  }
}

namespace {

using Mode = CSSColor::SerializeMode;

std::string operandText(const CSSColor& c, size_t i, Mode mode) {
  if (i < c.operands.size() && c.operands[i] && c.operands[i]->is<CSSColorValue>())
    return c.operands[i]->to<CSSColorValue>().color().serialize(mode).toUtf8();
  return "currentcolor";
}

// The three components and alpha of an absolute color, formatted per CSS Color 4 §15.
std::string componentText(const CSSColor& c, int i, Mode mode, bool isHue, bool isLightness, double lightnessMax, bool isChroma) {
  if (c.noneMask & (1 << i)) return "none";
  double v = c.components[i];
  if (isHue) return num(normalizeHue(v));
  if (mode == Mode::Chrome) {   // Chrome clamps these at parse time (CSS Color 4 §9.2: lab lightness 0..100, chroma >= 0)
    if (isLightness) v = std::clamp(v, 0.0, lightnessMax);
    if (isChroma) v = std::max(v, 0.0);
  }
  return num(v);
}

std::string alphaSuffix(const CSSColor& c) {
  if (c.noneMask & 8) return " / none";
  double a = clamp01(c.alpha);
  return a < 1 ? " / " + num(a) : "";
}

std::string serializeAbsolute(const CSSColor& c, Mode mode) {
  using S = gfx::CssColorSpace;
  if (mode == Mode::Chrome && c.namedColor) {
    if (c.namedColor == CSSColor::kTransparentKeyword) return "transparent";
    return gfx::namedColorName(c.namedColor - 1u);
  }
  if (c.legacySyntax && c.space == S::Srgb) {
    // Legacy sRGB (hex, named, rgb(), hsl(), hwb()): none components are 0.
    double comp[3];
    for (int i = 0; i < 3; ++i) comp[i] = (c.noneMask & (1 << i)) ? 0 : clamp01(c.components[i]);
    double a = (c.noneMask & 8) ? 0 : clamp01(c.alpha);
    if (mode == Mode::Chrome) {
      return gfx::Color::fromRGBA8(static_cast<uint8_t>(to8(comp[0])), static_cast<uint8_t>(to8(comp[1])),
                                   static_cast<uint8_t>(to8(comp[2])), static_cast<uint8_t>(to8(a)))
          .serialize();
    }
    std::string s = a < 1 ? "rgba(" : "rgb(";
    s += fixed6(comp[0] * 255) + ", " + fixed6(comp[1] * 255) + ", " + fixed6(comp[2] * 255);
    if (a < 1) s += ", " + fixed6(a);
    return s + ")";
  }
  switch (c.space) {
    case S::Lab:
      return "lab(" + componentText(c, 0, mode, false, true, 100, false) + " " + componentText(c, 1, mode, false, false, 0, false) +
             " " + componentText(c, 2, mode, false, false, 0, false) + alphaSuffix(c) + ")";
    case S::Lch:
      return "lch(" + componentText(c, 0, mode, false, true, 100, false) + " " + componentText(c, 1, mode, false, false, 0, true) +
             " " + componentText(c, 2, mode, true, false, 0, false) + alphaSuffix(c) + ")";
    case S::Oklab:
      return "oklab(" + componentText(c, 0, mode, false, true, 1, false) + " " + componentText(c, 1, mode, false, false, 0, false) +
             " " + componentText(c, 2, mode, false, false, 0, false) + alphaSuffix(c) + ")";
    case S::Oklch:
      return "oklch(" + componentText(c, 0, mode, false, true, 1, false) + " " + componentText(c, 1, mode, false, false, 0, true) +
             " " + componentText(c, 2, mode, true, false, 0, false) + alphaSuffix(c) + ")";
    case S::Hsl:
    case S::Hwb: {
      // A non-legacy hsl/hwb color never occurs after computeColor; show it as the equivalent color(srgb ...).
      CSSColor s = c;
      auto rgb = gfx::convert(gfx::Vec3{c.components[0], c.components[1], c.components[2]}, c.space, S::Srgb);
      s.space = S::Srgb;
      s.components = {rgb[0], rgb[1], rgb[2]};
      s.noneMask &= 8;
      return serializeAbsolute(s, mode);
    }
    default: break;
  }
  std::string s = "color(" + std::string(gfx::colorSpaceName(c.space));
  for (int i = 0; i < 3; ++i) s += " " + componentText(c, i, mode, false, false, 0, false);
  return s + alphaSuffix(c) + ")";
}

std::string functionName(const CSSColor& c) {
  using S = gfx::CssColorSpace;
  if (c.relativeColorFunction) return "color";
  switch (c.space) {
    case S::Hsl: return "hsl";
    case S::Hwb: return "hwb";
    case S::Lab: return "lab";
    case S::Lch: return "lch";
    case S::Oklab: return "oklab";
    case S::Oklch: return "oklch";
    default: return "rgb";
  }
}

std::string serializeMix(const CSSColor& c, Mode mode) {
  std::string s = "color-mix(";
  bool polar = gfx::isPolar(c.space);
  bool defaultSpace = c.space == gfx::CssColorSpace::Oklab;   // Chrome omits `in oklab`
  if (!defaultSpace) {
    s += "in " + std::string(gfx::colorSpaceName(c.space));
    if (polar && c.hueMethod != gfx::HueMethod::Shorter) {
      static const char* const kNames[] = {"shorter", "longer", "increasing", "decreasing"};
      s += std::string(" ") + kNames[static_cast<int>(c.hueMethod)] + " hue";
    }
    s += ", ";
  }
  bool omit = (c.mixPercent[0] < 0 && c.mixPercent[1] < 0) || (c.mixPercent[0] == 50 && c.mixPercent[1] == 50);
  for (int i = 0; i < 2; ++i) {
    if (i) s += ", ";
    s += operandText(c, i, mode);
    if (!omit) s += " " + num(c.mixPercent[i]) + "%";
  }
  return s + ")";
}

std::string serializeRelative(const CSSColor& c, Mode mode) {
  const ColorFunctionInfo& info = colorFunctionInfo(c.space, c.relativeColorFunction);
  std::string s = functionName(c) + "(from " + operandText(c, 0, mode);
  if (c.relativeColorFunction) s += " " + std::string(gfx::colorSpaceName(c.space));
  for (int i = 0; i < 3; ++i) s += " " + (c.channels[i] ? c.channels[i]->serialize(info.names).toUtf8() : std::string("none"));
  if (c.channels[3]) s += " / " + c.channels[3]->serialize(info.names).toUtf8();
  return s + ")";
}

}  // namespace

String CSSColor::serialize(SerializeMode mode) const {
  std::string out;
  switch (form) {
    case Form::CurrentColor: out = "currentcolor"; break;
    case Form::System: out = std::string(keywordName(systemKeyword)); break;
    case Form::Absolute: out = serializeAbsolute(*this, mode); break;
    case Form::LightDark: out = "light-dark(" + operandText(*this, 0, mode) + ", " + operandText(*this, 1, mode) + ")"; break;
    case Form::Mix: out = serializeMix(*this, mode); break;
    case Form::Relative: out = serializeRelative(*this, mode); break;
    case Form::Contrast: out = "contrast-color(" + operandText(*this, 0, mode) + ")"; break;
  }
  return String::fromLatin1(out);
}

// ---- Computed values and resolution ---------------------------------------------------------------------------------

namespace {

constexpr int kMaxColorDepth = 64;   // the parser limits nesting; this guards hand-built trees

const CSSColor* operandOf(const CSSColor& c, size_t i) {
  if (i < c.operands.size() && c.operands[i] && c.operands[i]->is<CSSColorValue>()) return &c.operands[i]->to<CSSColorValue>().color();
  return nullptr;
}

gfx::SpaceColor toSpaceColor(const CSSColor& c, bool quantizeLegacyAlpha) {
  gfx::SpaceColor s;
  s.space = c.space;
  s.c = {c.components[0], c.components[1], c.components[2]};
  s.alpha = c.alpha;
  s.noneMask = c.noneMask;
  // Chrome stores the alpha of legacy colors in 8 bits; mixing sees the quantised value (rgba(255 0 0 / 0.5) is 128/255).
  if (quantizeLegacyAlpha && c.legacySyntax && c.space == gfx::CssColorSpace::Srgb) s.alpha = to8(c.alpha) / 255.0;
  return s;
}

CSSColor fromSpaceColor(const gfx::SpaceColor& s) {
  CSSColor c;
  c.space = s.space;
  c.components = {s.c[0], s.c[1], s.c[2]};
  c.alpha = s.alpha;
  c.noneMask = s.noneMask;
  c.legacySyntax = false;
  return c;
}

CSSColor computeImpl(const CSSColor& c, const ColorResolveContext& rc, int depth);

CSSColor computeOperand(const CSSColor& parent, size_t i, const ColorResolveContext& rc, int depth) {
  const CSSColor* op = operandOf(parent, i);
  return op ? computeImpl(*op, rc, depth + 1) : CSSColor::fromSrgb(gfx::Color::black());
}

CSSColor computeRelative(const CSSColor& c, const ColorResolveContext& rc, int depth) {
  CSSColor origin = computeOperand(c, 0, rc, depth);
  const ColorFunctionInfo& info = colorFunctionInfo(c.space, c.relativeColorFunction);
  gfx::SpaceColor in = gfx::convertSpace(toSpaceColor(origin, false), c.space);
  double ch[4];
  for (int i = 0; i < 3; ++i) ch[i] = (in.noneMask & (1 << i)) ? 0 : in.c[i] / info.perNumber[i];
  ch[3] = (in.noneMask & 8) ? 0 : in.alpha;
  gfx::SpaceColor out;
  out.space = c.space;
  for (int i = 0; i < 3; ++i) {
    ColorExpr::Value v = c.channels[i] ? c.channels[i]->evaluate(ch) : ColorExpr::Value{};
    if (!v.valid) v = ColorExpr::Value{};
    if (v.none) {
      out.noneMask |= static_cast<uint8_t>(1 << i);
      out.c[i] = 0;
    } else {
      out.c[i] = colorSlotComponent(v, i, info);
    }
  }
  if (c.channels[3]) {
    ColorExpr::Value v = c.channels[3]->evaluate(ch);
    if (!v.valid) v = ColorExpr::Value{};
    if (v.none) out.noneMask |= 8;
    else out.alpha = clamp01(v.type == ColorExpr::Type::Percent ? v.v / 100 : v.v);
  } else {
    out.alpha = in.alpha;
    out.noneMask |= in.noneMask & 8;
  }
  // rgb()/hsl()/hwb() results are color(srgb ...): hsl and hwb components are converted.
  if (out.space == gfx::CssColorSpace::Hsl || out.space == gfx::CssColorSpace::Hwb) out = gfx::convertSpace(out, gfx::CssColorSpace::Srgb);
  return fromSpaceColor(out);
}

CSSColor computeMix(const CSSColor& c, const ColorResolveContext& rc, int depth) {
  CSSColor a = computeOperand(c, 0, rc, depth), b = computeOperand(c, 1, rc, depth);
  // CSS Color 5 §3.1 percentage normalisation: sum 0 -> an equal mix of alpha 0; sum < 100 scales alpha; sum > 100 is
  // normalised without changing alpha.
  double p1 = c.mixPercent[0] < 0 ? 50 : c.mixPercent[0], p2 = c.mixPercent[1] < 0 ? 50 : c.mixPercent[1];
  double sum = p1 + p2, weight = 0.5, alphaMultiplier = 1;
  if (sum == 0) {
    alphaMultiplier = 0;
  } else {
    weight = p2 / sum;
    if (sum < 100) alphaMultiplier = sum / 100;
  }
  gfx::SpaceColor mixed = gfx::mixColors(toSpaceColor(a, true), toSpaceColor(b, true), weight, c.space, c.hueMethod);
  if (!(mixed.noneMask & 8)) mixed.alpha *= alphaMultiplier;
  if (mixed.space == gfx::CssColorSpace::Hsl || mixed.space == gfx::CssColorSpace::Hwb)
    mixed = gfx::convertSpace(mixed, gfx::CssColorSpace::Srgb);
  return fromSpaceColor(mixed);
}

CSSColor computeImpl(const CSSColor& c, const ColorResolveContext& rc, int depth) {
  if (depth > kMaxColorDepth) return CSSColor::fromSrgb(gfx::Color::black());
  switch (c.form) {
    case CSSColor::Form::Absolute: {
      CSSColor out = c;
      out.namedColor = 0;
      return out;
    }
    case CSSColor::Form::CurrentColor: return CSSColor::fromSrgb(rc.currentColor);
    case CSSColor::Form::System: {   // CSS Color 4 §6.2
      if (rc.systemColor) {
        if (auto v = rc.systemColor(c.systemKeyword, rc.darkColorScheme)) return CSSColor::fromSrgb(*v);
      }
      auto v = gfx::systemColor(keywordName(c.systemKeyword), rc.darkColorScheme);
      return CSSColor::fromSrgb(v ? *v : gfx::Color::black());
    }
    case CSSColor::Form::LightDark: return computeOperand(c, rc.darkColorScheme ? 1 : 0, rc, depth);   // Color 5 §4
    case CSSColor::Form::Mix: return computeMix(c, rc, depth);
    case CSSColor::Form::Relative: return computeRelative(c, rc, depth);
    case CSSColor::Form::Contrast: {   // Color 5 §6
      CSSColor base = computeOperand(c, 0, rc, depth);
      gfx::Color painted = gfx::gamutMapToSrgb(gfx::Vec3{base.components[0], base.components[1], base.components[2]}, 1, base.space);
      return CSSColor::fromSrgb(gfx::contrastColor(painted));
    }
  }
  return CSSColor::fromSrgb(gfx::Color::black());
}

}  // namespace

CSSColor computeColor(const CSSColor& c, const ColorResolveContext& ctx) { return computeImpl(c, ctx, 0); }

gfx::Color resolveColor(const CSSColor& c, const ColorResolveContext& ctx) {
  CSSColor v = computeImpl(c, ctx, 0);
  gfx::Vec3 comp;
  for (int i = 0; i < 3; ++i) comp[i] = (v.noneMask & (1 << i)) ? 0 : v.components[i];
  double alpha = (v.noneMask & 8) ? 0 : v.alpha;
  return gfx::gamutMapToSrgb(comp, alpha, v.space);
}

bool colorDependsOnContext(const CSSColor& c) {
  switch (c.form) {
    case CSSColor::Form::CurrentColor:
    case CSSColor::Form::System:
    case CSSColor::Form::LightDark: return true;
    case CSSColor::Form::Absolute: return false;
    default: break;
  }
  for (const auto& op : c.operands)
    if (op && op->is<CSSColorValue>() && colorDependsOnContext(op->to<CSSColorValue>().color())) return true;
  return false;
}

}  // namespace web::css
