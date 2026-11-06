// Collapsed borders of a table (CSS 2.1 §17.6.2 and §17.6.2.1, CSS Tables 3 §7.1): every edge of the grid gets the border
// that wins among all the boxes it belongs to. Half of it is on either side of the grid line. Logical, in the table's
// writing direction.
#pragma once

#include <vector>

#include "layout/fragment/fragment_data.h"
#include "layout/geometry/logical.h"
#include "layout/table/table_structure.h"

namespace web::layout {

// More edges than this and they are not resolved: cells and table take half of their own border, and paint gets nothing.
// A grid of 2000 by 1000 is what this keeps in, at 24 bytes an edge in here.
inline constexpr size_t kMaxTableCollapsedEdges = size_t{1} << 22;

class TableCollapsedBorders {
 public:
  void build(const LayoutBox& table, const TableStructure&, uint32_t columnCount, WritingDirectionMode tableDirection);
  bool isEnabled() const { return enabled_; }  // border-collapse: collapse
  // The half of the winning borders on the inside of a cell's grid area (the widest where the side has several edges).
  BoxStrut cellBorders(const TableCellSlot&) const;
  // CSS Tables 3 §7.1 "the table's border": half of the widest edge at each side of the grid; Chrome takes all the rows for
  // the inline sides, where CSS 2.1 §17.6.2 says the first.
  const BoxStrut& tableBorders() const { return tableBorders_; }
  // Everything paint needs, in the physical order of paint/box/table_column_painter.h: vertical lines rows x (cols + 1),
  // horizontal lines (rows + 1) x cols, row-major. `rows` and `columns` run in the physical directions.
  bool hasEdges() const { return !inlineEdges_.empty() || !blockEdges_.empty(); }
  void fillPhysicalEdges(TableFragmentData&) const;

 private:
  struct Edge {
    const LayoutBox* source = nullptr;
    LayoutUnit width;
    uint32_t order = 0;
    uint8_t physicalSide = 0;  // 0 top, 1 right, 2 bottom, 3 left
    style::EBorderStyle borderStyle = style::EBorderStyle::None;
    bool isInsideSpan = false;  // inside a cell that spans it: no border goes here
  };
  Edge& inlineEdge(uint32_t row, uint32_t line) { return inlineEdges_[size_t{row} * (columns_ + 1) + line]; }
  Edge& blockEdge(uint32_t line, uint32_t column) { return blockEdges_[size_t{line} * columns_ + column]; }
  const Edge& inlineEdge(uint32_t row, uint32_t line) const { return inlineEdges_[size_t{row} * (columns_ + 1) + line]; }
  const Edge& blockEdge(uint32_t line, uint32_t column) const { return blockEdges_[size_t{line} * columns_ + column]; }
  void mergeBox(const LayoutBox&, uint32_t row, uint32_t column, uint32_t rowspan, uint32_t colspan);
  void markInsideSpan(uint32_t row, uint32_t column, uint32_t rowspan, uint32_t colspan);
  TableFragmentData::CollapsedEdge toPaintEdge(const Edge&) const;

  bool enabled_ = false, degraded_ = false;
  uint32_t rows_ = 0, columns_ = 0, nextOrder_ = 0;
  WritingDirectionMode direction_;
  std::vector<Edge> inlineEdges_, blockEdges_;
  BoxStrut tableBorders_;
};

}  // namespace web::layout
