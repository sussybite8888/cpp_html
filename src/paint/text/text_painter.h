// Text painting beyond the TextPainter::paint entry of painters.h (docs/design/paint.md §4 TextPainter): the hooks
// other packages plug into (custom highlights, caret, glyph outlines for background-clip: text) and the raster-side
// helper that draws a DrawGlyphsItem with the calibrated contrast LUT. Owned by paint-text.
#pragma once

#include <optional>
#include <vector>

#include "base/atomic_string.h"
#include "base/ref_counted.h"
#include "dom/element.h"
#include "gfx/canvas_ext.h"
#include "gfx/path.h"
#include "paint/painters.h"

namespace web::dom {
class AbstractRange;
class Document;
}  // namespace web::dom

namespace web::paint {

// A set of ranges painted with a highlight pseudo-element's style (CSS Pseudo 4 §3: ::highlight(name),
// ::target-text). ::spelling-error and ::grammar-error are never painted: nothing checks spelling in a headless
// frame (paint.md §4).
struct TextHighlight {
  dom::PseudoId pseudo = dom::PseudoId::Highlight;  // Highlight or TargetText
  AtomicString name;                                // the ::highlight() argument
  int priority = 0;                                 // CSS Custom Highlight API 1 §3.2: higher paints over lower
  std::vector<RefPtr<dom::AbstractRange>> ranges;
};
// The CSS Custom Highlight API registry and find-in-page / text-fragment results live outside paint: whoever owns
// them installs a source (css-typed-om-highlight, browser). With no source nothing but the selection highlights.
using TextHighlightSource = std::vector<TextHighlight> (*)(const dom::Document&);
void setTextHighlightSource(TextHighlightSource);

struct TextPainterTools {
  // The union of the glyph outlines of one text fragment at `offset`, in the fragment's transform space (for
  // `background-clip: text` and text-shadow blur). Empty for fragments without glyphs.
  static gfx::Path glyphOutline(const layout::PhysicalTextFragment&, layout::PhysicalOffset);
  // The caret rectangle before text-content offset `textContentOffset` of the fragment (CSS UI 4 `caret-shape: auto`
  // is a bar: `width` CSS px wide, the line box tall), or nullopt when the offset is outside the fragment.
  static std::optional<gfx::Rect> caretRect(const layout::PhysicalTextFragment&, layout::PhysicalOffset,
                                            uint32_t textContentOffset, float width = 1);
  // Records a DrawCaret item for caretRect (paint-time `PaintOptions::paintCaret`; never painted in headless dumps).
  static bool paintCaret(const layout::PhysicalTextFragment&, layout::PhysicalOffset, uint32_t textContentOffset,
                         gfx::Color, PaintContext&, float width = 1);
};

// ---- raster side -----------------------------------------------------------------------------------------------

// Draws one DrawGlyphsItem onto `canvas` (whose transform already includes the device scale `deviceScale`): the
// font-block-period `invisible` flag, glyph stroke, and the Chrome-macOS text contrast LUT calibrated on
// tests/pages/text (text_contrast.h). rasterize() calls this for DrawGlyphs; it replaces the plain drawGlyphs call.
void rasterizeGlyphs(gfx::ExtCanvas& canvas, const DrawGlyphsItem& item, float deviceScale, bool contrastBoost);

}  // namespace web::paint
