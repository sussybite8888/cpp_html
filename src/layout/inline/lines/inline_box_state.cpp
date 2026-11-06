// CSS 2.1 §10.8 "Line height calculations", CSS Inline 3 §3: Blink's InlineBoxState and InlineLayoutStateStack, whose
// order of operations decides where boxes end up (the metrics of a box are complete when it closes, `top` and `bottom`
// wait for the whole line, `text-top` and `text-bottom` for the parent's strut).
#include "layout/inline/lines/inline_box_state.h"

#include <algorithm>

#include "layout/length_utils.h"

namespace web::layout {

// --- InlineBoxState --------------------------------------------------------------------------------------------------

void InlineBoxState::computeTextMetrics(const style::ComputedStyle& s, FontBaseline baseline) {
  if (const fonts::Font* primary = primaryFontOf(s)) {
    textMetrics = fontHeightOf(*primary, baseline);
    textTop = -textMetrics.ascent;
    textHeight = textMetrics.lineHeight();
  } else {
    textMetrics = FontHeight();
    textTop = LayoutUnit();
    textHeight = LayoutUnit();
  }
  addLeading(textMetrics, leadingSpaceFor(computedLineHeight(s), textMetrics));
  metrics.unite(textMetrics);
  includeUsedFonts = s.lineHeight().isNormal();
}

void InlineBoxState::accumulateUsedFonts(const ShapeResultView& shape, FontBaseline baseline) {
  if (shape.isEmpty()) return;
  for (const RefPtr<fonts::Font>& used : shape.usedFonts()) {
    if (!used || used.get() == font) continue;
    FontHeight h = fontHeightOf(*used, baseline);
    addLeading(h, leadingSpaceFor(fixedLineSpacingOf(*used), h));
    metrics.unite(h);
  }
}

LayoutUnit InlineBoxState::currentTextTop(FontBaseline baseline) const {
  if (textTop) return *textTop;
  return font ? -fixedAscentOf(*font, baseline) : LayoutUnit();
}

// --- Lines -----------------------------------------------------------------------------------------------------------

InlineBoxState* InlineLayoutStateStack::onBeginPlaceItems(const style::ComputedStyle& lineStyle, FontBaseline baseline,
                                                          bool lineHeightQuirk, LogicalLineItems& line) {
  const WritingMode mode = lineStyle.writingMode();
  if (stack_.empty()) {
    stack_.resize(1);
  } else {
    // For the following lines, clear what is not shared across lines.
    for (InlineBoxState& box : stack_) {
      box.fragmentStart = line.size();
      box.startedOnThisLine = false;
      if (box.hasStartEdge) {
        // Boxes are wrapped before they were closed, so they have no start edges, unless they clone them.
        box.hasStartEdge =
            box.needsBoxFragment && box.style->boxDecorationBreak() == style::EBoxDecorationBreak::Clone;
      }
      box.hasEndEdge = false;
      if (box.needsBoxFragment) addBoxFragmentPlaceholder(box, line, baseline, mode);
      if (!lineHeightQuirk) box.metrics = box.textMetrics;
      else box.resetTextMetrics();
      box.pendingDescendants.clear();
    }
  }
  boxData_.clear();
  // The root inline box: its strut is the initial metrics of the line (CSS 2.1 §10.8.1). In quirks mode it counts only
  // once there is text (HTML's "line height calculation quirk").
  InlineBoxState& root = stack_.front();
  if (root.style != &lineStyle) {
    root.style = &lineStyle;
    root.font = primaryFontOf(lineStyle);
    if (!lineHeightQuirk) root.computeTextMetrics(lineStyle, baseline);
  }
  return &stack_.back();
}

InlineBoxState* InlineLayoutStateStack::onOpenTag(const InlineItem& item, const InlineItemResult& result,
                                                  bool needsBoxFragment, FontBaseline baseline, WritingMode mode,
                                                  LogicalLineItems& line) {
  stack_.resize(stack_.size() + 1);
  InlineBoxState& box = stack_.back();
  box.fragmentStart = line.size();
  box.style = item.style ? item.style : &item.object->style();
  box.font = primaryFontOf(*box.style);
  box.item = &item;
  box.needsBoxFragment = needsBoxFragment;
  box.startedOnThisLine = true;
  box.hasStartEdge = result.hasEdge;
  box.marginInlineStart = result.marginInlineStart;
  box.marginInlineEnd = result.marginInlineEnd;
  box.borders = result.borders;
  box.padding = result.padding;
  if (box.needsBoxFragment) addBoxFragmentPlaceholder(box, line, baseline, mode);
  return &box;
}

InlineBoxState* InlineLayoutStateStack::onCloseTag(LogicalLineItems& line, InlineBoxState* box, FontBaseline baseline,
                                                   WritingMode mode) {
  box->hasEndEdge = true;
  box->closedOnThisLine = true;
  endBoxState(*box, line, baseline, mode);
  stack_.pop_back();
  return &stack_.back();
}

void InlineLayoutStateStack::onEndPlaceItems(LogicalLineItems& line, FontBaseline baseline, WritingMode mode) {
  for (size_t i = stack_.size(); i; --i) {
    InlineBoxState& box = stack_[i - 1];
    if (!box.hasEndEdge && box.needsBoxFragment && box.style->boxDecorationBreak() == style::EBoxDecorationBreak::Clone)
      box.hasEndEdge = true;
    endBoxState(box, line, baseline, mode);
  }
  // Up to here the offsets of inline boxes were in their placeholders, so that vertical-align could move them with
  // their children. The final ones go to the box data.
  for (BoxData& data : boxData_) data.rect.offset.blockOffset = line[data.fragmentStart].rect.offset.blockOffset;
}

void InlineLayoutStateStack::endBoxState(InlineBoxState& box, LogicalLineItems& line, FontBaseline baseline,
                                         WritingMode mode) {
  if (box.needsBoxFragment) addBoxData(box, line, mode);
  const PositionPending pending = applyBaselineShift(box, line, baseline);
  if (&box == stack_.data()) return;
  // The metrics of the box join its parent's, except for those aligned to something not known yet.
  if (pending == PositionPending::No) (&box)[-1].metrics.unite(box.metrics);
}

// The box fragment comes around a flat list of children, which suits vertical-align better than a tree; this marks
// where it goes. Block offset and size are those of the font without line-height, extended by borders and padding (CSS
// Inline 3 §3.1 "inline box" content area).
void InlineLayoutStateStack::addBoxFragmentPlaceholder(InlineBoxState& box, LogicalLineItems& line,
    FontBaseline baseline,
                                                       WritingMode mode) {
  box.fragmentStart = line.size();
  FontHeight font;
  if (box.font) font = fontHeightOf(*box.font, baseline);
  const bool flipped = isFlippedLines(mode);
  const LayoutUnit over = flipped ? box.borders.blockEnd + box.padding.blockEnd : box.borders.blockStart
      + box.padding.blockStart;
  LogicalLineItem placeholder;
  placeholder.rect.offset.blockOffset = -font.ascent - over;
  placeholder.rect.size.blockSize = font.lineHeight() + box.borders.blockSum() + box.padding.blockSum();
  line.add(std::move(placeholder));
}

void InlineLayoutStateStack::addBoxData(InlineBoxState& box, LogicalLineItems& line, WritingMode mode) {
  const size_t end = line.size();
  LogicalLineItem& placeholder = line[box.fragmentStart];
  const bool rtl = box.style->direction() == TextDirection::Rtl;
  const bool flipped = isFlippedLines(mode);
  BoxData data;
  data.fragmentStart = box.fragmentStart;
  data.fragmentEnd = end;
  data.item = box.item;
  data.rect.size.blockSize = placeholder.rect.size.blockSize;
  LayoutUnit startMargin, startBorder, startPadding, endMargin, endBorder, endPadding;
  if (box.hasStartEdge) {
    startMargin = box.marginInlineStart;
    startBorder = box.borders.inlineStart;
    startPadding = box.padding.inlineStart;
  }
  if (box.hasEndEdge) {
    endMargin = box.marginInlineEnd;
    endBorder = box.borders.inlineEnd;
    endPadding = box.padding.inlineEnd;
  }
  data.hasLineLeftEdge = rtl ? box.hasEndEdge : box.hasStartEdge;
  data.hasLineRightEdge = rtl ? box.hasStartEdge : box.hasEndEdge;
  data.marginLineLeft = rtl ? endMargin : startMargin;
  data.marginLineRight = rtl ? startMargin : endMargin;
  data.marginBorderPaddingLineLeft = rtl ? endMargin + endBorder + endPadding : startMargin + startBorder
      + startPadding;
  data.marginBorderPaddingLineRight = rtl ? startMargin + startBorder + startPadding : endMargin + endBorder
      + endPadding;
  InlineBoxInfo& info = data.info;
  info.item = box.item;
  info.borderLineLeft = rtl ? endBorder : startBorder;
  info.borderLineRight = rtl ? startBorder : endBorder;
  info.paddingLineLeft = rtl ? endPadding : startPadding;
  info.paddingLineRight = rtl ? startPadding : endPadding;
  info.borderLineOver = flipped ? box.borders.blockEnd : box.borders.blockStart;
  info.borderLineUnder = flipped ? box.borders.blockStart : box.borders.blockEnd;
  info.paddingLineOver = flipped ? box.padding.blockEnd : box.padding.blockStart;
  info.paddingLineUnder = flipped ? box.padding.blockStart : box.padding.blockEnd;
  info.isFirstForNode = box.startedOnThisLine;
  info.isLastForNode = box.closedOnThisLine;
  if (end > box.fragmentStart + 1) {
    boxData_.push_back(std::move(data));
    return;
  }
  // An empty inline box: placeholders cannot be reordered when empty, and there is nothing to wait for.
  placeholder.rect.offset.inlineOffset += data.marginLineLeft;
  const LayoutUnit advance = data.marginBorderPaddingLineLeft + data.marginBorderPaddingLineRight;
  placeholder.rect.size.inlineSize = advance - data.marginLineLeft - data.marginLineRight;
  placeholder.inlineSize = advance;
  placeholder.kind = LogicalLineItem::Kind::InlineBox;
  placeholder.box = std::make_shared<const InlineBoxInfo>(info);
}

// CSS 2.1 §10.8.1 `vertical-align`, CSS Inline 3 §3.2: moves the box and everything in it.
InlineLayoutStateStack::PositionPending InlineLayoutStateStack::applyBaselineShift(InlineBoxState& box,
                                                                                   LogicalLineItems& line,
                                                                                   FontBaseline baseline) {
  LayoutUnit shift;
  // Some values need the size of their parent: they were waiting for this box to be complete.
  if (!box.pendingDescendants.empty()) {
    bool hasTopOrBottom = false;
    for (InlineBoxState::PendingPosition& child : box.pendingDescendants) {
      // In quirks mode, metrics stay empty when there is no content.
      if (isEmptyFontHeight(child.metrics)) child.metrics = FontHeight();
      switch (child.verticalAlign) {
        case VerticalAlign::TextTop:
          shift = child.metrics.ascent + box.currentTextTop(baseline);
          break;
        case VerticalAlign::TextBottom:
          shift = (box.font ? fixedDescentOf(*box.font, baseline) : LayoutUnit()) - child.metrics.descent;
          break;
        default:
          hasTopOrBottom = true;
          continue;
      }
      moveFontHeight(child.metrics, shift);
      box.metrics.unite(child.metrics);
      line.moveInBlockDirection(shift, child.fragmentStart, child.fragmentEnd);
    }
    // `top` and `bottom` align to the largest metrics, which the other values above can still change.
    if (hasTopOrBottom) {
      const FontHeight largest = metricsForTopAndBottomAlign(box, line);
      for (InlineBoxState::PendingPosition& child : box.pendingDescendants) {
        if (child.verticalAlign == VerticalAlign::Top) shift = child.metrics.ascent - largest.ascent;
        else if (child.verticalAlign == VerticalAlign::Bottom) shift = largest.descent - child.metrics.descent;
        else continue;
        moveFontHeight(child.metrics, shift);
        box.metrics.unite(child.metrics);
        line.moveInBlockDirection(shift, child.fragmentStart, child.fragmentEnd);
      }
    }
    box.pendingDescendants.clear();
  }
  const VerticalAlign align = verticalAlignOf(*box.style);
  if (align == VerticalAlign::Baseline) return PositionPending::No;
  // A line box has no parent to align to.
  if (&box == stack_.data()) return PositionPending::No;
  InlineBoxState& parent = (&box)[-1];
  const size_t fragmentEnd = line.size();
  if (box.fragmentStart == fragmentEnd) return PositionPending::No;
  if (isEmptyFontHeight(box.metrics)) box.metrics = FontHeight();
  switch (align) {
    case VerticalAlign::Sub:
      shift = fontSizeAsFixed(*parent.style) / 5 + LayoutUnit(1);
      break;
    case VerticalAlign::Super:
      shift = -(fontSizeAsFixed(*parent.style) / 3 + LayoutUnit(1));
      break;
    case VerticalAlign::Length: {
      // Percentages refer to the line-height of the element itself (CSS 2.1 §10.8.1).
      const LayoutUnit base = verticalAlignHasPercent(*box.style) ? computedLineHeight(*box.style)
                                                                  : box.textMetrics.lineHeight();
      shift = -verticalAlignLength(*box.style, base);
      break;
    }
    case VerticalAlign::Middle:
      shift = (box.metrics.ascent - box.metrics.descent) / 2;
      if (parent.font) shift -= LayoutUnit::fromFloatRound(parent.font->metrics().xHeight / 2);
      break;
    case VerticalAlign::BaselineMiddle:
      shift = (box.metrics.ascent - box.metrics.descent) / 2;
      break;
    case VerticalAlign::Top:
    case VerticalAlign::Bottom: {
      // These align to the line box, or to the nearest ancestor that aligns to the line itself (CSS 2.1 §10.8.1
      // "aligned subtree").
      InlineBoxState* ancestor = &parent;
      for (; ancestor != stack_.data(); --ancestor) {
        const VerticalAlign a = verticalAlignOf(*ancestor->style);
        if (a == VerticalAlign::Top || a == VerticalAlign::Bottom) break;
      }
      ancestor->pendingDescendants.push_back({box.fragmentStart, fragmentEnd, box.metrics, align});
      return PositionPending::Yes;
    }
    default:  // TextTop, TextBottom
      parent.pendingDescendants.push_back({box.fragmentStart, fragmentEnd, box.metrics, align});
      return PositionPending::Yes;
  }
  moveFontHeight(box.metrics, shift);
  line.moveInBlockDirection(shift, box.fragmentStart, fragmentEnd);
  return PositionPending::No;
}

FontHeight InlineLayoutStateStack::metricsForTopAndBottomAlign(const InlineBoxState& box,
                                                               const LogicalLineItems& line) const {
  // The bounds of the aligned subtree (CSS 2.1 §10.8.1): descendants that are not `top` or `bottom` themselves.
  FontHeight metrics = box.metrics;
  for (const BoxData& data : boxData_) {
    const style::ComputedStyle& s = data.item->style ? *data.item->style : data.item->object->style();
    const VerticalAlign align = verticalAlignOf(s);
    if (align == VerticalAlign::Top || align == VerticalAlign::Bottom) continue;
    const LogicalLineItem& placeholder = line[data.fragmentStart];
    const LayoutUnit boxAscent = -placeholder.rect.offset.blockOffset;
    FontHeight boxMetrics{boxAscent, data.rect.size.blockSize - boxAscent};
    // Their content area counts, not their padding; and line-height applies to it.
    boxMetrics.ascent -= data.info.paddingLineOver;
    boxMetrics.descent -= data.info.paddingLineUnder;
    addLeading(boxMetrics, leadingSpaceFor(computedLineHeight(s), boxMetrics));
    metrics.unite(boxMetrics);
  }
  if (isEmptyFontHeight(metrics)) metrics = FontHeight();
  // A `top` or `bottom` box taller than the line makes it taller.
  for (const InlineBoxState::PendingPosition& child : box.pendingDescendants) {
    if (child.verticalAlign == VerticalAlign::Top) {
      metrics.descent = gfx::layoutMax(metrics.descent, child.metrics.lineHeight() - metrics.ascent);
    } else if (child.verticalAlign == VerticalAlign::Bottom) {
      metrics.ascent = gfx::layoutMax(metrics.ascent, child.metrics.lineHeight() - metrics.descent);
    }
  }
  return metrics;
}

// --- Bidi reordering -------------------------------------------------------------------------------------------------

// Before reordering, every child learns the innermost box around it and every box its parent, to find the boxes again.
void InlineLayoutStateStack::prepareForReorder(LogicalLineItems& line) {
  // A line with so many boxes is not a page: it goes without them rather than taking quadratic time and stack.
  constexpr size_t kMaxBoxesInBidiLine = 4096;
  if (boxData_.size() > kMaxBoxesInBidiLine) boxData_.clear();
  unsigned index = 0;
  for (const BoxData& data : boxData_) {
    ++index;
    for (size_t i = data.fragmentStart; i < data.fragmentEnd; ++i) {
      LogicalLineItem& child = line[i];
      unsigned childIndex = child.boxDataIndex;
      if (!childIndex) {
        child.boxDataIndex = index;
        continue;
      }
      // This box has child boxes: record the nesting.
      while (childIndex != index) {
        BoxData& childData = boxData_[childIndex - 1];
        childIndex = childData.parentBoxDataIndex;
        if (!childIndex) {
          childData.parentBoxDataIndex = index;
          break;
        }
      }
    }
  }
}

void InlineLayoutStateStack::updateAfterReorder(LogicalLineItems& line) {
  if (boxData_.empty()) return;
  for (BoxData& data : boxData_) data.fragmentStart = data.fragmentEnd = 0;
  // Each box now spans the first contiguous range of its children; further ranges make fragmented boxes.
  std::vector<BoxData> fragmentedBoxes;
  for (size_t i = 0; i < line.size();) i = updateBoxDataFragmentRange(line, i, fragmentedBoxes);
  if (!fragmentedBoxes.empty()) updateFragmentedBoxDataEdges(fragmentedBoxes);
}

size_t InlineLayoutStateStack::updateBoxDataFragmentRange(LogicalLineItems& line, size_t index,
                                                          std::vector<BoxData>& fragmentedBoxes) {
  for (; index < line.size(); ++index) {
    const unsigned boxDataIndex = line[index].boxDataIndex;
    if (!boxDataIndex) continue;
    // Children done with this box belong to its parent from now on.
    const unsigned parentIndex = boxData_[boxDataIndex - 1].parentBoxDataIndex;
    line[index].boxDataIndex = parentIndex;
    const size_t startIndex = index;
    for (++index; index < line.size(); ++index) {
      // A nested box found on the way is updated first, which makes its children members of its parent: maybe this box.
      while (line[index].boxDataIndex && line[index].boxDataIndex < boxDataIndex)
        updateBoxDataFragmentRange(line, index, fragmentedBoxes);
      if (line[index].boxDataIndex != boxDataIndex) break;
      line[index].boxDataIndex = parentIndex;
    }
    BoxData& data = boxData_[boxDataIndex - 1];
    if (!data.fragmentEnd) {
      data.fragmentStart = startIndex;
      data.fragmentEnd = index;
    } else {
      // Fragmented by reordering (CSS Writing Modes 4 §2.4.5): a box of its own with no inline edges.
      BoxData piece;
      piece.fragmentStart = startIndex;
      piece.fragmentEnd = index;
      piece.item = data.item;
      piece.rect = data.rect;
      piece.info.item = data.item;
      piece.info.borderLineOver = data.info.borderLineOver;
      piece.info.borderLineUnder = data.info.borderLineUnder;
      piece.info.paddingLineOver = data.info.paddingLineOver;
      piece.info.paddingLineUnder = data.info.paddingLineUnder;
      piece.info.isFirstForNode = piece.info.isLastForNode = false;
      piece.fragmentedBoxDataIndex = boxDataIndex;
      fragmentedBoxes.push_back(std::move(piece));
      data.info.isLastForNode = false;
    }
    // With a parent box this range is looked at again: it may be part of the parent's.
    return parentIndex ? startIndex : index;
  }
  return index;
}

// Each piece goes right after the box it was fragmented from: the order of the list is inner before outer, which the
// positions below rely on. The line-right edge moves to the last piece (CSS Break 3 §5.4 "slice" along the line).
void InlineLayoutStateStack::updateFragmentedBoxDataEdges(std::vector<BoxData>& fragmentedBoxes) {
  std::stable_sort(fragmentedBoxes.begin(), fragmentedBoxes.end(), [](const BoxData& a, const BoxData& b) {
    if (a.fragmentedBoxDataIndex != b.fragmentedBoxDataIndex)
      return a.fragmentedBoxDataIndex < b.fragmentedBoxDataIndex;
    return a.fragmentStart < b.fragmentStart;
  });
  std::vector<BoxData> merged;
  merged.reserve(boxData_.size() + fragmentedBoxes.size());
  size_t next = 0;
  for (size_t i = 0; i < boxData_.size(); ++i) {
    merged.push_back(std::move(boxData_[i]));
    BoxData* lastPiece = nullptr;
    const size_t original = merged.size() - 1;
    while (next < fragmentedBoxes.size() && fragmentedBoxes[next].fragmentedBoxDataIndex == i + 1) {
      fragmentedBoxes[next].fragmentedBoxDataIndex = 0;
      merged.push_back(std::move(fragmentedBoxes[next++]));
      lastPiece = &merged.back();
    }
    if (!lastPiece || !merged[original].hasLineRightEdge) continue;
    BoxData& first = merged[original];
    lastPiece->hasLineRightEdge = true;
    lastPiece->marginLineRight = first.marginLineRight;
    lastPiece->marginBorderPaddingLineRight = first.marginBorderPaddingLineRight;
    lastPiece->info.borderLineRight = first.info.borderLineRight;
    lastPiece->info.paddingLineRight = first.info.paddingLineRight;
    first.hasLineRightEdge = false;
    first.marginLineRight = first.marginBorderPaddingLineRight = LayoutUnit();
    first.info.borderLineRight = first.info.paddingLineRight = LayoutUnit();
  }
  boxData_ = std::move(merged);
}

// --- Inline positions ------------------------------------------------------------------------------------------------

LayoutUnit InlineLayoutStateStack::computeInlinePositions(LogicalLineItems& line, LayoutUnit position) {
  // Children are in visual order with their origins at 0: accumulate from line-left. Margins, borders and padding of
  // boxes come next.
  for (LogicalLineItem& child : line) {
    child.marginLineLeft = child.rect.offset.inlineOffset;
    child.rect.offset.inlineOffset += position;
    if (child.hasFragment()) position += child.inlineSize;
  }
  if (boxData_.empty()) return position;
  // The edges of boxes move everything after them. One pass over a list of differences, because a line can hold as many
  // boxes as children.
  std::vector<LayoutUnit> moves(line.size() + 1);
  for (const BoxData& data : boxData_) {
    if (data.fragmentEnd <= data.fragmentStart) continue;
    if (data.marginBorderPaddingLineLeft != LayoutUnit()) {
      moves[data.fragmentStart] += data.marginBorderPaddingLineLeft;
      position += data.marginBorderPaddingLineLeft;
    }
    if (data.marginBorderPaddingLineRight != LayoutUnit()) {
      moves[data.fragmentEnd] += data.marginBorderPaddingLineRight;
      position += data.marginBorderPaddingLineRight;
    }
  }
  LayoutUnit moved;
  for (size_t i = 0; i < line.size(); ++i) {
    moved += moves[i];
    line[i].rect.offset.inlineOffset += moved;
  }
  // Positions and sizes of the boxes: nested boxes come first in the list, so what they need around a shared first or
  // last child accumulates for the boxes around them.
  struct LinePadding {
    LayoutUnit lineLeft, lineRight;
  };
  std::vector<LinePadding> accumulated(line.size());
  for (BoxData& data : boxData_) {
    if (data.fragmentEnd <= data.fragmentStart) continue;
    const LogicalLineItem& first = line[data.fragmentStart];
    LayoutUnit left = first.rect.offset.inlineOffset - first.marginLineLeft;
    LinePadding& startPadding = accumulated[data.fragmentStart];
    startPadding.lineLeft += data.marginBorderPaddingLineLeft;
    left -= startPadding.lineLeft - data.marginLineLeft;
    const LogicalLineItem& last = line[data.fragmentEnd - 1];
    LayoutUnit right = last.rect.offset.inlineOffset - last.marginLineLeft + last.inlineSize;
    LinePadding& endPadding = accumulated[data.fragmentEnd - 1];
    endPadding.lineRight += data.marginBorderPaddingLineRight;
    right += endPadding.lineRight - data.marginLineRight;
    data.rect.offset.inlineOffset = left;
    data.rect.size.inlineSize = right - left;
  }
  return position;
}

LogicalOffset relativeOffsetForInline(const style::ComputedStyle& s, WritingDirectionMode wd, LogicalSize available) {
  if (s.position() != style::EPosition::Relative) return {};
  const PhysicalSize size = toPhysicalSize(available, wd.mode);
  const auto inset = [](const style::Length& l, LayoutUnit base) -> std::optional<LayoutUnit> {
    if (!l.isSpecified() || (l.hasPercent() && base == kIndefiniteSize)) return std::nullopt;
    return resolveLengthOrZero(l, base.clampIndefiniteToZero());
  };
  std::optional<LayoutUnit> left = inset(s.left(), size.width), right = inset(s.right(), size.width);
  std::optional<LayoutUnit> top = inset(s.top(), size.height), bottom = inset(s.bottom(), size.height);
  if (!left && !right && !top && !bottom) return {};
  // CSS Position 3 §3.3: one inset is the negative of the other; when both are given, the block's direction decides.
  if (!left && !right) left = right = LayoutUnit();
  if (!left) left = -*right;
  if (!right) right = -*left;
  if (!top && !bottom) top = bottom = LayoutUnit();
  if (!top) top = -*bottom;
  if (!bottom) bottom = -*top;
  const bool ltr = wd.isLtr();
  LogicalOffset offset;
  switch (wd.mode) {
    case WritingMode::HorizontalTb: offset = {ltr ? *left : *right, *top}; break;
    case WritingMode::VerticalRl:
    case WritingMode::SidewaysRl: offset = {ltr ? *top : *bottom, *right}; break;
    case WritingMode::VerticalLr: offset = {ltr ? *top : *bottom, *left}; break;
    case WritingMode::SidewaysLr: offset = {ltr ? *bottom : *top, *left}; break;
  }
  // Lines are built from line-left and from line-over: the offset turns with them.
  if (!ltr) offset.inlineOffset = -offset.inlineOffset;
  if (isFlippedLines(wd.mode)) offset.blockOffset = -offset.blockOffset;
  return offset;
}

void InlineLayoutStateStack::applyRelativePositioning(LogicalLineItems& line, WritingDirectionMode wd,
    LogicalSize available) {
  // A box's rectangle is in the box data and has no way from a child to it: accumulate what moved its first child.
  std::vector<LogicalOffset> accumulated;
  for (BoxData& data : boxData_) {
    const style::ComputedStyle& s = data.item->style ? *data.item->style : data.item->object->style();
    const LogicalOffset offset = relativeOffsetForInline(s, wd, available);
    if (offset == LogicalOffset()) continue;
    if (accumulated.empty()) accumulated.resize(line.size());
    for (size_t i = data.fragmentStart; i < data.fragmentEnd; ++i) {
      line[i].rect.offset += offset;
      accumulated[i] += offset;
    }
  }
  if (!accumulated.empty()) {
    for (BoxData& data : boxData_) data.rect.offset += accumulated[data.fragmentStart];
  }
  // Atomic inlines and boxes that are finished already move by themselves.
  for (LogicalLineItem& child : line) {
    if (child.kind == LogicalLineItem::Kind::Box || child.kind == LogicalLineItem::Kind::InlineBox) {
      const LayoutObject* object = child.kind == LogicalLineItem::Kind::Box ? child.item->object
          : child.box->item->object;
      child.rect.offset += relativeOffsetForInline(object->style(), wd, available);
    }
  }
}

void InlineLayoutStateStack::childInserted(size_t index) {
  for (InlineBoxState& state : stack_)
    if (state.fragmentStart >= index) ++state.fragmentStart;
  for (BoxData& data : boxData_) {
    if (data.fragmentStart >= index) ++data.fragmentStart;
    if (data.fragmentEnd >= index) ++data.fragmentEnd;
  }
}

void InlineLayoutStateStack::createBoxFragments(LogicalLineItems& line, size_t& budget) {
  if (boxData_.empty()) return;
  // Reordering may have moved the placeholder away: then the box goes in as a new item before its first child. Those
  // wait until the end, so that a line with many of them stays linear. Outer boxes come after inner ones in the list
  // and go in front of them.
  std::vector<std::pair<size_t, LogicalLineItem>> inserts;
  for (BoxData& data : boxData_) {
    if (!budget) break;
    if (data.fragmentEnd <= data.fragmentStart) continue;
    --budget;
    LogicalLineItem& child = line[data.fragmentStart];
    auto info = std::make_shared<const InlineBoxInfo>(data.info);
    if (child.isPlaceholder()) {
      child.kind = LogicalLineItem::Kind::InlineBox;
      child.box = std::move(info);
      child.rect = data.rect;
      child.inlineSize = LayoutUnit();
      continue;
    }
    LogicalLineItem box;
    box.kind = LogicalLineItem::Kind::InlineBox;
    box.box = std::move(info);
    box.rect = data.rect;
    inserts.emplace_back(data.fragmentStart, std::move(box));
  }
  boxData_.clear();
  if (inserts.empty()) return;
  std::stable_sort(inserts.begin(), inserts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  LogicalLineItems::Items merged;
  merged.reserve(line.size() + inserts.size());
  size_t last = inserts.size();
  // Same index: the later one first, because it is the outer box.
  size_t cursor = 0;
  for (size_t i = 0; i < line.size(); ++i) {
    size_t end = cursor;
    while (end < last && inserts[end].first == i) ++end;
    for (size_t k = end; k > cursor; --k) merged.push_back(std::move(inserts[k - 1].second));
    cursor = end;
    merged.push_back(std::move(line[i]));
  }
  line.swap(merged);
}

}  // namespace web::layout
