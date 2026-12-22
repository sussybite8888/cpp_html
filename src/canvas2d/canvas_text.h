// Canvas text (HTML §4.12.5.1.12, docs/design/canvas2d.md §2 "Text").
//
// `font` is parsed by the css module's `font` shorthand parser and resolved against the canvas element's computed
// style (or the default 10px sans-serif when the canvas is not connected, as Blink does) into a fonts::FontDescription;
// fontKerning, fontStretch, fontVariantCaps and textRendering are applied on top. Text is itemized with fonts::itemize,
// shaped with fonts::shape under fonts::shapeOptionsFor (one word at a time while the description asks for no
// typesetting features, Blink's CachingWordShapeIterator, fonts::wordShapingRanges), reordered by UAX #9 and drawn as
// glyph outlines through gfx::ExtCanvas::drawGlyphs. measureText reports Blink's TextMetrics (TextMetrics::Update).
#pragma once

#include <optional>

#include "canvas2d/canvas_state.h"
#include "canvas2d/text_metrics.h"
#include "dom/document.h"
#include "fonts/font.h"
#include "gfx/canvas_ext.h"
#include "style/computed_style.h"

namespace web::canvas2d {

// What the text algorithms need to know about the canvas the context belongs to.
class CanvasTextHost {
 public:
  virtual ~CanvasTextHost() = default;
  // The canvas element's computed style when the element is connected to a document and styled; null for an
  // OffscreenCanvas or a detached canvas (the default font 10px sans-serif is then the font all relative lengths
  // resolve against).
  virtual const style::ComputedStyle* elementStyle() const { return nullptr; }
  virtual const dom::Document* hostDocument() const { return nullptr; }
};

// The result of parsing a `font` value (ignored by the setter when parsing fails).
struct ParsedCanvasFont {
  fonts::FontDescription description;
  String serialized;  // the `font` getter: [italic] [bold|<weight>] [small-caps] <size>px <families>
};
std::optional<ParsedCanvasFont> parseCanvasFont(const String& text, const CanvasTextHost&);
// The default context font: 10px sans-serif.
ParsedCanvasFont defaultCanvasFont();

// letterSpacing / wordSpacing: "<number><length unit>" or 0, no surrounding space (Blink parses the value as a CSS
// <length> exactly); returns the canonical text ("0" -> "0px") and the px value for `fontSizePx`.
struct CanvasSpacing {
  String text;
  float px = 0;
};
std::optional<CanvasSpacing> parseCanvasSpacing(const String& text, float fontSizePx);

// One laid-out line of text: the glyphs in visual order with their pen origins relative to the start of the line, the
// advance width (letter and word spacing included) and the bounds of the ink.
struct CanvasTextLine {
  struct Glyph {
    RefPtr<fonts::Font> font;
    fonts::GlyphId id = 0;
    gfx::Point origin;  // glyph origin relative to the line start, y down from the baseline
    bool color = false;  // an emoji or other colour glyph: drawn as its image or layers, not its outline
  };
  std::vector<Glyph> glyphs;
  float width = 0;
  RefPtr<fonts::Font> primary;
  gfx::Rect ink;  // union of the glyph bounds relative to the line start and baseline (empty when nothing is drawn)
  bool rtl = false;  // the paragraph direction: `start` aligns to the right
};

// The description every shaping call uses: the parsed `font` with the context's fontKerning / fontStretch /
// fontVariantCaps / textRendering applied.
fonts::FontDescription effectiveCanvasFont(const CanvasState::Entry&);
CanvasTextLine layoutCanvasText(const CanvasState::Entry&, const CanvasTextHost&, const String& text);

RefPtr<TextMetrics> measureCanvasText(const CanvasState::Entry&, const CanvasTextHost&, const String& text);

// Where `drawCanvasText` puts the text: the user-space bounds of the ink (for shadow and filter regions); empty when
// nothing is drawn.
gfx::Rect canvasTextInkBounds(const CanvasTextLine&, const CanvasState::Entry&, double x, double y, std::optional<double> maxWidth);
// Fills or strokes `text` with its alignment point at (x, y), scaled to `maxWidth` when wider, in the canvas's current
// transform (spec: fillText / strokeText). `paint` is the fill or stroke paint, `stroke` the line style when stroking.
void drawCanvasText(gfx::ExtCanvas& canvas, const CanvasTextLine& line, const CanvasState::Entry&, double x, double y,
                    std::optional<double> maxWidth, const gfx::Paint& paint, const gfx::StrokeStyle* stroke);

}  // namespace web::canvas2d
