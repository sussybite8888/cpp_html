// Canvas text (HTML §4.12.5.1.12, docs/design/canvas2d.md §2 "Text"). Font parsing uses the css font shorthand, the
// FontDescription comes from style::FontBuilder, shaping from fonts::shape with fonts::shapeOptionsFor, and glyphs
// are drawn through ExtCanvas::drawGlyphs. Wave 0 declares the entry points and implements the `font` syntax check
// only: measureText reports zero metrics and fillText/strokeText draw nothing. Owner after wave 0: canvas2d.
#pragma once

#include <optional>

#include "canvas2d/canvas_state.h"
#include "canvas2d/text_metrics.h"
#include "gfx/canvas_ext.h"

namespace web::canvas2d {

// The font shorthand grammar's skeleton: [style/variant/weight/stretch]* <size><unit> [/ line-height] <family>+.
// Returns false (the assignment is ignored, HTML §4.12.5.1.12) when there is no size or no family.
bool isValidCanvasFont(const String& font);

RefPtr<TextMetrics> measureCanvasText(const CanvasState::Entry& state, const String& text);
// Draws `text` with its alignment point at (x, y) scaled to `maxWidth` when wider; filled or stroked with `paint`.
void drawCanvasText(gfx::ExtCanvas& canvas, const CanvasState::Entry& state, const String& text, double x, double y,
                    std::optional<double> maxWidth, bool stroke, const gfx::Paint& paint);

}  // namespace web::canvas2d
