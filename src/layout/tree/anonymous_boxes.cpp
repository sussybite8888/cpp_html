// Anonymous boxes: every child list the builder touched is brought to the shape the algorithms rely on, idempotently.
// CSS 2.1 §9.2.1.1 anonymous block boxes (a block container's in-flow children are all block-level or all inline-level;
// floats and out-of-flow boxes may sit among either), LayoutNG's block-in-inline (a block inside an inline stays inside
// it, in an anonymous block that is a block-level item of the inline formatting context), Flexbox 1 §4 / Grid 2 §6
// (text runs become anonymous items), and the call sites of the table and ruby fixups. Runs follow Blink's
// GetInlineRun: a wrapped run starts at the first inline-level or neutral child and takes the neutral ones along.
#include "layout/forms/fieldset_layout.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/ruby/ruby_fixup.h"
#include "layout/table/table_fixup.h"

namespace web::layout {

namespace {

enum class ChildClass : uint8_t { Marker, Neutral, Inline, Block, Wrapper };

// The anonymous boxes this file creates: anonymous, block display, not the fixups' table boxes or generated images.
bool isWrapper(const LayoutObject& o) {
  return o.isAnonymousBox() && !o.isReplaced() && o.style().display() == style::EDisplay::Block;
}

ChildClass classify(const LayoutObject& o) {
  if (o.isListMarker()) return ChildClass::Marker;
  if (isWrapper(o)) return ChildClass::Wrapper;
  if (o.isFloating() || o.isOutOfFlowPositioned()) return ChildClass::Neutral;
  return o.isInlineLevel() ? ChildClass::Inline : ChildClass::Block;
}

bool isTableInternal(style::EDisplay d) {
  using D = style::EDisplay;
  return d == D::TableRow || d == D::TableCell || d == D::TableRowGroup || d == D::TableHeaderGroup ||
         d == D::TableFooterGroup || d == D::TableColumn || d == D::TableColumnGroup || d == D::TableCaption;
}

// Inline fragment references name the block whose lines held them; a moved object gets new ones at the next layout.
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

}  // namespace

void LayoutTreeBuilder::moveChild(LayoutObject& child, LayoutObject& newParent, LayoutObject* before) {
  std::unique_ptr<LayoutObject> owned = child.parent()->removeChild(child);
  clearInlineFragmentRefs(child);
  newParent.insertChild(std::move(owned), before);
}

// The wrapper's children take its place; the wrapper goes.
void LayoutTreeBuilder::unwrap(LayoutObject& parent, LayoutBox& wrapper) {
  while (LayoutObject* c = wrapper.firstChild()) moveChild(*c, parent, &wrapper);
  parent.removeChild(wrapper);
}

// One wrapper around the children in [first, end): an existing wrapper of the run absorbs the others.
void LayoutTreeBuilder::wrapRun(LayoutObject& parent, LayoutObject* first, LayoutObject* end) {
  LayoutObject* wrapper = nullptr;
  for (LayoutObject* c = first; c != end; c = c->nextSibling()) {
    if (isWrapper(*c)) {
      wrapper = c;
      break;
    }
  }
  if (!wrapper) {
    std::unique_ptr<LayoutBox> created = createAnonymousBox(parent.style());
    wrapper = created.get();
    parent.insertChild(std::move(created), first);
  }
  // Children in front of the wrapper go to its start, in order; the ones behind it to its end.
  LayoutObject* insertionPoint = wrapper->firstChild();
  bool behind = false;
  for (LayoutObject* c = first; c != end;) {
    LayoutObject* next = c->nextSibling();
    if (c == wrapper) {
      behind = true;
    } else if (isWrapper(*c)) {
      auto& other = static_cast<LayoutBox&>(*c);
      while (LayoutObject* inner = other.firstChild()) moveChild(*inner, *wrapper, behind ? nullptr : insertionPoint);
      parent.removeChild(other);
    } else {
      moveChild(*c, *wrapper, behind ? nullptr : insertionPoint);
    }
    c = next;
  }
}

void LayoutTreeBuilder::normalizeBlockContainer(LayoutBox& box) {
  // A wrapper may have received a block-level child (insertion in front of an object inside it) or lost its last
  // inline-level one: its children go back to the parent and are wrapped again below.
  for (LayoutObject* c = box.firstChild(); c;) {
    LayoutObject* next = c->nextSibling();
    if (isWrapper(*c)) {
      bool keep = false, broken = false;
      for (LayoutObject* i = c->firstChild(); i; i = i->nextSibling()) {
        const ChildClass k = classify(*i);
        keep |= k == ChildClass::Inline;
        broken |= k == ChildClass::Block || k == ChildClass::Wrapper;
      }
      if (!keep || broken) unwrap(box, static_cast<LayoutBox&>(*c));
    }
    c = next;
  }
  bool hasBlock = false;
  for (LayoutObject* c = box.firstChild(); c && !hasBlock; c = c->nextSibling()) hasBlock = classify(*c) == ChildClass::Block;
  if (!hasBlock) {  // Nothing needs separating: an inline formatting context (or only neutral children).
    for (LayoutObject* c = box.firstChild(); c;) {
      LayoutObject* next = c->nextSibling();
      if (isWrapper(*c)) unwrap(box, static_cast<LayoutBox&>(*c));
      c = next;
    }
    return;
  }
  for (LayoutObject* c = box.firstChild(); c;) {
    const ChildClass first = classify(*c);
    if (first == ChildClass::Block || first == ChildClass::Marker) {
      c = c->nextSibling();
      continue;
    }
    bool sawInline = false;
    size_t count = 0;
    LayoutObject* end = c;
    for (; end; end = end->nextSibling()) {
      const ChildClass k = classify(*end);
      if (k == ChildClass::Block || k == ChildClass::Marker) break;
      sawInline |= k == ChildClass::Inline || k == ChildClass::Wrapper;
      ++count;
    }
    if (sawInline && !(count == 1 && first == ChildClass::Wrapper)) wrapRun(box, c, end);
    c = end;
  }
}

// Flexbox 1 §4, Grid 2 §6: each run of text becomes an anonymous item; out-of-flow children stay direct children.
void LayoutTreeBuilder::normalizeFlexOrGridItems(LayoutBox& box) {
  for (LayoutObject* c = box.firstChild(); c;) {
    LayoutObject* next = c->nextSibling();
    if (isWrapper(*c)) {
      bool empty = true, broken = false;
      for (LayoutObject* i = c->firstChild(); i; i = i->nextSibling()) {
        empty = false;
        broken |= classify(*i) != ChildClass::Inline;
      }
      if (empty || broken) unwrap(box, static_cast<LayoutBox&>(*c));
    }
    c = next;
  }
  for (LayoutObject* c = box.firstChild(); c;) {
    ChildClass first = classify(*c);
    if (first != ChildClass::Inline && first != ChildClass::Wrapper) {
      c = c->nextSibling();
      continue;
    }
    size_t count = 0;
    LayoutObject* end = c;
    for (; end; end = end->nextSibling()) {
      const ChildClass k = classify(*end);
      if (k != ChildClass::Inline && k != ChildClass::Wrapper) break;
      ++count;
    }
    if (!(count == 1 && first == ChildClass::Wrapper)) wrapRun(box, c, end);
    c = end;
  }
}

// Block-in-inline: consecutive block-level children of an inline share one anonymous block; the inline itself is never
// split (Blink's LayoutInline::AddChildAsBlockInInline). Neutral children stay in the inline.
void LayoutTreeBuilder::normalizeInline(LayoutObject& inlineBox) {
  for (LayoutObject* c = inlineBox.firstChild(); c;) {
    LayoutObject* next = c->nextSibling();
    if (isWrapper(*c)) {
      bool keep = false, broken = false;
      for (LayoutObject* i = c->firstChild(); i; i = i->nextSibling()) {
        const ChildClass k = classify(*i);
        keep |= k == ChildClass::Block;
        broken |= k != ChildClass::Block;  // a neutral child stays in the inline, between the wrappers
      }
      if (!keep || broken) unwrap(inlineBox, static_cast<LayoutBox&>(*c));
    }
    c = next;
  }
  for (LayoutObject* c = inlineBox.firstChild(); c;) {
    const ChildClass first = classify(*c);
    if (first != ChildClass::Block && first != ChildClass::Wrapper) {
      c = c->nextSibling();
      continue;
    }
    size_t count = 0;
    LayoutObject* end = c;
    for (; end; end = end->nextSibling()) {
      const ChildClass k = classify(*end);
      if (k != ChildClass::Block && k != ChildClass::Wrapper) break;
      ++count;
    }
    if (!(count == 1 && first == ChildClass::Wrapper)) wrapRun(inlineBox, c, end);
    c = end;
  }
}

void LayoutTreeBuilder::normalizeChildList(LayoutObject& object) {
  if (object.isInline()) {
    normalizeInline(object);
    // The wrappers may hold table-internal boxes: the fixup takes LayoutBox parents.
    for (LayoutObject* c = object.firstChild(); c; c = c->nextSibling())
      if (isWrapper(*c)) normalizeChildList(*c);
    return;
  }
  // The view's children are the root box and the top layer (block-level by CSS Position 4 §2): nothing to wrap.
  if (!object.isBox() || object.isReplaced() || object.isView()) return;
  auto& box = static_cast<LayoutBox&>(object);
  if (box.foreignLayoutAlgorithm()) return;
  const FormattingContextKind kind = box.formattingContextKind();
  // A wrapper's shape is its parent's business (markChildListChanged marks the parent too).
  if (!isWrapper(box) && kind == FormattingContextKind::Fieldset && isFieldsetBox(box)) {
    // layout-replaced-forms: rendered legend + one anonymous flow-root content box (forms/fieldset_layout.h).
    if (LayoutBox* content = arrangeFieldsetChildren(*this, box)) normalizeChildList(*content);
  } else if (!isWrapper(box)) {
    switch (kind) {
      case FormattingContextKind::Flex: case FormattingContextKind::Grid: normalizeFlexOrGridItems(box); break;
      case FormattingContextKind::Block: case FormattingContextKind::TableCell: case FormattingContextKind::Fieldset:
      case FormattingContextKind::Ruby: case FormattingContextKind::MathML:
        normalizeBlockContainer(box);
        break;
      default: break;
    }
  }
  // Fixups after the block/inline separation, so their anonymous boxes are block-level like the rest (CSS Tables 3
  // §3.1 is defined on the box tree after display: contents and white space removal).
  bool tableChild = kind == FormattingContextKind::Table || kind == FormattingContextKind::TableRowGroup ||
                    kind == FormattingContextKind::TableRow;
  for (LayoutObject* c = box.firstChild(); c && !tableChild; c = c->nextSibling())
    tableChild = !c->isText() && isTableInternal(c->style().display());
  if (tableChild) fixupTableChildren(*this, box);
  if (kind == FormattingContextKind::Ruby) fixupRubyChildren(*this, box);
}

}  // namespace web::layout
