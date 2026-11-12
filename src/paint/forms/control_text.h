// One line of text a control draws itself (docs/design/paint.md §4): the label of an <input type=button|submit|reset>, the
// selected label of a menulist, the alt text of a broken image. layout sizes these but builds no text boxes for them, so
// they are shaped here from the style's font (layout::shapeGeneratedText, the same shaper and fallback as inline text)
// and recorded as DrawGlyphs like TextPainter does. Shared by forms/ and replaced/ (paint-replaced-forms).
#pragma once

#include "base/string.h"
#include "gfx/color.h"
#include "paint/paint_context.h"
#include "style/computed_style.h"

namespace web::paint::forms {

// The advance of `text` in `style`'s fonts (CSS px); 0 for empty text.
float measureText(const style::ComputedStyle& style, StringView text);
// Records `text` with its baseline at `baseline` and its inline start edge at `x` (an RTL style draws from the right edge
// `x` leftwards). The baseline is snapped to device pixels as Chrome snaps text baselines. Returns the advance.
float drawText(PaintContext&, const style::ComputedStyle& style, StringView text, float x, float baseline, gfx::Color color);
// The baseline of a line box of the style's used line height whose top edge is `top` (CSS 2.1 §10.8.1 half-leading).
float baselineOfLine(const style::ComputedStyle& style, float top);
// `text` shortened with an ellipsis (U+2026) to fit `maxWidth`, or unchanged when it fits.
String ellipsized(const style::ComputedStyle& style, const String& text, float maxWidth);

}  // namespace web::paint::forms
