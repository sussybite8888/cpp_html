// Color space math (CSS Color 4). Full implementation belongs to the
// css-color package; the skeleton handles sRGB and linear sRGB.
#include "gfx/color_space.h"

#include <cmath>

namespace web::gfx {

Components fromSrgb(const Color& c, ColorSpace space) {
  if (space == ColorSpace::SrgbLinear)
    return {Color::srgbToLinear(c.r), Color::srgbToLinear(c.g), Color::srgbToLinear(c.b), c.a};
  return {c.r, c.g, c.b, c.a};
}

Color toSrgb(const Components& v, ColorSpace space) {
  if (space == ColorSpace::SrgbLinear)
    return Color(Color::linearToSrgb(v[0]), Color::linearToSrgb(v[1]), Color::linearToSrgb(v[2]), v[3]);
  return Color(v[0], v[1], v[2], v[3]);
}

Components convert(const Components& v, ColorSpace from, ColorSpace to) {
  if (from == to) return v;
  return fromSrgb(toSrgb(v, from), to);
}

bool isHueComponent(ColorSpace space, int index) {
  switch (space) {
    case ColorSpace::Hsl:
    case ColorSpace::Hwb: return index == 0;
    case ColorSpace::Lch:
    case ColorSpace::Oklch: return index == 2;
    default: return false;
  }
}

Color gamutMapToSrgb(const Components& v, ColorSpace space) {
  Color c = toSrgb(v, space);
  c.r = std::clamp(c.r, 0.f, 1.f);
  c.g = std::clamp(c.g, 0.f, 1.f);
  c.b = std::clamp(c.b, 0.f, 1.f);
  return c;
}

float relativeLuminance(const Color& c) {
  return 0.2126f * Color::srgbToLinear(c.r) + 0.7152f * Color::srgbToLinear(c.g) + 0.0722f * Color::srgbToLinear(c.b);
}

}  // namespace web::gfx
