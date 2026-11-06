// Table layout (CSS Tables 3 §5, CSS 2.1 §17.5), after Blink's TableLayoutAlgorithm. In short:
//   1. the columns: what the cells and col elements say (cached, table_layout_algorithm.h);
//   2. the table's inline size and the used widths of the columns;
//   3. the rows: each cell is measured at the width of its columns in the Measure slot, without a block size, and the rows,
//      the spanning cells, the row groups and the table's own block size decide the rows' block sizes;
//   4. each cell is laid out at its final size, its contents moved by vertical-align, and the row, row group and column
//      fragments are built around that.
// A measuring pass of a table stops after step 3: only the size and baselines of its fragment are looked at. That keeps nested
// tables linear: a pass of a cell in the Measure slot sees the nested table's cells only in that slot. Deliberate deviations
// from the plain standard, all Chrome's and all measured: see the comments marked "as measured".
// Owned by layout-table.
#include "layout/table/table_layout_algorithm.h"

#include <algorithm>
#include <memory>

#include "dom/document.h"
#include "layout/fragment/box_fragment_builder.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/inline/lines/line_metrics.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "style/types/flex.h"

namespace web::layout {

namespace {

using style::EDisplay;

// --- Reading style -------------------------------------------------------------------------------------------------------

// CSS Tables 3 §6 table-layout: `fixed` applies when the table's inline size is not auto, and as measured not max-content either.
bool isFixedTableLayout(const style::ComputedStyle& s) {
  if (s.tableLayout() != style::ETableLayout::Fixed) return false;
  const style::Length& width = logicalWidthLength(s, LengthKind::Main);
  using T = style::Length::Type;
  return width.isSpecified() || width.type() == T::FitContent || width.type() == T::MinContent || width.type() == T::MinIntrinsic;
}

// border-spacing in the table's writing mode (CSS 2.1 §17.6.1), none with collapsed borders (§17.6.2).
LogicalSize tableBorderSpacing(const style::ComputedStyle& s) {
  if (s.borderCollapse() == style::EBorderCollapse::Collapse) return {};
  const style::LengthSize& spacing = s.borderSpacing();
  // As measured, whole pixels: Blink keeps it in a short.
  const LayoutUnit horizontal(static_cast<int>(spacing.width.value())), vertical(static_cast<int>(spacing.height.value()));
  return s.isHorizontalWritingMode() ? LogicalSize{horizontal, vertical} : LogicalSize{vertical, horizontal};
}

// CSS Tables 3 §7.1: with collapsed borders a table has half of the outer edges as its borders, and no padding (§5.1 as well).
BoxStrut tableBorders(const TableAlgorithmData& data, const BlockNode& node, const ConstraintSpace& space) {
  return data.collapsedBorders.isEnabled() ? data.collapsedBorders.tableBorders() : computeBorders(space, node);
}
BoxStrut tablePadding(const TableAlgorithmData& data, const BlockNode& node, const ConstraintSpace& space) {
  return data.collapsedBorders.isEnabled() ? BoxStrut() : computePadding(space, node.style());
}

// What a cell's borders are, in physical sides: CSS 2.1 §17.6.2 half of the winning edges, or its own.
PhysicalBoxStrut cellPhysicalBorders(const TableAlgorithmData& data, const TableCellSlot& cell, WritingDirectionMode tableDirection) {
  if (data.collapsedBorders.isEnabled()) return data.collapsedBorders.cellBorders(cell).toPhysical(tableDirection);
  return cell.box->borderWidths();
}

// CSS 2.1 §17.6.1.1 empty-cells applies in the separated borders model only.
bool hidesIfEmpty(const LayoutBox& cell, const TableAlgorithmData& data) {
  return cell.style().emptyCells() == style::EEmptyCells::Hide && !data.collapsedBorders.isEnabled();
}

enum class CellAlignment : uint8_t { Start, Baseline, Center, End };

// CSS 2.1 §17.5.4: vertical-align on a cell knows top, middle and bottom; the rest computes to baseline. CSS Align 3 §5.4:
// align-content applies to block containers and table cells, and goes first (as measured).
CellAlignment cellAlignmentOf(const style::ComputedStyle& s) {
  const style::ContentAlignment content = s.alignContent();
  if (!content.isNormal()) {
    switch (content.position) {
      case style::ContentPosition::Center: return CellAlignment::Center;
      case style::ContentPosition::Start: case style::ContentPosition::FlexStart: return CellAlignment::Start;
      case style::ContentPosition::End: case style::ContentPosition::FlexEnd: return CellAlignment::End;
      case style::ContentPosition::Baseline: return CellAlignment::Baseline;
      default: break;
    }
  }
  switch (verticalAlignOf(s)) {
    case VerticalAlign::Top: return CellAlignment::Start;
    case VerticalAlign::Middle: return CellAlignment::Center;
    case VerticalAlign::Bottom: return CellAlignment::End;
    default: return CellAlignment::Baseline;
  }
}

// CSS 2.1 §17.5.3: the height property of a cell is a minimum. min-height and max-height do nothing on a cell, as measured.
// Quirks §3.9 "the table cell height box sizing quirk": border-box whatever box-sizing says.
std::optional<LayoutUnit> cellSpecifiedBlockSize(const LayoutBox& cell, const style::ComputedStyle& s, bool isParallel, const BoxStrut& bp) {
  const style::Length& height = isParallel ? logicalHeightLength(s, LengthKind::Main) : logicalWidthLength(s, LengthKind::Main);
  if (!height.isSpecified() || height.hasPercent()) return std::nullopt;
  const LayoutUnit value = height.resolve(LayoutUnit());
  const LayoutUnit sum = isParallel ? bp.blockSum() : bp.inlineSum();
  const bool borderBox = s.boxSizing() == style::EBoxSizing::BorderBox || cell.view().document().inQuirksMode();
  return borderBox ? gfx::layoutMax(value, sum) : value.clampNegativeToZero() + sum;
}

// --- Columns (cached) ----------------------------------------------------------------------------------------------------

// CSS Tables 3 §5.2 "computing cell measures" for one cell: its min and max content, the width property. In fixed layout the
// content has no say in the minimum.
TableCellInlineConstraint cellInlineConstraint(const TableCellSlot& cell, const TableAlgorithmData& data, const ConstraintSpace& tableSpace,
                                               WritingDirectionMode tableDirection, bool isFixedLayout) {
  LayoutBox& box = *cell.box;
  const style::ComputedStyle& s = box.style();
  const WritingDirectionMode own(s.writingDirection());
  const bool isParallel = own.isHorizontal() == tableDirection.isHorizontal();
  ConstraintSpaceBuilder b(tableSpace, own, true);
  b.setAvailableSize({kIndefiniteSize, kIndefiniteSize});
  b.setPercentageResolutionSize({kIndefiniteSize, kIndefiniteSize});
  const PhysicalBoxStrut physicalBorders = cellPhysicalBorders(data, cell, tableDirection);
  b.setIsTableCell(true, physicalBorders, false);
  b.setCacheSlot(CacheSlot::Measure);
  if (!isParallel) {
    const gfx::LayoutSize icb = box.view().viewportSize();
    b.setOrthogonalFallbackInlineSize(tableDirection.isHorizontal() ? icb.height : icb.width);
  }
  const ConstraintSpace space = b.toConstraintSpace();
  const BlockNode node(&box);
  std::optional<MinMaxSizes> intrinsic;
  const auto contents = [&]() -> const MinMaxSizes& {
    if (!intrinsic) {
      intrinsic = isParallel ? node.computeIntrinsicSizes(MinMaxSizesType::Content, space).sizes
                             : node.computeMinMaxSizes(tableDirection.mode, MinMaxSizesType::Content, space).sizes;
    }
    return *intrinsic;
  };
  const LayoutUnit bp = physicalBorders.toLogical(tableDirection).inlineSum() +
                        computePadding(space, s).toPhysical(own).toLogical(tableDirection).inlineSum();
  const TableCssInlineSizes css = tableCssInlineSizes(s, bp, isParallel);
  TableCellInlineConstraint constraint;
  if (!isFixedLayout) {
    constraint.minInline = contents().minSize;
    // Quirks §3.8 "the table cell nowrap minimum width calculation quirk".
    if (css.inlineSize && box.view().document().inQuirksMode() && box.node() && box.node()->isElementNode() && !box.isPseudoElement() &&
        static_cast<const dom::Element*>(box.node())->hasAttribute(AtomicString("nowrap"))) {
      constraint.minInline = gfx::layoutMax(constraint.minInline, *css.inlineSize);
    }
  }
  LayoutUnit contentMax = css.inlineSize ? *css.inlineSize : contents().maxSize;
  if (css.maxInlineSize) {
    contentMax = gfx::layoutMin(contentMax, *css.maxInlineSize);
    constraint.minInline = gfx::layoutMin(constraint.minInline, *css.maxInlineSize);
  }
  if (css.minInlineSize) {
    contentMax = gfx::layoutMax(contentMax, *css.minInlineSize);
    constraint.minInline = gfx::layoutMax(constraint.minInline, *css.minInlineSize);
  }
  constraint.maxInline = gfx::layoutMax(contentMax, constraint.minInline);
  constraint.percent = css.percent;
  if (css.percent && isFixedLayout && s.boxSizing() == style::EBoxSizing::ContentBox) constraint.percentBorderPadding = bp;
  constraint.isConstrained = css.inlineSize.has_value();
  return constraint;
}

// CSS 2.1 §17.3: the columns from the col and colgroup elements. A col without a width takes its colgroup's, except in a table
// with fixed layout.
TableColumns columnsFromElements(const TableStructure& grid, bool isFixedLayout) {
  TableColumns columns;
  columns.reserve(grid.specifiedColumnCount);
  std::optional<TableColumn> group;
  const auto add = [&](const TableColumn& column, uint32_t span) {
    for (uint32_t i = 0; i < span && columns.size() < kMaxTableColumns; ++i) columns.push_back(column);
  };
  for (const TableColumnSlot& slot : grid.columnSlots) {
    if (slot.isGroup) {
      group = createTableColumn(slot.box->style(), std::nullopt, isFixedLayout);
      if (!slot.hasChildren) add(*group, slot.span);
      continue;
    }
    add(createTableColumn(slot.box->style(), !isFixedLayout && slot.group && group ? group->maxInline : std::nullopt, isFixedLayout), slot.span);
  }
  return columns;
}

// The caption's contribution to the table's width (CSS Tables 3 §5.1 CAPMIN).
LayoutUnit captionMinInlineSize(const TableStructure& grid, const ConstraintSpace& tableSpace, WritingDirectionMode wd) {
  LayoutUnit result;
  for (LayoutBox* caption : grid.captions) {
    const style::ComputedStyle& s = caption->style();
    ConstraintSpaceBuilder b(tableSpace, WritingDirectionMode(s.writingDirection()), true);
    b.setAvailableSize({kIndefiniteSize, kIndefiniteSize});
    b.setPercentageResolutionSize({kIndefiniteSize, kIndefiniteSize});
    const MinMaxSizesResult sizes = BlockNode(caption).computeMinMaxSizes(wd.mode, MinMaxSizesType::Content, b.toConstraintSpace());
    result = gfx::layoutMax(result, sizes.sizes.minSize + computeMarginsInContainer(s, LayoutUnit(), wd).inlineSum());
  }
  return result;
}

// GRIDMIN and GRIDMAX with the table's own borders and padding, and CAPMIN.
MinMaxSizes tableMinMaxInlineSizes(const TableAlgorithmData& data, const BlockNode& node, const ConstraintSpace& space, bool forSizeOfContainer) {
  const style::ComputedStyle& s = node.style();
  const LayoutUnit bp = (tableBorders(data, node, space) + tablePadding(data, node, space)).inlineSum();
  const LogicalSize spacing = tableBorderSpacing(s);
  const LayoutUnit undistributable = tableUndistributableInlineSpace(data.columns, bp, spacing.inlineSize);
  const bool isFixedPercentWidth = forSizeOfContainer && data.isFixedLayout && logicalWidthLength(s, LengthKind::Main).hasPercent();
  const bool usesPercentContributions = logicalWidthLength(s, LengthKind::Main).type() != style::Length::Type::MaxContent;
  MinMaxSizes sizes = tableGridInlineMinMax(data.columns, undistributable, data.isFixedLayout, isFixedPercentWidth, usesPercentContributions);
  sizes.encompass({data.captionMinInlineSize, data.captionMinInlineSize});
  return sizes;
}

// Brings the box's TableAlgorithmData up to date (table_layout_algorithm.h says when it is).
TableAlgorithmData& ensureTableData(const BlockNode& node, const ConstraintSpace& space) {
  LayoutBox& box = *node.box();
  auto* data = dynamic_cast<TableAlgorithmData*>(box.algorithmData());
  // BlockNode::computeIntrinsicSizes also writes that cache from an aspect ratio, without coming here: it says so.
  const std::optional<MinMaxSizesResult>& cached = box.cachedMinMaxSizes(MinMaxSizesType::Content);
  if (data && cached && !cached->dependsOnBlockConstraints) return *data;
  if (!data) {
    auto fresh = std::make_unique<TableAlgorithmData>();
    data = fresh.get();
    box.setAlgorithmData(std::move(fresh));
  }
  const style::ComputedStyle& s = box.style();
  const WritingDirectionMode wd = space.writingDirection();
  data->isFixedLayout = isFixedTableLayout(s);
  data->structure.build(box, data->isFixedLayout);
  const TableStructure& grid = data->structure;
  data->columns = columnsFromElements(grid, data->isFixedLayout);

  // Which columns a table has decides the collapsed borders, which go into the cells' measures: first the count.
  const auto columnCountFromElements = [&] {
    if (data->columns.size() <= grid.cellColumnCount) return static_cast<size_t>(grid.cellColumnCount);
    size_t keep = data->columns.size();
    while (keep > grid.cellColumnCount && data->columns[keep - 1].isMergeable) --keep;
    return keep;
  };
  data->collapsedBorders.build(box, grid, static_cast<uint32_t>(columnCountFromElements()), wd);

  const LogicalSize spacing = tableBorderSpacing(s);
  std::vector<std::optional<TableCellInlineConstraint>> cellConstraints(grid.cellColumnCount);
  std::vector<TableColspanCell> colspanCells;
  bool isFirstSection = true;
  for (const TableSectionSlot& section : grid.sections) {
    if (section.rowCount == 0) continue;
    for (uint32_t r = section.firstRow; r < section.firstRow + section.rowCount; ++r) {
      const TableRowSlot& row = grid.rows[r];
      // CSS 2.1 §17.5.2.1: only the first row counts in fixed layout.
      const bool isIgnored = data->isFixedLayout && (!isFirstSection || r != section.firstRow);
      if (isIgnored) continue;
      for (uint32_t i = row.firstCell; i < row.firstCell + row.cellCount; ++i) {
        const TableCellSlot& cell = grid.cells[i];
        const TableCellInlineConstraint constraint = cellInlineConstraint(cell, *data, space, wd, data->isFixedLayout);
        if (cell.colspan == 1) {
          std::optional<TableCellInlineConstraint>& slot = cellConstraints[cell.column];
          if (slot) slot->encompass(constraint);
          else slot = constraint;
        } else {
          colspanCells.push_back({constraint, cell.column, cell.colspan});
          // A cell starts here: as measured, that alone keeps the column from merging into its neighbours.
          if (!data->isFixedLayout && !cellConstraints[cell.column]) cellConstraints[cell.column] = TableCellInlineConstraint();
        }
      }
    }
    isFirstSection = false;
  }
  applyCellConstraintsToColumns(cellConstraints, colspanCells, spacing.inlineSize, data->isFixedLayout, data->columns);
  data->captionMinInlineSize = captionMinInlineSize(grid, space, wd);

  // The table's intrinsic sizes are the mark that all this is good: see the class comment.
  const LayoutUnit styleBp = (computeBorders(space, node) + computePadding(space, s)).inlineSum();
  MinMaxSizes contents = tableMinMaxInlineSizes(*data, node, space, true);
  contents += -styleBp;
  box.setCachedMinMaxSizes(MinMaxSizesType::Content, {contents, false});
  box.clearIntrinsicSizesDirty();
  return *data;
}

// --- Column locations ----------------------------------------------------------------------------------------------------

struct ColumnLocation {
  LayoutUnit offset, size;  // from the inline start of the table's border box
  bool isCollapsed = false;
  LayoutUnit end() const { return offset + size; }
};

// CSS Tables 3 §5.3. Merged and collapsed columns have no spacing on either side. `end` is where the last spacing ends.
std::vector<ColumnLocation> computeColumnLocations(const TableColumns& columns, const std::vector<LayoutUnit>& sizes, LayoutUnit gridStart,
                                                   LayoutUnit spacing, LayoutUnit& end) {
  std::vector<ColumnLocation> locations(columns.size());
  LayoutUnit offset = gridStart + spacing;
  bool isFirst = true;
  for (size_t i = 0; i < columns.size(); ++i) {
    ColumnLocation& location = locations[i];
    if (columns[i].isCollapsed || columns[i].isMergeable) {
      location.offset = offset;
      location.isCollapsed = columns[i].isCollapsed;
      continue;
    }
    if (!isFirst) offset += spacing;
    isFirst = false;
    location.offset = offset;
    location.size = sizes[i];
    offset += location.size;
  }
  end = offset + spacing;
  return locations;
}

// --- Rows ------------------------------------------------------------------------------------------------------------------

// What a pass of a cell gives its row.
struct CellMetrics {
  LayoutUnit blockSize;   // of the cell, along the table's block axis
  LayoutUnit baseline;    // of its contents where they start, in the cell
  LayoutUnit intrinsic;   // how much the contents take, along the cell's block axis
  LayoutUnit available;   // how much there is for that
  CellAlignment alignment = CellAlignment::Baseline;
  bool isParallel = true, hasContent = false;
  bool hasRestrictedChild = false;  // measured without what restrictedScrollerContribution says
};

LayoutUnit cellContentShift(const CellMetrics& cell) {
  // CSS Align 3 §4.3 `safe`: contents are not moved out of the cell at the start.
  const LayoutUnit free = (cell.available - cell.intrinsic).clampNegativeToZero();
  switch (cell.alignment) {
    case CellAlignment::Center: return free / 2;
    case CellAlignment::End: return free;
    default: return LayoutUnit();
  }
}

// CSS 2.1 §17.5.3: the baseline of a row is the one its baseline-aligned cells share, as far down as the lowest needs. Blink's
// RowBaselineTabulator: a spanning cell has a say in that but not in what comes below the baseline. Without such cells it is the end
// of the row (as measured, whatever the other cells have), and for a row without any cell its start.
class RowBaselineTabulator {
 public:
  void processCell(const CellMetrics& cell, bool isRowspanned) {
    hasCells_ = true;
    if (!cell.hasContent || cell.alignment != CellAlignment::Baseline || !cell.isParallel) return;
    maxAscent_ = gfx::layoutMax(maxAscent_.value_or(LayoutUnit::min()), cell.baseline);
    // Below the baseline counts what the contents take, not the size the height property gives the cell (as measured).
    if (!isRowspanned) maxDescent_ = gfx::layoutMax(maxDescent_.value_or(LayoutUnit::min()), cell.intrinsic - cell.baseline);
  }
  LayoutUnit rowBlockSize(LayoutUnit maxCellBlockSize) const {
    if (maxAscent_ && maxDescent_) return gfx::layoutMax(maxCellBlockSize, *maxAscent_ + *maxDescent_);
    return maxCellBlockSize;
  }
  LayoutUnit baseline(LayoutUnit rowBlockSize) const {
    if (maxAscent_) return *maxAscent_;
    return hasCells_ ? rowBlockSize : LayoutUnit();
  }

