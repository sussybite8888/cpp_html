// Border conflict resolution (CSS 2.1 §17.6.2.1), after Blink's TableBorders.
#include "layout/table/table_borders.h"

#include <algorithm>

namespace web::layout {

namespace {

using style::EBorderStyle;

enum PhysicalSide : uint8_t { kTop, kRight, kBottom, kLeft };

// CSS Writing Modes 4 §6.4 for one side of the table.
uint8_t physicalSideOf(WritingDirectionMode wd, bool isInlineAxis, bool isStart) {
  if (wd.isHorizontal()) {
    if (isInlineAxis) return isStart == wd.isLtr() ? kLeft : kRight;
    return isStart ? kTop : kBottom;
  }
  if (isInlineAxis) return isStart != wd.isInlineReversedPhysically() ? kTop : kBottom;
  return isStart != wd.isFlippedBlocks() ? kLeft : kRight;
}

EBorderStyle borderStyleOf(const style::ComputedStyle& s, uint8_t side) {
  switch (side) {
    case kTop: return s.borderTopStyle();
    case kRight: return s.borderRightStyle();
    case kBottom: return s.borderBottomStyle();
    default: return s.borderLeftStyle();
  }
}

LayoutUnit borderWidthOf(const style::ComputedStyle& s, uint8_t side) {
  switch (side) {
    case kTop: return LayoutUnit(s.borderTopWidth());
    case kRight: return LayoutUnit(s.borderRightWidth());
    case kBottom: return LayoutUnit(s.borderBottomWidth());
    default: return LayoutUnit(s.borderLeftWidth());
  }
}

gfx::Color borderColorOf(const style::ComputedStyle& s, uint8_t side) {
  const gfx::Color current = s.color().resolve(gfx::Color::black());
  switch (side) {
    case kTop: return s.borderTopColor().resolve(current);
    case kRight: return s.borderRightColor().resolve(current);
    case kBottom: return s.borderBottomColor().resolve(current);
    default: return s.borderLeftColor().resolve(current);
  }
}

css::Keyword borderStyleKeyword(EBorderStyle s) {
  switch (s) {
    case EBorderStyle::None: return css::Keyword::None;
    case EBorderStyle::Hidden: return css::Keyword::Hidden;
    case EBorderStyle::Dotted: return css::Keyword::Dotted;
    case EBorderStyle::Dashed: return css::Keyword::Dashed;
    case EBorderStyle::Solid: return css::Keyword::Solid;
    case EBorderStyle::Double: return css::Keyword::Double;
    case EBorderStyle::Groove: return css::Keyword::Groove;
    case EBorderStyle::Ridge: return css::Keyword::Ridge;
    case EBorderStyle::Inset: return css::Keyword::Inset;
    case EBorderStyle::Outset: return css::Keyword::Outset;
  }
  return css::Keyword::None;
}

// CSS 2.1 §17.6.2.1 rule 3: 'double' over 'solid', 'dashed', 'dotted', 'ridge', 'outset', 'groove' and 'inset'.
int stylePriority(EBorderStyle s) {
  switch (s) {
    case EBorderStyle::Double: return 7;
    case EBorderStyle::Solid: return 6;
    case EBorderStyle::Dashed: return 5;
    case EBorderStyle::Dotted: return 4;
    case EBorderStyle::Ridge: return 3;
    case EBorderStyle::Outset: return 2;
    case EBorderStyle::Groove: return 1;
    default: return 0;
  }
}

}  // namespace

void TableCollapsedBorders::markInsideSpan(uint32_t row, uint32_t column, uint32_t rowspan, uint32_t colspan) {
  for (uint32_t r = row; r < row + rowspan; ++r)
    for (uint32_t line = column + 1; line < column + colspan; ++line) inlineEdge(r, line).isInsideSpan = true;
  for (uint32_t line = row + 1; line < row + rowspan; ++line)
    for (uint32_t c = column; c < column + colspan; ++c) blockEdge(line, c).isInsideSpan = true;
}

// CSS 2.1 §17.6.2.1: rule 1 'hidden' wins over everything, rule 2 'none' over nothing, then the wider border, the style
// order and, by rule 4, the box that came first: the order of the merges is cell, row, row group, column, column group,
// table, in tree order within each, which also gives the cell furthest to the start and the top of a tie.
void TableCollapsedBorders::mergeBox(const LayoutBox& box, uint32_t row, uint32_t column, uint32_t rowspan, uint32_t colspan) {
  const style::ComputedStyle& s = box.style();
  const uint32_t order = nextOrder_++;
  const auto merge = [&](Edge& edge, uint8_t side, EBorderStyle borderStyle, LayoutUnit width) {
    if (edge.isInsideSpan) return;
    const bool wins = [&] {
      if (!edge.source || edge.borderStyle == EBorderStyle::None) return true;
      if (edge.borderStyle == EBorderStyle::Hidden) return false;
      if (borderStyle == EBorderStyle::Hidden) return true;
      if (width != edge.width) return width > edge.width;
      return stylePriority(borderStyle) > stylePriority(edge.borderStyle);
    }();
    if (!wins) return;
    edge.source = &box;
    edge.physicalSide = side;
    edge.borderStyle = borderStyle;
    edge.width = borderStyle == EBorderStyle::Hidden ? LayoutUnit() : width;
    edge.order = order;
  };
  const auto mergeSide = [&](bool isInlineAxis, bool isStart) {
    const uint8_t side = physicalSideOf(direction_, isInlineAxis, isStart);
    const EBorderStyle borderStyle = borderStyleOf(s, side);
    if (borderStyle == EBorderStyle::None) return;
    const LayoutUnit width = borderWidthOf(s, side);
    if (isInlineAxis) {
      const uint32_t line = isStart ? column : column + colspan;
      for (uint32_t r = row; r < row + rowspan; ++r) merge(inlineEdge(r, line), side, borderStyle, width);
    } else {
      const uint32_t line = isStart ? row : row + rowspan;
      for (uint32_t c = column; c < column + colspan; ++c) merge(blockEdge(line, c), side, borderStyle, width);
    }
  };
  mergeSide(false, true);
  mergeSide(false, false);
  mergeSide(true, true);
  mergeSide(true, false);
}

void TableCollapsedBorders::build(const LayoutBox& table, const TableStructure& grid, uint32_t columnCount,
                                  WritingDirectionMode tableDirection) {
  *this = TableCollapsedBorders();
  direction_ = tableDirection;
  enabled_ = table.style().borderCollapse() == style::EBorderCollapse::Collapse;
  if (!enabled_) return;
  rows_ = static_cast<uint32_t>(grid.rows.size());
  columns_ = columnCount;
  if (rows_ == 0 || columns_ == 0) return;
  if ((size_t{rows_} * columns_) * 2 + rows_ + columns_ > kMaxTableCollapsedEdges) {
    degraded_ = true;
    const PhysicalBoxStrut own{borderWidthOf(table.style(), kTop) / 2, borderWidthOf(table.style(), kRight) / 2,
                               borderWidthOf(table.style(), kBottom) / 2, borderWidthOf(table.style(), kLeft) / 2};
    tableBorders_ = own.toLogical(direction_);
    return;
  }
  inlineEdges_.resize(size_t{rows_} * (columns_ + 1));
  blockEdges_.resize(size_t{rows_ + 1} * columns_);
  for (const TableCellSlot& cell : grid.cells) {
    const uint32_t colspan = cell.endColumn(columns_) - cell.column;
    if (cell.column >= columns_) continue;
    if (cell.rowspan > 1 || colspan > 1) markInsideSpan(cell.row, cell.column, cell.rowspan, colspan);
  }
  for (const TableCellSlot& cell : grid.cells) {
    if (cell.column >= columns_) continue;
    mergeBox(*cell.box, cell.row, cell.column, cell.rowspan, cell.endColumn(columns_) - cell.column);
  }
  for (uint32_t r = 0; r < rows_; ++r) mergeBox(*grid.rows[r].box, r, 0, 1, columns_);
  for (const TableSectionSlot& section : grid.sections)
    if (section.rowCount > 0) mergeBox(*section.box, section.firstRow, 0, section.rowCount, columns_);
  // CSS 2.1 §17.6.2.1 rule 4: columns over column groups. A col or colgroup past the columns there are has no edges.
  const auto mergeColumnSlot = [&](const TableColumnSlot& slot) {
    if (slot.start >= columns_ || slot.span == 0) return;
    mergeBox(*slot.box, 0, slot.start, rows_, std::min(slot.span, columns_ - slot.start));
  };
  for (const TableColumnSlot& slot : grid.columnSlots)
    if (!slot.isGroup) mergeColumnSlot(slot);
  for (const TableColumnSlot& slot : grid.columnSlots)
    if (slot.isGroup) mergeColumnSlot(slot);
  mergeBox(table, 0, 0, rows_, columns_);

  LayoutUnit inlineStart, inlineEnd, blockStart, blockEnd;
  for (uint32_t r = 0; r < rows_; ++r) {
    inlineStart = gfx::layoutMax(inlineStart, inlineEdge(r, 0).width);
    inlineEnd = gfx::layoutMax(inlineEnd, inlineEdge(r, columns_).width);
  }
  for (uint32_t c = 0; c < columns_; ++c) {
    blockStart = gfx::layoutMax(blockStart, blockEdge(0, c).width);
    blockEnd = gfx::layoutMax(blockEnd, blockEdge(rows_, c).width);
  }
  tableBorders_ = {inlineStart / 2, inlineEnd / 2, blockStart / 2, blockEnd / 2};
}

BoxStrut TableCollapsedBorders::cellBorders(const TableCellSlot& cell) const {
  if (degraded_) {
    const style::ComputedStyle& s = cell.box->style();
    const PhysicalBoxStrut own{borderWidthOf(s, kTop) / 2, borderWidthOf(s, kRight) / 2, borderWidthOf(s, kBottom) / 2,
                               borderWidthOf(s, kLeft) / 2};
    return own.toLogical(direction_);
  }
  if (rows_ == 0 || cell.column >= columns_) return {};
  const uint32_t endColumn = cell.endColumn(columns_);
  const uint32_t endRow = cell.row + cell.rowspan;
  LayoutUnit inlineStart, inlineEnd, blockStart, blockEnd;
  for (uint32_t c = cell.column; c < endColumn; ++c) {
    blockStart = gfx::layoutMax(blockStart, blockEdge(cell.row, c).width);
    blockEnd = gfx::layoutMax(blockEnd, blockEdge(endRow, c).width);
  }
  for (uint32_t r = cell.row; r < endRow; ++r) {
    inlineStart = gfx::layoutMax(inlineStart, inlineEdge(r, cell.column).width);
    inlineEnd = gfx::layoutMax(inlineEnd, inlineEdge(r, endColumn).width);
  }
  return {inlineStart / 2, inlineEnd / 2, blockStart / 2, blockEnd / 2};
}

TableFragmentData::CollapsedEdge TableCollapsedBorders::toPaintEdge(const Edge& edge) const {
  TableFragmentData::CollapsedEdge out;
  if (!edge.source) return out;
  // The colour at this layout. A later paint-only change of it does not reach this data (a contract change is requested).
  out.color = borderColorOf(edge.source->style(), edge.physicalSide);
  out.style = borderStyleKeyword(edge.borderStyle);
  out.width = edge.width;
  out.source = edge.physicalSide;
  return out;
}

void TableCollapsedBorders::fillPhysicalEdges(TableFragmentData& data) const {
  if (rows_ == 0 || columns_ == 0 || !hasEdges()) return;
  const WritingDirectionMode wd = direction_;
  data.hasCollapsedBorders = true;
  if (wd.isHorizontal()) {
    data.collapsedInlineEdges.reserve(inlineEdges_.size());
    data.collapsedBlockEdges.reserve(blockEdges_.size());
    const bool ltr = wd.isLtr();
    for (uint32_t r = 0; r < rows_; ++r)
      for (uint32_t i = 0; i <= columns_; ++i) data.collapsedInlineEdges.push_back(toPaintEdge(inlineEdge(r, ltr ? i : columns_ - i)));
    for (uint32_t l = 0; l <= rows_; ++l)
      for (uint32_t i = 0; i < columns_; ++i) data.collapsedBlockEdges.push_back(toPaintEdge(blockEdge(l, ltr ? i : columns_ - 1 - i)));
    return;
  }
  // Vertical: the physical rows are the logical columns, the physical columns the logical rows.
  const bool flipped = wd.isFlippedBlocks(), reversed = wd.isInlineReversedPhysically();
  data.collapsedInlineEdges.reserve(size_t{columns_} * (rows_ + 1));
  data.collapsedBlockEdges.reserve(size_t{columns_ + 1} * rows_);
  for (uint32_t i = 0; i < columns_; ++i) {
    const uint32_t c = reversed ? columns_ - 1 - i : i;
    for (uint32_t j = 0; j <= rows_; ++j) data.collapsedInlineEdges.push_back(toPaintEdge(blockEdge(flipped ? rows_ - j : j, c)));
  }
  for (uint32_t i = 0; i <= columns_; ++i) {
    const uint32_t line = reversed ? columns_ - i : i;
    for (uint32_t j = 0; j < rows_; ++j) data.collapsedBlockEdges.push_back(toPaintEdge(inlineEdge(flipped ? rows_ - 1 - j : j, line)));
  }
}

}  // namespace web::layout
