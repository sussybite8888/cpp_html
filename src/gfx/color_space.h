// Color space conversions (CSS Color 4 §10-§12). Component vectors are
// {c0, c1, c2, alpha} in the space's native units (degrees for hue).
// Reference white D65 for everything except lab/lch (D50, with Bradford
// adaptation), as the spec prescribes.
#pragma once

#include <array>

#include "gfx/color.h"
#include "gfx/gradient.h"

namespace web::gfx {

using Components = std::array<float, 4>;

// sRGB (gamma) <-> the named space.
Components fromSrgb(const Color& c, ColorSpace space);
Color toSrgb(const Components& v, ColorSpace space);
// Converts between any two spaces via XYZ D65.
Components convert(const Components& v, ColorSpace from, ColorSpace to);
// Whether component index i of the space is a hue angle.
bool isHueComponent(ColorSpace space, int index);
// Gamut mapping of out-of-sRGB colors (CSS Color 4 §13.2 OKLCH chroma
// reduction) so wide-gamut colors render sensibly on an sRGB surface.
Color gamutMapToSrgb(const Components& v, ColorSpace space);

// Relative luminance and contrast helpers (used by forced colors / tests).
float relativeLuminance(const Color& c);

}  // namespace web::gfx