 private:
  std::optional<LayoutUnit> maxAscent_, maxDescent_;
  bool hasCells_ = false;
};

// CSS 2.1 §17.5.3 for a cell with no line or row inside: the end of its content box.
LayoutUnit cellBaselineIn(const PhysicalBoxFragment& fragment, LayoutUnit intrinsic, WritingDirectionMode own, LayoutUnit shift) {
  if (fragment.firstBaseline()) return *fragment.firstBaseline() - shift;
  return intrinsic - (fragment.borders().toLogical(own).blockEnd + fragment.padding().toLogical(own).blockEnd);
}

// CSS Tables 3 §5.4 "row layout": in a table with a block size of its own, a child of a cell that scrolls and has a percentage block
// size contributes nothing to the row. Blink has a mode of the constraint space for this measuring pass. Here the pass measures as
// usual, percentages being of nothing, and this takes it off again: margins stay and what comes after moves up, which is the same
// for a block size that does not depend on what comes before.
LayoutUnit restrictedScrollerContribution(const PhysicalBoxFragment& cellFragment, WritingDirectionMode own) {
  LayoutUnit contribution;
  for (const PhysicalFragmentLink& link : cellFragment.children()) {
    const LayoutObject* object = link.fragment->isBox() ? link.fragment->layoutObject() : nullptr;
    if (!object || !object->isBox() || object->isOutOfFlowPositioned() || object->isFloating()) continue;
    const style::ComputedStyle& s = object->style();
    const style::EOverflow overflow = own.isHorizontal() ? s.overflowY() : s.overflowX();
    if ((overflow != style::EOverflow::Auto && overflow != style::EOverflow::Scroll) || !logicalHeightLength(s, LengthKind::Main).hasPercent()) continue;
    const auto& child = static_cast<const PhysicalBoxFragment&>(*link.fragment);
    contribution += toLogicalSize(child.size(), own.mode).blockSize - child.borders().toLogical(own).blockSum() - child.padding().toLogical(own).blockSum();
  }
  return contribution;
}

CellMetrics cellMetricsFrom(const LayoutResult& result, const LayoutBox& cell, WritingDirectionMode tableDirection,
                            std::optional<LayoutUnit> specifiedBlockSize, LayoutUnit shift, bool isRestrictedMeasure = false) {
  const PhysicalBoxFragment& fragment = result.fragment();
  const style::ComputedStyle& s = cell.style();
  const WritingDirectionMode own = result.constraintSpace().writingDirection();
  CellMetrics metrics;
  metrics.isParallel = own.mode == tableDirection.mode;
  metrics.intrinsic = result.intrinsicBlockSize();
  if (isRestrictedMeasure) {
    const LayoutUnit contribution = restrictedScrollerContribution(fragment, own);
    metrics.intrinsic -= contribution;
    metrics.hasRestrictedChild = contribution != LayoutUnit();
  }
  metrics.available = toLogicalSize(fragment.size(), own.mode).blockSize;
  metrics.alignment = cellAlignmentOf(s);
  metrics.hasContent = !fragment.children().empty();
  metrics.baseline = cellBaselineIn(fragment, metrics.intrinsic, own, shift);
  if (own.isHorizontal() == tableDirection.isHorizontal()) {
    metrics.blockSize = gfx::layoutMax(metrics.intrinsic, specifiedBlockSize.value_or(LayoutUnit()));
  } else {
    metrics.blockSize = gfx::layoutMax(toLogicalSize(fragment.size(), tableDirection.mode).blockSize, specifiedBlockSize.value_or(LayoutUnit()));
  }
  return metrics;
}

// --- The algorithm ---------------------------------------------------------------------------------------------------------

class TableLayouter {
 public:
  TableLayouter(const BlockNode& node, const ConstraintSpace& space, TableAlgorithmData& data)
      : node_(node), box_(*node.box()), space_(space), style_(node.style()), wd_(space.writingDirection()), data_(data),
        grid_(data.structure), builder_(node, space, wd_) {
    borders_ = tableBorders(data, node, space);
    padding_ = tablePadding(data, node, space);
    bp_ = borders_ + padding_;
    styleSpacing_ = tableBorderSpacing(style_);
    // As measured, border spacing is around and between what is there: without columns the row groups get none.
    if (!data.columns.empty()) spacing_ = styleSpacing_;
    isBlockSizeSpecified_ = !logicalHeightLength(style_, LengthKind::Main).isAuto();
  }
  RefPtr<const LayoutResult> run();

