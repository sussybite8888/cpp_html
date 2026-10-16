// Gradients (CSS Images 3/4 and Canvas 2D).
//
// A Gradient is a resolved, device-space description: geometry in device
// pixels, color stops already fixed up (positions resolved, hints expanded,
// repeating handled). Rasterization happens in ExtCanvas (cpp_canvas has no
// native gradients): the shape coverage mask is obtained from cpp_canvas and
// the gradient paint is evaluated per pixel here.
//
// Color interpolation follows CSS Color 4 §12 in the requested color space
// (default oklab for CSS gradients, premultiplied) with the chosen hue
// interpolation method; Canvas gradients interpolate in sRGB (legacy).
#pragma once

#include <vector>

#include "gfx/color.h"
#include "gfx/geometry.h"
#include "gfx/matrix.h"

namespace web::gfx {

enum class ColorSpace : uint8_t { Srgb, SrgbLinear, Lab, Oklab, Lch, Oklch, Hsl, Hwb, DisplayP3, XyzD65 };
enum class HueMethod : uint8_t { Shorter, Longer, Increasing, Decreasing };

struct ColorStop {
  float offset;  // 0..1 along the gradient line (may be outside for repeating)
  Color color;
};

struct Gradient {
  enum class Kind : uint8_t { Linear, Radial, Conic };
  Kind kind = Kind::Linear;
  // Linear: start -> end. Radial: center + radii (ellipse) ; focal for canvas
  // createRadialGradient(x0,y0,r0,x1,y1,r1). Conic: center + startAngle.
  Point start, end;
  Size radii;              // radial
  Point focal;             // canvas two-circle radial: start circle center
  float focalRadius = 0;   // canvas: r0
  float startAngle = 0;    // conic, radians
  bool repeating = false;
  ColorSpace space = ColorSpace::Oklab;
  HueMethod hue = HueMethod::Shorter;
  bool premultiplied = true;
  std::vector<ColorStop> stops;  // sorted by offset, at least one
  AffineTransform transform;     // gradient space -> device space (for background-size/tiles)

  // Color at parameter t in [0,1] (or beyond for repeating), after
  // interpolation in `space`.
  Color colorAt(float t) const;
  // Device-pixel evaluation used by the rasterizer.
  Color colorAtDevicePoint(Point p) const;
  // True when every stop is the same color (paint as a solid fill).
  bool isSolid() const;
};

// CSS Color 4 interpolation of two colors in a color space.
Color interpolateColors(const Color& a, const Color& b, float t, ColorSpace space, HueMethod hue, bool premultiplied);

}  // namespace web::gfx
