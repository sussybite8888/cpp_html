// Specified CSS colors (CSS Color 4/5): CSSColor and CSSColorValue.
//
// A CSSColor is either an absolute color (space + three components + alpha, with `none` tracking and the
// legacy-syntax flag that selects rgb() serialization) or a form that needs the used context to resolve:
// currentcolor, a system color, light-dark(), color-mix(), relative color syntax and contrast-color(). Like Chrome 155
// (tests/probes/css-color/serialize.chrome.json) the unresolved forms are kept as written even when their operands
// are absolute; computeColor() produces the computed-value form (an absolute color) and resolveColor() the gamut-mapped
// sRGB paint color.
//
// Deliberate deviations from the contract written in wave 0 (recorded in the css-color report):
//   * `space` is gfx::CssColorSpace, the full CSS set; gfx::ColorSpace (gradient.h) cannot name a98-rgb, prophoto-rgb,
//     rec2020 or xyz-d50.
//   * cssText() follows the style the color was parsed for (SerializeMode); see CSSColor::SerializeMode.
//   * components/alpha are double: the css-parsing-tests corpus serializes hsl()/hwb() results with six decimals of the
//     0..255 value, which float cannot hold.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "css/values/css_value.h"
#include "gfx/color.h"
#include "gfx/color_space.h"
#include "gfx/gradient.h"

namespace web::css {

// One component of a relative color, e.g. the `calc(r / 2)` of rgb(from red calc(r / 2) g b) (CSS Color 5 §4.1):
// a small typed expression over the origin color's channel keywords. Absolute colors fold their calc() to numbers at
// parse time and never hold one.
class ColorExpr final : public RefCounted<ColorExpr> {
 public:
  enum class Kind : uint8_t { Number, Percent, Angle, None, Channel, Add, Sub, Mul, Div, Call };
  enum class Fn : uint8_t { Min, Max, Clamp, Abs, Sign, Round, Mod, Rem, Sqrt, Pow, Hypot, Sin, Cos, Tan, Asin, Acos,
                            Atan, Atan2, Exp, Log };
  enum class Rounding : uint8_t { Nearest, Up, Down, ToZero };
  enum class Type : uint8_t { Number, Percent, Angle };
  struct Value {
    double v = 0;
    Type type = Type::Number;
    bool none = false;
    bool valid = true;
  };

  static RefPtr<const ColorExpr> number(double v) { return leaf(Kind::Number, v); }
  static RefPtr<const ColorExpr> percent(double v) { return leaf(Kind::Percent, v); }
  static RefPtr<const ColorExpr> angle(double degrees) { return leaf(Kind::Angle, degrees); }
  static RefPtr<const ColorExpr> none() { return leaf(Kind::None, 0); }
  static RefPtr<const ColorExpr> channel(int index) { return leaf(Kind::Channel, index); }
  static RefPtr<const ColorExpr> binary(Kind op, RefPtr<const ColorExpr> a, RefPtr<const ColorExpr> b);
  static RefPtr<const ColorExpr> call(Fn fn, std::vector<RefPtr<const ColorExpr>> args, Rounding r = Rounding::Nearest);

  Kind kind() const { return kind_; }
  // `channels` are the values of the channel keywords (index 0..3: the function's three components, then alpha),
  // in the units a keyword has (r g b are 0..255, s and l 0..100, ...). Null: a channel is a type error.
  Value evaluate(const double* channels) const;
  bool usesChannels() const;
  // `names` are the four channel keywords ("r", "g", "b", "alpha"); the form is normalised, not byte-identical.
  String serialize(const std::array<const char*, 4>& names) const;

  ColorExpr(Kind k, double v, Fn f, Rounding r, std::vector<RefPtr<const ColorExpr>> args)
      : kind_(k), value_(v), fn_(f), rounding_(r), args_(std::move(args)) {}

 private:
  static RefPtr<const ColorExpr> leaf(Kind k, double v) { return makeRef<ColorExpr>(k, v, Fn::Min, Rounding::Nearest, std::vector<RefPtr<const ColorExpr>>{}); }
  enum WriteMode { kTop, kArgument, kNested };
  void write(std::string&, const std::array<const char*, 4>&, WriteMode) const;
  Kind kind_;
  double value_;
  Fn fn_;
  Rounding rounding_;
  std::vector<RefPtr<const ColorExpr>> args_;
};

// How the three components of one color function are written (CSS Color 4 §4, §9, §10; CSS Color 5 §4): the unit of a
// plain <number> and of 100% per component, which component is the hue, and the channel keywords usable in relative
// colors. rgb() numbers are 0..255 (the stored component is 0..1), hsl()/hwb() s l w b numbers are 0..100, lab()
// a/b percentages reach 125, and so on. `space` is the space the components are expressed in; colorFunction selects
// color(<space> ...) (all components 0..1 / 100%) over the legacy-named function of that space.
struct ColorFunctionInfo {
  gfx::CssColorSpace space;
  std::array<double, 3> perNumber;    // component = number * perNumber
  std::array<double, 3> perPercent;   // component = percent * perPercent  (percent as written: 50% -> 50)
  int hueIndex;                       // -1 when there is no hue
  std::array<const char*, 4> names;   // channel keywords: three components then "alpha"
};
const ColorFunctionInfo& colorFunctionInfo(gfx::CssColorSpace space, bool colorFunction);
// A parsed component value as the stored component: a <number> through perNumber, a <percentage> through perPercent, a
// hue wrapped to [0, 360); NaN is 0 and infinities clamp to the float range (Chrome).
double colorSlotComponent(const ColorExpr::Value&, int slot, const ColorFunctionInfo&);

struct CSSColor {
  enum class Form : uint8_t { Absolute, CurrentColor, System, LightDark, Mix, Relative, Contrast };
  // Serialization style. Spec follows CSS Color 4 §15 as the css-parsing-tests corpus encodes it (legacy rgb() keeps six
  // decimals, lab()/oklab() lightness and lch() chroma are not clamped, named colors serialize as rgb()); Chrome follows
  // Chrome 155's CSSOM (legacy colors rounded to 8 bits, alpha as the shortest of 2 or 3 decimals that round-trips,
  // lab/lch/oklab/oklch clamped when parsed, named colors kept as the keyword, six significant digits). The two cannot
  // both be cssText(): a color serializes in the style it was parsed for, Chrome for the engine (the three-argument
  // parseColor, parseColorText) and Spec for the two-argument parseColor, the context-free entry point the
  // conformance runner uses.
  enum class SerializeMode : uint8_t { Spec, Chrome };
  SerializeMode cssTextMode = SerializeMode::Chrome;   // what serialize() and CSSColorValue::cssText() produce; not part of ==
  static constexpr uint8_t kTransparentKeyword = 255;   // `namedColor` marker for the `transparent` keyword

