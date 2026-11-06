// The grid of a table: which boxes are its captions, columns, row groups, rows and cells, and which slots they take
// (CSS Tables 3 §3.2 "table grid", HTML §4.9.12 "forming a table" for the slot rules). The box tree is already in shape
// (table_fixup.h); whatever else a child turns out to be, it is left out.
#pragma once

#include <cstdint>
#include <utility>
#include <vector>

#include "layout/layout_object.h"

namespace web::layout {

// A hostile table cannot make more columns than this: cells beyond it share the last one. Chrome has no such limit, and
// a page that gets near it is not a page anyone reads.
inline constexpr uint32_t kMaxTableColumns = 1u << 17;

struct TableCellSlot {
  LayoutBox* box = nullptr;
  uint32_t row = 0;       // index into TableStructure::rows, over all sections
  uint32_t column = 0;
  uint32_t rowspan = 1;   // clamped to the row group
  uint32_t colspan = 1;   // as specified: endColumn() clamps it to the columns there are
  uint32_t endColumn(uint32_t columnCount) const {
    const uint32_t end = column + colspan;
    return end < columnCount ? end : (columnCount > column ? columnCount : column + 1);
  }
};

struct TableRowSlot {
  LayoutBox* box = nullptr;
  uint32_t firstCell = 0, cellCount = 0;
  uint32_t section = 0;
};

struct TableSectionSlot {
  LayoutBox* box = nullptr;
  uint32_t firstRow = 0, rowCount = 0;
  bool isBody = false;  // not the table's header or footer group: this is what grows first (CSS Tables 3 §5.4)
};

// A col or colgroup: the columns [start, start + span). The col children of a colgroup have group set; a colgroup with col
// children spans those. `start` and `span` can reach past the columns the table ends up with.
struct TableColumnSlot {
  LayoutBox* box = nullptr;
  LayoutBox* group = nullptr;
  uint32_t start = 0, span = 1;
  bool isGroup = false, hasChildren = false;
};

struct TableStructure {
  std::vector<LayoutBox*> captions;
  std::vector<TableColumnSlot> columnSlots;  // in tree order: a colgroup comes before its col children
  std::vector<TableSectionSlot> sections;    // in visual order: the header, the bodies, the footer (CSS 2.1 §17.2)
  std::vector<TableRowSlot> rows;
  std::vector<TableCellSlot> cells;
  uint32_t specifiedColumnCount = 0;         // what col and colgroup elements add up to
  uint32_t cellColumnCount = 0;              // the columns that have a cell starting in them or, fixed, spanned by one

  void build(LayoutBox& table, bool isFixedLayout);
  // The slot of a cell of this grid, null when it is not in there.
  const TableCellSlot* findCell(const LayoutBox& cell) const;

 private:
  mutable std::vector<std::pair<const LayoutBox*, uint32_t>> cellIndex_;  // made when asked, sorted by box
};

// Whether a box with a table display value is a table part. As measured, what is not made of block boxes in the first place (replaced
// elements, form controls, legends) stays what it is whatever `display` says: a block-level box.
bool canBeTablePart(const LayoutObject&);

// CSS 2.1 §17.5.5: a row in a collapsed row or row group.
bool isCollapsedRow(const TableStructure&, const TableRowSlot&);

}  // namespace web::layout
