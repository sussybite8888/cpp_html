// CSS Overflow 3 §3 text-overflow: "the first character or atomic inline-level element on a line must be clipped rather
// than ellipsed", everything else that does not fit leaves room for the ellipsis. Follows Blink's LineTruncator,
// including the choice to keep the full text (hidden) next to the visible rest: scrollWidth, getClientRects and the
// layout JSON see the whole text as if nothing was cut.
#include "layout/inline/lines/line_truncator.h"

#include "layout/inline/items/text_shaping.h"

namespace web::layout {

namespace {

constexpr char16_t kEllipsis[] = u"…";
constexpr char16_t kThreeDots[] = u"...";

// How many glyphs from the line-start side of `view` fit in `space`: whole clusters only, so a ligature is never cut.
uint32_t glyphsThatFit(const ShapeResultView& view, float space, TextDirection lineDirection) {
  const std::vector<fonts::ShapedGlyph>& glyphs = view.result->glyphs;
  const bool fromLeft = lineDirection == TextDirection::Ltr;
  const uint32_t count = view.endGlyph - view.startGlyph;
  float width = 0;
  uint32_t fit = 0, i = 0;
  while (i < count) {
    const uint32_t first = fromLeft ? view.startGlyph + i : view.endGlyph - 1 - i;
    const uint32_t cluster = glyphs[first].cluster;
    uint32_t n = 0;
    float clusterWidth = 0;
    while (i + n < count) {
      const uint32_t g = fromLeft ? view.startGlyph + i + n : view.endGlyph - 1 - (i + n);
      if (glyphs[g].cluster != cluster) break;
      clusterWidth += glyphs[g].advance;
      ++n;
    }
    if (width + clusterWidth > space) break;
    width += clusterWidth;
    i += n;
    fit = i;
  }
  return fit;
}

// How many glyphs make the first cluster from the line-start side.
uint32_t firstClusterGlyphs(const ShapeResultView& view, TextDirection lineDirection) {
  const std::vector<fonts::ShapedGlyph>& glyphs = view.result->glyphs;
  const bool fromLeft = lineDirection == TextDirection::Ltr;
  const uint32_t count = view.endGlyph - view.startGlyph;
  const uint32_t cluster = glyphs[fromLeft ? view.startGlyph : view.endGlyph - 1].cluster;
  uint32_t n = 1;
  while (n < count && glyphs[fromLeft ? view.startGlyph + n : view.endGlyph - 1 - n].cluster == cluster) ++n;
  return n;
}

}  // namespace

LineTruncator::LineTruncator(const LineInfo& line)
    : lineStyle_(line.lineStyle),
      availableWidth_(line.availableWidth - line.textIndent),
      lineDirection_(line.baseDirection) {}

// The ellipsis is styled according to the line (CSS Overflow 3 §3): U+2026 when the primary font has it, else three
// dots.
void LineTruncator::setupEllipsis() {
  const fonts::Font* primary = primaryFontOf(*lineStyle_);
  const bool hasGlyph = primary && primary->data().hasGlyphFor(0x2026);
  const ShapedText shaped = shapeGeneratedText(*lineStyle_, lineDirection_, StringView(hasGlyph ? kEllipsis
      : kThreeDots));
  ellipsisShape_ = viewOf(shaped, 0, static_cast<uint32_t>(shaped.result->glyphs.size()));
  ellipsisWidth_ = LayoutUnit::fromFloatCeil(ellipsisShape_.width);
  if (primary) ellipsisMetrics_ = fontHeightOf(*primary, fontBaselineOf(*lineStyle_));
}

LayoutUnit LineTruncator::truncateLine(LayoutUnit lineWidth, LogicalLineItems& line, InlineLayoutStateStack& states) {
  setupEllipsis();
  // From the logical last child to the logical first, to determine where the ellipsis goes.
  std::optional<LogicalLineItem> truncated;
  std::optional<size_t> ellipsized;
  if (lineDirection_ == TextDirection::Ltr) {
    const LogicalLineItem* first = line.firstInFlowChild();
    for (size_t i = line.size(); i; --i) {
      if (ellipsizeChild(lineWidth, &line[i - 1] == first, line[i - 1], line, truncated)) {
        ellipsized = i - 1;
        break;
      }
    }
  } else {
    const LogicalLineItem* first = line.lastInFlowChild();
    for (size_t i = 0; i < line.size(); ++i) {
      if (ellipsizeChild(lineWidth, &line[i] == first, line[i], line, truncated)) {
        ellipsized = i;
        break;
      }
    }
  }
  if (!ellipsized) return lineWidth;
  size_t index = *ellipsized;
  if (truncated) {
    // The whole text stays, hidden, for layout queries; the visible part comes right after it.
    line.insert(index + 1, std::move(*truncated));
    states.childInserted(index + 1);
    LogicalLineItem& original = line[index];
    LogicalLineItem& copy = line[index + 1];
    const LayoutUnit originalSize = original.inlineSize;
    hideChild(original, line);
    if (lineDirection_ == TextDirection::Rtl) copy.rect.offset.inlineOffset += originalSize - copy.inlineSize;
    ++index;
  }
  const LayoutUnit ellipsisOffset = placeEllipsisNextTo(line, index);
  return gfx::layoutMax(ellipsisOffset + ellipsisWidth_, lineWidth);
}

LayoutUnit LineTruncator::placeEllipsisNextTo(LogicalLineItems& line, size_t index) {
  const LogicalLineItem& child = line[index];
  const LayoutUnit offset = lineDirection_ == TextDirection::Ltr ? child.rect.offset.inlineOffset + child.inlineSize
                                                                 : child.rect.offset.inlineOffset - ellipsisWidth_;
  LogicalLineItem e;
  e.kind = LogicalLineItem::Kind::Text;
  e.isEllipsis = true;
  e.isTruncatedCopy = true;
  e.item = child.item;
  e.result = child.result;
  e.shape = ellipsisShape_;
  e.startOffset = e.endOffset = child.endOffset;
  e.rect.offset = {offset, -ellipsisMetrics_.ascent};
  e.rect.size = {ellipsisWidth_, ellipsisMetrics_.lineHeight()};
  e.inlineSize = ellipsisWidth_;
  e.bidiLevel = 0;
  // After the children of every box: the ellipsis belongs to none of them.
  line.add(std::move(e));
  return offset;
}

bool LineTruncator::ellipsizeChild(LayoutUnit lineWidth, bool isFirstChild, LogicalLineItem& child,
    LogicalLineItems& line,
                                   std::optional<LogicalLineItem>& truncated) {
  if (!child.hasInFlowFragment() || child.isInlineBox() || child.hiddenForPaint) return false;
  // Can't place an ellipsis next to a child completely outside the box. It is hidden all the same: with padding it
  // could still show.
  const LayoutUnit childOffset = lineDirection_ == TextDirection::Ltr
                                     ? child.rect.offset.inlineOffset
                                     : lineWidth - (child.rect.offset.inlineOffset + child.inlineSize);
  LayoutUnit space = availableWidth_ - childOffset;
  if (space <= LayoutUnit()) {
    hideChild(child, line);
    return false;
  }
  // If it fits next to the ellipsis, the line is cut right after it.
  space -= ellipsisWidth_;
  if (space >= child.inlineSize) return true;
  if (truncateChild(space, isFirstChild, child, truncated)) return true;
  if (!isFirstChild) hideChild(child, line);
  return false;
}

bool LineTruncator::truncateChild(LayoutUnit space, bool isFirstChild, const LogicalLineItem& child,
                                  std::optional<LogicalLineItem>& truncated) {
  if (space <= LayoutUnit() && !isFirstChild) return false;
  // Only text can be cut. The first atomic inline stays and is clipped.
  if (child.kind != LogicalLineItem::Kind::Text || child.shape.isEmpty()) return isFirstChild;
  uint32_t keep = glyphsThatFit(child.shape, gfx::layoutMax(space, LayoutUnit()).toFloat(), lineDirection_);
  if (!keep) {
    if (!isFirstChild) return false;
    keep = firstClusterGlyphs(child.shape, lineDirection_);  // the first character is clipped rather than ellipsed
  }
  truncated = truncatedCopy(child, keep);
  return true;
}

LogicalLineItem LineTruncator::truncatedCopy(const LogicalLineItem& child, uint32_t keep) const {
  LogicalLineItem copy = child;
  copy.isTruncatedCopy = true;
  copy.isHyphenated = false;
  const ShapeResultView& view = child.shape;
  const std::vector<fonts::ShapedGlyph>& glyphs = view.result->glyphs;
  const bool fromLeft = lineDirection_ == TextDirection::Ltr;
  copy.shape.startGlyph = fromLeft ? view.startGlyph : view.endGlyph - keep;
  copy.shape.endGlyph = fromLeft ? view.startGlyph + keep : view.endGlyph;
  float width = 0, before = 0;
  for (uint32_t i = view.startGlyph; i < copy.shape.startGlyph; ++i) before += glyphs[i].advance;
  for (uint32_t i = copy.shape.startGlyph; i < copy.shape.endGlyph; ++i) width += glyphs[i].advance;
  copy.shape.width = width;
  copy.shape.startOffsetX = view.startOffsetX + before;
  // The text range kept: clusters are monotonic per direction (fonts/shaper.h).
  const uint32_t a = view.startGlyph, b = view.endGlyph, ka = copy.shape.startGlyph, kb = copy.shape.endGlyph;
  if (view.result->direction == TextDirection::Ltr) {
    if (ka != a) copy.startOffset = glyphs[ka].cluster;
    if (kb != b) copy.endOffset = glyphs[kb].cluster;
  } else {
    if (kb != b) copy.startOffset = glyphs[kb - 1].cluster;
    if (ka != a) copy.endOffset = glyphs[ka - 1].cluster;
  }
  copy.inlineSize = LayoutUnit::fromFloatCeil(width).clampNegativeToZero();
  copy.rect.size.inlineSize = copy.inlineSize;
  return copy;
}

void LineTruncator::hideChild(LogicalLineItem& child, LogicalLineItems& line) {
  if (child.kind == LogicalLineItem::Kind::Text) {
    child.hiddenForPaint = true;
    return;
  }
  if (child.kind == LogicalLineItem::Kind::Spacer) {
    // A hyphen that does not show any more.
    for (LogicalLineItem& other : line)
      if (other.result == child.result && other.kind == LogicalLineItem::Kind::Text) other.isHyphenated = false;
    child.hiddenForPaint = true;
    return;
  }
  // An atomic inline goes, unless out-of-flow descendants still need it to reach their containing block.
  if (child.kind == LogicalLineItem::Kind::Box && child.layoutResult &&
      child.layoutResult->outOfFlowDescendants().empty()) {
    child.hiddenForPaint = true;
  }
}

}  // namespace web::layout
