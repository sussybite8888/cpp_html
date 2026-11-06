// Borders that belong to a container rather than one box: the collapsed borders of a table (CSS Tables 3 §7.1,
// CSS 2.1 §17.6.2) from layout's TableFragmentData, and the column rules of a multicol container (CSS Multicol 1 §4)
// from ColumnRuleData. Both paint each edge through the shared border painter, so every border-style works.
#pragma once

#include <vector>

#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "paint/paint_context.h"

namespace web::paint::box {

// The grid lines of a collapsed-border table. Vertical edge (row, line) is at xs[line] over rows [ys[row], ys[row+1]];
// horizontal edge (line, col) at ys[line] over columns [xs[col], xs[col+1]].
struct CollapsedGrid {
  int rows = 0, cols = 0;
  std::vector<float> xs, ys;                                         // cols + 1 and rows + 1 grid line positions
  std::vector<const layout::TableFragmentData::CollapsedEdge*> vertical, horizontal;   // rows*(cols+1) and (rows+1)*cols
  bool valid = false;
};

// Interprets TableFragmentData: `collapsedInlineEdges` hold the edges at the inline-start of every cell (the vertical
// lines, rows x (cols + 1)) and `collapsedBlockEdges` those at its block-start (the horizontal lines, (rows + 1) x
// cols), each row-major; the arrays' sizes decide when a table is written the other way round. Row positions are the
// top edges of the rows (rows or rows + 1 entries), column positions the left edges of the columns. Positions are
// relative to the table fragment's border box. `size` is that box's size (the closing grid lines when not listed).
CollapsedGrid resolveCollapsedGrid(const layout::TableFragmentData&, float tableWidth, float tableHeight);

// Paints the collapsed borders of a table fragment; false when the fragment has none.
bool paintCollapsedBorders(PaintContext&, const layout::PhysicalBoxFragment&, layout::PhysicalOffset offset);

// Paints the column rules of a multicol fragment; false when it has none.
bool paintColumnRules(PaintContext&, const layout::PhysicalBoxFragment&, layout::PhysicalOffset offset);

}  // namespace web::paint::box
