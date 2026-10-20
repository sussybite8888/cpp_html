// Color space conversions, interpolation and gamut mapping (CSS Color 4 §10-§13, CSS Color 5 §3).
//
// Two layers:
//   * The wave-0 contract (Components = float {c0, c1, c2, alpha}, gfx::ColorSpace from gradient.h) keeps working for
//     gradients and canvas; it forwards to the double-precision layer below.
//   * CssColorSpace is the full CSS set. gfx::ColorSpace (gradient.h, owned by gfx-raster-core) lacks a98-rgb,
//     prophoto-rgb, rec2020 and xyz-d50, so CSS colors carry a CssColorSpace; toGradientSpace() maps the ten that
//     gradient.h can interpolate in.
//
// Component units are the spec's: sRGB-family channels 0..1, XYZ 0..1, Lab L 0..100 and a/b ~±125, LCH C ~0..150,
// Oklab L 0..1 and a/b ~±0.4, hue in degrees [0, 360), HSL/HWB s/l/w/b in 0..1 (not percent).
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "gfx/color.h"
#include "gfx/gradient.h"

namespace web::gfx {

using Components = std::array<float, 4>;

// ---- The full CSS color space set ------------------------------------------------------------------------------
enum class CssColorSpace : uint8_t {
  Srgb, SrgbLinear, DisplayP3, A98Rgb, ProphotoRgb, Rec2020, XyzD50, XyzD65, Lab, Lch, Oklab, Oklch, Hsl, Hwb };

using Vec3 = std::array<double, 3>;

// CSS Color 4 §10 name as written inside color() / color-mix() ("srgb", "xyz-d65", "lab", ...).
std::string_view colorSpaceName(CssColorSpace);
// The identifiers valid in color(): srgb srgb-linear display-p3 a98-rgb prophoto-rgb rec2020 xyz xyz-d50 xyz-d65
// (xyz is xyz-d65), ASCII case-insensitive. Lab, lch, oklab, oklch, hsl and hwb are not <predefined-rgb>/<xyz-space>.
std::optional<CssColorSpace> predefinedColorSpaceFromName(std::string_view);
// Every name valid after `in` in color-mix()/gradients (the predefined ones plus lab lch oklab oklch hsl hwb).
std::optional<CssColorSpace> interpolationSpaceFromName(std::string_view);
// Index of the hue component (0 for hsl/hwb, 2 for lch/oklch), or -1 for rectangular spaces.
int hueComponentIndex(CssColorSpace);
inline bool isPolar(CssColorSpace s) { return hueComponentIndex(s) >= 0; }
// Spaces whose channels are display-referred RGB (a gamut is defined by [0,1]).
bool isRgbFamily(CssColorSpace);
// gfx::ColorSpace for gradients; nullopt for a98-rgb, prophoto-rgb, rec2020 and xyz-d50.
std::optional<ColorSpace> toGradientSpace(CssColorSpace);
CssColorSpace fromGradientSpace(ColorSpace);

// Plain conversion (CSS Color 4 §10, via XYZ D65; lab/lch via D50 with Bradford adaptation). Powerless hues come out
// as the computed number (0 when chroma is 0); use convertSpace for missing-component semantics.
Vec3 convert(const Vec3& v, CssColorSpace from, CssColorSpace to);

// A color in a space with CSS "missing component" (`none`) tracking: bit i of noneMask is component i, bit 3 alpha.
struct SpaceColor {
  CssColorSpace space = CssColorSpace::Srgb;
  Vec3 c{};
  double alpha = 1;
  uint8_t noneMask = 0;
};
// Conversion with CSS Color 4 §12.2: missing components carry forward to the analogous component of the target,
// and a hue that becomes powerless (chroma/saturation ~ 0) in a polar target is missing.
SpaceColor convertSpace(const SpaceColor&, CssColorSpace to);

// CSS Color 4 §12 / CSS Color 5 §3.2 interpolation: both colors are converted to `space`; a missing component takes
// the other color's value; non-hue components are premultiplied by alpha (polar spaces' hue excepted); hues are
// fixed up by `hue` (§12.4); t is the weight of `b` (0..1). The result is in `space`, premultiplication undone.
SpaceColor mixColors(const SpaceColor& a, const SpaceColor& b, double t, CssColorSpace space, HueMethod hue);

// ---- sRGB-surface helpers ----------------------------------------------------------------------------------------
// CSS Color 4 §13.2 gamut mapping to sRGB: in-gamut colors are exact; others are mapped by the OKLCH chroma binary
// search with the deltaEOK just-noticeable-difference test (JND 0.02), finishing with a clip. Colors in the sRGB
// space itself are clipped (Chrome parity). Alpha is clamped to 0..1; missing components are 0.
Color gamutMapToSrgb(const Vec3& v, double alpha, CssColorSpace space);
// True when the color lies inside the sRGB gamut (within the spec's epsilon).
bool isInSrgbGamut(const Vec3& srgb);
// CSS Color 4 §13.1 deltaEOK: Euclidean distance in Oklab.
double deltaEOK(const Vec3& oklabA, const Vec3& oklabB);

// ---- Wave-0 contract (float) -------------------------------------------------------------------------------------
// sRGB (gamma) <-> the named space.
Components fromSrgb(const Color& c, ColorSpace space);
Color toSrgb(const Components& v, ColorSpace space);
// Converts between any two spaces via XYZ D65.
Components convert(const Components& v, ColorSpace from, ColorSpace to);
// Whether component index i of the space is a hue angle.
bool isHueComponent(ColorSpace space, int index);
// Gamut mapping of out-of-sRGB colors (CSS Color 4 §13.2 OKLCH chroma reduction) so wide-gamut colors render
// sensibly on an sRGB surface.
Color gamutMapToSrgb(const Components& v, ColorSpace space);

// WCAG 2 relative luminance of an sRGB color (CSS Color 4 §? / WCAG 2.1 1.4.3) and contrast ratio (L1+.05)/(L2+.05).
float relativeLuminance(const Color& c);
float contrastRatio(const Color& a, const Color& b);
// CSS Color 5 §6 contrast-color(): opaque white or black, whichever has the higher WCAG 2 contrast ratio with `base`
// (black on ties).
Color contrastColor(const Color& base);

}  // namespace web::gfx
