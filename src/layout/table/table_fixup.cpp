// CSS Tables 3 §3.1 "Fixup" and CSS 2.1 §17.2.1, the way Blink's LayoutObject::AddChild and LayoutTable::AddChild come out:
//   - a child of a table that is no caption, column, column group or row group goes in an anonymous row group, a run of such
//     children in one; out-of-flow children and floats are no exception (their display is block by then);
//   - a child of a row group that is no row goes in an anonymous row, a child of a row that is no cell in an anonymous cell;
//   - anywhere else, a run of table-internal boxes goes in an anonymous table; next to inline content in a LayoutInline an
//     anonymous inline-table, so that it stays on the line.
// The boxes that are not asked for by CSS (the children of a col, anything but a col in a colgroup) stay in the tree, but the table
// algorithm never looks at them: they get no fragment, so CSSOM View says they have no box, as it does in Chrome.
//
// The builder knows only the logical structure: it treats anonymous boxes as transparent (layout.md §3) and may put a new object
// next to its logical sibling inside one of them. So this works from the logical children each time: when `parent`'s anonymous
// descendants are not what its logical children call for, they are taken apart and made again.
#include "layout/table/table_fixup.h"

#include <memory>
#include <vector>

#include "layout/layout_object.h"
#include "layout/layout_tree_builder.h"
#include "layout/table/table_structure.h"

