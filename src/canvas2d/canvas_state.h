// CanvasState: the drawing state stack of a 2D context (HTML §4.12.5.1.1 "the context's drawing state").
// The transformation matrix, global alpha and clip live in gfx::ExtCanvas, which saves and restores them in step
// with this stack; everything else of the drawing state is here.
#pragma once

#include <optional>
#include <vector>

#include "canvas2d/canvas_gradient.h"
#include "canvas2d/canvas_pattern.h"
#include "canvas2d/canvas_types.h"
#include "fonts/font_database.h"
#include "gfx/canvas_ext.h"
#include "gfx/color.h"
#include "gfx/matrix.h"
#include "gfx/path.h"

namespace web::canvas2d {

struct ParsedCanvasColor {
  gfx::Color color;    // the sRGB colour painted (wide-gamut colours are gamut-mapped)
  String serialized;   // the value the fillStyle / shadowColor getter returns
};

// HTML §4.12.5.1.5 "parse a colour": any CSS <color> parsed by css::parseColorText, `currentcolor` and the system
// colours resolved against `currentColor` (the canvas element's `color`; Chrome resolves at assignment time). Returns
// nullopt for anything that is not exactly one colour. The serialization follows Chrome (tests/probes/canvas2d/
// state.chrome.json): "#rrggbb" for opaque sRGB colours, "rgba(r, g, b, a)" otherwise (alpha rounded to two decimals
// when that keeps the 8-bit value, else three), and the CSS serialization of the computed colour for lab(), oklch(),
// color() and the like.
std::optional<ParsedCanvasColor> parseCanvasColor(const String& text, gfx::Color currentColor);
// A declaration Chrome's canvas takes as its currentcolor: an absolute colour (not var(), a keyword that depends on the
// element, color-mix() or light-dark()), else nullopt.
std::optional<ParsedCanvasColor> parseCanvasDeclaredColor(const String& text);
// "#rrggbb" for opaque colours, "rgba(r, g, b, a)" otherwise.
String serializeCanvasColor(gfx::Color color);

// The linear part of the transform as Chrome's rasterizer (Skia) holds it: float, composed call by call, rotate() with
// sines and cosines within 1/65536 of zero snapped to zero. It alone decides whether drawImage antialiases:
// rotate(Math.PI / 2) keeps rectangles straight, setTransform(getTransform()) afterwards does not
// (tests/probes/canvas2d/review3.chrome.json "quarterTurns").
struct RasterMatrix {
  float a = 1, b = 0, c = 0, d = 1;
  void concat(double ta, double tb, double tc, double td);
  void rotate(double radians);
  // `exact` with the terms this matrix has as zero set to zero, when they are rounding noise in `exact`.
  gfx::AffineTransform straighten(gfx::AffineTransform exact) const;
};

class CanvasState {
 public:
  struct Entry {
    Entry();
    // fillStyle / strokeStyle: strings keep their canonical serialization; the colour is cached for drawing.
    FillStrokeStyle fillStyle = String("#000000"), strokeStyle = String("#000000");
    gfx::Color fillColor = gfx::Color::black(), strokeColor = gfx::Color::black();
    RasterMatrix raster;  // follows the transform that gfx::ExtCanvas holds
    // compositing and smoothing
    double globalAlpha = 1;
    String compositeOperation = "source-over";
    gfx::BlendMode blend = gfx::BlendMode::SourceOver;
    bool clear = false;  // globalCompositeOperation "clear": destination-out by the shape's coverage alone
    bool imageSmoothingEnabled = true;
    ImageSmoothingQuality imageSmoothingQuality = ImageSmoothingQuality::Low;
    // line styles
    double lineWidth = 1, miterLimit = 10, lineDashOffset = 0;
    CanvasLineCap lineCap = CanvasLineCap::Butt;
    CanvasLineJoin lineJoin = CanvasLineJoin::Miter;
    std::vector<double> lineDash;
    // shadows and filter
    double shadowOffsetX = 0, shadowOffsetY = 0, shadowBlur = 0;
    gfx::Color shadowColor = gfx::Color::transparent();
    String shadowColorText = "rgba(0, 0, 0, 0)";  // what the shadowColor getter returns (ParsedCanvasColor::serialized)
    String filter = "none";
    gfx::FilterChain filterChain;  // `filter` parsed (empty for none; length units already in px)
    // text
    String font = "10px sans-serif", lang = "inherit", letterSpacing = "0px", wordSpacing = "0px";
    CanvasTextAlign textAlign = CanvasTextAlign::Start;
    CanvasTextBaseline textBaseline = CanvasTextBaseline::Alphabetic;
    CanvasDirection direction = CanvasDirection::Inherit;
    CanvasFontKerning fontKerning = CanvasFontKerning::Auto;
    CanvasFontStretch fontStretch = CanvasFontStretch::Normal;
    CanvasFontVariantCaps fontVariantCaps = CanvasFontVariantCaps::Normal;
    CanvasTextRendering textRendering = CanvasTextRendering::Auto;
    fonts::FontDescription fontDescription;  // `font` parsed and resolved (the default is 10px sans-serif)
  };

  Entry& current() { return stack_.back(); }
  const Entry& current() const { return stack_.back(); }
  void save() { stack_.push_back(stack_.back()); }
  // Returns false when the stack holds only the base entry (restore() on an empty stack does nothing).
  bool restore();
  // Back to the initial state (reset(), and a canvas width/height change).
  void reset() { stack_.assign(1, Entry()); }
  size_t depth() const { return stack_.size() - 1; }

 private:
  std::vector<Entry> stack_ = std::vector<Entry>(1);
};

}  // namespace web::canvas2d
