// CSS Inline 3 §5.2 "Initial Letter Size": the font is scaled for the cap height of the letter to reach from the cap
// height line of the first line to the baseline of line `size`. As measured in Chrome 156: the box takes the ink width
// of the glyphs, the glyphs' side bearing sticks out of it, its baseline is `size - 1` lines below the first line's and
// stays there while the lines go down for a raised letter (sink < size). An omitted sink is the size rounded up,
// `raise` is 1.
#include "layout/inline/lines/initial_letter.h"

#include <algorithm>
#include <cmath>

#include "layout/inline/items/text_shaping.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

// Blink's ComputeInitialLetterFont: scaled from the letter's own font, then down in half pixels while the rounding of
// the metrics leaves the cap height too tall.
std::shared_ptr<const style::ComputedStyle> scaledLetterStyle(const style::ComputedStyle& letter,
    float desiredCapHeight) {
  const fonts::Font* font = primaryFontOf(letter);
  if (!font || font->metrics().capHeight <= 0) return nullptr;
  constexpr float kMaxSize = 10000;  // `initial-letter: 1e9` is not a font size any font engine wants to see
  float size = std::min(desiredCapHeight * letter.computedFontSize() / font->metrics().capHeight, kMaxSize);
  const auto styleWith = [&](float s) {
    style::ComputedStyleBuilder builder(letter);
    fonts::FontDescription description = letter.fontDescription();
    description.computedSize = s;
    description.specifiedSize = s;
    builder.setFontDescription(description);
    return builder.build();
  };
  std::shared_ptr<const style::ComputedStyle> scaled = styleWith(size);
  for (int i = 0; i < 64 && size > 1; ++i) {
    const fonts::Font* actual = primaryFontOf(*scaled);
    if (!actual || actual->metrics().capHeight <= desiredCapHeight) break;
    size -= 0.5f;
    scaled = styleWith(size);
  }
  return scaled;
}

}  // namespace

