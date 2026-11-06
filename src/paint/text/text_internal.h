// Declarations shared by the files of src/paint/text (paint-text internal).
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "gfx/color.h"
#include "gfx/geometry.h"
#include "layout/fragment/physical_fragment.h"
#include "paint/display_list.h"
#include "paint/paint_context.h"
#include "paint/text/glyph_run.h"
#include "style/computed_style.h"

namespace web::paint::text {

// ---- resolved text paint style (text_style.cpp) ----------------------------------------------------------------

struct ShadowLayer {
  gfx::Color color;
  float x = 0, y = 0, blur = 0;   // blur radius; the shadow's sigma is blur / 2 (paint.md §4 blur table)
};

struct TextPaintStyle {
  gfx::Color current;             // `color`: what currentcolor means for this text
  gfx::Color fill;                // -webkit-text-fill-color
  gfx::Color stroke;              // -webkit-text-stroke-color
  float strokeWidth = 0;          // -webkit-text-stroke-width, CSS px
  bool strokeFirst = false;       // paint-order: stroke before fill
  std::vector<ShadowLayer> shadows;   // in CSS order: the first one paints on top
  bool paintsFill() const { return !fill.isTransparent(); }
  bool paintsStroke() const { return strokeWidth > 0 && !stroke.isTransparent(); }
};

// CSS Color 4 / Text Decoration 3 §4: the fill, stroke and shadows of a style (the fragment's, or a highlight
// pseudo-element's).
TextPaintStyle resolveTextPaintStyle(const style::ComputedStyle&);

// ---- highlights (text_highlight.cpp) ---------------------------------------------------------------------------

// A highlighted range of one fragment, in text-content offsets clipped to the fragment (CSS Pseudo 4 §3, painted in
// increasing `order`: custom highlights by priority, ::target-text, then ::selection on top).
struct HighlightOverlay {
  uint32_t begin = 0, end = 0;
  std::shared_ptr<const style::ComputedStyle> style;   // the pseudo-element's style; null: UA default selection
  bool isSelection = false;
  gfx::Color background;                               // transparent: none
  TextPaintStyle paint;                                // text paint inside the range
  bool paintsText = false;                             // false when the text keeps the fragment's paint
};

std::vector<HighlightOverlay> collectOverlays(const layout::PhysicalTextFragment&, const PaintContext&);

// The line box's block extent around a text fragment at `offset`: {top, height}. Falls back to the fragment's own
// extent when layout recorded no line box for it (Blink paints highlight rectangles the full line tall).
std::pair<float, float> lineExtent(const layout::PhysicalTextFragment&, layout::PhysicalOffset);

// ---- other painters --------------------------------------------------------------------------------------------

void paintEmphasisMarks(const layout::PhysicalTextFragment&, const GlyphRun&, const TextPaintStyle&, PaintContext&);
// list-style-type disc, circle, square and disclosure-* markers drawn as shapes (Blink ListMarkerPainter); false
// when the marker is not a symbol.
bool paintSymbolMarker(const layout::PhysicalTextFragment&, layout::PhysicalOffset, PaintContext&);

// Emits the glyphs [begin, end) of `run` for one paint (fill, stroke, synthetic bold) shifted by `shift`; color
// glyphs become bitmaps (text_color_glyph.cpp). `invisible` marks the font block period (still recorded).
struct GlyphPaintSpec {
  gfx::Color fill;
  bool drawFill = true;
  gfx::Color stroke;
  float strokeWidth = 0;
  bool strokeFirst = false;
};
void emitGlyphs(PaintContext&, const layout::PhysicalTextFragment&, const GlyphRun&, size_t begin, size_t end,
                const GlyphPaintSpec&, gfx::Point shift);
// The union of the outlines of glyphs [begin, end) (a blurred text-shadow's shape, background-clip: text).
gfx::Path glyphOutlines(const GlyphRun&, size_t begin, size_t end);

// Records a color glyph (sbix/CBDT bitmap or COLR layers) as a bitmap draw; false when `id` has none.
bool emitColorGlyph(PaintContext&, const layout::PhysicalTextFragment&, const fonts::Font&, fonts::GlyphId, gfx::Point pos,
                    float advance, gfx::Color foreground, gfx::Point shift);
bool fontHasColorGlyphs(const fonts::Font&);

}  // namespace web::paint::text
