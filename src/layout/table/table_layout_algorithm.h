// Table layout (CSS Tables 3, CSS 2.1 §17, docs/design/layout.md §11), after Blink's TablesNG. There is one box for the
// table wrapper and the table grid: its fragment holds the captions and the grid, its borders and padding belong to the
// grid. The entry points are in layout_algorithm.h. layoutTable does the work of the table, its row groups and rows: those
// boxes get their fragments here and not through BlockNode::layout, because what they depend on (the columns, the row
// sizes, the row baselines) is the table's business and not in any constraint space. Cells go through BlockNode::layout
// and its caches. Created by w0-layout; owned afterwards by layout-table.
#pragma once

#include <optional>
#include <vector>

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
};

// On a cell: how far its contents have been moved for vertical-align after the layout that made the current result.
class TableCellAlgorithmData final : public LayoutAlgorithmData {
 public:
  LayoutUnit appliedShift;
};

// CSS 2.1 §17.5.3: the result of a cell with its contents `wantedShift` from where its layout put them, replacing the box's
// layout result when that is not where they are now.
RefPtr<const LayoutResult> moveTableCellContents(const BlockNode&, const LayoutResult&, LayoutUnit wantedShift);

}  // namespace web::layout