std::optional<InitialLetter> findInitialLetter(const InlineItemsData& data, const style::ComputedStyle& paragraph,
                                               LayoutUnit percentBase) {
  using Type = InlineItem::Type;
  // It must come before anything that shows.
  const InlineItem* open = nullptr;
  size_t index = 0;
  for (; index < data.items.size(); ++index) {
    const InlineItem& item = data.items[index];
    if (item.type == Type::OpenTag) {
      if (item.object->pseudoKey().id == dom::PseudoId::FirstLetter && item.style->initialLetter().size > 0) {
        open = &item;
        break;
      }
      continue;
    }
    if (!item.isEmptyItem) return std::nullopt;
  }
  if (!open) return std::nullopt;
  const style::ComputedStyle& s = *open->style;
  const style::InitialLetter& value = s.initialLetter();
  const fonts::Font* paragraphFont = primaryFontOf(paragraph);
  const fonts::Font* ownFont = primaryFontOf(s);
  if (!paragraphFont || !ownFont) return std::nullopt;
  InitialLetter letter;
  letter.box = open->object;
  letter.size = value.size;
  letter.sink = value.sink > 0 ? static_cast<float>(value.sink)
                : value.mode == style::InitialLetter::Mode::Raise ? 1.f
                                                                  : std::ceil(value.size);
  letter.lineHeight = computedLineHeight(paragraph);
  const float desired = letter.lineHeight.toFloat() * (letter.size - 1) + paragraphFont->metrics().capHeight;
  if (!std::isfinite(desired) || desired <= 0) return std::nullopt;
  letter.scaledStyle = scaledLetterStyle(s, desired);
  if (!letter.scaledStyle) return std::nullopt;
  // The text of the box: one text item in practice (the letter and punctuation around it).
  uint32_t start = 0, end = 0;
  LayoutUnit measured;
  const StringView text = data.textContent.view();
  const auto& box = static_cast<const LayoutBoxModelObject&>(*open->object);
  const WritingDirectionMode ownWd = s.writingDirection();
  const BoxStrut borders = box.borderWidths().toLogical(ownWd), padding = box.paddingFor(percentBase).toLogical(ownWd);
  const BoxStrut margins = box.marginsFor(percentBase).toLogical(ownWd);
  const LayoutUnit startEdge = borders.inlineStart + padding.inlineStart + margins.inlineStart;
  const LayoutUnit endEdge = borders.inlineEnd + padding.inlineEnd + margins.inlineEnd;
  measured = startEdge + endEdge;
  bool found = false;
  for (size_t i = index + 1; i < data.items.size(); ++i) {
    const InlineItem& item = data.items[i];
    if (item.type == Type::CloseTag && item.object == open->object) break;
    if (item.type != Type::Text || !item.length()) continue;
    if (!found) {
      start = item.startOffset;
      letter.textItem = &item;
    }
    end = item.endOffset;
    found = true;
    if (item.shapeResult) measured += LayoutUnit::fromFloatCeil(item.shapeResult->width);
  }
  if (!found || end <= start) return std::nullopt;
  letter.measuredInlineSize = measured;
  const ShapedText shaped = shapeGeneratedText(*letter.scaledStyle, open->direction(), text.substr(start, end - start));
  if (!shaped.result || shaped.result->glyphs.empty()) return std::nullopt;
  letter.shape = viewOf(shaped, 0, static_cast<uint32_t>(shaped.result->glyphs.size()));
  // The ink of the glyphs along the line.
  float pen = 0, inkLeft = 0, inkRight = 0;
  bool hasInk = false;
  letter.shape.forEachFontRun([&](const fonts::Font* font, uint32_t first, uint32_t last) {
    for (uint32_t i = first; i < last; ++i) {
      const fonts::ShapedGlyph& g = letter.shape.result->glyphs[i];
      const gfx::Rect bounds = font->glyphBoundsPx(g.glyph);
      if (bounds.width > 0) {
        const float left = pen + g.offset.x + bounds.x, right = left + bounds.width;
        inkLeft = hasInk ? std::min(inkLeft, left) : left;
        inkRight = hasInk ? std::max(inkRight, right) : right;
        hasInk = true;
      }
      pen += g.advance;
    }
  });
  if (!hasInk) inkRight = pen;
  letter.inkInlineSize = LayoutUnit::fromFloatCeil(inkRight - inkLeft);
  letter.inkShift = LayoutUnit::fromFloatRound(-inkLeft);
  const bool rtl = ownWd.direction == TextDirection::Rtl;
  letter.marginLineLeft = rtl ? margins.inlineEnd : margins.inlineStart;
  letter.borderPaddingLineLeft = rtl ? borders.inlineEnd + padding.inlineEnd : borders.inlineStart
      + padding.inlineStart;
  letter.borderPaddingLineRight = rtl ? borders.inlineStart + padding.inlineStart : borders.inlineEnd
      + padding.inlineEnd;
  letter.marginLineOver = margins.blockStart;
  letter.marginLineUnder = margins.blockEnd;
  letter.borderPaddingLineOver = borders.blockStart + padding.blockStart;
  letter.borderPaddingLineUnder = borders.blockEnd + padding.blockEnd;
  letter.boxInlineSize = letter.inkInlineSize + startEdge + endEdge;
  letter.borders = box.borderWidths();
  letter.padding = box.paddingFor(percentBase);
  if (const fonts::Font* scaled = primaryFontOf(*letter.scaledStyle)) {
    letter.scaledMetrics = fontHeightOf(*scaled, FontBaseline::Alphabetic);
    letter.capHeight = LayoutUnit(scaled->metrics().capHeight);
  }
  letter.ownFontHeight = fontHeightOf(*ownFont, FontBaseline::Alphabetic).lineHeight();
  return letter;
}

}  // namespace web::layout
