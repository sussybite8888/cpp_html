// Gradients (CSS Images 3/4 and Canvas 2D).
//
// A Gradient is a resolved, device-space description: geometry in device
// pixels, color stops already fixed up (positions resolved, hints expanded,
// repeating handled). Rasterization happens in ExtCanvas (cpp_canvas has no
// native gradients): the shape coverage mask is obtained from cpp_canvas and
// the gradient paint is evaluated per pixel here.
//
// Color interpolation follows CSS Color 4 §12 in the requested color space
// (premultiplied, with the chosen hue interpolation method). The default is
// sRGB, which is what Chrome paints for a gradient without an `in <space>`
// clause (verified against tests/probes/gfx-raster-core/gradients.ref.png);
// Canvas gradients interpolate unpremultiplied (`premultiplied = false`).
//
// CONTRACT NOTE for style/paint callers: the default `space` here is Srgb, not the Oklab of the wave-0 comment. CSS Color 4
// §12.1 ("default interpolation") says a gradient whose stops are all legacy colours (hex, rgb(), hsl(), named) interpolates
// in sRGB, and one with any non-legacy stop (color(), oklab(), oklch(), lab(), lch(), hwb() ...) interpolates in Oklab. The
// gradient builder must therefore set `space = ColorSpace::Oklab` itself when any stop is non-legacy and no `in <space>`
// clause is given; an explicit `in <space>` always wins.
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
  bool twoCircle = false;  // canvas createRadialGradient(x0, y0, r0, x1, y1, r1): focal/focalRadius are circle 0 and
                           // `start`/`radii.width` circle 1; gradient extends infinitely (HTML §4.12.5.1.10)
  Point focal;             // canvas two-circle radial: start circle center
  float focalRadius = 0;   // canvas: r0
  float startAngle = 0;    // conic, radians
  bool repeating = false;
  ColorSpace space = ColorSpace::Srgb;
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

// CSS Color 4 §12 interpolation of two colors in a color space (hue methods per §12.4, premultiplication per §12.3,
// powerless hues of achromatic colors take the other color's hue). The result is not gamut clamped.
Color interpolateColors(const Color& a, const Color& b, float t, ColorSpace space, HueMethod hue, bool premultiplied);

// Rasterisation of a Gradient: per-segment colour tables (257 entries, built once in the interpolation space) and
// the geometry of CSS Images 3 §3 (linear, radial ellipse, conic with `from`/`at`, repeating) and Canvas 2D
// (two-circle radial gradients, which extend infinitely). Colours are sampled at pixel centres.
class GradientShader {
 public:
  // More stops than this are subsampled (each segment costs a 257-entry table).
  static constexpr size_t kMaxStops = 1024;
  explicit GradientShader(const Gradient& g);
  // Straight-alpha RGBA8 for `count` pixels of row `y` starting at pixel `x`.
  void shadeRow(int x, int y, int count, uint8_t* rgba) const;
  Color colorAt(Point devicePoint) const;
  bool isTransparent() const { return transparent_; }

 private:
  struct Segment {
    float t0, t1;
    size_t lut;  // index of the first of 257 float RGBA entries
    float scale = 0;  // kLutSteps / (t1 - t0)
  };
  double parameter(double x, double y, bool& valid) const;
  void lookup(float t, float* rgba) const;
  Gradient::Kind kind_;
  Point start_, focal_;
  Size radii_;
  float focalRadius_, startAngle_;
  bool repeating_, twoPoint_ = false, transparent_ = false, degenerate_ = false;
  AffineTransform inverse_;
  float tFirst_ = 0, tLast_ = 1;
  float firstColor_[4] = {0, 0, 0, 0}, lastColor_[4] = {0, 0, 0, 0};
  std::vector<Segment> segments_;
  std::vector<float> lut_;
};

}  // namespace web::gfx
