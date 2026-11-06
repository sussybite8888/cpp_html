// text-emphasis marks (CSS Text Decoration 4 §5, Blink TextPainter::PaintEmphasisMark).
#include <cmath>

#include "layout/inline/inline_item.h"
#include "paint/text/text_internal.h"

namespace web::paint::text {

namespace {

using Mark = style::TextEmphasisStyle::Mark;

// CSS Text Decoration 4 §5.1: the mark of each keyword, filled and open.
uint32_t markCodePoint(const style::TextEmphasisStyle& s) {
  switch (s.mark) {
    case Mark::Dot: return s.open ? 0x25E6 : 0x2022;
    case Mark::Circle: return s.open ? 0x25CB : 0x25CF;
    case Mark::DoubleCircle: return s.open ? 0x25CE : 0x25C9;
    case Mark::Triangle: return s.open ? 0x25B3 : 0x25B2;
    case Mark::Sesame: return s.open ? 0xFE46 : 0xFE45;
    case Mark::Custom: {
      StringView v = s.custom.view();
      if (v.empty()) return 0;
      char16_t c = v[0];
      if (c >= 0xD800 && c < 0xDC00 && v.size() > 1 && v[1] >= 0xDC00 && v[1] < 0xE000)
        return 0x10000 + ((c - 0xD800) << 10) + (v[1] - 0xDC00);
      return c;
    }
    case Mark::None: break;
  }
  return 0;
}

// §5.2: marks are not drawn for spaces and other separators or for control characters.
bool takesMark(char16_t c) {
  if (c <= 0x20 || (c >= 0x7F && c <= 0xA0)) return false;
  return c != 0x1680 && !(c >= 0x2000 && c <= 0x200F) && c != 0x2028 && c != 0x2029 && c != 0x202F && c != 0x205F && c != 0x3000 &&
         c != 0xFEFF;
}

}  // namespace

void paintEmphasisMarks(const layout::PhysicalTextFragment& f, const GlyphRun& run, const TextPaintStyle& paint, PaintContext& ctx) {
  const style::ComputedStyle& s = f.style();
  const style::TextEmphasisStyle& es = s.textEmphasisStyle();
  if (es.mark == Mark::None || run.empty() || !f.itemsData()) return;
  const uint32_t cp = markCodePoint(es);
  if (!cp) return;
  gfx::Color color = s.textEmphasisColor().resolve(paint.current);
  if (color.isTransparent()) return;
  // The mark is set at half the text's font size (§5.3), in the first font that has it.
  fonts::FontDescription desc = s.fontDescription();
  desc.computedSize = desc.specifiedSize = std::max(1.0f, desc.computedSize / 2);
  RefPtr<fonts::FontList> list = fonts::FontCache::instance().fontList(desc, nullptr);
  if (!list) return;
  String markText = String::fromCodePoint(cp);
  RefPtr<fonts::Font> markFont = list->fontForCluster(markText.view(), unicode::Script::Common, fonts::EmojiPresentation::Default, desc.locale);
  if (!markFont) return;
  fonts::GlyphId markGlyph = markFont->data().glyphForCodePoint(cp);
  if (markGlyph == fonts::kMissingGlyph) return;
  const gfx::Path& outline = markFont->glyphPath(markGlyph);
  if (outline.isEmpty()) return;
  const float markAdvance = markFont->advance(markGlyph);
  const fonts::Font& base = run.font(run.glyphs.front());
  const style::TextEmphasisPosition position = s.textEmphasisPosition();
  // §5.4: over the text the mark's descent edge sits on the font's ascent line; under it, its ascent edge on the
  // descent line.
  const float markBaseline = position.under ? run.baseline + base.metrics().descent + markFont->metrics().ascent
                                            : run.baseline - base.metrics().ascent - markFont->metrics().descent;
  const String& content = f.itemsData()->textContent;
  // In a vertical line the mark has its own orientation whatever glyph it marks (Blink shapes it as a run of the same
  // vertical font). An upright mark hangs from its line with its usual bearing and is centered by its bounds along the
  // glyph (tests/probes/paint-text/vertical.html: 3 to 11 px past the box for the sesame of 24 px Hiragino Sans).
  const bool markUpright = uprightInVerticalLine(s, cp);
  const gfx::Rect markBounds = outline.bounds();
  DrawGlyphsItem item;
  item.font = markFont;
  item.paint = gfx::Paint::solid(color);
  uint32_t lastCluster = UINT32_MAX;
  // Marks, like the glyphs they sit on, stay out while the web font is in its block period.
  std::vector<int8_t> hidden(run.fonts.size(), -1);
  for (const PositionedGlyph& g : run.glyphs) {
    int8_t& h = hidden[g.fontIndex];
    if (h < 0) h = inBlockPeriod(s, *run.fonts[g.fontIndex]) ? 1 : 0;
    if (h) continue;
    if (g.isHyphen || g.cluster == lastCluster || g.cluster >= content.length() || g.advance <= 0) continue;
    lastCluster = g.cluster;
    if (!takesMark(content[g.cluster])) continue;
    const gfx::Point at = markUpright ? gfx::Point(-markBaseline, g.pen.x + g.advance / 2 - markBounds.y - markBounds.height / 2)
                                      : gfx::Point(g.pen.x + (g.advance - markAdvance) / 2, markBaseline);
    item.glyphs.push_back({&outline, at, markFont->uniqueId(), markGlyph});
  }
  if (item.glyphs.empty()) return;
  if (markUpright) {
    ctx.builder().save();
    ctx.builder().transform(lineFromUpright());
  }
  ctx.builder().drawGlyphs(std::move(item));
  if (markUpright) ctx.builder().restore();
}

}  // namespace web::paint::text