 private:
  void computeInlineSizes();
  void layoutCaptions();
  ConstraintSpace cellSpace(const TableCellSlot&, LayoutUnit blockSize, bool isMeasure) const;
  LayoutUnit cellInlineSize(const TableCellSlot&) const;
  void measureRows();
  void measureSection(const TableSectionSlot&, uint32_t sectionIndex);
  void collapseRows();
  void distributeTableBlockSize();
  LayoutUnit cellFinalBlockSize(const TableCellSlot&) const;
  void placeTable();
  RefPtr<const LayoutResult> buildColumnFragment(const TableColumnSlot&, LayoutUnit inlineSize, LayoutUnit blockSize, BoxFragmentBuilder* parent,
                                                 LogicalOffset offset);
  void addColumnFragments(LayoutUnit gridBlockStart, LayoutUnit gridBlockSize);
  void addSectionFragment(uint32_t sectionIndex, LayoutUnit blockOffset);
  RefPtr<const LayoutResult> layoutRow(uint32_t rowIndex, LayoutUnit blockSize, std::optional<LayoutUnit>* baselineOut);
  LayoutUnit rowBaselineFromMeasure(uint32_t rowIndex) const;
  RefPtr<const LayoutResult> layoutFinalCell(const TableCellSlot&, CellMetrics&);
  std::unique_ptr<TableFragmentData> fragmentData(const std::vector<LayoutUnit>& rowOffsets, PhysicalSize size) const;
  void addCaption(LayoutBox&);
  bool isMeasuring() const { return space_.cacheSlot() == CacheSlot::Measure; }

