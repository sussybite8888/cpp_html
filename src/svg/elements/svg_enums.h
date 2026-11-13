// The enumerated attributes of SVG 2 and Filter Effects 1 as SVGEnumSpec tables (value i + 1 is names[i]; the IDL
// constants SVG_*_UNKNOWN = 0 are never an attribute's value).
#pragma once

#include "svg/dom_types/svg_animated.h"

namespace web::svg {

// clang-format off
#define SVG_ENUM_SPEC(var, dflt, ...)                                                                          \
  inline constexpr const char* var##Names[] = {__VA_ARGS__};                                                   \
  inline constexpr SVGEnumSpec var{var##Names, sizeof(var##Names) / sizeof(var##Names[0]), dflt}

// SVGUnitTypes: gradientUnits, patternUnits, maskUnits, filterUnits default to objectBoundingBox; the *ContentUnits,
// primitiveUnits and clipPathUnits to userSpaceOnUse.
SVG_ENUM_SPEC(kUnitsObjectBoundingBox, 2, "userSpaceOnUse", "objectBoundingBox");
SVG_ENUM_SPEC(kUnitsUserSpaceOnUse, 1, "userSpaceOnUse", "objectBoundingBox");
SVG_ENUM_SPEC(kSpreadMethod, 1, "pad", "reflect", "repeat");
SVG_ENUM_SPEC(kMarkerUnits, 2, "userSpaceOnUse", "strokeWidth");
SVG_ENUM_SPEC(kLengthAdjust, 1, "spacing", "spacingAndGlyphs");
SVG_ENUM_SPEC(kTextPathMethod, 1, "align", "stretch");
SVG_ENUM_SPEC(kTextPathSpacing, 1, "auto", "exact");
SVG_ENUM_SPEC(kTextPathSide, 1, "left", "right");
SVG_ENUM_SPEC(kBlendMode, 1, "normal", "multiply", "screen", "darken", "lighten", "overlay", "color-dodge", "color-burn",
              "hard-light", "soft-light", "difference", "exclusion", "hue", "saturation", "color", "luminosity");
SVG_ENUM_SPEC(kColorMatrixType, 1, "matrix", "saturate", "hueRotate", "luminanceToAlpha");
SVG_ENUM_SPEC(kTransferFunctionType, 1, "identity", "table", "discrete", "linear", "gamma");
SVG_ENUM_SPEC(kCompositeOperator, 1, "over", "in", "out", "atop", "xor", "arithmetic");
SVG_ENUM_SPEC(kEdgeModeConvolve, 1, "duplicate", "wrap", "none");
SVG_ENUM_SPEC(kEdgeModeBlur, 3, "duplicate", "wrap", "none");
SVG_ENUM_SPEC(kChannelSelector, 4, "R", "G", "B", "A");
SVG_ENUM_SPEC(kMorphologyOperator, 1, "erode", "dilate");
SVG_ENUM_SPEC(kTurbulenceType, 2, "fractalNoise", "turbulence");
SVG_ENUM_SPEC(kStitchType, 2, "stitch", "noStitch");
#undef SVG_ENUM_SPEC
// clang-format on

// Marker `orient` (SVG 2 §11.8.3 and SVG 1.1 §11.6.2): orientType is auto (1), angle (2) or auto-start-reverse (3);
// orientAngle reads the angle of the same attribute.
extern const SVGEnumSpec kMarkerOrientType;

}  // namespace web::svg
