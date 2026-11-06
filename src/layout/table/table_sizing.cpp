// Column constraints and distribution of sizes (CSS Tables 3 §5). See the header.
#include "layout/table/table_sizing.h"

#include <algorithm>

namespace web::layout {

namespace {

LayoutUnit mulDiv(LayoutUnit a, LayoutUnit numerator, LayoutUnit denominator) {
  if (denominator == LayoutUnit()) return LayoutUnit();
  const int64_t raw = static_cast<int64_t>(a.rawValue()) * numerator.rawValue() / denominator.rawValue();
  const int64_t limit = LayoutUnit::max().rawValue();
  return LayoutUnit::fromRawValue(static_cast<int32_t>(std::clamp(raw, -limit, limit)));
}

LayoutUnit percentOf(float percent, LayoutUnit base) {
  return LayoutUnit(static_cast<float>(static_cast<double>(percent) * base.toDouble() / 100));
}

// CSS Tables 3 §5.3 "distributing excess width to columns" and §5.2 for spanning cells. Blink's
// DistributeInlineSizeToComputedInlineSizeAuto: a column is percent (it has one), constrained or auto.
// The guesses are the four "assignable table width" cases of the standard's width distribution algorithm.
std::vector<LayoutUnit> distributeAuto(LayoutUnit target, const TableColumn* begin, const TableColumn* end,
                                       bool treatTargetAsConstrained) {
  enum Guess { kMin, kPercent, kSpecified, kMax, kAboveMax };
  unsigned percentCount = 0, fixedCount = 0, autoCount = 0;
  LayoutUnit guess[kAboveMax], guessIncrease[kAboveMax];
  float totalPercent = 0;
  LayoutUnit totalAutoMax, totalFixedMax;
  const auto size = static_cast<size_t>(end - begin);
  const auto minOf = [](const TableColumn& c) { return c.minInline.value_or(LayoutUnit()); };
  const auto maxOf = [](const TableColumn& c) { return c.maxInline.value_or(LayoutUnit()); };
  for (const TableColumn* c = begin; c != end; ++c) {
    if (c->isMergeable) continue;
    guess[kMin] += minOf(*c);
    if (c->percent) {
      ++percentCount;
      totalPercent += *c->percent;
      const LayoutUnit percentSize = c->resolvePercent(target);
      guess[kPercent] += percentSize;
      guess[kSpecified] += percentSize;
      guess[kMax] += percentSize;
      guessIncrease[kPercent] += percentSize - minOf(*c);
    } else if (c->isConstrained) {
      ++fixedCount;
      totalFixedMax += maxOf(*c);
      guess[kPercent] += minOf(*c);
      guess[kSpecified] += maxOf(*c);
      guess[kMax] += maxOf(*c);
      guessIncrease[kSpecified] += maxOf(*c) - minOf(*c);
    } else {
      ++autoCount;
      totalAutoMax += maxOf(*c);
      guess[kPercent] += minOf(*c);
      guess[kSpecified] += minOf(*c);
      guess[kMax] += maxOf(*c);
      guessIncrease[kMax] += maxOf(*c) - minOf(*c);
    }
  }
  std::vector<LayoutUnit> sizes(size);
  // Inline sizes can never make a column smaller than its minimum.
  target = gfx::layoutMax(target, guess[kMin]);
  unsigned starting = kAboveMax;
  for (unsigned i = kMin; i != kAboveMax; ++i) {
    if (guess[i] >= target) {
      starting = i;
      break;
    }
  }
  // Grows the columns `isGrown` says by their share, and hands the rounding errors to the last of them.
  const auto grow = [&](auto isGrown, auto baseOf, auto shareOf) {
    LayoutUnit remaining;
    LayoutUnit* last = nullptr;
    size_t i = 0;
    for (const TableColumn* c = begin; c != end; ++c, ++i) {
      if (c->isMergeable) continue;
      sizes[i] = baseOf(*c);
      if (!isGrown(*c)) continue;
      const LayoutUnit share = shareOf(*c);
      remaining += share;
      sizes[i] += share;
      last = &sizes[i];
    }
    return std::pair<LayoutUnit, LayoutUnit*>(remaining, last);
  };
  const auto finish = [](std::pair<LayoutUnit, LayoutUnit*> grown, LayoutUnit wanted) {
    if (grown.second && grown.first != wanted) *grown.second += wanted - grown.first;
  };
  switch (starting) {
    case kMin: {
      size_t i = 0;
      for (const TableColumn* c = begin; c != end; ++c, ++i)
        if (!c->isMergeable) sizes[i] = minOf(*c);
      break;
    }
    case kPercent: {
      // Percent columns grow by the difference between their percentage size and their minimum.
      const LayoutUnit distributable = target - guess[kMin];
      finish(grow([](const TableColumn& c) { return c.percent.has_value(); }, minOf,
                  [&](const TableColumn& c) {
                    if (guessIncrease[kPercent] > LayoutUnit())
                      return mulDiv(distributable, c.resolvePercent(target) - minOf(c), guessIncrease[kPercent]);
                    return distributable / static_cast<int>(percentCount);
                  }),
             distributable);
      break;
    }
    case kSpecified: {
      // Fixed columns grow, auto ones stay at their minimum, percent ones have their percentage.
      const LayoutUnit distributable = target - guess[kPercent];
      finish(grow([](const TableColumn& c) { return !c.percent && c.isConstrained; },
                  [&](const TableColumn& c) { return c.percent ? c.resolvePercent(target) : minOf(c); },
                  [&](const TableColumn& c) {
                    if (guessIncrease[kSpecified] > LayoutUnit())
                      return mulDiv(distributable, maxOf(c) - minOf(c), guessIncrease[kSpecified]);
                    return distributable / static_cast<int>(fixedCount);
                  }),
             distributable);
      break;
    }
    case kMax: {
      // Auto columns grow, fixed ones have their maximum, percent ones their percentage.
      const LayoutUnit distributable = target - guess[kSpecified];
      finish(grow([](const TableColumn& c) { return !c.percent && !c.isConstrained; },
                  [&](const TableColumn& c) {
                    if (c.percent) return c.resolvePercent(target);
                    return c.isConstrained ? maxOf(c) : minOf(c);
                  },
                  [&](const TableColumn& c) {
                    if (guessIncrease[kMax] > LayoutUnit()) return mulDiv(distributable, maxOf(c) - minOf(c), guessIncrease[kMax]);
                    return distributable / static_cast<int>(autoCount);
                  }),
             distributable);
      break;
    }
    default: {
      const LayoutUnit distributable = target - guess[kMax];
      const auto base = [&](const TableColumn& c) { return c.percent ? c.resolvePercent(target) : maxOf(c); };
      if (autoCount > 0) {
        // All that is left goes to the auto columns, in proportion to their maximum.
        finish(grow([](const TableColumn& c) { return !c.percent && !c.isConstrained; }, base,
                    [&](const TableColumn& c) {
                      if (totalAutoMax > LayoutUnit()) return mulDiv(distributable, maxOf(c), totalAutoMax);
                      return distributable / static_cast<int>(autoCount);
                    }),
               distributable);
      } else if (fixedCount > 0 && treatTargetAsConstrained) {
        finish(grow([](const TableColumn& c) { return !c.percent && c.isConstrained; }, base,
                    [&](const TableColumn& c) {
                      if (totalFixedMax > LayoutUnit()) return mulDiv(distributable, maxOf(c), totalFixedMax);
                      return distributable / static_cast<int>(fixedCount);
                    }),
               distributable);
      } else if (percentCount > 0) {
        finish(grow([](const TableColumn& c) { return c.percent.has_value(); }, base,
                    [&](const TableColumn& c) {
                      if (totalPercent > 0) return LayoutUnit(distributable.toFloat() * *c.percent / totalPercent);
                      return distributable / static_cast<int>(percentCount);
                    }),
               distributable);
      } else {
        grow([](const TableColumn&) { return false; }, base, [](const TableColumn&) { return LayoutUnit(); });
      }
      break;
    }
  }
  return sizes;
}

// CSS 2.1 §17.5.2.1 as Chrome has it: fixed columns keep their width and percent ones theirs while there is room, auto columns
// share what is left. Columns of width 0 count as auto but share only when all the auto columns are like that. With no auto
// column the rest goes to the fixed ones, without those to the percent ones. Too little: percent columns shrink together.
std::vector<LayoutUnit> distributeFixed(LayoutUnit target, const TableColumns& columns) {
  const auto treatAsFixed = [](const TableColumn& c) { return c.isFixed() && c.maxInline.value_or(LayoutUnit()) != LayoutUnit(); };
  const auto isZeroSized = [](const TableColumn& c) { return c.isConstrained && !c.percent && c.maxInline.value_or(LayoutUnit()) == LayoutUnit(); };
  unsigned percentCount = 0, fixedCount = 0, autoCount = 0, zeroCount = 0;
  LayoutUnit totalPercentSize, totalFixed;
  float totalPercent = 0;
  for (const TableColumn& c : columns) {
    if (c.percent) {
      ++percentCount;
      totalPercent += *c.percent;
      totalPercentSize += c.resolvePercent(target);
    } else if (treatAsFixed(c)) {
      ++fixedCount;
      totalFixed += c.maxInline.value_or(LayoutUnit());
    } else {
      ++autoCount;
      if (isZeroSized(c)) ++zeroCount;
    }
  }
  std::vector<LayoutUnit> sizes(columns.size());
  const LayoutUnit forOthers = (target - totalFixed).clampNegativeToZero();
  const bool percentFits = totalPercentSize <= forOthers;
  LayoutUnit left = forOthers;
  LayoutUnit* lastGrowing = nullptr;
  if (percentFits) left -= totalPercentSize;
  for (size_t i = 0; i < columns.size(); ++i) {
    const TableColumn& c = columns[i];
    if (c.percent) {
      sizes[i] = percentFits ? c.resolvePercent(target) : mulDiv(forOthers, c.resolvePercent(target), totalPercentSize);
    } else if (treatAsFixed(c)) {
      sizes[i] = c.maxInline.value_or(LayoutUnit());
    }
  }
  if (!percentFits) {
    // Rounding errors of the shrinking go to the last percent column.
    LayoutUnit used;
    for (size_t i = 0; i < columns.size(); ++i) {
      if (!columns[i].percent) continue;
      used += sizes[i];
      lastGrowing = &sizes[i];
    }
    if (lastGrowing) *lastGrowing += forOthers - used;
    return sizes;
  }
  if (left <= LayoutUnit()) return sizes;
  LayoutUnit given;
  if (autoCount > 0) {
    const bool onlyZeroSized = autoCount == zeroCount;
    const int sharing = static_cast<int>(onlyZeroSized ? autoCount : autoCount - zeroCount);
    for (size_t i = 0; i < columns.size(); ++i) {
      const TableColumn& c = columns[i];
      if (c.percent || treatAsFixed(c) || (!onlyZeroSized && isZeroSized(c))) continue;
      sizes[i] = left / sharing;
      given += sizes[i];
      lastGrowing = &sizes[i];
    }
  } else if (fixedCount > 0) {
    for (size_t i = 0; i < columns.size(); ++i) {
      if (columns[i].percent || !treatAsFixed(columns[i])) continue;
      const LayoutUnit share = mulDiv(left, columns[i].maxInline.value_or(LayoutUnit()), totalFixed);
      sizes[i] += share;
      given += share;
      lastGrowing = &sizes[i];
    }
  } else if (percentCount > 0) {
    for (size_t i = 0; i < columns.size(); ++i) {
      if (!columns[i].percent) continue;
      const LayoutUnit share = totalPercent > 0 ? LayoutUnit(left.toFloat() * *columns[i].percent / totalPercent)
                                                : left / static_cast<int>(percentCount);
      sizes[i] += share;
      given += share;
      lastGrowing = &sizes[i];
    }
  }
  if (lastGrowing) *lastGrowing += left - given;
  return sizes;
}

// A spanning cell in a table with fixed layout: the columns no col gives a size share its size evenly.
void distributeColspanCellFixed(const TableColspanCell& cell, LayoutUnit spacing, TableColumns& columns) {
  const auto start = static_cast<size_t>(cell.startColumn);
  const size_t end = std::min(start + cell.span, columns.size());
  if (start >= end) return;
  const auto effectiveSpan = static_cast<int>(end - start);
  const LayoutUnit innerSpacing = spacing * (effectiveSpan - 1);
  const LayoutUnit minSize = (cell.constraint.minInline - innerSpacing).clampNegativeToZero();
  const LayoutUnit maxSize = (cell.constraint.maxInline - innerSpacing).clampNegativeToZero();
  std::optional<float> percent = cell.constraint.percent;
  if (percent) percent = *percent / static_cast<float>(effectiveSpan);
  // Rounding errors go to the first column.
  const LayoutUnit minShare = minSize / effectiveSpan, maxShare = maxSize / effectiveSpan;
  LayoutUnit minRest = minSize - minShare * effectiveSpan, maxRest = maxSize - maxShare * effectiveSpan;
  for (size_t i = start; i < end; ++i) {
    TableColumn& c = columns[i];
    if (!c.isConstrained && !c.percent) {
      c.minInline = minShare + minRest;
      c.maxInline = maxShare + maxRest;
      c.percent = percent;
      c.isConstrained = cell.constraint.isConstrained;
    }
    minRest = maxRest = LayoutUnit();
  }
}

// CSS Tables 3 §5.2: a spanning cell's sizes go over the columns it spans, as the table's width goes over all of them.
void distributeColspanCellAuto(const TableColspanCell& cell, LayoutUnit spacing, TableColumns& columns) {
  const auto start = static_cast<size_t>(cell.startColumn);
  const size_t end = std::min(start + cell.span, columns.size());
  if (start >= end) return;
  LayoutUnit innerSpacing;
  bool isFirst = true;
  for (size_t i = start; i < end; ++i) {
    if (columns[i].isMergeable) continue;
    if (!isFirst) innerSpacing += spacing;
    isFirst = false;
  }
  const LayoutUnit minSize = (cell.constraint.minInline - innerSpacing).clampNegativeToZero();
  const LayoutUnit maxSize = (cell.constraint.maxInline - innerSpacing).clampNegativeToZero();
  if (cell.constraint.percent) {
    float columnsPercent = 0;
    unsigned allCount = 0, percentCount = 0, nonPercentCount = 0;
    LayoutUnit nonPercentMax;
    for (size_t i = start; i < end; ++i) {
      TableColumn& c = columns[i];
      if (!c.maxInline) c.maxInline = LayoutUnit();
      if (!c.minInline) c.minInline = LayoutUnit();
      if (c.isMergeable) continue;
      ++allCount;
      if (c.percent) {
        ++percentCount;
        columnsPercent += *c.percent;
      } else {
        ++nonPercentCount;
        nonPercentMax += *c.maxInline;
      }
    }
    const float surplus = *cell.constraint.percent - columnsPercent;
    if (surplus > 0 && allCount > percentCount) {
      // The surplus goes to the columns without a percentage, in proportion to their maximum.
      for (size_t i = start; i < end; ++i) {
        TableColumn& c = columns[i];
        if (c.percent || c.isMergeable) continue;
        c.percent = nonPercentMax != LayoutUnit() ? surplus * c.maxInline->toFloat() / nonPercentMax.toFloat()
                                                  : surplus / static_cast<float>(nonPercentCount);
      }
    }
  }
  for (size_t i = start; i < end; ++i) {
    TableColumn& c = columns[i];
    if (!c.maxInline) c.maxInline = LayoutUnit();
    if (!c.minInline) c.minInline = LayoutUnit();
  }
  const TableColumn* first = columns.data() + start;
  const TableColumn* last = columns.data() + end;
  std::vector<LayoutUnit> sizes = distributeAuto(minSize, first, last, true);
  for (size_t i = start; i < end; ++i) columns[i].minInline = gfx::layoutMax(*columns[i].minInline, sizes[i - start]);
  sizes = distributeAuto(maxSize, first, last, cell.constraint.isConstrained);
  for (size_t i = start; i < end; ++i) {
    TableColumn& c = columns[i];
    c.maxInline = gfx::layoutMax(gfx::layoutMax(*c.minInline, *c.maxInline), sizes[i - start]);
  }
}

}  // namespace

void TableCellInlineConstraint::encompass(const TableCellInlineConstraint& other) {
  if (isConstrained == other.isConstrained) maxInline = gfx::layoutMax(maxInline, other.maxInline);
  else if (other.isConstrained) maxInline = other.maxInline;
  minInline = gfx::layoutMax(minInline, other.minInline);
  maxInline = gfx::layoutMax(maxInline, minInline);
  if (other.percent && (!percent || *other.percent > *percent)) {
    percent = other.percent;
    percentBorderPadding = other.percentBorderPadding;
  }
  isConstrained = isConstrained || other.isConstrained;
}

LayoutUnit TableColumn::resolvePercent(LayoutUnit percentBase) const {
  return gfx::layoutMax(minInline.value_or(LayoutUnit()), percentOf(*percent, percentBase) + percentBorderPadding);
}

void TableColumn::encompass(const TableCellInlineConstraint& cell) {
  // CSS 2.1 §17.5.2.1: a column's width goes before that of a cell in a table with fixed layout.
  if (isConstrained && isTableFixed) return;
  if (!isTableFixed) isMergeable = false;
  if (minInline) {
    minInline = gfx::layoutMax(*minInline, cell.minInline);
    const LayoutUnit currentMax = maxInline.value_or(LayoutUnit());
    if (isConstrained) {
      if (cell.isConstrained) maxInline = gfx::layoutMax(currentMax, cell.maxInline);
    } else if (cell.isConstrained) {
      maxInline = cell.maxInline;
    } else {
      maxInline = gfx::layoutMax(currentMax, cell.maxInline);
    }
  } else {
    minInline = cell.minInline;
    maxInline = cell.maxInline;
  }
  if (minInline) maxInline = gfx::layoutMax(*minInline, maxInline.value_or(LayoutUnit()));
  if (cell.percent && (!percent || *cell.percent > *percent)) {
    percent = cell.percent;
    percentBorderPadding = cell.percentBorderPadding;
  }
  isConstrained = isConstrained || cell.isConstrained;
}

TableCssInlineSizes tableCssInlineSizes(const style::ComputedStyle& s, LayoutUnit borderPadding, bool isParallel) {
  TableCssInlineSizes out;
  const bool isHorizontal = s.isHorizontalWritingMode() == isParallel;
  const style::Length& length = isHorizontal ? s.width() : s.height();
  const style::Length& minLength = isHorizontal ? s.minWidth() : s.minHeight();
  const style::Length& maxLength = isHorizontal ? s.maxWidth() : s.maxHeight();
  const bool isContentBox = s.boxSizing() == style::EBoxSizing::ContentBox;
  const auto borderBox = [&](const style::Length& l) {
    const LayoutUnit v(l.value());
    return isContentBox ? v + borderPadding : gfx::layoutMax(v, borderPadding);
  };
  if (length.isFixed()) out.inlineSize = borderBox(length);
  if (minLength.isFixed()) out.minInlineSize = borderBox(minLength);
  if (maxLength.isFixed()) {
    out.maxInlineSize = borderBox(maxLength);
    if (out.minInlineSize) out.maxInlineSize = gfx::layoutMax(*out.minInlineSize, *out.maxInlineSize);
  }
  if (length.isPercent()) out.percent = length.value();
  if (out.percent && maxLength.isPercent()) out.percent = std::min(*out.percent, maxLength.value());
  return out;
}

TableColumn createTableColumn(const style::ComputedStyle& s, std::optional<LayoutUnit> defaultInline, bool isTableFixed) {
  const TableCssInlineSizes css = tableCssInlineSizes(s, LayoutUnit(), true);
  TableColumn column;
  std::optional<LayoutUnit> inlineSize = css.inlineSize ? css.inlineSize : defaultInline;
  if (css.minInlineSize && inlineSize) inlineSize = gfx::layoutMax(*inlineSize, *css.minInlineSize);
  column.isConstrained = inlineSize.has_value();
  column.percent = css.percent && *css.percent != 0 ? css.percent : std::nullopt;
  column.isCollapsed = s.visibility() == style::EVisibility::Collapse;
  column.isTableFixed = isTableFixed;
  // As measured, a width of 0 specifies as little as none.
  column.isMergeable = !isTableFixed && (!inlineSize || *inlineSize == LayoutUnit()) && !column.percent && !column.isCollapsed;
  column.minInline = css.minInlineSize.value_or(LayoutUnit());
  column.maxInline = inlineSize;
  return column;
}

void applyCellConstraintsToColumns(const std::vector<std::optional<TableCellInlineConstraint>>& cells,
                                   std::vector<TableColspanCell>& colspanCells, LayoutUnit inlineSpacing, bool isFixedLayout,
                                   TableColumns& columns) {
  if (columns.size() < cells.size()) {
    TableColumn fallback;
    fallback.isTableFixed = isFixedLayout;
    fallback.isMergeable = !isFixedLayout;
    columns.resize(cells.size(), fallback);
  } else if (columns.size() > cells.size()) {
    // Trailing columns that specify nothing are not there.
    size_t keep = columns.size();
    while (keep > cells.size() && columns[keep - 1].isMergeable) --keep;
    columns.resize(keep);
  }
  // Every spanning cell needs a column to take its size.
  for (const TableColspanCell& cell : colspanCells) {
    const size_t end = std::min<size_t>(size_t{cell.startColumn} + cell.span, columns.size());
    bool found = false;
    for (size_t i = cell.startColumn; i < end && !found; ++i) found = !columns[i].isMergeable;
    if (!found && cell.startColumn < columns.size()) columns[cell.startColumn].isMergeable = false;
  }
  for (size_t i = 0; i < cells.size(); ++i)
    if (cells[i]) columns[i].encompass(*cells[i]);
  std::stable_sort(colspanCells.begin(), colspanCells.end(), [](const TableColspanCell& a, const TableColspanCell& b) {
    return a.span != b.span ? a.span < b.span : a.startColumn < b.startColumn;
  });
  for (const TableColspanCell& cell : colspanCells) {
    if (isFixedLayout) distributeColspanCellFixed(cell, inlineSpacing, columns);
    else distributeColspanCellAuto(cell, inlineSpacing, columns);
  }
  // CSS Tables 3 §5.2: auto layout has no use for more than 100%, what comes after that much has no percentage left. In fixed
  // layout the percentages stay as they are (as measured).
  float totalPercent = 0;
  for (TableColumn& c : columns) {
    if (c.percent && !isFixedLayout) {
      c.percent = std::min(*c.percent, 100.0f - totalPercent);
      totalPercent += *c.percent;
    }
    if (!c.minInline) c.minInline = LayoutUnit();
    if (!c.maxInline) c.maxInline = LayoutUnit();
  }
}

LayoutUnit tableUndistributableInlineSpace(const TableColumns& columns, LayoutUnit borderPaddingSum, LayoutUnit inlineSpacing) {
  int spaces = 2;
  bool isFirst = true;
  for (const TableColumn& c : columns) {
    if (c.isMergeable) continue;
    if (!isFirst) ++spaces;
    isFirst = false;
  }
  return borderPaddingSum + inlineSpacing * spaces;
}

MinMaxSizes tableGridInlineMinMax(const TableColumns& columns, LayoutUnit undistributable, bool isFixedLayout,
                                  bool isFixedPercentWidth, bool usesPercentContributions) {
  MinMaxSizes sizes;
  LayoutUnit percentEstimate, nonPercentMax, maxSum;
  float percentSum = 0;
  for (const TableColumn& c : columns) {
    const LayoutUnit minSize = c.minInline.value_or(LayoutUnit());
    const LayoutUnit maxSize = c.maxInline.value_or(LayoutUnit());
    // In fixed layout a constrained column has its size whatever is in it.
    sizes.minSize += isFixedLayout && c.isFixed() ? maxSize : minSize;
    maxSum += maxSize;
    if (c.percent && *c.percent > 0) {
      if (maxSize > LayoutUnit())
        percentEstimate = gfx::layoutMax(percentEstimate, LayoutUnit((maxSize - c.percentBorderPadding).toDouble() * 100 / *c.percent));
      percentSum += *c.percent;
    } else {
      nonPercentMax += maxSize;
    }
  }
  // CSS Tables 3 §5.1 "percentage contributions": a column with p% and a maximum m wants a table of m / p%, and the columns
  // without a percentage want what the percentages leave to be their maximum. At 100% that is no table at all.
  if (nonPercentMax > LayoutUnit()) {
    if (percentSum < 100) {
      percentEstimate = gfx::layoutMax(percentEstimate, LayoutUnit(nonPercentMax.toDouble() * 100 / (100 - percentSum)));
    } else {
      percentEstimate = kTableMaxInlineSize;
    }
  }
  percentEstimate = gfx::layoutMin(percentEstimate, kTableMaxInlineSize);
  sizes.maxSize = gfx::layoutMax(sizes.minSize, usesPercentContributions ? percentEstimate : maxSum);
  sizes += undistributable;
  if (isFixedPercentWidth) sizes.maxSize = kTableMaxInlineSize;
  return sizes;
}

std::vector<LayoutUnit> distributeTableInlineSize(LayoutUnit target, bool isFixedLayout, const TableColumns& columns) {
  if (columns.empty()) return {};
  if (isFixedLayout) return distributeFixed(target, columns);
  return distributeAuto(target, columns.data(), columns.data() + columns.size(), true);
}

// --- Block sizes -------------------------------------------------------------------------------------------------------

void distributeBlockSizeToRows(uint32_t start, uint32_t count, LayoutUnit desired, bool isRowspanDistribution, LayoutUnit spacing,
                               LayoutUnit percentBase, std::vector<TableRowSizing>& rows) {
  if (count == 0) return;
  const uint32_t end = start + count;
  std::vector<TableRowSizing*> originating, percentWithDeficit, unconstrainedNonEmpty, empty, nonEmpty;
  std::vector<LayoutUnit> deficits;
  LayoutUnit total, totalDeficit;
  float totalPercent = 0;
  int spaces = -1;
  for (uint32_t i = start; i < end; ++i) {
    TableRowSizing* row = &rows[i];
    // CSS 2.1 §17.5.5: a collapsed row is not there.
    if (row->isCollapsed) continue;
    ++spaces;
    total += row->blockSize;
    if (isRowspanDistribution && i != start && row->hasRowspanStart) originating.push_back(row);
    const bool isEmpty = row->blockSize == LayoutUnit();
    const bool hasPercentBase = percentBase != kIndefiniteSize;
    if (row->percent && hasPercentBase) {
      // As measured, the percentages of the rows add up to 100 at most: what comes after that has none left.
      const float percent = std::min(*row->percent, 100 - totalPercent);
      totalPercent += percent;
      const LayoutUnit deficit = (percentOf(percent, percentBase) - row->blockSize).clampNegativeToZero();
      if (deficit != LayoutUnit()) {
        percentWithDeficit.push_back(row);
        deficits.push_back(deficit);
        totalDeficit += deficit;
      }
    }
    // Without a size to take a percentage of, a percentage row is like any other (as measured).
    const bool isConstrained = row->isConstrained || (row->percent && hasPercentBase);
    if (isEmpty) {
      empty.push_back(row);
    } else {
      nonEmpty.push_back(row);
      if (!isConstrained) unconstrainedNonEmpty.push_back(row);
    }
  }
  if (spaces < 0) return;
  LayoutUnit distributing = desired - spacing * spaces - total;
  if (distributing <= LayoutUnit()) return;

  // Step 1: percentage rows grow to no more than their percentage size.
  if (!percentWithDeficit.empty()) {
    const LayoutUnit forPercent = gfx::layoutMin(totalDeficit, distributing);
    LayoutUnit remaining = forPercent;
    for (size_t i = 0; i < percentWithDeficit.size(); ++i) {
      const LayoutUnit delta = mulDiv(forPercent, deficits[i], totalDeficit);
      percentWithDeficit[i]->blockSize += delta;
      remaining -= delta;
    }
    percentWithDeficit.back()->blockSize += remaining;
    distributing -= forPercent;
    if (distributing <= LayoutUnit()) return;
  }
  // Step 2: rows that start another spanning cell: that cell can use it.
  if (!originating.empty()) {
    const LayoutUnit delta = distributing / static_cast<int>(originating.size());
    for (TableRowSizing* row : originating) row->blockSize += delta;
    originating.back()->blockSize += distributing - delta * static_cast<int>(originating.size());
    return;
  }
  const auto growProportionally = [&](const std::vector<TableRowSizing*>& grown) {
    LayoutUnit sum;
    for (const TableRowSizing* row : grown) sum += row->blockSize;
    LayoutUnit remaining = distributing;
    for (TableRowSizing* row : grown) {
      const LayoutUnit delta = mulDiv(distributing, row->blockSize, sum);
      row->blockSize += delta;
      remaining -= delta;
    }
    grown.back()->blockSize += remaining;
  };
  // Step 3: unconstrained rows with something in them, in proportion to their size.
  if (!unconstrainedNonEmpty.empty()) {
    growProportionally(unconstrainedNonEmpty);
    return;
  }
  // Step 4: what is left are constrained rows and empty ones. A spanning cell over nothing but empty rows leaves it all to the last
  // one, and does not grow empty ones next to others; a table or row group grows its empty rows evenly (as measured).
  if (!empty.empty()) {
    if (isRowspanDistribution) {
      if (nonEmpty.empty()) {
        empty.back()->blockSize += distributing;
        return;
      }
    } else {
      const LayoutUnit delta = distributing / static_cast<int>(empty.size());
      for (TableRowSizing* row : empty) row->blockSize += delta;
      empty.back()->blockSize += distributing - delta * static_cast<int>(empty.size());
      return;
    }
  }
  // Step 5: what is left of them all.
  if (!nonEmpty.empty()) growProportionally(nonEmpty);
}

void distributeBlockSizeToSections(LayoutUnit tableGridBlockSize, LayoutUnit spacing, std::vector<TableSectionSizing>& sections) {
  if (sections.empty()) return;
  // As measured, every row group counts for the spacing here, also one that gets none when it is placed for having no rows.
  const LayoutUnit distributable = (tableGridBlockSize - spacing * static_cast<int>(sections.size() + 1)).clampNegativeToZero();
  const auto percentSize = [&](const TableSectionSizing& s) { return gfx::layoutMax(s.blockSize, percentOf(*s.percent, distributable)); };
  LayoutUnit minimumGuess, percentGuess;
  bool hasBody = false;
  std::vector<TableSectionSizing*> autos, fixed, percents;
  for (TableSectionSizing& section : sections) {
    TableSectionSizing* s = &section;
    minimumGuess += s->blockSize;
    percentGuess += s->percent ? percentSize(*s) : s->blockSize;
    hasBody = hasBody || s->isBody;
    if (s->percent) percents.push_back(s);
    else if (s->isConstrained) fixed.push_back(s);
    else autos.push_back(s);
  }
  if (distributable <= minimumGuess) return;
  // The percentage sections up to their percentage, or as far as there is room.
  if (distributable <= percentGuess) {
    const LayoutUnit free = distributable - minimumGuess;
    const LayoutUnit difference = percentGuess - minimumGuess;
    LayoutUnit remaining = free;
    for (TableSectionSizing* s : percents) {
      const LayoutUnit delta = mulDiv(free, percentSize(*s) - s->blockSize, difference);
      s->blockSize += delta;
      s->needsRedistribution = true;
      remaining -= delta;
    }
    if (!percents.empty()) percents.back()->blockSize += remaining;
    return;
  }
  for (TableSectionSizing* s : percents) {
    s->blockSize = percentSize(*s);
    s->needsRedistribution = true;
  }
  LayoutUnit free = distributable - percentGuess;
  // Bodies go first, then the rest; auto ones before fixed ones before percentage ones. In a group that is all empty they share
  // evenly, otherwise the empty ones stay empty and the others grow in proportion to their size.
  const auto growGroup = [&](const std::vector<TableSectionSizing*>& group) {
    std::vector<TableSectionSizing*> picked;
    for (TableSectionSizing* s : group) {
      if (!hasBody || s->isBody) picked.push_back(s);
    }
    if (picked.empty()) return false;
    LayoutUnit sum;
    for (TableSectionSizing* s : picked) sum += s->blockSize;
    LayoutUnit remaining = free;
    for (TableSectionSizing* s : picked) {
      const LayoutUnit delta = sum > LayoutUnit() ? mulDiv(free, s->blockSize, sum) : free / static_cast<int>(picked.size());
      s->blockSize += delta;
      s->needsRedistribution = true;
      remaining -= delta;
    }
    picked.back()->blockSize += remaining;
    return true;
  };
  if (growGroup(autos) || growGroup(fixed) || growGroup(percents)) return;
  // Only sections that are not bodies are of the kind that would grow: they do then.
  hasBody = false;
  (void)(growGroup(autos) || growGroup(fixed) || growGroup(percents));
}

}  // namespace web::layout