  struct CaptionPlacement {
    LayoutBox* box = nullptr;
    RefPtr<const LayoutResult> result;
    BoxStrut margins;
    bool isBottom = false;
  };

  BlockNode node_;
  LayoutBox& box_;
  const ConstraintSpace& space_;
  const style::ComputedStyle& style_;
  WritingDirectionMode wd_;
  TableAlgorithmData& data_;
  const TableStructure& grid_;
  BoxFragmentBuilder builder_;
  BoxStrut borders_, padding_, bp_;
  LogicalSize spacing_, styleSpacing_;
  LayoutUnit tableInlineSize_, gridInlineSize_, gridContentInlineSize_;
  bool isBlockSizeSpecified_ = false;
  std::vector<ColumnLocation> locations_;
  std::vector<CaptionPlacement> captions_;
  LayoutUnit topCaptionsSize_, bottomCaptionsSize_;
  std::vector<TableRowSizing> rows_;
  std::vector<TableSectionSizing> sections_;
  std::vector<CellMetrics> cellMetrics_;
  LayoutUnit gridBlockSize_;  // between the table's padding edges
  std::vector<LayoutUnit> rowOffsets_;
  std::optional<LayoutUnit> firstBaseline_, lastBaseline_;
};

void TableLayouter::computeInlineSizes() {
  const TableColumns& columns = data_.columns;
  const LayoutUnit undistributable = tableUndistributableInlineSpace(columns, bp_.inlineSum(), styleSpacing_.inlineSize);
  // CSS Tables 3 §5.1: the used width of the table is the greater of the specified or fit-content width, CAPMIN and GRIDMIN.
  LayoutUnit assignable;
  const MinMaxSizes minMax = tableMinMaxInlineSizes(data_, node_, space_, false);
  if (space_.isFixedInlineSize()) {
    assignable = (space_.availableSize().inlineSize - undistributable).clampNegativeToZero();
  } else {
    LayoutUnit used = computeInlineSizeForFragment(space_, node_, bp_, &minMax);
    used = gfx::layoutMin(gfx::layoutMax(used, minMax.minSize), gfx::layoutMax(kTableMaxInlineSize, minMax.minSize));
    assignable = (used - undistributable).clampNegativeToZero();
  }
  const std::vector<LayoutUnit> sizes = distributeTableInlineSize(assignable, data_.isFixedLayout, columns);
  LayoutUnit end;
  locations_ = computeColumnLocations(columns, sizes, bp_.inlineStart, spacing_.inlineSize, end);
  if (!columns.empty()) {
    tableInlineSize_ = end + bp_.inlineEnd;
    if (space_.isFixedInlineSize()) tableInlineSize_ = space_.availableSize().inlineSize;
  } else {
    // As measured, a table without columns is as wide as its width, min-width or fixed size say, otherwise as its captions and
    // borders and padding need.
    const bool isSized = space_.isFixedInlineSize() || !logicalWidthLength(style_, LengthKind::Main).isAuto() ||
                         !logicalWidthLength(style_, LengthKind::Min).isAuto();
    tableInlineSize_ = isSized ? assignable + undistributable : gfx::layoutMax(bp_.inlineSum(), data_.captionMinInlineSize);
  }
  gridInlineSize_ = (tableInlineSize_ - bp_.inlineSum()).clampNegativeToZero();
  gridContentInlineSize_ = (gridInlineSize_ - spacing_.inlineSize * 2).clampNegativeToZero();
}

// CSS 2.1 §17.4: captions are as wide as the table's border box (margins off that) and stacked outside the grid. Their margins
// add up, as nothing collapses across boxes that are new formatting contexts.
void TableLayouter::layoutCaptions() {
  const LogicalSize available{tableInlineSize_, kIndefiniteSize};
  for (LayoutBox* caption : grid_.captions) {
    const style::ComputedStyle& s = caption->style();
    const WritingDirectionMode own(s.writingDirection());
    ConstraintSpaceBuilder b(space_, own, true);
    if (own.isHorizontal() != wd_.isHorizontal()) {
      b.setOrthogonalFallbackInlineSize(orthogonalFallbackInlineSize(style_, *caption));
      b.setBlockAutoBehavior(AutoSizeBehavior::StretchImplicit);
    } else {
      b.setInlineAutoBehavior(AutoSizeBehavior::StretchImplicit);
    }
    b.setAvailableSize(available);
    b.setPercentageResolutionSize(available);
    const ConstraintSpace captionSpace = b.toConstraintSpace();
    CaptionPlacement placement;
    placement.box = caption;
    placement.result = BlockNode(caption).layout(captionSpace);
    placement.margins = computeMarginsInContainer(s, tableInlineSize_, wd_);
    const LogicalSize size = toLogicalSize(placement.result->fragment().size(), wd_.mode);
    resolveInlineAutoMargins(s, style_, wd_, tableInlineSize_, size.inlineSize, placement.margins);
    placement.isBottom = s.captionSide() == style::ECaptionSide::Bottom;
    (placement.isBottom ? bottomCaptionsSize_ : topCaptionsSize_) += size.blockSize + placement.margins.blockSum();
    captions_.push_back(std::move(placement));
  }
}

LayoutUnit TableLayouter::cellInlineSize(const TableCellSlot& cell) const {
  const uint32_t end = cell.endColumn(static_cast<uint32_t>(locations_.size()));
  return locations_[end - 1].end() - locations_[cell.column].offset;
}

// CSS Tables 3 §5.4: the cell's space. Measuring it has no block size.
ConstraintSpace TableLayouter::cellSpace(const TableCellSlot& cell, LayoutUnit blockSize, bool isMeasure) const {
  const style::ComputedStyle& s = cell.box->style();
  const WritingDirectionMode own(s.writingDirection());
  ConstraintSpaceBuilder b(space_, own, true);
  const bool isParallel = own.isHorizontal() == wd_.isHorizontal();
  if (!isParallel) {
    const gfx::LayoutSize icb = cell.box->view().viewportSize();
    b.setOrthogonalFallbackInlineSize(wd_.isHorizontal() ? icb.height : icb.width);
  }
  const LayoutUnit inlineSize = cellInlineSize(cell);
  b.setAvailableSize({inlineSize, blockSize});
  // As measured, a percentage of padding on a cell is of the grid without the border spacing at its ends.
  b.setPercentageResolutionSize({gridContentInlineSize_, blockSize});
  b.setIsFixedInlineSize(true);
  if (blockSize != kIndefiniteSize) b.setIsFixedBlockSize(true);
  // As measured: what is in a cell is measured with its percentages of nothing. At the cell's final size they go by that size if
  // the cell has a block size of its own, or the table has one and it made the cell larger than it was measured.
  bool isInitialBlockSizeIndefinite = true;
  if (!isMeasure) {
    const style::Length& height = isParallel ? logicalHeightLength(s, LengthKind::Main) : logicalWidthLength(s, LengthKind::Main);
    const bool hasFixedBlockSize = height.isSpecified() && !height.hasPercent();
    const CellMetrics& measured = cellMetrics_[static_cast<size_t>(&cell - grid_.cells.data())];
    const bool hasGrown = blockSize != measured.blockSize || measured.hasRestrictedChild;
    isInitialBlockSizeIndefinite = !hasFixedBlockSize && !(isBlockSizeSpecified_ && hasGrown);
  }
  b.setIsInitialBlockSizeIndefinite(isInitialBlockSizeIndefinite);
  b.setIsTableCell(true, cellPhysicalBorders(data_, cell, wd_), hidesIfEmpty(*cell.box, data_));
  b.setCacheSlot(isMeasure ? CacheSlot::Measure : space_.cacheSlot());
  const uint32_t end = cell.endColumn(static_cast<uint32_t>(locations_.size()));
  // CSS 2.1 §17.5.5: what is in a collapsed row or column does not show.
  if (isCollapsedRow(grid_, grid_.rows[cell.row]) || (end == cell.column + 1 && locations_[cell.column].isCollapsed)) b.setIsHiddenForPaint(true);
  return b.toConstraintSpace();
}

// CSS Tables 3 §5.4 "row layout": what each row needs by its cells, then what spanning cells need of the rows they span, then
// the row group's own height (Blink's ComputeSectionMinimumRowBlockSizes).
void TableLayouter::measureSection(const TableSectionSlot& section, uint32_t) {
  struct RowspanCell {
    uint32_t startRow, span;
    LayoutUnit blockSize;
  };
  std::vector<RowspanCell> rowspanCells;
  for (uint32_t r = section.firstRow; r < section.firstRow + section.rowCount; ++r) {
    const TableRowSlot& row = grid_.rows[r];
    TableRowSizing& sizing = rows_[r];
    const style::ComputedStyle& rowStyle = row.box->style();
    const style::Length& rowHeight = logicalHeightLength(rowStyle, LengthKind::Main);
    LayoutUnit maxCellBlockSize;
    RowBaselineTabulator tabulator;
    for (uint32_t i = row.firstCell; i < row.firstCell + row.cellCount; ++i) {
      const TableCellSlot& cell = grid_.cells[i];
      const ConstraintSpace space = cellSpace(cell, kIndefiniteSize, true);
      const RefPtr<const LayoutResult> result = BlockNode(cell.box).layout(space);
      const style::ComputedStyle& s = cell.box->style();
      const WritingDirectionMode own = space.writingDirection();
      const bool isParallel = own.isHorizontal() == wd_.isHorizontal();
      const BoxStrut bp = computeBorders(space, BlockNode(cell.box)) + computePadding(space, s);
      const std::optional<LayoutUnit> specified = cellSpecifiedBlockSize(*cell.box, s, isParallel, bp);
      const CellMetrics metrics = cellMetricsFrom(*result, *cell.box, wd_, specified, LayoutUnit(), isBlockSizeSpecified_ || specified.has_value());
      const bool isRowspanned = cell.rowspan > 1;
      tabulator.processCell(metrics, isRowspanned);
      if (isRowspanned) {
        rowspanCells.push_back({r, cell.rowspan, metrics.blockSize});
        sizing.hasRowspanStart = true;
      } else {
        maxCellBlockSize = gfx::layoutMax(maxCellBlockSize, metrics.blockSize);
        const style::Length& height = isParallel ? logicalHeightLength(s, LengthKind::Main) : logicalWidthLength(s, LengthKind::Main);
        if (height.isPercent()) sizing.percent = std::max(sizing.percent.value_or(0.f), height.value());
        else if (height.isSpecified() && !height.hasPercent()) sizing.isConstrained = true;
      }
      cellMetrics_[i] = metrics;
    }
    sizing.blockSize = tabulator.rowBlockSize(maxCellBlockSize);
    if (rowHeight.isPercent()) {
      sizing.percent = std::max(sizing.percent.value_or(0.f), rowHeight.value());
    } else if (rowHeight.isSpecified() && !rowHeight.hasPercent()) {
      sizing.blockSize = gfx::layoutMax(sizing.blockSize, rowHeight.resolve(LayoutUnit()));
      sizing.isConstrained = true;
    }
  }
  // Spanning cells, the shorter spans first.
  std::stable_sort(rowspanCells.begin(), rowspanCells.end(), [](const RowspanCell& a, const RowspanCell& b) {
    return a.span != b.span ? a.span < b.span : a.startRow < b.startRow;
  });
  for (const RowspanCell& cell : rowspanCells)
    distributeBlockSizeToRows(cell.startRow, cell.span, cell.blockSize, true, spacing_.blockSize, kIndefiniteSize, rows_);
}

void TableLayouter::collapseRows() {
  for (uint32_t r = 0; r < rows_.size(); ++r) {
    if (!isCollapsedRow(grid_, grid_.rows[r])) continue;
    rows_[r].blockSize = LayoutUnit();
    rows_[r].isCollapsed = true;
  }
}

void TableLayouter::measureRows() {
  rows_.assign(grid_.rows.size(), {});
  cellMetrics_.assign(grid_.cells.size(), {});
  sections_.reserve(grid_.sections.size());
  uint32_t sectionIndex = 0;
  LayoutUnit minimal;
  int sectionsWithRows = 0;
  for (const TableSectionSlot& section : grid_.sections) {
    measureSection(section, sectionIndex++);
    const auto sum = [&] {
      LayoutUnit total;
      bool isFirst = true;
      for (uint32_t r = section.firstRow; r < section.firstRow + section.rowCount; ++r) {
        if (!isCollapsedRow(grid_, grid_.rows[r])) {
          if (!isFirst) total += spacing_.blockSize;
          isFirst = false;
          total += rows_[r].blockSize;
        }
      }
      return total;
    };
    TableSectionSizing sizing;
    sizing.firstRow = section.firstRow;
    sizing.rowCount = section.rowCount;
    sizing.isBody = section.isBody;
    sizing.blockSize = sum();
    // A row group's own height: its rows take it, the percentages of them going by it.
    const style::Length& height = logicalHeightLength(section.box->style(), LengthKind::Main);
    if (height.isPercent()) sizing.percent = height.value();
    sizing.isConstrained = height.isFixed() || height.isPercent();
    if (height.isFixed()) {
      const LayoutUnit fixed(height.value());
      if (fixed > sizing.blockSize) {
        if (section.rowCount > 0) {
          for (uint32_t r = section.firstRow; r < section.firstRow + section.rowCount; ++r)
            if (isCollapsedRow(grid_, grid_.rows[r])) rows_[r].isCollapsed = true;
          distributeBlockSizeToRows(section.firstRow, section.rowCount, fixed, false, spacing_.blockSize, fixed, rows_);
        }
        sizing.blockSize = fixed;
      }
    }
    minimal += sizing.blockSize;
    if (section.rowCount > 0) ++sectionsWithRows;
    sections_.push_back(sizing);
  }
  collapseRows();
  for (TableSectionSizing& sizing : sections_) {
    LayoutUnit total;
    bool isFirst = true;
    for (uint32_t r = sizing.firstRow; r < sizing.firstRow + sizing.rowCount; ++r) {
      if (!rows_[r].isCollapsed) {
        if (!isFirst) total += spacing_.blockSize;
        isFirst = false;
        total += rows_[r].blockSize;
      }
    }
    if (sizing.rowCount > 0) minimal += total - sizing.blockSize;
    if (sizing.rowCount > 0) sizing.blockSize = gfx::layoutMax(total, logicalHeightLength(grid_.sections[&sizing - sections_.data()].box->style(), LengthKind::Main).isFixed() ? sizing.blockSize : total);
  }
  gridBlockSize_ = minimal + (sectionsWithRows > 0 ? spacing_.blockSize * (sectionsWithRows + 1) : LayoutUnit());
}

// CSS Tables 3 §5.4: the table's block size, from `height` and friends or from a flex or grid container, without the captions
// (as measured, and the caption is not part of the grid box anyway). Rows do not shrink for it.
void TableLayouter::distributeTableBlockSize() {
  const LayoutUnit minimalGrid = gridBlockSize_;
  LayoutUnit wanted;
  if (space_.isFixedBlockSize()) {
    wanted = space_.availableSize().blockSize - topCaptionsSize_ - bottomCaptionsSize_ - bp_.blockSum();
  } else if (grid_.sections.empty() && box_.view().document().inQuirksMode()) {
    return;  // Quirks §3.10 "the collapsing table quirk": a table without row groups does not have the height it says.
  } else {
    wanted = computeBlockSizeForFragment(space_, node_, bp_, minimalGrid + bp_.blockSum(), tableInlineSize_) - bp_.blockSum();
  }
  gridBlockSize_ = gfx::layoutMax(minimalGrid, wanted);
  if (gridBlockSize_ <= minimalGrid) return;
  distributeBlockSizeToSections(gridBlockSize_, styleSpacing_.blockSize, sections_);
  for (TableSectionSizing& sizing : sections_) {
    if (!sizing.needsRedistribution) continue;
    distributeBlockSizeToRows(sizing.firstRow, sizing.rowCount, sizing.blockSize, false, spacing_.blockSize, sizing.blockSize, rows_);
  }
}

LayoutUnit TableLayouter::cellFinalBlockSize(const TableCellSlot& cell) const {
  LayoutUnit size = rows_[cell.row].blockSize;
  for (uint32_t r = cell.row + 1; r < cell.row + cell.rowspan; ++r) {
    if (!rows_[r].isCollapsed) size += spacing_.blockSize;
    size += rows_[r].blockSize;
  }
  return size;
}

RefPtr<const LayoutResult> TableLayouter::layoutFinalCell(const TableCellSlot& cell, CellMetrics& metrics) {
  const ConstraintSpace space = cellSpace(cell, cellFinalBlockSize(cell), false);
  const BlockNode node(cell.box);
  RefPtr<const LayoutResult> result = node.layout(space);
  const auto* shiftData = dynamic_cast<const TableCellAlgorithmData*>(cell.box->algorithmData());
  const LayoutUnit shift = shiftData ? shiftData->appliedShift : LayoutUnit();
  const CellMetrics finalMetrics = cellMetricsFrom(*result, *cell.box, wd_, std::nullopt, shift);
  // tableCellSlot() goes by this.
  auto* cellData = dynamic_cast<TableCellAlgorithmData*>(cell.box->algorithmData());
  if (!cellData) {
    auto created = std::make_unique<TableCellAlgorithmData>();
    cellData = created.get();
    cell.box->setAlgorithmData(std::move(created));
  }
  cellData->slotIndex = static_cast<uint32_t>(&cell - grid_.cells.data());
  metrics.blockSize = finalMetrics.blockSize;
  metrics.baseline = finalMetrics.baseline;
  metrics.intrinsic = finalMetrics.intrinsic;
  metrics.available = finalMetrics.available;
  metrics.hasContent = finalMetrics.hasContent;
  return result;
}

// The row's cells at their final sizes, their contents moved where vertical-align says (CSS 2.1 §17.5.3).
RefPtr<const LayoutResult> TableLayouter::layoutRow(uint32_t rowIndex, LayoutUnit blockSize, std::optional<LayoutUnit>* baselineOut) {
  const TableRowSlot& row = grid_.rows[rowIndex];
  const bool isCollapsed = rows_[rowIndex].isCollapsed;
  ConstraintSpaceBuilder b(space_, wd_, true);
  b.setAvailableSize({gridContentInlineSize_, blockSize});
  b.setPercentageResolutionSize({gridContentInlineSize_, blockSize});
  b.setIsFixedInlineSize(true);
  b.setIsFixedBlockSize(true);
  if (isCollapsed) b.setIsHiddenForPaint(true);
  const ConstraintSpace rowSpace = b.toConstraintSpace();
  BoxFragmentBuilder builder(BlockNode(row.box), rowSpace, wd_);
  builder.setInlineSize(gridContentInlineSize_);
  builder.setFragmentBlockSize(blockSize);
  builder.setIntrinsicBlockSize(blockSize);
  std::vector<RefPtr<const LayoutResult>> results(row.cellCount);
  for (uint32_t i = 0; i < row.cellCount; ++i) {
    const TableCellSlot& cell = grid_.cells[row.firstCell + i];
    results[i] = layoutFinalCell(cell, cellMetrics_[row.firstCell + i]);
  }
  RowBaselineTabulator tabulator;
  for (uint32_t i = 0; i < row.cellCount; ++i) {
    const TableCellSlot& cell = grid_.cells[row.firstCell + i];
    tabulator.processCell(cellMetrics_[row.firstCell + i], cell.rowspan > 1);
  }
  const LayoutUnit rowBaseline = tabulator.baseline(blockSize);
  const LayoutUnit rowStart = bp_.inlineStart + spacing_.inlineSize;
  for (uint32_t i = 0; i < row.cellCount; ++i) {
    const TableCellSlot& cell = grid_.cells[row.firstCell + i];
    const CellMetrics& metrics = cellMetrics_[row.firstCell + i];
    const bool isBaselineAligned = metrics.alignment == CellAlignment::Baseline && metrics.isParallel;
    const LayoutUnit wanted = isBaselineAligned ? (metrics.hasContent ? rowBaseline - metrics.baseline : LayoutUnit()) : cellContentShift(metrics);
    results[i] = moveTableCellContents(BlockNode(cell.box), *results[i], wanted);
    const LogicalOffset relative = computeRelativeOffset(cell.box->style(), wd_, {gridContentInlineSize_, blockSize});
    builder.addResult(*results[i], LogicalOffset{locations_[cell.column].offset - rowStart, LayoutUnit()} + relative, nullptr, relative);
  }
  builder.setBaselines(rowBaseline, rowBaseline);
  *baselineOut = rowBaseline;
  RefPtr<const LayoutResult> result = builder.toBoxFragment();
  row.box->setLayoutResult(result, 0);
  row.box->clearNeedsLayout();
  return result;
}

// CSS 2.1 §17.5.3: the row's baseline by the measures alone, for a measuring pass.
LayoutUnit TableLayouter::rowBaselineFromMeasure(uint32_t rowIndex) const {
  const TableRowSlot& row = grid_.rows[rowIndex];
  const LayoutUnit blockSize = rows_[rowIndex].blockSize;
  RowBaselineTabulator tabulator;
  for (uint32_t i = row.firstCell; i < row.firstCell + row.cellCount; ++i) tabulator.processCell(cellMetrics_[i], grid_.cells[i].rowspan > 1);
  return tabulator.baseline(blockSize);
}

void TableLayouter::addSectionFragment(uint32_t sectionIndex, LayoutUnit blockOffset) {
  const TableSectionSlot& section = grid_.sections[sectionIndex];
  const LayoutUnit blockSize = sections_[sectionIndex].blockSize;
  ConstraintSpaceBuilder b(space_, wd_, true);
  b.setAvailableSize({gridContentInlineSize_, blockSize});
  b.setPercentageResolutionSize({gridContentInlineSize_, blockSize});
  b.setIsFixedInlineSize(true);
  b.setIsFixedBlockSize(true);
  const ConstraintSpace sectionSpace = b.toConstraintSpace();
  BoxFragmentBuilder builder(BlockNode(section.box), sectionSpace, wd_);
  builder.setInlineSize(gridContentInlineSize_);
  builder.setFragmentBlockSize(blockSize);
  builder.setIntrinsicBlockSize(blockSize);
  std::optional<LayoutUnit> first, last;
  LayoutUnit offset;
  bool isFirst = true;
  const LogicalOffset sectionOffset{bp_.inlineStart + spacing_.inlineSize, blockOffset};
  for (uint32_t r = section.firstRow; r < section.firstRow + section.rowCount; ++r) {
    if (!rows_[r].isCollapsed && !isFirst) offset += spacing_.blockSize;
    if (!rows_[r].isCollapsed) isFirst = false;
    rowOffsets_[r] = blockOffset + offset;
    std::optional<LayoutUnit> baseline;
    const RefPtr<const LayoutResult> rowResult = layoutRow(r, rows_[r].blockSize, &baseline);
    const LogicalOffset relative = computeRelativeOffset(grid_.rows[r].box->style(), wd_, {gridContentInlineSize_, blockSize});
    builder.addResult(*rowResult, LogicalOffset{LayoutUnit(), offset} + relative, nullptr, relative);
    if (baseline) {
      if (!first) first = offset + *baseline;
      last = offset + *baseline;
    }
    offset += rows_[r].blockSize;
  }
  builder.setBaselines(first, last);
  if (first && !firstBaseline_) firstBaseline_ = blockOffset + *first;
  if (last) lastBaseline_ = blockOffset + *last;
  const RefPtr<const LayoutResult> result = builder.toBoxFragment();
  section.box->setLayoutResult(result, 0);
  section.box->clearNeedsLayout();
  const LogicalOffset relative = computeRelativeOffset(section.box->style(), wd_, {gridContentInlineSize_, gridBlockSize_});
  builder_.addResult(*result, sectionOffset + relative, nullptr, relative);
}

// A col or colgroup gets a fragment for its geometry (CSSOM View answers from it) and its background, which paints in tree order
// between the table's and the row groups' (CSS 2.1 §17.5.1).
RefPtr<const LayoutResult> TableLayouter::buildColumnFragment(const TableColumnSlot& slot, LayoutUnit inlineSize, LayoutUnit blockSize,
                                                              BoxFragmentBuilder* parent, LogicalOffset offset) {
  ConstraintSpaceBuilder b(space_, wd_, true);
  b.setAvailableSize({inlineSize, blockSize});
  b.setPercentageResolutionSize({inlineSize, blockSize});
  b.setIsFixedInlineSize(true);
  b.setIsFixedBlockSize(true);
  const ConstraintSpace columnSpace = b.toConstraintSpace();
  BoxFragmentBuilder builder(BlockNode(slot.box), columnSpace, wd_);
  builder.setInlineSize(inlineSize);
  builder.setFragmentBlockSize(blockSize);
  builder.setIntrinsicBlockSize(blockSize);
  if (slot.isGroup) {
    // The columns are relative to it.
    const auto count = static_cast<uint32_t>(locations_.size());
    for (const TableColumnSlot& column : grid_.columnSlots) {
      if (column.group != slot.box) continue;
      LayoutUnit columnInline, columnBlock = blockSize;
      LogicalOffset columnOffset;
      if (column.start >= count) {
        columnBlock = LayoutUnit();  // as measured, a col past the columns there are has no place: zero at its parent's start
      } else {
        const uint32_t end = std::min(column.start + column.span, count);
        columnInline = locations_[end - 1].end() - locations_[column.start].offset;
        columnOffset.inlineOffset = locations_[column.start].offset - locations_[slot.start].offset;
        if (columnInline == LayoutUnit()) columnBlock = LayoutUnit();  // as measured: a col of no width has no height either
      }
      buildColumnFragment(column, columnInline, columnBlock, &builder, columnOffset);
    }
  }
  RefPtr<const LayoutResult> result = builder.toBoxFragment();
  slot.box->setLayoutResult(result, 0);
  slot.box->clearNeedsLayout();
  if (parent) parent->addResult(*result, offset);
  return result;
}

void TableLayouter::addColumnFragments(LayoutUnit gridBlockStart, LayoutUnit gridBlockSize) {
  const auto count = static_cast<uint32_t>(locations_.size());
  for (const TableColumnSlot& slot : grid_.columnSlots) {
    if (slot.group) continue;
    LayoutUnit inlineSize, blockSize = gridBlockSize;
    LogicalOffset offset{bp_.inlineStart, gridBlockStart};
    if (slot.start >= count || slot.span == 0) {
      blockSize = LayoutUnit();
      offset = {};
    } else {
      const uint32_t end = std::min(slot.start + slot.span, count);
      inlineSize = locations_[end - 1].end() - locations_[slot.start].offset;
      offset.inlineOffset = locations_[slot.start].offset;
      if (inlineSize == LayoutUnit()) blockSize = LayoutUnit();
      if (blockSize == LayoutUnit()) offset.blockOffset = LayoutUnit();  // as measured: nothing to place in the block direction
    }
    buildColumnFragment(slot, inlineSize, blockSize, &builder_, offset);
  }
}

// The physical numbers paint and resolved values go by (paint/box/table_column_painter.h).
std::unique_ptr<TableFragmentData> TableLayouter::fragmentData(const std::vector<LayoutUnit>& rowOffsets, PhysicalSize size) const {
  auto data = std::make_unique<TableFragmentData>();
  const size_t columnCount = locations_.size(), rowCount = rowOffsets_.size();
  std::vector<LayoutUnit> inlineLines(columnCount + 1), blockLines(rowCount + 1);
  for (size_t i = 0; i < columnCount; ++i) inlineLines[i] = locations_[i].offset;
  if (columnCount) inlineLines[columnCount] = locations_[columnCount - 1].end();
  for (size_t i = 0; i < rowCount; ++i) blockLines[i] = rowOffsets[i];
  if (rowCount) blockLines[rowCount] = rowOffsets[rowCount - 1] + rows_[rowCount - 1].blockSize;
  const auto physicalAxis = [](const std::vector<LayoutUnit>& lines, bool reversed, LayoutUnit outer) {
    std::vector<LayoutUnit> out;
    out.reserve(lines.size());
    if (reversed) {
      for (size_t i = lines.size(); i-- > 0;) out.push_back(outer - lines[i]);
    } else {
      out = lines;
    }
    return out;
  };
  std::vector<LayoutUnit> xs, ys;
  if (wd_.isHorizontal()) {
    if (columnCount) xs = physicalAxis(inlineLines, !wd_.isLtr(), size.width);
    if (rowCount) ys = blockLines;
  } else {
    if (rowCount) xs = physicalAxis(blockLines, wd_.isFlippedBlocks(), size.width);
    if (columnCount) ys = physicalAxis(inlineLines, wd_.isInlineReversedPhysically(), size.height);
  }
  for (size_t i = 0; i + 1 < xs.size(); ++i) {
    data->columnOffsets.push_back(xs[i]);
    data->columnWidths.push_back(xs[i + 1] - xs[i]);
  }
  data->rowOffsets = ys;
  if (data_.collapsedBorders.isEnabled() && data_.collapsedBorders.hasEdges()) data_.collapsedBorders.fillPhysicalEdges(*data);
  return data;
}

// CSS 2.1 §17.4 and §17.5: captions, the grid with border spacing around and between the row groups that have rows.
void TableLayouter::placeTable() {
  LayoutUnit blockOffset;
  const auto addCaptions = [&](bool bottom) {
    for (const CaptionPlacement& caption : captions_) {
      if (caption.isBottom != bottom) continue;
      blockOffset += caption.margins.blockStart;
      builder_.addResult(*caption.result, {caption.margins.inlineStart, blockOffset});
      blockOffset += toLogicalSize(caption.result->fragment().size(), wd_.mode).blockSize + caption.margins.blockEnd;
    }
  };
  addCaptions(false);
  const LayoutUnit gridStart = blockOffset + bp_.blockStart;
  LayoutUnit offset = gridStart;
  bool hasRows = false;
  for (const TableSectionSizing& s : sections_) hasRows = hasRows || s.rowCount > 0;
  const LayoutUnit columnsStart = gridStart + (hasRows ? spacing_.blockSize : LayoutUnit());
  const LayoutUnit columnsBlockSize = (gridBlockSize_ - (hasRows ? spacing_.blockSize * 2 : gridBlockSize_)).clampNegativeToZero();
  addColumnFragments(columnsStart, columnsBlockSize);
  rowOffsets_.assign(rows_.size(), LayoutUnit());
  for (uint32_t i = 0; i < sections_.size(); ++i) {
    if (sections_[i].rowCount > 0) offset += spacing_.blockSize;
    addSectionFragment(i, offset);
    offset += sections_[i].blockSize;
  }
  blockOffset = gridStart + gridBlockSize_ + bp_.blockEnd;
  addCaptions(true);
}

RefPtr<const LayoutResult> TableLayouter::run() {
  computeInlineSizes();
  builder_.setInlineSize(tableInlineSize_);
  builder_.setBorders(borders_);
  builder_.setPadding(padding_);
  builder_.setBfcLineOffset(space_.bfcOffset().lineOffset);
  builder_.setBfcBlockOffset(space_.bfcOffset().blockOffset);
  layoutCaptions();
  measureRows();
  distributeTableBlockSize();
  const LayoutUnit blockSize = topCaptionsSize_ + bottomCaptionsSize_ + bp_.blockSum() + gridBlockSize_;
  builder_.setFragmentBlockSize(blockSize);
  builder_.setIntrinsicBlockSize(blockSize);
  const auto dependsOnPercent = [](const style::Length& l) { return l.hasPercent() || l.type() == style::Length::Type::Stretch; };
  if (dependsOnPercent(logicalHeightLength(style_, LengthKind::Main)) || dependsOnPercent(logicalHeightLength(style_, LengthKind::Min)) ||
      dependsOnPercent(logicalHeightLength(style_, LengthKind::Max))) {
    builder_.setHasDescendantThatDependsOnPercentageBlockSize();
  }
  if (isMeasuring()) {
    // Only size and baselines are of interest in here.
    if (!rows_.empty()) {
      LayoutUnit offset = topCaptionsSize_ + bp_.blockStart;
      bool isFirstSection = true;
      for (uint32_t i = 0; i < sections_.size(); ++i) {
        if (sections_[i].rowCount == 0) {
          offset += sections_[i].blockSize;
          continue;
        }
        offset += spacing_.blockSize;
        LayoutUnit inSection;
        bool isFirstRow = true;
        for (uint32_t r = sections_[i].firstRow; r < sections_[i].firstRow + sections_[i].rowCount; ++r) {
          if (!rows_[r].isCollapsed && !isFirstRow) inSection += spacing_.blockSize;
          if (!rows_[r].isCollapsed) isFirstRow = false;
          if (isFirstSection && r == sections_[i].firstRow) firstBaseline_ = offset + inSection + rowBaselineFromMeasure(r);
          lastBaseline_ = offset + inSection + rowBaselineFromMeasure(r);
          inSection += rows_[r].blockSize;
        }
        isFirstSection = false;
        offset += sections_[i].blockSize;
      }
    }
  } else {
    placeTable();
    const PhysicalSize size = toPhysicalSize({tableInlineSize_, blockSize}, wd_.mode);
    builder_.setExtensionData(fragmentData(rowOffsets_, size));
  }
  if (firstBaseline_ || lastBaseline_) builder_.setBaselines(firstBaseline_, lastBaseline_);
  return builder_.toBoxFragment();
}

}  // namespace

// --- Cells -----------------------------------------------------------------------------------------------------------------

// Blink moves the contents of a cell while it builds its fragment; here the fragment exists by then: a new one is built around the
// same children, at the place vertical-align says. An out-of-flow box goes along when its position is a static one. The result
// keeps its space, so that it stays in the cache of BlockNode::layout, and the box remembers what has been applied.
RefPtr<const LayoutResult> moveTableCellContents(const BlockNode& node, const LayoutResult& result, LayoutUnit wantedShift) {
  LayoutBox& box = *node.box();
  auto* shiftData = dynamic_cast<TableCellAlgorithmData*>(box.algorithmData());
  const LayoutUnit current = shiftData ? shiftData->appliedShift : LayoutUnit();
  const LayoutUnit delta = wantedShift - current;
  if (delta == LayoutUnit()) return RefPtr<const LayoutResult>(&result);
  const PhysicalBoxFragment& old = result.fragment();
  const ConstraintSpace& space = result.constraintSpace();
  const WritingDirectionMode own = space.writingDirection();
  BoxFragmentBuilder builder(node, space, own);
  const LogicalSize size = toLogicalSize(old.size(), own.mode);
  builder.setInlineSize(size.inlineSize);
  builder.setFragmentBlockSize(size.blockSize);
  builder.setIntrinsicBlockSize(result.intrinsicBlockSize());
  builder.setBorders(old.borders().toLogical(own));
  builder.setPadding(old.padding().toLogical(own));
  const auto moved = [&](std::optional<LayoutUnit> baseline) -> std::optional<LayoutUnit> {
    return baseline ? std::optional<LayoutUnit>(*baseline + delta) : std::nullopt;
  };
  builder.setBaselines(moved(old.firstBaseline()), moved(old.lastBaseline()));
  builder.setIsMonolithic(old.isMonolithic());
  builder.setIsHiddenForPaint(old.isHiddenForPaint());
  builder.setBoxType(old.boxType());
  const WritingModeConverter converter(own, old.size());
  for (const PhysicalFragmentLink& link : old.children()) {
    LogicalOffset offset = converter.toLogical(link.offset, link.fragment->size());
    const LayoutObject* object = link.fragment->isBox() ? link.fragment->layoutObject() : nullptr;
    bool moves = true;
    if (object && object->isOutOfFlowPositioned() && !object->isListMarker()) {
      // CSS Position 3 §4.1: only a block position that comes from the static position goes along.
      const style::ComputedStyle& s = object->style();
      moves = own.isHorizontal() ? s.top().isAuto() && s.bottom().isAuto() : s.left().isAuto() && s.right().isAuto();
    }
    if (moves) offset.blockOffset += delta;
    builder.addChild(link.fragment, offset);
  }
  const RefPtr<const LayoutResult> fresh = builder.toBoxFragment();
  std::vector<OutOfFlowCandidate> passedOn = result.outOfFlowDescendants();
  const LogicalOffset blockDelta{LayoutUnit(), delta};
  const PhysicalOffset physicalZero = converter.toPhysical(LogicalOffset{}, {});
  const PhysicalOffset physicalDelta = converter.toPhysical(blockDelta, {}) - physicalZero;
  for (OutOfFlowCandidate& candidate : passedOn) candidate.staticPosition.physicalOffset += physicalDelta;
  RefPtr<const LayoutResult> movedResult = LayoutResult::cloneWithFragment(result, *fresh, std::move(passedOn));
  if (shiftData) shiftData->appliedShift = wantedShift;
  box.setLayoutResult(movedResult, 0);
  return movedResult;
}

RefPtr<const LayoutResult> layoutTableCell(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  RefPtr<const LayoutResult> result = layoutBlockFlow(node, space, token);
  if (space.cacheSlot() == CacheSlot::Layout) {
    if (auto* shiftData = dynamic_cast<TableCellAlgorithmData*>(node.box()->algorithmData())) shiftData->appliedShift = LayoutUnit();
  }
  // CSS 2.1 §17.6.1.1 empty-cells: hide.
  if (result->status() != LayoutResult::Status::Success || !space.hideTableCellIfEmpty() || !result->fragment().children().empty() ||
      space.isHiddenForPaint()) {
    return result;
  }
  const PhysicalBoxFragment& old = result->fragment();
  const WritingDirectionMode own = space.writingDirection();
  BoxFragmentBuilder builder(node, space, own);
  const LogicalSize size = toLogicalSize(old.size(), own.mode);
  builder.setInlineSize(size.inlineSize);
  builder.setFragmentBlockSize(size.blockSize);
  builder.setIntrinsicBlockSize(result->intrinsicBlockSize());
  builder.setBorders(old.borders().toLogical(own));
  builder.setPadding(old.padding().toLogical(own));
  builder.setBaselines(old.firstBaseline(), old.lastBaseline());
  builder.setBoxType(old.boxType());
  builder.setIsHiddenForPaint(true);
  const RefPtr<const LayoutResult> fresh = builder.toBoxFragment();
  return LayoutResult::cloneWithFragment(*result, *fresh, result->outOfFlowDescendants());
}

MinMaxSizesResult computeMinMaxSizesTableCell(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  return computeMinMaxSizesBlockFlow(node, space, type);
}

// --- Table --------------------------------------------------------------------------------------------------------------------

RefPtr<const LayoutResult> layoutTable(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken*) {
  TableAlgorithmData& data = ensureTableData(node, space);
  TableLayouter layouter(node, space, data);
  return layouter.run();
}

MinMaxSizesResult computeMinMaxSizesTable(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType) {
  TableAlgorithmData& data = ensureTableData(node, space);
  return {tableMinMaxInlineSizes(data, node, space, true), false};
}

PhysicalRect tableGridRect(const PhysicalBoxFragment& table) {
  const PhysicalSize size = table.size();
  const LayoutObject* object = table.layoutObject();
  if (!object) return {{}, size};
  const WritingDirectionMode wd(object->style().writingDirection());
  const LogicalSize logical = toLogicalSize(size, wd.mode);
  LayoutUnit top, bottom;
  for (const PhysicalFragmentLink& link : table.children()) {
    const LayoutObject* child = link.fragment->layoutObject();
    if (!child || child->style().display() != EDisplay::TableCaption) continue;
    const LayoutUnit taken = toLogicalSize(link.fragment->size(), wd.mode).blockSize + computeMarginsInContainer(child->style(), logical.inlineSize, wd).blockSum();
    (child->style().captionSide() == style::ECaptionSide::Bottom ? bottom : top) += taken;
  }
  return WritingModeConverter(wd, size).toPhysical(LogicalRect{{LayoutUnit(), top}, {logical.inlineSize, (logical.blockSize - top - bottom).clampNegativeToZero()}});
}

const LayoutBox* tableOfPart(const LayoutBox& tablePart) {
  for (const LayoutBox* box = tablePart.parentBox(); box; box = box->parentBox()) {
    if (box->formattingContextKind() == FormattingContextKind::Table) return box;
    if (box->formattingContextKind() != FormattingContextKind::TableRowGroup && box->formattingContextKind() != FormattingContextKind::TableRow &&
        box->formattingContextKind() != FormattingContextKind::TableColumn) {
      return nullptr;
    }
  }
  return nullptr;
}

const TableCellSlot* tableCellSlot(const LayoutBox& cell) {
  const auto* cellData = dynamic_cast<const TableCellAlgorithmData*>(cell.algorithmData());
  const LayoutBox* table = tableOfPart(cell);
  const auto* tableData = table ? dynamic_cast<const TableAlgorithmData*>(table->algorithmData()) : nullptr;
  if (!cellData || !tableData || cellData->slotIndex >= tableData->structure.cells.size()) return nullptr;
  const TableCellSlot& slot = tableData->structure.cells[cellData->slotIndex];
  return slot.box == &cell ? &slot : nullptr;
}

// Row groups and rows get their fragments from layoutTable. These are for a box that got here anyway: nothing is known of a table
// around it, so it is laid out as what is left of it.
RefPtr<const LayoutResult> layoutTableRowGroup(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  return layoutBlockFlow(node, space, token);
}
MinMaxSizesResult computeMinMaxSizesTableRowGroup(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  return computeMinMaxSizesBlockFlow(node, space, type);
}
RefPtr<const LayoutResult> layoutTableRow(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  return layoutBlockFlow(node, space, token);
}
MinMaxSizesResult computeMinMaxSizesTableRow(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  return computeMinMaxSizesBlockFlow(node, space, type);
}

}  // namespace web::layout
