// CSS Text 3 §7.3: `text-justify` decides what opportunities exist: `auto` and `inter-word` take the word separators of
// CSS Text 3 §8.1 and, as Chrome's default does, both sides of CJK ideographs and symbols; `inter-character` every
// typographic character unit boundary; `none` nothing. The first and last positions of the line never expand.
#include "layout/inline/lines/justification.h"

#include <cmath>

#include "base/utf.h"
#include "layout/layout_object.h"
#include "layout/inline/lines/line_metrics.h"

namespace web::layout {

bool isCjkIdeographOrSymbol(uint32_t c) {
  if (c < 0x2C7) return false;
  // Blink's kIsCJKIdeographOrSymbolArray and ranges (character_property_data.h).
  static constexpr uint16_t kSingles[] = {
      0x2C7,  0x2CA,  0x2CB,  0x2D9,  0x2020, 0x2021, 0x2030, 0x203B, 0x203C, 0x2042, 0x2047, 0x2048, 0x2049, 0x2051,
      0x20DD, 0x20DE, 0x2100, 0x2103, 0x2105, 0x2109, 0x210A, 0x2113, 0x2116, 0x2121, 0x212A, 0x212B, 0x2153, 0x2154,
      0x2155, 0x215B, 0x215C, 0x215D, 0x215E, 0x2189, 0x2312, 0x2318, 0x2605, 0x2606, 0x2609, 0x260E, 0x260F, 0x2640,
      0x2642, 0x266D, 0x266F, 0x2728, 0x273D, 0x2756, 0x29BF, 0xFFE2, 0xFFE4};
  struct Range {
    uint32_t first, last;
  };
  static constexpr Range kRanges[] = {
      {0x2190, 0x2193},   {0x21C4, 0x21C6},   {0x21CD, 0x21D5},   {0x2200, 0x22FF},   {0x2460, 0x24FF},
      {0x2500, 0x259F},   {0x25A0, 0x25FF},   {0x2600, 0x26FF},   {0x2776, 0x2793},   {0x2B50, 0x2B59},
      {0x2E80, 0x2EF3},   {0x2F00, 0x2FD5},   {0x2FF0, 0x2FFB},   {0x3000, 0x3004},   {0x3006, 0x3006},
      {0x3008, 0x3020},   {0x3021, 0x3029},   {0x302A, 0x302D},   {0x302E, 0x303F},   {0x3041, 0x3096},
      {0x3099, 0x30FF},   {0x3105, 0x312F},   {0x3190, 0x31BF},   {0x31C0, 0x31E3},   {0x31F0, 0x31FF},
      {0x3200, 0x33FF},   {0x3400, 0x4DBF},   {0x4DC0, 0x4DFF},   {0x4E00, 0x9FFF},   {0xA000, 0xA4FF},
      {0xAC00, 0xD7AF},   {0xD7B0, 0xD7FF},   {0xF900, 0xFAFF},   {0xFE10, 0xFE1F},   {0xFE30, 0xFE6F},
      {0xFF00, 0xFFEF},   {0x1B000, 0x1B16F}, {0x1F100, 0x1F1FF}, {0x1F200, 0x1F6FF}, {0x1F900, 0x1F9FF},
      {0x20000, 0x2FA1F}, {0x30000, 0x3134F}};
  for (const Range& r : kRanges)
    if (c >= r.first && c <= r.last) return true;
  for (uint16_t s : kSingles)
    if (c == s) return true;
  return false;
}

namespace {

bool treatAsSpace(uint32_t c) { return c == ' ' || c == '\t' || c == '\n' || c == 0xA0; }

// Blink's ShapeResultSpacing with an expansion: the opportunities of the line's text, and what each one adds as glyphs
// ask in visual order. The count and the walk treat CJK alike, so the whole space gets used even in mixed direction
// lines.
class Expansion {
 public:
  Expansion(StringView text, float space, TextDirection direction, style::ETextJustify justify)
      : text_(text), expansion_(space), justify_(justify) {
    count_ = countOpportunities(direction);
    if (count_) perOpportunity_ = expansion_ / static_cast<float>(count_);
  }
  bool hasExpansion() const { return count_ != 0; }
  // Spacing after the character at `index`; `before` adds what goes in front of a CJK character after other text.
  float spacingAt(uint32_t index, float& before) {
    if (!count_ || index >= text_.size()) return 0;
    size_t at = index;
    const uint32_t c = decodeUtf16(text_, at);
    if (justify_ == style::ETextJustify::InterCharacter) return next();
    if (treatAsSpace(c)) return next();
    if (!isCjkIdeographOrSymbol(c)) {
      afterExpansion_ = false;
      return 0;
    }
    float spacing = 0;
    if (!afterExpansion_) {
      const float b = next();
      before += b;
      spacing += b;
      if (!count_) return spacing;
    }
    return spacing + next();
  }

