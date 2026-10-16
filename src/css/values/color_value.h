// Specified CSS colors (CSS Color 4/5): CSSColor and CSSColorValue.
// Owned later by css-color; wave 0 builds only absolute sRGB colors, system
// colors and currentcolor.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "css/values/css_value.h"
#include "gfx/color.h"
#include "gfx/gradient.h"

namespace web::css {

// An absolute color (space + 3 components + alpha, with "none" components and
// the legacy-syntax flag that selects rgb() serialization), or a form that is
// resolved at computed-value time.
struct CSSColor {
  enum class Form : uint8_t { Absolute, CurrentColor, System, LightDark, Mix, Relative, Contrast };
  Form form = Form::Absolute;
  gfx::ColorSpace space = gfx::ColorSpace::Srgb;
  std::array<float, 3> components{};   // in the space's native units (0..1 for sRGB)
  float alpha = 1;
  uint8_t noneMask = 0;                // bit i: component i is "none"; bit 3: alpha
  bool legacySyntax = true;            // serialize as rgb()/rgba()
  Keyword systemKeyword = Keyword::Invalid;
  // light-dark(a, b), color-mix() inputs, relative-color origin, contrast-color() argument.
  std::vector<RefPtr<const CSSValue>> operands;

  static CSSColor fromSrgb(const gfx::Color&, bool legacy = true);
  static CSSColor currentColor();
  String serialize() const;            // CSS Color 4 §15
  bool operator==(const CSSColor&) const;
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
  // returning nullopt: the built-in light palette (gfx::systemColor).
  std::function<std::optional<gfx::Color>(Keyword systemColor, bool dark)> systemColor;
};
// Resolution to sRGB (gamut-mapped); called by style at computed-value time.
gfx::Color resolveColor(const CSSColor&, const ColorResolveContext&);

}  // namespace web::css
