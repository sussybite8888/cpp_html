// CanvasState: the drawing state stack of a 2D context (HTML §4.12.5.1.1 "the context's drawing state").
// The transformation matrix, global alpha and clip live in gfx::ExtCanvas, which saves and restores them in step
// with this stack. Owner after wave 0: canvas2d.
#pragma once

#include <optional>
#include <vector>

#include "canvas2d/canvas_gradient.h"
#include "canvas2d/canvas_pattern.h"
#include "canvas2d/canvas_types.h"
#include "gfx/color.h"
#include "gfx/path.h"

namespace web::canvas2d {

// Wave-0 colour grammar of fillStyle/strokeStyle/shadowColor/addColorStop: CSS named colours, `transparent`,
// `currentcolor` (-> `currentColor`), #rgb, #rgba, #rrggbb and #rrggbbaa. Returns nullopt for anything else; the
// css::parseColor-based grammar replaces this in the canvas2d package.
std::optional<gfx::Color> parseCanvasColor(const String& text, gfx::Color currentColor);
// HTML §4.12.5.1.5 serialization: "#rrggbb" for opaque colours, "rgba(r, g, b, a)" otherwise.
String serializeCanvasColor(gfx::Color color);

class CanvasState {
 public:
  struct Entry {
    // fillStyle / strokeStyle: strings keep their canonical serialization; the colour is cached for drawing.
    FillStrokeStyle fillStyle = String("#000000"), strokeStyle = String("#000000");
    gfx::Color fillColor = gfx::Color::black(), strokeColor = gfx::Color::black();
    // compositing and smoothing
    double globalAlpha = 1;
    String compositeOperation = "source-over";
    bool imageSmoothingEnabled = true;
    String imageSmoothingQuality = "low";
    // line styles
    double lineWidth = 1, miterLimit = 10, lineDashOffset = 0;
    String lineCap = "butt", lineJoin = "miter";
    std::vector<double> lineDash;
    // shadows and filter
    double shadowOffsetX = 0, shadowOffsetY = 0, shadowBlur = 0;
    gfx::Color shadowColor = gfx::Color::transparent();
    String filter = "none";
    // text
    String font = "10px sans-serif", textAlign = "start", textBaseline = "alphabetic", direction = "inherit";
    String letterSpacing = "0px", wordSpacing = "0px", fontKerning = "auto", fontStretch = "normal";
    String fontVariantCaps = "normal", textRendering = "auto";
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