namespace web::layout {

namespace {

using style::EDisplay;

enum class Context : uint8_t { Table, RowGroup, Row, Other };

bool isRowGroupDisplay(EDisplay d) { return d == EDisplay::TableRowGroup || d == EDisplay::TableHeaderGroup || d == EDisplay::TableFooterGroup; }

bool isTableInternalDisplay(EDisplay d) {
  return isRowGroupDisplay(d) || d == EDisplay::TableRow || d == EDisplay::TableCell || d == EDisplay::TableColumn ||
         d == EDisplay::TableColumnGroup || d == EDisplay::TableCaption;
}

bool isTableInternal(const LayoutObject& o) { return canBeTablePart(o) && isTableInternalDisplay(o.style().display()); }

// The boxes this file makes.
bool isAnonymousTablePart(const LayoutObject& o) {
  if (!o.isAnonymousBox() || o.isReplaced()) return false;
  const EDisplay d = o.style().display();
  return isTableInternalDisplay(d) || d == EDisplay::Table || d == EDisplay::InlineTable;
}

Context contextOf(const LayoutBox& box) {
  switch (box.style().display()) {
    case EDisplay::Table: case EDisplay::InlineTable: return Context::Table;
    case EDisplay::TableRowGroup: case EDisplay::TableHeaderGroup: case EDisplay::TableFooterGroup: return Context::RowGroup;
    case EDisplay::TableRow: return Context::Row;
    default: return Context::Other;
  }
}

// A child that can stay where it is in this context.
bool belongsIn(const LayoutObject& o, Context context) {
  if (!canBeTablePart(o)) return context == Context::Other;
  const EDisplay d = o.style().display();
  switch (context) {
    case Context::Table:
      return isRowGroupDisplay(d) || d == EDisplay::TableCaption || d == EDisplay::TableColumn || d == EDisplay::TableColumnGroup;
    case Context::RowGroup: return d == EDisplay::TableRow;
    case Context::Row: return d == EDisplay::TableCell;
    case Context::Other: return !isTableInternalDisplay(d);
  }
  return false;
}

Context contextInside(Context context) {
  switch (context) {
    case Context::Table: return Context::RowGroup;
    case Context::RowGroup: return Context::Row;
    case Context::Row: return Context::Other;
    case Context::Other: return Context::Table;
  }
  return Context::Other;
}

EDisplay anonymousDisplayFor(Context context) {
  switch (context) {
    case Context::Table: return EDisplay::TableRowGroup;
    case Context::RowGroup: return EDisplay::TableRow;
    case Context::Row: return EDisplay::TableCell;
    case Context::Other: return EDisplay::Table;
  }
  return EDisplay::Table;
}

// Whether the anonymous boxes in `parent` are exactly what `parent`'s logical children ask for. Two anonymous boxes in a row
// should have been one, an empty one should not be there.
bool isWellFormed(const LayoutObject& parent, Context context) {
  bool previousWasAnonymous = false;
  for (const LayoutObject* c = parent.firstChild(); c; c = c->nextSibling()) {
    if (isAnonymousTablePart(*c)) {
      const EDisplay expected = anonymousDisplayFor(context);
      const EDisplay d = c->style().display();
      if (d != expected && !(expected == EDisplay::Table && d == EDisplay::InlineTable)) return false;
      if (previousWasAnonymous || !c->firstChild() || !isWellFormed(*c, contextInside(context))) return false;
      previousWasAnonymous = true;
      continue;
    }
    if (!belongsIn(*c, context)) return false;
    previousWasAnonymous = false;
  }
  return true;
}

// As in the builder's own moveChild: inline fragment references name the block whose lines held them.
void clearInlineFragmentRefs(LayoutObject& root) {
  for (LayoutObject* o = &root; o;) {
    if (o->isText()) static_cast<LayoutText*>(o)->clearFragmentRefs();
    if (o->isInline()) {
      static_cast<LayoutInline*>(o)->clearFragmentRefs();
      if (o->firstChild()) {
        o = o->firstChild();
        continue;
      }
    }
    if (o == &root) return;
    o = o->nextInPreOrderAfterChildren(&root);
  }
}

using Items = std::vector<std::unique_ptr<LayoutObject>>;

bool isEmptyAnonymous(const LayoutObject& o) {
  if (!o.isAnonymousBox() || o.isReplaced()) return false;
  for (const LayoutObject* c = o.firstChild(); c; c = c->nextSibling())
    if (!isEmptyAnonymous(*c)) return false;
  return true;
}

// Takes the children out, anonymous table parts dissolved. Those go away here, as do anonymous boxes with nothing in them.
void takeLogicalChildren(LayoutObject& parent, Items& items) {
  while (LayoutObject* c = parent.firstChild()) {
    std::unique_ptr<LayoutObject> owned = parent.removeChild(*c);
    if (isEmptyAnonymous(*owned)) continue;
    if (isAnonymousTablePart(*owned)) {
      takeLogicalChildren(*owned, items);
      continue;
    }
    clearInlineFragmentRefs(*owned);
    items.push_back(std::move(owned));
  }
}

void arrange(LayoutTreeBuilder& builder, LayoutObject& parent, Context context, Items& items, size_t begin, size_t end,
             LayoutObject* before = nullptr) {
  for (size_t i = begin; i < end;) {
    if (belongsIn(*items[i], context)) {
      parent.insertChild(std::move(items[i]), before);
      ++i;
      continue;
    }
    size_t runEnd = i + 1;
    while (runEnd < end && !belongsIn(*items[runEnd], context)) ++runEnd;
    std::unique_ptr<LayoutBox> anonymous = builder.createAnonymousBox(parent.style(), anonymousDisplayFor(context));
    LayoutBox& box = *anonymous;
    parent.insertChild(std::move(anonymous), before);
    arrange(builder, box, contextInside(context), items, i, runEnd);
    i = runEnd;
  }
}

// CSS Tables 3 §3.1: inside an inline box the anonymous table is an inline-table. normalizeInline has put the run in a
// block-in-inline wrapper by now: the wrapper becomes that table, or the block-level part of its children stays in it and the
// table goes next to it. The builder is iterating over the inline's children while this runs: nothing there goes away.
void fixupBlockInInline(LayoutTreeBuilder& builder, LayoutBox& wrapper) {
  LayoutObject& inlineParent = *wrapper.parent();
  Items items;
  takeLogicalChildren(wrapper, items);
  LayoutObject* before = wrapper.nextSibling();
  bool usedWrapper = false;
  for (size_t i = 0; i < items.size();) {
    const bool isInternal = isTableInternal(*items[i]);
    size_t runEnd = i + 1;
    while (runEnd < items.size() && isTableInternal(*items[runEnd]) == isInternal) ++runEnd;
    const EDisplay display = isInternal ? EDisplay::InlineTable : EDisplay::Block;
    LayoutBox* target = nullptr;
    if (!usedWrapper) {
      target = &wrapper;
      usedWrapper = true;
      if (display != wrapper.style().display()) {
        style::StyleDifference difference;
        difference.layout = true;
        wrapper.setStyle(builder.createAnonymousBox(inlineParent.style(), display)->styleRef(), difference);
      }
    } else {
      std::unique_ptr<LayoutBox> created = builder.createAnonymousBox(inlineParent.style(), display);
      target = created.get();
      inlineParent.insertChild(std::move(created), before);
    }
    if (isInternal) {
      arrange(builder, *target, Context::Table, items, i, runEnd);
    } else {
      for (size_t k = i; k < runEnd; ++k) target->insertChild(std::move(items[k]), nullptr);
    }
    i = runEnd;
  }
}

// The builder puts a new object next to its logical sibling, and that sibling can be deep in anonymous boxes: a block in an anonymous
// row of a plain block's anonymous table, a row in the anonymous cell of a table. That is not the place for it, and which place is
// depends on what comes before and after it: all the box around the anonymous boxes holds is arranged anew. The anonymous boxes on the
// way down to `keep` cannot go yet, the builder is iterating over their children: they stay, empty, after the rest.
void takeItemsAround(LayoutObject& from, const LayoutObject& keep, Items& items) {
  for (LayoutObject* c = from.firstChild(); c;) {
    LayoutObject* next = c->nextSibling();
    bool isOnPath = false;
    for (const LayoutObject* a = &keep; a && !isOnPath; a = a->parent()) isOnPath = a == c;
    if (isOnPath) {
      takeItemsAround(*c, keep, items);
    } else {
      std::unique_ptr<LayoutObject> owned = from.removeChild(*c);
      if (isAnonymousTablePart(*owned)) {
        takeLogicalChildren(*owned, items);
      } else if (!isEmptyAnonymous(*owned)) {
        clearInlineFragmentRefs(*owned);
        items.push_back(std::move(owned));
      }
    }
    c = next;
  }
}

bool hoistMisplacedChildren(LayoutTreeBuilder& builder, LayoutBox& parent) {
  if (!isAnonymousTablePart(parent)) return false;
  const Context context = contextOf(parent);
  bool isMisplaced = false;
  for (const LayoutObject* c = parent.firstChild(); c && !isMisplaced; c = c->nextSibling())
    isMisplaced = !isAnonymousTablePart(*c) && !belongsIn(*c, context);
  if (!isMisplaced) return false;
  LayoutObject* top = &parent;
  while (top->parent() && isAnonymousTablePart(*top->parent())) top = top->parent();
  LayoutObject* around = top->parent();
  if (!around || !around->isBox()) return false;
  Items items;
  takeItemsAround(*around, parent, items);
  arrange(builder, *around, contextOf(static_cast<LayoutBox&>(*around)), items, 0, items.size(), top);
  return true;
}

// An anonymous table part that has lost all it held cannot remove itself: the builder is iterating over its parent's children. An
// anonymous block without anything in it is nothing to anyone, and normalization of its parent removes it when it gets to it.
void neutralizeIfEmpty(LayoutTreeBuilder& builder, LayoutBox& parent) {
  style::StyleDifference difference;
  difference.layout = true;
  for (LayoutObject* a = &parent; a && a->parent() && a->isAnonymousBox() && isEmptyAnonymous(*a); a = a->parent()) {
    const EDisplay d = a->style().display();
    if (isAnonymousTablePart(*a) && d != EDisplay::InlineTable)
      a->setStyle(builder.createAnonymousBox(a->parent()->style(), EDisplay::Block)->styleRef(), difference);
  }
}

}  // namespace

void fixupTableChildren(LayoutTreeBuilder& builder, LayoutBox& parent) {
  if (parent.isReplaced() || parent.formattingContextKind() == FormattingContextKind::TableColumn) return;
  if (parent.isBlockInInline() && parent.style().display() == EDisplay::Block) {
    bool hasInternal = false;
    for (const LayoutObject* c = parent.firstChild(); c && !hasInternal; c = c->nextSibling()) hasInternal = isTableInternal(*c);
    if (hasInternal) {
      fixupBlockInInline(builder, parent);
      return;
    }
  }
  if (hoistMisplacedChildren(builder, parent)) {
    neutralizeIfEmpty(builder, parent);
    return;
  }
  const Context context = contextOf(parent);
  if (!isWellFormed(parent, context)) {
    Items items;
    takeLogicalChildren(parent, items);
    arrange(builder, parent, context, items, 0, items.size());
  }
  neutralizeIfEmpty(builder, parent);
}

}  // namespace web::layout