  Form form = Form::Absolute;
  gfx::CssColorSpace space = gfx::CssColorSpace::Srgb;  // Absolute: the color's space. Mix: the interpolation space.
                                                         // Relative: the function's result space.
  std::array<double, 3> components{};  // in the space's native units (0..1 for sRGB, degrees for hue)
  double alpha = 1;
  uint8_t noneMask = 0;                // bit i: component i is "none"; bit 3: alpha
  bool legacySyntax = true;            // serialize as rgb()/rgba()
  Keyword systemKeyword = Keyword::Invalid;
  uint8_t namedColor = 0;              // 1 + gfx::namedColorIndex for a color written as a keyword; kTransparentKeyword
  // light-dark(a, b), color-mix() inputs, relative-color origin, contrast-color() argument (CSSColorValue each).
  std::vector<RefPtr<const CSSValue>> operands;
  // color-mix(): the hue interpolation method and the two percentages (negative: omitted, both then 50%).
  gfx::HueMethod hueMethod = gfx::HueMethod::Shorter;
  std::array<double, 2> mixPercent{-1, -1};
  // Relative: `color(from ...)` rather than rgb()/hsl()/...; the three component expressions and alpha (null: omitted,
  // alpha passes through).
  bool relativeColorFunction = false;
  std::array<RefPtr<const ColorExpr>, 4> channels;

  static CSSColor fromSrgb(const gfx::Color&, bool legacy = true);
  static CSSColor currentColor();
  String serialize() const { return serialize(cssTextMode); }   // CSS Color 4 §15
  String serialize(SerializeMode mode) const;
  bool operator==(const CSSColor&) const;
  bool isAbsolute() const { return form == Form::Absolute; }
  // CSS Color 4 §12.1 "legacy color syntax" (hex, named, rgb(), hsl(), hwb(), currentcolor, system colors, and light-dark()
  // of those): decides the default interpolation space of a gradient (sRGB when every stop is legacy, otherwise Oklab).
  bool isLegacy() const;
};

class CSSColorValue final : public CSSValue {
 public:
  static constexpr Kind kKind = Kind::Color;
  static RefPtr<const CSSColorValue> create(CSSColor c) { return makeRef<CSSColorValue>(std::move(c)); }
  const CSSColor& color() const { return color_; }
  String cssText() const override { return color_.serialize(); }
  bool equals(const CSSValue& o) const override { return o.is<CSSColorValue>() && o.to<CSSColorValue>().color_ == color_; }
  explicit CSSColorValue(CSSColor c) : CSSValue(kKind), color_(std::move(c)) {}

 private:
  CSSColor color_;
};

struct ColorResolveContext {
  gfx::Color currentColor = gfx::Color::black();
  bool darkColorScheme = false;     // used color scheme (light-dark(), system colors)
  // css.md §5.5: the system colors (CSS Color 4 §6.2) for the used scheme, e.g. forced-colors palettes. Empty or
  // returning nullopt: the built-in palette (gfx::systemColor(name, dark)).
  std::function<std::optional<gfx::Color>(Keyword systemColor, bool dark)> systemColor;
};
// Resolution to sRGB (gamut-mapped); called by style at computed-value time.
gfx::Color resolveColor(const CSSColor&, const ColorResolveContext&);
// The computed value (CSS Color 5 §7 / Chrome getComputedStyle): an Absolute color. currentcolor, system colors and
// light-dark() become the color they select, color-mix() and relative colors are evaluated (result in the
// interpolation / function space, hsl and hwb results in srgb), contrast-color() becomes black or white. Absolute colors
// are returned unchanged except that the keyword they were written as is forgotten.
CSSColor computeColor(const CSSColor&, const ColorResolveContext&);
// True when resolving needs currentcolor or the used color scheme (anywhere in the tree).
bool colorDependsOnContext(const CSSColor&);

}  // namespace web::css