 private:
  unsigned countOpportunities(TextDirection direction) {
    unsigned count = 0;
    bool after = true;  // no opportunity before the first character of the line
    const auto visit = [&](uint32_t c) {
      if (justify_ == style::ETextJustify::InterCharacter) {
        ++count;
        after = true;
        return;
      }
      if (treatAsSpace(c)) {
        ++count;
        after = true;
      } else if (isCjkIdeographOrSymbol(c)) {
        if (!after) ++count;
        ++count;
        after = true;
      } else {
        after = false;
      }
    };
    if (direction == TextDirection::Ltr) {
      for (size_t i = 0; i < text_.size();) visit(decodeUtf16(text_, i));
    } else {
      for (size_t i = text_.size(); i;) visit(decodeUtf16Backward(text_, i));
    }
    // Nor one after the last character (CSS Text 3 §7.3 "must not be expanded at the line edges").
    if (after && count) --count;
    return count;
  }
  float next() {
    afterExpansion_ = true;
    if (!count_) return 0;
    if (!--count_) {
      const float rest = expansion_;
      expansion_ = 0;
      return rest;
    }
    expansion_ -= perOpportunity_;
    return perOpportunity_;
  }
  StringView text_;
  float expansion_ = 0, perOpportunity_ = 0;
  unsigned count_ = 0;
  bool afterExpansion_ = true;
  style::ETextJustify justify_;
};

// The view with `expansion` applied, as a result of its own: the shared one stays as it is. Glyphs are in visual order,
// the spacing goes after each cluster.
ShapeResultView expandedView(const ShapeResultView& view, Expansion& expansion, uint32_t lineStart) {
  auto own = std::make_shared<fonts::ShapeResult>();
  const fonts::ShapeResult& source = *view.result;
  own->font = source.font;
  own->extraFonts = source.extraFonts;
  own->direction = source.direction;
  own->textStart = source.textStart;
  own->textEnd = source.textEnd;
  own->glyphs.assign(source.glyphs.begin() + view.startGlyph, source.glyphs.begin() + view.endGlyph);
  float width = 0;
  const size_t count = own->glyphs.size();
  for (size_t i = 0; i < count; ++i) {
    fonts::ShapedGlyph& g = own->glyphs[i];
    // Only at the end of a cluster, not between its glyphs.
    if (i + 1 >= count || own->glyphs[i + 1].cluster != g.cluster) {
      float before = 0;
      const float spacing = expansion.spacingAt(g.cluster - lineStart, before);
      g.advance += spacing;
      if (before != 0) g.offset.x += before;  // CJK after other text: its share of the space goes in front
    }
    width += g.advance;
  }
  own->width = width;
  ShapeResultView out;
  out.result = std::move(own);
  out.endGlyph = static_cast<uint32_t>(count);
  out.width = width;
  if (view.fontRuns && !view.fontRuns->empty()) {
    auto runs = std::make_shared<GlyphFontRuns>();
    view.forEachFontRun([&](const fonts::Font* font, uint32_t first, uint32_t) {
      runs->push_back({first - view.startGlyph, RefPtr<fonts::Font>(const_cast<fonts::Font*>(font))});
    });
    if (runs->size() > 1) out.fontRuns = std::move(runs);
  }
  return out;
}

}  // namespace

uint32_t endOffsetForJustify(StringView text, const LineInfo& line) {
  for (size_t i = line.results.size(); i; --i) {
    const InlineItemResult& r = line.results[i - 1];
    const InlineItem& item = *r.item;
    if (item.endCollapseType == InlineItem::OpaqueToCollapsing) continue;
    if (item.type == InlineItem::Type::Control || r.hasOnlyTrailingSpaces) continue;
    if (item.type != InlineItem::Type::Text) return r.endOffset;
    if (r.endOffset == r.startOffset) continue;
    uint32_t end = r.endOffset;
    if (line.hangWidth != LayoutUnit()) {
      while (end > r.startOffset && text[end - 1] == ' ') --end;
      if (end == r.startOffset) continue;
    }
    return end;
  }
  return line.startOffset;
}

bool applyJustification(LayoutUnit space, StringView text, LineInfo& line) {
  if (line.isEmptyLine || line.results.empty() || space <= LayoutUnit()) return false;
  const uint32_t end = endOffsetForJustify(text, line);
  if (end <= line.startOffset) return false;
  const uint32_t start = line.results.front().startOffset;
  if (start >= end || end > text.size()) return false;
  const style::ETextJustify justify = line.lineStyle ? line.lineStyle->textJustify() : style::ETextJustify::Auto;
  if (justify == style::ETextJustify::None) return false;
  const StringView lineText = text.substr(start, end - start);
  Expansion expansion(lineText, space.toFloat(), line.baseDirection, justify);
  if (!expansion.hasExpansion()) return false;
  for (InlineItemResult& r : line.results) {
    if (r.hasOnlyTrailingSpaces) break;
    if (r.item->type == InlineItem::Type::Text && !r.shape.isEmpty() && !r.isTextCombine) {
      r.shape = expandedView(r.shape, expansion, start);
      r.inlineSize = LayoutUnit::fromFloatCeil(r.shape.width).clampNegativeToZero();
    } else if (r.item->type == InlineItem::Type::AtomicInline) {
      float before = 0;
      if (r.startOffset >= start) r.inlineSize += LayoutUnit(expansion.spacingAt(r.startOffset - start, before));
    }
  }
  return true;
}

}  // namespace web::layout
