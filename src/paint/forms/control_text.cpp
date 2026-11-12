#include "paint/forms/control_text.h"

#include <algorithm>
#include <cmath>

#include "layout/inline/items/text_shaping.h"
#include "layout/length_utils.h"

namespace web::paint::forms {

namespace {

float snap(float v, float dsf) { return dsf > 0 ? std::round(v * dsf) / dsf : v; }

}  // namespace

float measureText(const style::ComputedStyle& style, StringView text) {
  if (text.empty()) return 0;
  const layout::ShapedText shaped = layout::shapeGeneratedText(style, style.direction(), text);
  return shaped.result ? shaped.result->width : 0.f;
}

float baselineOfLine(const style::ComputedStyle& style, float top) {
  return top + layout::inlineBoxHeight(style).ascent.toFloat();
}

float drawText(PaintContext& ctx, const style::ComputedStyle& style, StringView text, float x, float baseline, gfx::Color color) {
  if (text.empty() || color.isTransparent()) return 0;
  const layout::ShapedText shaped = layout::shapeGeneratedText(style, style.direction(), text);
  if (!shaped.result || shaped.result->glyphs.empty() || !shaped.result->font) return 0;
  const fonts::ShapeResult& result = *shaped.result;
  const float width = result.width;
  const bool rtl = style.direction() == gfx::TextDirection::Rtl;
  float pen = rtl ? x - width : x;
  const float y = snap(baseline, ctx.options().deviceScaleFactor);
  const layout::ShapeResultView view = layout::viewOf(shaped, 0, static_cast<uint32_t>(result.glyphs.size()));
  view.forEachFontRun([&](const fonts::Font* font, uint32_t first, uint32_t last) {
    if (!font) font = result.font.get();
    DrawGlyphsItem item;
    item.font = RefPtr<const fonts::Font>(font);
    item.paint = gfx::Paint::solid(color);
    last = std::min<uint32_t>(last, static_cast<uint32_t>(result.glyphs.size()));
    // Glyphs of earlier runs advance the pen even though they are drawn by another item.
    float runPen = pen;
    for (uint32_t i = 0; i < first; ++i) runPen += result.glyphs[i].advance;
    for (uint32_t i = first; i < last; ++i) {
      const fonts::ShapedGlyph& g = result.glyphs[i];
      const gfx::Path& outline = font->glyphPath(g.glyph);
      if (!outline.isEmpty())
        item.glyphs.push_back({&outline, gfx::Point(runPen + g.offset.x, y + g.offset.y), font->uniqueId(), g.glyph});
      runPen += g.advance;
    }
    if (!item.glyphs.empty()) ctx.builder().drawGlyphs(std::move(item));
  });
  return width;
}

String ellipsized(const style::ComputedStyle& style, const String& text, float maxWidth) {
  if (text.isEmpty() || measureText(style, text.view()) <= maxWidth) return text;
  const float dots = measureText(style, StringView(u"…", 1));
  // Longest prefix that fits with the ellipsis; text is cut at UTF-16 code unit boundaries that are not inside a surrogate pair.
  const std::u16string full = text.toU16();
  size_t lo = 0, hi = full.size();
  while (lo < hi) {
    const size_t mid = (lo + hi + 1) / 2;
    size_t cut = mid;
    if (cut > 0 && cut < full.size() && (full[cut] & 0xFC00) == 0xDC00) --cut;
    if (measureText(style, StringView(full.data(), cut)) + dots <= maxWidth) lo = mid;
    else hi = mid - 1;
  }
  size_t cut = lo;
  if (cut > 0 && cut < full.size() && (full[cut] & 0xFC00) == 0xDC00) --cut;
  std::u16string out = full.substr(0, cut);
  out.push_back(u'…');
  return String(StringView(out.data(), out.size()));
}

}  // namespace web::paint::forms
