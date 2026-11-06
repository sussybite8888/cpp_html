// Table layout (CSS Tables 3, CSS 2.1 §17, docs/design/layout.md §11), after Blink's TablesNG. There is one box for the
// table wrapper and the table grid: its fragment holds the captions and the grid, its borders and padding belong to the
// grid. The entry points are in layout_algorithm.h. layoutTable does the work of the table, its row groups and rows: those
// boxes get their fragments here and not through BlockNode::layout, because what they depend on (the columns, the row
// sizes, the row baselines) is the table's business and not in any constraint space. Cells go through BlockNode::layout
// and its caches. Created by w0-layout; owned afterwards by layout-table.
#pragma once

#include <optional>
#include <unordered_map>
#include <vector>

#include "layout/fragment/physical_fragment.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_input_node.h"
#include "layout/layout_object.h"
#include "layout/table/table_borders.h"
#include "layout/table/table_sizing.h"
#include "layout/table/table_structure.h"

namespace web::layout {

// What a table's layout does not need to compute again until something below it changes: the placement of its cells and
// columns, the collapsed borders and the column constraints. Valid as long as the table's intrinsic size cache is: every
// change of the box tree and every style change that can affect layout below a box clears that cache on all its ancestors
// (LayoutObject::setIntrinsicSizesDirty, markContainerChainForLayoutAndClearCaches), so this data is rebuilt before it can
// point at anything that is gone.
class TableAlgorithmData final : public LayoutAlgorithmData {
 public:
  TableStructure structure;
  TableCollapsedBorders collapsedBorders;
  TableColumns columns;
  LayoutUnit captionMinInlineSize;
  bool isFixedLayout = false;
  // How far the contents of a cell have been moved for vertical-align after the layout that made its result, when they have. Not
  // on the cell: its algorithm data is the inline items' (InlineNodeCache). An entry goes when the cell is laid out, and every new cell
  // is, so an entry of a box that is gone cannot be mistaken for one of a new box at its address.
  std::unordered_map<const LayoutBox*, LayoutUnit> cellShifts;
};

// For paint and hit testing. CSS Tables 3 §3: the table grid box of a table's fragment, in the coordinates of that fragment: the
// fragment also holds the captions, the table's background and borders go around the grid only.
PhysicalRect tableGridRect(const PhysicalBoxFragment& table);
// The table around a table part, and where a laid out cell is in its grid (columns [column, endColumn(columnCount)), the columns
// being TableAlgorithmData::columns): CSS 2.1 §17.5.1 paints the backgrounds of column groups, columns, row groups and rows in
// the cells. Null when it has not been through a table's layout.
const LayoutBox* tableOfPart(const LayoutBox& tablePart);
const TableCellSlot* tableCellSlot(const LayoutBox& cell);
// How far vertical-align has moved the contents of a laid out cell: what geometry that is not in the cell's fragment has to add.
LayoutUnit tableCellContentShift(const LayoutBox& cell);

}  // namespace web::layout
