// A glyph sub-range of a shared fonts::ShapeResult (docs/design/layout.md §6.2): what one text fragment paints, plus
// the caret data line breaking needs to measure and cut a shaped text item in O(1) per query.
// Created by w0-layout; owned afterwards by layout-inline-breaking.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include "fonts/shaper.h"

namespace web::layout {

// Font fallback does not split an inline item (layout.md §10), so one ShapeResult can hold glyphs of several fonts:
// glyphs [startGlyph, next run's startGlyph) of a result use `font`. fonts::ShapedGlyph has no font field.
struct GlyphFontRun {
  uint32_t startGlyph = 0;
  RefPtr<fonts::Font> font;
};
using GlyphFontRuns = std::vector<GlyphFontRun>;

struct ShapeResultView {
  std::shared_ptr<const fonts::ShapeResult> result;
  uint32_t startGlyph = 0, endGlyph = 0;  // [startGlyph, endGlyph) in result->glyphs (visual order)
  float width = 0;                        // sum of the range's advances, px
  float startOffsetX = 0;                 // x of startGlyph from the start of `result`, px
  // Which glyphs use which font. Null when every glyph of `result` uses result->font.
  std::shared_ptr<const GlyphFontRuns> fontRuns;

  bool isEmpty() const { return !result || startGlyph >= endGlyph; }
  // The font of result->glyphs[glyphIndex].
  const fonts::Font* fontForGlyph(uint32_t glyphIndex) const;
  // Runs of the view: fn(font, firstGlyph, lastGlyphExclusive), in visual order. Paint draws one glyph run per call.
  template <typename Fn>
  void forEachFontRun(Fn&& fn) const {
    if (isEmpty()) return;
    if (!fontRuns || fontRuns->empty()) {
      fn(result->font.get(), startGlyph, endGlyph);
      return;
    }
    // From the run that holds the first glyph: a long text can have as many runs as lines.
    const auto byStart = [](uint32_t v, const GlyphFontRun& r) { return v < r.startGlyph; };
    size_t i = static_cast<size_t>(std::upper_bound(fontRuns->begin(), fontRuns->end(), startGlyph, byStart) -
                                   fontRuns->begin());
    i = i ? i - 1 : 0;
    for (; i < fontRuns->size(); ++i) {
      const uint32_t from = (*fontRuns)[i].startGlyph;
      if (from >= endGlyph) break;
      const uint32_t to = i + 1 < fontRuns->size() ? (*fontRuns)[i + 1].startGlyph : endGlyph;
      if (to <= startGlyph) continue;
      fn((*fontRuns)[i].font.get(), from > startGlyph ? from : startGlyph, to < endGlyph ? to : endGlyph);
    }
  }
  // Every distinct font of the range, the first one first (Blink ShapeResultView::FallbackFonts): a line's
  // `line-height: normal` counts only the fonts of what is on that line (CSS Inline 3 §2, layout.md §10).
  std::vector<RefPtr<fonts::Font>> usedFonts() const;
};

// Caret data of one shaped text range (Blink's ShapeResult::CharacterPositionData), by UTF-16 code unit of [start,
// end].
class TextPositions {
 public:
  uint32_t start() const { return start_; }
  uint32_t end() const { return end_; }
  // Inline distance from the logical start of the range to the caret before `offset`, px. Logical in both
  // directions; a ligature's advance is split evenly over its grapheme clusters as shaper.h specifies.
  float position(uint32_t offset) const { return positions_[index(offset)]; }
  float width() const { return positions_.empty() ? 0 : positions_.back(); }
  // A line break before `offset` needs no reshaping (HarfBuzz's safe-to-break, per cluster; the ends always are).
  bool isSafeToBreak(uint32_t offset) const { return flags_[index(offset)] & kSafe; }
  // Largest safe offset <= `offset`, smallest safe offset >= `offset`.
  uint32_t previousSafe(uint32_t offset) const;
  uint32_t nextSafe(uint32_t offset) const;
  // Largest offset >= `from` whose position does not pass position(from) + `distance` (Blink's
  // CachedOffsetForPosition measured from a line start). Mid-grapheme offsets are not returned.
  uint32_t offsetForDistance(uint32_t from, float distance) const;

  // `glyphs` in visual order with absolute clusters.
  static std::shared_ptr<const TextPositions> create(const fonts::ShapeResult&, uint32_t start, uint32_t end);

 private:
  static constexpr uint8_t kSafe = 1, kCaret = 2;
  size_t index(uint32_t offset) const {
    return offset <= start_ ? 0 : offset >= end_ ? positions_.size() - 1 : offset - start_;
  }
  uint32_t start_ = 0, end_ = 0;
  bool monotonic_ = true;  // negative letter-spacing can make positions go back
  std::vector<float> positions_;
  std::vector<uint8_t> flags_;
};

}  // namespace web::layout
