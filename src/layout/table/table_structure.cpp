// The grid of a table (CSS Tables 3 §3.2, CSS 2.1 §17.2, §17.5). See the header.
#include "layout/table/table_structure.h"

#include <algorithm>

#include "dom/element.h"
#include "html/elements/tables/html_table_elements.h"

namespace web::layout {

namespace {

const html::HTMLTableCellElement* cellElement(const LayoutBox& box) {
  if (box.isPseudoElement() || !box.node()) return nullptr;
  return dynamic_cast<const html::HTMLTableCellElement*>(box.node());
}

const html::HTMLTableColElement* colElement(const LayoutBox& box) {
  if (box.isPseudoElement() || !box.node()) return nullptr;
  return dynamic_cast<const html::HTMLTableColElement*>(box.node());
}

uint32_t columnSpanOf(const LayoutBox& box) {
  const html::HTMLTableColElement* e = colElement(box);
  return e ? std::max(1u, e->span()) : 1u;
}

bool isRowGroup(style::EDisplay d) {
  using D = style::EDisplay;
  return d == D::TableRowGroup || d == D::TableHeaderGroup || d == D::TableFooterGroup;
}

// HTML §4.9.12 "forming a table" for one row group: rowspan=0 and a span past the end stop at the end of the group, a cell
// goes in the first slot no cell from above takes. `occupiedUntil` says per column up to which row it is taken.
void placeSectionCells(TableStructure& s, TableSectionSlot& section, uint32_t sectionIndex, bool isFixedLayout) {
  const uint32_t endRow = [&] {
    uint32_t count = 0;
    for (const LayoutObject* c = section.box->firstChild(); c; c = c->nextSibling())
      if (c->style().display() == style::EDisplay::TableRow && canBeTablePart(*c)) ++count;
    return section.firstRow + count;
  }();
  std::vector<uint32_t> occupiedUntil;
  for (LayoutObject* r = section.box->firstChild(); r; r = r->nextSibling()) {
    if (r->style().display() != style::EDisplay::TableRow || !canBeTablePart(*r)) continue;
    const auto rowIndex = static_cast<uint32_t>(s.rows.size());
    TableRowSlot row;
    row.box = static_cast<LayoutBox*>(r);
    row.firstCell = static_cast<uint32_t>(s.cells.size());
    row.section = sectionIndex;
    uint32_t column = 0;
    for (LayoutObject* c = r->firstChild(); c; c = c->nextSibling()) {
      if (c->style().display() != style::EDisplay::TableCell || !canBeTablePart(*c)) continue;
      auto* box = static_cast<LayoutBox*>(c);
      while (column < occupiedUntil.size() && occupiedUntil[column] > rowIndex) ++column;
      TableCellSlot cell;
      cell.box = box;
      cell.row = rowIndex;
      cell.column = std::min(column, kMaxTableColumns - 1);
      const html::HTMLTableCellElement* element = cellElement(*box);
      const uint32_t specifiedColspan = element ? std::max(1u, element->colSpan()) : 1;
      const uint32_t specifiedRowspan = element ? element->rowSpan() : 1;
      cell.colspan = std::min(specifiedColspan, kMaxTableColumns - cell.column);
      cell.rowspan = specifiedRowspan == 0 ? endRow - rowIndex : std::min(specifiedRowspan, endRow - rowIndex);
      if (cell.rowspan > 1) {
        const uint32_t end = cell.column + cell.colspan;
        if (occupiedUntil.size() < end) occupiedUntil.resize(end, 0);
        for (uint32_t i = cell.column; i < end; ++i) occupiedUntil[i] = std::max(occupiedUntil[i], rowIndex + cell.rowspan);
      }
      column = cell.column + cell.colspan;
      // A trailing part of a colspan makes no column of its own in auto layout: Blink's ComputeMaxColumn.
      s.cellColumnCount = std::max(s.cellColumnCount, isFixedLayout ? column : cell.column + 1);
      s.cells.push_back(cell);
      ++row.cellCount;
    }
    s.rows.push_back(row);
    ++section.rowCount;
  }
}

}  // namespace

bool canBeTablePart(const LayoutObject& o) {
  if (!o.isBox() || o.isReplaced() || static_cast<const LayoutBox&>(o).foreignLayoutAlgorithm()) return false;
  if (!o.node() || o.isPseudoElement() || !o.node()->isElementNode()) return true;
  const auto& element = static_cast<const dom::Element&>(*o.node());
  if (!element.isHTMLElement()) return true;
  static const AtomicString kNames[] = {AtomicString("input"), AtomicString("select"), AtomicString("button"), AtomicString("textarea"),
                                        AtomicString("fieldset"), AtomicString("legend"), AtomicString("meter"), AtomicString("progress"),
                                        AtomicString("marquee")};
  for (const AtomicString& name : kNames)
    if (element.localName() == name) return false;
  return true;
}

void TableStructure::build(LayoutBox& table, bool isFixedLayout) {
  *this = TableStructure();
  LayoutBox* header = nullptr;
  LayoutBox* footer = nullptr;
  std::vector<LayoutBox*> bodies;
  uint32_t nextColumn = 0;
  const auto addColumns = [&](uint32_t span) {
    const uint32_t start = nextColumn;
    nextColumn = std::min(nextColumn + span, kMaxTableColumns);
    return start;
  };
  using D = style::EDisplay;
  for (LayoutObject* c = table.firstChild(); c; c = c->nextSibling()) {
    if (!canBeTablePart(*c)) continue;
    auto* box = static_cast<LayoutBox*>(c);
    const D display = box->style().display();
    if (display == D::TableCaption) {
      captions.push_back(box);
    } else if (display == D::TableColumn) {
      TableColumnSlot slot;
      slot.box = box;
      slot.span = columnSpanOf(*box);
      slot.start = addColumns(slot.span);
      columnSlots.push_back(slot);
    } else if (display == D::TableColumnGroup) {
      // CSS 2.1 §17.2: a column group with col children takes its columns from them, without any from its span.
      TableColumnSlot group;
      group.box = box;
      group.isGroup = true;
      group.start = nextColumn;
      group.span = 0;
      const size_t groupIndex = columnSlots.size();
      columnSlots.push_back(group);
      for (LayoutObject* k = box->firstChild(); k; k = k->nextSibling()) {
        if (k->style().display() != D::TableColumn || !canBeTablePart(*k)) continue;
        TableColumnSlot slot;
        slot.box = static_cast<LayoutBox*>(k);
        slot.group = box;
        slot.span = columnSpanOf(*slot.box);
        slot.start = addColumns(slot.span);
        columnSlots.push_back(slot);
        columnSlots[groupIndex].hasChildren = true;
        columnSlots[groupIndex].span += slot.span;
      }
      if (!columnSlots[groupIndex].hasChildren) {
        columnSlots[groupIndex].span = columnSpanOf(*box);
        addColumns(columnSlots[groupIndex].span);
      }
    } else if (display == D::TableHeaderGroup && !header) {
      header = box;
    } else if (display == D::TableFooterGroup && !footer) {
      footer = box;
    } else if (isRowGroup(display)) {
      bodies.push_back(box);
    }
  }
  specifiedColumnCount = nextColumn;
  sections.reserve(bodies.size() + 2);
  const auto addSection = [&](LayoutBox* box, bool isBody) {
    TableSectionSlot section;
    section.box = box;
    section.firstRow = static_cast<uint32_t>(rows.size());
    section.isBody = isBody;
    placeSectionCells(*this, section, static_cast<uint32_t>(sections.size()), isFixedLayout);
    sections.push_back(section);
  };
  if (header) addSection(header, false);
  for (LayoutBox* body : bodies) addSection(body, true);
  if (footer) addSection(footer, false);
}

const TableCellSlot* TableStructure::findCell(const LayoutBox& cell) const {
  if (cellIndex_.size() != cells.size()) {
    cellIndex_.clear();
    cellIndex_.reserve(cells.size());
    for (uint32_t i = 0; i < cells.size(); ++i) cellIndex_.emplace_back(cells[i].box, i);
    std::sort(cellIndex_.begin(), cellIndex_.end());
  }
  const auto it = std::lower_bound(cellIndex_.begin(), cellIndex_.end(), std::make_pair(&cell, uint32_t{0}),
                                   [](const auto& a, const auto& b) { return a.first < b.first; });
  return it != cellIndex_.end() && it->first == &cell ? &cells[it->second] : nullptr;
}

bool isCollapsedRow(const TableStructure& s, const TableRowSlot& row) {
  return row.box->style().visibility() == style::EVisibility::Collapse ||
         s.sections[row.section].box->style().visibility() == style::EVisibility::Collapse;
}

}  // namespace web::layout
