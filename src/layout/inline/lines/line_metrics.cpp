// Font and line metrics of inline layout. The rounding follows Blink's FontMetrics and ComputedStyle line-height
// helpers, because line positions depend on it: Chrome rounds ascents and descents to whole pixels.
#include "layout/inline/lines/line_metrics.h"

#include <cmath>

#include "css/values/calc.h"
#include "css/values/css_value.h"
#include "layout/length_utils.h"

namespace web::layout {

const fonts::Font* primaryFontOf(const style::ComputedStyle& s) {
  fonts::FontList& list = s.fontList();
  return list.fonts().empty() ? nullptr : &list.primaryFont();
}

FontBaseline fontBaselineOf(const style::ComputedStyle& s) {
  if (s.isHorizontalWritingMode()) return FontBaseline::Alphabetic;
  const WritingMode mode = s.writingMode();
  if (mode == WritingMode::SidewaysRl || mode == WritingMode::SidewaysLr) return FontBaseline::Alphabetic;
  return s.textOrientation() == style::ETextOrientation::Sideways ? FontBaseline::Alphabetic : FontBaseline::Central;
}

namespace {

struct VerticalMetrics {
  float ascent, descent, lineSpacing;
};

// As Blink's FontMetrics on macOS, from Font::metrics(), except for Apple Color Emoji: CoreText draws that font larger
// at small sizes and reports its metrics for the size it draws (shaper.cpp's applyCoreTextAdvances has the same for
// advances), in a sweep of Chrome 156 from 8 to 160 px. A change request of this package asks to move it into
// Font::metrics().
VerticalMetrics verticalMetricsOf(const fonts::Font& font) {
  const fonts::ScaledMetrics& m = font.metrics();
  const String& name = font.data().styleInfo().postScriptName;
  if (name != String("AppleColorEmoji") && name != String(".AppleColorEmojiUI")) return {m.ascent, m.descent,
      m.lineSpacing};
  const float size = font.size();
  const float em = size <= 16 ? size * 1.25f : size < 24 ? (size + 24) / 2 : size;
  const float ascent = std::floor(em + 0.5f), descent = std::floor(em * 0.3125f + 0.5f);
  return {ascent, descent, ascent + descent};
}

}  // namespace

FontHeight fontHeightOf(const fonts::Font& font, FontBaseline baseline) {
  const VerticalMetrics m = verticalMetricsOf(font);
  const int ascent = static_cast<int>(std::lround(m.ascent)), descent = static_cast<int>(std::lround(m.descent));
  if (baseline == FontBaseline::Alphabetic) return {LayoutUnit(ascent), LayoutUnit(descent)};
  const int height = ascent + descent;
  return {LayoutUnit(height - height / 2), LayoutUnit(height / 2)};
}

LayoutUnit fixedAscentOf(const fonts::Font& font, FontBaseline baseline) {
  const VerticalMetrics m = verticalMetricsOf(font);
  if (baseline == FontBaseline::Alphabetic) return LayoutUnit::fromFloatRound(m.ascent);
  return LayoutUnit::fromFloatRound((m.ascent + m.descent) / 2);
}

LayoutUnit fixedDescentOf(const fonts::Font& font, FontBaseline baseline) {
  const VerticalMetrics m = verticalMetricsOf(font);
  if (baseline == FontBaseline::Alphabetic) return LayoutUnit::fromFloatRound(m.descent);
  return LayoutUnit::fromFloatRound((m.ascent + m.descent) / 2);
}

LayoutUnit fixedLineSpacingOf(const fonts::Font& font) { return LayoutUnit::fromFloatRound(verticalMetricsOf(
    font).lineSpacing); }

FontHeight leadingSpaceFor(LayoutUnit lineHeight, const FontHeight& current) {
  const LayoutUnit total = lineHeight - current.lineHeight();
  const LayoutUnit over((total / 2).floor());
  return {over, total - over};
}

// CSS 2.1 §10.8.1: the used line-height of a style (normal = the primary font's line spacing). A fixed value floors to
// the layout unit, percentages (and numbers, which compute to percentages) resolve against the font size.
LayoutUnit computedLineHeight(const style::ComputedStyle& s) {
  const style::Length& lh = s.lineHeight();
  if (lh.isFixed()) return LayoutUnit::fromFloatFloor(lh.value());
  if (lh.isPercent()) return LayoutUnit(fontSizeAsFixed(s).toFloat() * lh.value() / 100.0f);
  if (lh.isCalculated()) return LayoutUnit(lh.resolveFloat(fontSizeAsFixed(s).toFloat()));
  if (const fonts::Font* font = primaryFontOf(s)) return fixedLineSpacingOf(*font);
  return LayoutUnit::fromFloatRound(s.computedFontSize() * 1.2f);
}

// CSS 2.1 §10.8.1: the block extent of an inline box of this style around its baseline.
FontHeight inlineBoxHeight(const style::ComputedStyle& s) {
  FontHeight f;
  if (const fonts::Font* font = primaryFontOf(s)) f = fontHeightOf(*font, fontBaselineOf(s));
  addLeading(f, leadingSpaceFor(computedLineHeight(s), f));
  return f;
}

VerticalAlign verticalAlignOf(const style::ComputedStyle& s) {
  using A = style::EAlignmentBaseline;
  switch (s.alignmentBaseline()) {
    case A::TextTop: case A::TextBeforeEdge: return VerticalAlign::TextTop;
    case A::TextBottom: case A::TextAfterEdge: return VerticalAlign::TextBottom;
    case A::Middle: return VerticalAlign::Middle;
    case A::WebkitBaselineMiddle: return VerticalAlign::BaselineMiddle;
    default: break;
  }
  const css::CSSValue* shift = s.baselineShift().get();
  if (!shift) return VerticalAlign::Baseline;
  if (shift->kind() == css::CSSValue::Kind::Keyword) {
    switch (shift->to<css::CSSKeywordValue>().keyword()) {
      case css::Keyword::Sub: return VerticalAlign::Sub;
      case css::Keyword::Super: return VerticalAlign::Super;
      case css::Keyword::Top: return VerticalAlign::Top;
      case css::Keyword::Bottom: return VerticalAlign::Bottom;
      default: return VerticalAlign::Baseline;
    }
  }
  if (shift->is<css::CSSNumericValue>()) {
    const auto& n = shift->to<css::CSSNumericValue>();
    if (n.value() == 0 && css::categoryOf(n.unit()) != css::UnitCategory::Percent) return VerticalAlign::Baseline;
  }
  return VerticalAlign::Length;
}

LayoutUnit verticalAlignLength(const style::ComputedStyle& s, LayoutUnit percentBase) {
  const css::CSSValue* shift = s.baselineShift().get();
  if (!shift) return LayoutUnit();
  if (shift->is<css::CSSNumericValue>()) {
    const auto& n = shift->to<css::CSSNumericValue>();
    if (css::categoryOf(n.unit()) == css::UnitCategory::Percent) {
      return LayoutUnit(percentBase.toFloat() * static_cast<float>(n.value()) / 100.0f);
    }
    if (n.unit() == css::Unit::Em) return LayoutUnit(static_cast<float>(n.value()) * s.computedFontSize());
    return LayoutUnit(static_cast<float>(css::isAbsolute(n.unit()) ? css::toCanonical(n.value(), n.unit()) : n.value(
        )));
  }
  if (shift->is<css::CSSCalcValue>()) {
    const auto& calc = shift->to<css::CSSCalcValue>();
    return LayoutUnit(style::CalculationValue::create(RefPtr<const css::CalcNode>(&calc.root()), calc.range())
                          ->evaluate(percentBase.toFloat()));
  }
  return LayoutUnit();
}

bool verticalAlignHasPercent(const style::ComputedStyle& s) {
  const css::CSSValue* shift = s.baselineShift().get();
  if (!shift) return false;
  if (shift->is<css::CSSNumericValue>()) {
    return css::categoryOf(shift->to<css::CSSNumericValue>().unit()) == css::UnitCategory::Percent;
  }
  return shift->is<css::CSSCalcValue>();
}

PhysicalBoxStrut lineToPhysical(WritingMode mode, LayoutUnit lineLeft, LayoutUnit lineRight, LayoutUnit lineOver,
                                LayoutUnit lineUnder) {
  PhysicalBoxStrut p;
  switch (mode) {
    case WritingMode::HorizontalTb:
      p.top = lineOver, p.bottom = lineUnder, p.left = lineLeft, p.right = lineRight;
      break;
    case WritingMode::VerticalRl: case WritingMode::VerticalLr: case WritingMode::SidewaysRl:
      p.right = lineOver, p.left = lineUnder, p.top = lineLeft, p.bottom = lineRight;
      break;
    case WritingMode::SidewaysLr:
      p.left = lineOver, p.right = lineUnder, p.bottom = lineLeft, p.top = lineRight;
      break;
  }
  return p;
}

}  // namespace web::layout
