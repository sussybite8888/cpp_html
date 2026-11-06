// The box tree shape of a <fieldset> (fieldset_layout.h): rendered legend first, everything else in one anonymous
// flow-root box (Blink's LayoutFieldset::AddChild and its "fieldset content" anonymous block).
#include <vector>

#include "dom/element.h"
#include "layout/forms/fieldset_layout.h"
#include "layout/layout_tree_builder.h"

namespace web::layout {

namespace {

bool isHTMLNamed(const LayoutObject& o, const char* name) {
  if (o.isPseudoElement() || !o.node() || !o.node()->isElementNode()) return false;
  const auto& e = static_cast<const dom::Element&>(*o.node());
  return e.isHTMLElement() && e.localName() == name;
}

bool isContentBox(const LayoutObject& o) {
  return o.isAnonymousBox() && !o.isReplaced() && o.style().display() == style::EDisplay::FlowRoot;
}

// A moved object's inline fragment references name the block whose lines held them (anonymous_boxes.cpp does the same).
void clearRefs(LayoutObject& root) {
  for (LayoutObject* o = &root; o; o = o->nextInPreOrder(&root)) {
    if (o->isText()) static_cast<LayoutText*>(o)->clearFragmentRefs();
    else if (o->isInline()) static_cast<LayoutInline*>(o)->clearFragmentRefs();
  }
}

void moveBefore(LayoutObject& child, LayoutObject& newParent, LayoutObject* before) {
  std::unique_ptr<LayoutObject> owned = child.parent()->removeChild(child);
  clearRefs(child);
  newParent.insertChild(std::move(owned), before);
}

bool isLegendCandidate(const LayoutObject& o) {
  return o.isBox() && !o.isAnonymous() && isHTMLNamed(o, "legend") && !o.isFloating() && !o.isOutOfFlowPositioned();
}

}  // namespace

bool isFieldsetBox(const LayoutBox& box) { return !box.isAnonymous() && isHTMLNamed(box, "fieldset"); }

LayoutBox* renderedLegendOf(const LayoutBox& fieldset) {
  for (LayoutObject* c = fieldset.firstChild(); c; c = c->nextSibling())
    if (isLegendCandidate(*c)) return static_cast<LayoutBox*>(c);
  return nullptr;
}

LayoutBox* arrangeFieldsetChildren(LayoutTreeBuilder& builder, LayoutBox& fieldset) {
  LayoutBox* content = nullptr;
  std::vector<LayoutObject*> order;  // logical children in tree order, the content box dissolved
  for (LayoutObject* c = fieldset.firstChild(); c; c = c->nextSibling()) {
    if (!content && isContentBox(*c)) {
      content = static_cast<LayoutBox*>(c);
      for (LayoutObject* i = content->firstChild(); i; i = i->nextSibling()) order.push_back(i);
    } else {
      order.push_back(c);
    }
  }
  // Blink FindInFlowLegend: the first in-flow <legend> that is a direct child of the fieldset (the content box only
  // holds the ones that are not rendered).
  LayoutObject* legend = nullptr;
  for (LayoutObject* o : order) {
    if (o->parent() == &fieldset && isLegendCandidate(*o)) {
      legend = o;
      break;
    }
  }
  if (!legend) {
    // A legend that lost its place in front (the first one was removed): the first one in the content box takes over.
    for (LayoutObject* o : order) {
      if (isLegendCandidate(*o)) {
        legend = o;
        break;
      }
    }
  }
  std::vector<LayoutObject*> rest;
  for (LayoutObject* o : order)
    if (o != legend) rest.push_back(o);
  if (rest.empty()) {
    // Only a legend is left: it must leave the content box before that goes.
    if (legend && legend->parent() != &fieldset) moveBefore(*legend, fieldset, content);
    if (content) fieldset.removeChild(*content);
    return nullptr;
  }
  if (!content) {
    std::unique_ptr<LayoutBox> created = builder.createAnonymousBox(fieldset.style(), style::EDisplay::FlowRoot);
    content = created.get();
    fieldset.insertChild(std::move(created), nullptr);
  }
  // Everything but the legend, in order, inside the content box.
  LayoutObject* cursor = content->firstChild();
  for (LayoutObject* o : rest) {
    if (o == cursor) {
      cursor = cursor->nextSibling();
      continue;
    }
    moveBefore(*o, *content, cursor);
  }
  if (legend && (legend->parent() != &fieldset || legend->nextSibling() != content)) moveBefore(*legend, fieldset, content);
  return content;
}

}  // namespace web::layout
