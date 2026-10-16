// Owner: shaping-ot. shape() and the ShapeResult accessors (skeleton: cmap + advances, no GSUB/GPOS).
// Split out of fonts_stub.cpp by w0-lower-modules (moved verbatim, plus the ShapedGlyph/usedFonts contract fields).
#include <algorithm>
#include "base/string_utils.h"
#include "fonts/shaper.h"
#include "unicode/properties.h"

namespace web::fonts {

// --- Shaper (skeleton: cmap + advances, no GSUB/GPOS) -------------------------------

std::vector<RefPtr<Font>> ShapeResult::usedFonts() const {
  std::vector<RefPtr<Font>> out;
  if (font) out.push_back(font);
  for (const RefPtr<Font>& f : extraFonts)
    if (f && std::find(out.begin(), out.end(), f) == out.end()) out.push_back(f);
  return out;
}

float ShapeResult::positionForOffset(size_t offset) const {
  float x = 0;
  for (const ShapedGlyph& g : glyphs) {
    if (direction == gfx::TextDirection::Ltr ? g.cluster >= offset : g.cluster < offset) break;
    x += g.advance;
  }
  return x;
}

size_t ShapeResult::offsetForPosition(float x) const {
  float acc = 0;
  for (const ShapedGlyph& g : glyphs) {
    if (x < acc + g.advance / 2) return g.cluster;
    acc += g.advance;
  }
  return textEnd;
}

std::vector<size_t> ShapeResult::safeBreakOffsets() const {
  std::vector<size_t> out;
  for (const ShapedGlyph& g : glyphs)
    if (g.safeToBreakBefore) out.push_back(g.cluster);
  return out;
}

ShapeResult shape(const Font& font, StringView text, size_t start, size_t end, const ShapeOptions& options) {
  ShapeResult result;
  result.font = RefPtr<Font>(const_cast<Font*>(&font));
  result.textStart = start;
  result.textEnd = end;
  result.direction = options.direction;
  for (size_t i = start; i < end;) {
    size_t cluster = i;
    uint32_t cp = decodeUtf16(text, i);
    if (cp == '\t') cp = ' ';
    if (unicode::isDefaultIgnorable(cp) && cp != 0x00AD) continue;
    GlyphId g = font.data().glyphForCodePoint(cp);
    float adv = font.advance(g);
    if (font.syntheticBold()) adv += 1;
    ShapedGlyph shaped{g, adv, gfx::Point(), static_cast<uint32_t>(cluster), true};
    // Vertical metrics: vmtx advance (else ascent + descent) and the default
    // vertical origin (half the advance across, the ascent down).
    shaped.verticalAdvance = static_cast<float>(font.data().verticalAdvance(g)) * font.scale();
    shaped.verticalOrigin = gfx::Point(adv / 2, font.metrics().ascent);
    result.glyphs.push_back(shaped);
    result.width += adv;
  }
  if (options.direction == gfx::TextDirection::Rtl) std::reverse(result.glyphs.begin(), result.glyphs.end());
  return result;
}

}  // namespace web::fonts
