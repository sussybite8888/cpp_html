// The numbers of table layout that do not need boxes: column constraints and the distribution of inline sizes (CSS Tables 3
// §5.1-§5.3, CSS 2.1 §17.5.2), and the distribution of block sizes over rows and row groups (CSS Tables 3 §5.4). Blink's
// table_layout_utils.cc is the model: the standard leaves much of this open, and Chrome's results are the target.
#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "layout/geometry/logical.h"
#include "style/computed_style.h"

namespace web::layout {

// CSS Tables 3 §5: no table gets wider than this by itself. It is also what the "infinite" max-content width of a table with
// 100% columns next to others comes out as (Blink's kTableMaxInlineSize).
inline constexpr LayoutUnit kTableMaxInlineSize = LayoutUnit::fromRawValue(1000000 * 64);

struct TableCellInlineConstraint {
  LayoutUnit minInline, maxInline;
  std::optional<float> percent;
  bool isConstrained = false;
  // In a table with fixed layout a percentage width of a content-box cell leaves out its borders and padding (as measured).
  LayoutUnit percentBorderPadding;
  // CSS Tables 3 §5.2: "A column is constrained if any of the cells spanning only that column has a computed width that is
  // not auto and not a percentage": a constrained cell's maximum wins over the others'.
  void encompass(const TableCellInlineConstraint&);
};

struct TableColspanCell {
  TableCellInlineConstraint constraint;
  uint32_t startColumn = 0, span = 0;
};

struct TableColumn {
  std::optional<LayoutUnit> minInline, maxInline;
  std::optional<float> percent;
  LayoutUnit percentBorderPadding;
  bool isConstrained = false, isCollapsed = false, isTableFixed = false;
  // A column no cell starts in and that specifies nothing: it takes no space and no border spacing (CSS Tables 3 §3.2 "track
  // merging").
  bool isMergeable = false;
  bool isFixed() const { return isConstrained && !percent; }
  LayoutUnit resolvePercent(LayoutUnit percentBase) const;
  void encompass(const TableCellInlineConstraint&);
};
using TableColumns = std::vector<TableColumn>;

// CSS 2.1 §17.3: a col or colgroup. `defaultInline` is what a col gets from its colgroup.
TableColumn createTableColumn(const style::ComputedStyle&, std::optional<LayoutUnit> defaultInline, bool isTableFixed);
// The width properties of a cell or col as border-box sizes (CSS Box Sizing 3 §4); max is not below min.
struct TableCssInlineSizes {
  std::optional<LayoutUnit> inlineSize, minInlineSize, maxInlineSize;
  std::optional<float> percent;
};
TableCssInlineSizes tableCssInlineSizes(const style::ComputedStyle&, LayoutUnit borderPadding, bool isParallel);
// Merges what the cells say into the columns the col elements made: the single-column cells, then the spanning ones by
// increasing span (CSS Tables 3 §5.2 step "distribute").
void applyCellConstraintsToColumns(const std::vector<std::optional<TableCellInlineConstraint>>& cells,
                                   std::vector<TableColspanCell>& colspanCells, LayoutUnit inlineSpacing, bool isFixedLayout,
                                   TableColumns&);
// CSS Tables 3 §5.1: what is not for the columns: border and padding of the table and the border spacing between them.
LayoutUnit tableUndistributableInlineSpace(const TableColumns&, LayoutUnit borderPaddingSum, LayoutUnit inlineSpacing);
// CSS Tables 3 §5.1 GRIDMIN, GRIDMAX. With `isFixedPercentWidth` (table-layout: fixed and a percentage width, in a size
// computation) the table wants all it can get. Without `usesPercentContributions` (width: max-content, as measured) GRIDMAX is the
// sum of the columns' maximums.
MinMaxSizes tableGridInlineMinMax(const TableColumns&, LayoutUnit undistributable, bool isFixedLayout, bool isFixedPercentWidth,
                                  bool usesPercentContributions = true);
// CSS Tables 3 §5.3 and §5.2 (CSS 2.1 §17.5.2.1 for fixed layout): the used widths of the columns for a grid of this size.
std::vector<LayoutUnit> distributeTableInlineSize(LayoutUnit target, bool isFixedLayout, const TableColumns&);

// One row while its block size is being decided.
struct TableRowSizing {
  LayoutUnit blockSize;
  std::optional<float> percent;
  bool isConstrained = false, hasRowspanStart = false, isCollapsed = false;
};
struct TableSectionSizing {
  uint32_t firstRow = 0, rowCount = 0;
  LayoutUnit blockSize;
  std::optional<float> percent;
  bool isConstrained = false, isBody = false, needsRedistribution = false;
};
// CSS Tables 3 §5.4, and csswg-drafts#4418 for what it does not say: grows the rows [start, start + count) so that they and
// the spacing between them take `desiredBlockSize`. `isRowspanDistribution` when that is a spanning cell's demand, otherwise it
// is a row group's size. Percentage rows go by `percentBase`.
void distributeBlockSizeToRows(uint32_t start, uint32_t count, LayoutUnit desiredBlockSize, bool isRowspanDistribution,
                               LayoutUnit blockSpacing, LayoutUnit percentBase, std::vector<TableRowSizing>& rows);
// The table's block size over its row groups: percentage ones up to their percentage, then the auto bodies, and so on.
// Row groups that grew say needsRedistribution.
void distributeBlockSizeToSections(LayoutUnit tableGridBlockSize, LayoutUnit blockSpacing, std::vector<TableSectionSizing>&);

}  // namespace web::layout
