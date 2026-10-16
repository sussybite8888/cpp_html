// TextPainter (docs/design/paint.md §4). Wave 0 (w0-paint): one DrawGlyphs item per text fragment with outlines
// from Font::glyphPath, baseline snapped to whole CSS px, subpixel x. paint-text owns this directory and adds
// decorations, emphasis, shadows, selection, stroke, color glyphs and synthetic styles.
#include <algorithm>
#include <cmath>

#include "layout/fragment/physical_fragment.h"
#include "layout/inline/shape_result_view.h"
#include "paint/painters.h"
#include "style/computed_style.h"

namespace web::paint {

void TextPainter::paint(const layout::PhysicalTextFragment& f, layout::PhysicalOffset offset, PaintPhase phase,
                        PaintContext& ctx) {
  if (phase != PaintPhase::Foreground) return;
  const style::ComputedStyle& s = f.style();
  if (s.visibility() != style::EVisibility::Visible) return;
  const layout::ShapeResultView& view = f.shape();
  if (view.isEmpty() || !view.result->font) return;
  gfx::Color color = s.color().resolve(gfx::Color::black());
  if (color.isTransparent()) return;
  const fonts::ShapeResult& result = *view.result;
  const fonts::Font& font = *result.font;
  float baseline = std::round(offset.top.toFloat() + f.metrics().ascent.toFloat());
  float x = offset.left.toFloat();
  DrawGlyphsItem item;
  item.font = result.font;
  item.paint = gfx::Paint::solid(color);
  item.invisible = s.fontList().isLoadingFallback(font);   // font-display block period: laid out, not drawn
  uint32_t end = std::min<uint32_t>(view.endGlyph, static_cast<uint32_t>(result.glyphs.size()));
  item.glyphs.reserve(end > view.startGlyph ? end - view.startGlyph : 0);
  for (uint32_t i = view.startGlyph; i < end; ++i) {
    const fonts::ShapedGlyph& g = result.glyphs[i];
    item.glyphs.push_back({&font.glyphPath(g.glyph), gfx::Point(x + g.offset.x, baseline + g.offset.y)});
    x += g.advance;
  }
  ctx.builder().drawGlyphs(std::move(item));
}

}  // namespace web::paint
