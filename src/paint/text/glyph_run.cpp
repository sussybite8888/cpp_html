#include "paint/text/glyph_run.h"

#include <algorithm>

#include "layout/inline/inline_item.h"
#include "style/computed_style.h"

namespace web::paint::text {

namespace {

using fonts::Font;

const layout::InlineItem* itemFor(const layout::PhysicalTextFragment& f, const fonts::ShapeResult& result) {
  const layout::InlineItemsData* data = f.itemsData().get();
  if (!data) return nullptr;
  for (const layout::InlineItem& item : data->items)
    if (item.type == layout::InlineItem::Type::Text && item.shapeResult.get() == &result) return &item;
  return nullptr;
}

// The font index (into `fonts`) of every glyph of a multi-font result, from the runs fonts::itemize makes of the
// item's text. Layout concatenated its per-run shape results in run order, so a glyph's cluster identifies its run.
std::vector<uint32_t> fontMap(const layout::PhysicalTextFragment& f, const fonts::ShapeResult& result,
                              const std::vector<RefPtr<Font>>& fonts) {
  std::vector<uint32_t> map(result.glyphs.size(), 0);
  const layout::InlineItem* item = itemFor(f, result);
  if (!item || !item->style) return map;
  const layout::InlineItemsData& data = *f.itemsData();
  if (item->endOffset > data.textContent.length() || item->startOffset >= item->endOffset) return map;
  StringView text = data.textContent.view();
  StringView piece = text.substr(item->startOffset, item->endOffset - item->startOffset);
  const gfx::TextDirection dir = item->style->direction();
  std::vector<uint8_t> levels(piece.size(), item->bidiLevel ? item->bidiLevel : (dir == gfx::TextDirection::Rtl ? 1 : 0));
  fonts::FontList& list = item->style->fontList();
  const fonts::FontDescription& desc = item->style->fontDescription();
  auto indexOf = [&](const RefPtr<Font>& font) -> int {
    for (size_t i = 0; i < fonts.size(); ++i)
      if (fonts[i] == font) return static_cast<int>(i);
    return -1;
  };
  for (int attempt = 0; attempt < 2; ++attempt) {
    fonts::ItemizeOptions options;
    if (attempt == 0) {
      options.emoji = desc.variantEmoji;
      options.locale = desc.locale;
    }
    std::vector<fonts::Run> runs = fonts::itemize(piece, levels, list, options);
    bool consistent = !runs.empty();
    for (const fonts::Run& r : runs) consistent = consistent && (!r.font || indexOf(r.font) >= 0);
    if (!consistent) continue;
    for (size_t g = 0; g < result.glyphs.size(); ++g) {
      uint32_t cluster = result.glyphs[g].cluster;
      if (cluster < item->startOffset) continue;
      size_t local = cluster - item->startOffset;
      for (const fonts::Run& r : runs) {
        if (local >= r.start && local < r.end) {
          int index = r.font ? indexOf(r.font) : 0;
          map[g] = static_cast<uint32_t>(std::max(index, 0));
          break;
        }
      }
    }
    return map;
  }
  return map;
}

// CSS Text 4 §6.3 hyphenate-character: auto is U+2010 when the font has it, else U+002D (Blink's HyphenString).
String hyphenString(const style::ComputedStyle& s, const Font& font) {
  const AtomicString& custom = s.hyphenateCharacter();
  if (!custom.isEmpty()) return custom.string();
  return font.data().hasGlyphFor(0x2010) ? String::fromCodePoint(0x2010) : String::fromCodePoint(0x2D);
}

}  // namespace

GlyphRun buildGlyphRun(const layout::PhysicalTextFragment& f, float x, float baseline) {
  GlyphRun run;
  run.x = x;
  run.baseline = baseline;
  const layout::ShapeResultView& view = f.shape();
  float pen = x;
  if (!view.isEmpty() && view.result->font) {
    const fonts::ShapeResult& result = *view.result;
    run.result = &result;
    run.startOffsetX = view.startOffsetX;
    run.fonts.push_back(result.font);
    for (const RefPtr<Font>& extra : result.extraFonts) run.fonts.push_back(extra);
    std::vector<uint32_t> map;
    if (run.fonts.size() > 1) map = fontMap(f, result, run.fonts);
    uint32_t end = std::min<uint32_t>(view.endGlyph, static_cast<uint32_t>(result.glyphs.size()));
    run.glyphs.reserve(end > view.startGlyph ? end - view.startGlyph : 0);
    for (uint32_t i = view.startGlyph; i < end; ++i) {
      const fonts::ShapedGlyph& g = result.glyphs[i];
      PositionedGlyph out;
      out.fontIndex = map.empty() ? 0 : map[i];
      out.id = g.glyph;
      out.pen = gfx::Point(pen, baseline);
      out.pos = gfx::Point(pen + g.offset.x, baseline + g.offset.y);
      out.advance = g.advance;
      out.cluster = g.cluster;
      run.glyphs.push_back(out);
      pen += g.advance;
    }
  }
  if (f.isHyphenated()) {
    const style::ComputedStyle& s = f.style();
    fonts::FontList& list = s.fontList();
    RefPtr<Font> font = run.fonts.empty() ? RefPtr<Font>(const_cast<Font&>(list.primaryFont())) : run.fonts.front();
    String hyphen = hyphenString(s, *font);
    if (!hyphen.isEmpty()) {
      fonts::ShapeOptions options =
          fonts::shapeOptionsFor(s.fontDescription(), unicode::Script::Common, s.direction(), fonts::GlyphOrientation::Horizontal);
      fonts::ShapeResult shaped = fonts::shape(*font, hyphen.view(), 0, hyphen.length(), options);
      uint32_t fontIndex = 0;
      if (run.fonts.empty()) run.fonts.push_back(font);
      uint32_t lastCluster = run.glyphs.empty() ? f.endOffset() : run.glyphs.back().cluster;
      for (const fonts::ShapedGlyph& g : shaped.glyphs) {
        PositionedGlyph out;
        out.fontIndex = fontIndex;
        out.id = g.glyph;
        out.pen = gfx::Point(pen, baseline);
        out.pos = gfx::Point(pen + g.offset.x, baseline + g.offset.y);
        out.advance = g.advance;
        out.cluster = std::max(lastCluster, f.endOffset());
        out.isHyphen = true;
        run.glyphs.push_back(out);
        pen += g.advance;
      }
    }
  }
  run.width = pen - x;
  return run;
}

float caretXForOffset(const GlyphRun& run, uint32_t offset) {
  if (!run.result) return 0;
  return run.result->positionForOffset(offset) - run.startOffsetX;
}

}  // namespace web::paint::text
