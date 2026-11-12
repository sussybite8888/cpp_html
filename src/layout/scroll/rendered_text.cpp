// HTMLElement.innerText (HTML §3.2.8.2 "rendered text collection steps") over the layout tree: the CSS-aware provider
// html asked for (HTMLElement::setInnerTextProvider). Text comes from the white-space processed, text-transformed text
// content of the inline formatting context (what the CSS text boxes show), so collapsing, `pre`, text-transform and soft
// hyphens follow the computed style; block-level boxes (by computed, blockified display) add required line breaks,
// `visibility` hides text, table cells and rows add their tab and newline.
#include <algorithm>
#include <optional>
#include <vector>

#include "base/string.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "html/elements/html_element.h"
#include "layout/inline/inline_item.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/scroll/cssom_internal.h"

namespace web::layout {

namespace {

using style::EDisplay;

// One item of the collection: a string, or a required line break count (strings are empty for counts).
struct Item {
  String text;
  int breaks = 0;
};

bool isBlockLevelDisplay(EDisplay d) {
  switch (d) {
    case EDisplay::Block: case EDisplay::ListItem: case EDisplay::Table: case EDisplay::Flex: case EDisplay::Grid:
    case EDisplay::FlowRoot: case EDisplay::WebkitBox: case EDisplay::TableCaption: case EDisplay::Math:
      return true;
    default:
      return false;
  }
}

bool isRowGroup(EDisplay d) {
  return d == EDisplay::TableRowGroup || d == EDisplay::TableHeaderGroup || d == EDisplay::TableFooterGroup;
}

EDisplay displayOf(const dom::Node& n) {
  const LayoutObject* o = n.isElementNode() ? n.layoutObject() : nullptr;
  return o ? o->style().display() : EDisplay::None;
}

// Whether a later `table-row` follows `row` in its table, directly or in a following row group (§3.2.8.2 step 6).
bool hasLaterRow(const dom::Node& row) {
  for (const dom::Node* cur = &row; cur; cur = dom::FlatTreeTraversal::parent(*cur)) {
    const EDisplay d = displayOf(*cur);
    if (cur != &row && (d == EDisplay::Table || d == EDisplay::InlineTable)) return false;
    for (const dom::Node* s = dom::FlatTreeTraversal::nextSibling(*cur); s; s = dom::FlatTreeTraversal::nextSibling(*s)) {
      const EDisplay sd = displayOf(*s);
      if (sd == EDisplay::TableRow) return true;
      if (isRowGroup(sd))
        for (const dom::Node* c = dom::FlatTreeTraversal::firstChild(*s); c; c = dom::FlatTreeTraversal::nextSibling(*c))
          if (displayOf(*c) == EDisplay::TableRow) return true;
    }
  }
  return false;
}

bool hasLaterCell(const dom::Node& cell) {
  for (const dom::Node* s = dom::FlatTreeTraversal::nextSibling(cell); s; s = dom::FlatTreeTraversal::nextSibling(*s))
    if (displayOf(*s) == EDisplay::TableCell) return true;
  return false;
}

// The characters of a Text node's CSS text boxes: its slice of the text content of the inline formatting context (both
// parts of a ::first-letter split).
void appendTextOf(const LayoutText& lt, StringBuilder& out) {
  for (const InlineFragmentRef& ref : lt.fragmentRefs()) {
    PhysicalRect rect;
    const PhysicalFragment* f = resolveInlineFragmentRef(ref, &rect);
    if (!f || !f->isText() || f->layoutObject() != &lt) continue;
    const auto& tf = static_cast<const PhysicalTextFragment&>(*f);
    const InlineItemsData* data = tf.itemsData().get();
    if (!data || !data->offsetMapping) return;
    const auto [start, end] = data->offsetMapping->textContentRange(lt);
    if (end > start && end <= data->textContent.length()) out.append(data->textContent.view().substr(start, end - start));
    return;  // every fragment of the object shares the one text content
  }
}

void collect(const dom::Node& node, std::vector<Item>& out) {
  if (node.isTextNode()) {
    const LayoutObject* o = node.layoutObject();
    if (!o || !o->isText() || o->style().visibility() != style::EVisibility::Visible) return;
    StringBuilder b;
    if (const LayoutObject* part = static_cast<const LayoutText*>(o)->firstLetterPart())
      for (const LayoutObject* d = part->isText() ? part : part->firstChild(); d; d = d->nextInPreOrder(part))
        if (d->isText()) appendTextOf(static_cast<const LayoutText&>(*d), b);
    appendTextOf(static_cast<const LayoutText&>(*o), b);
    out.push_back({b.releaseString(), 0});
    return;
  }
  if (!node.isElementNode()) return;
  const auto& element = static_cast<const dom::Element&>(node);
  const LayoutObject* o = element.layoutObject();
  // §3.2.8.2 step 3: "not being rendered" ends the element; display: contents has no box either but its children are
  // rendered, so they are still visited.
  if (!o && !(element.computedStyle() && element.computedStyle()->display() == EDisplay::Contents)) return;
  if (element.isHTMLElement() && element.localName() == AtomicString("textarea")) return;
  // Step 1: the children first.
  const size_t start = out.size();
  for (const dom::Node* c = dom::FlatTreeTraversal::firstChild(node); c; c = dom::FlatTreeTraversal::nextSibling(*c)) collect(*c, out);
  if (!o) return;
  // Step 2: an element that is not visible contributes only what its children (which may be visible) produced.
  if (o->style().visibility() != style::EVisibility::Visible) return;
  const EDisplay display = o->style().display();
  if (element.isHTMLElement() && element.localName() == AtomicString("br")) out.push_back({String("\n"), 0});
  if (display == EDisplay::TableCell && hasLaterCell(node)) out.push_back({String("\t"), 0});
  if (display == EDisplay::TableRow && hasLaterRow(node)) out.push_back({String("\n"), 0});
  int breaks = 0;
  if (element.isHTMLElement() && element.localName() == AtomicString("p")) breaks = 2;
  else if (isBlockLevelDisplay(display)) breaks = 1;
  if (breaks) {
    out.insert(out.begin() + static_cast<long>(start), Item{String(), breaks});
    out.push_back({String(), breaks});
  }
}

// §3.2.8.2 "innerText getter" steps 3-5: results without the line break counts at its ends or empty strings, each run
// of counts replaced by that many LFs (the largest count).
String finish(const std::vector<Item>& items) {
  size_t first = 0, last = items.size();
  while (first < last && items[first].breaks && items[first].text.isEmpty()) ++first;
  while (last > first && items[last - 1].breaks && items[last - 1].text.isEmpty()) --last;
  StringBuilder b;
  int pending = 0;
  for (size_t i = first; i < last; ++i) {
    const Item& item = items[i];
    if (item.breaks && item.text.isEmpty()) {
      pending = std::max(pending, item.breaks);
      continue;
    }
    if (item.text.isEmpty()) continue;
    for (; pending > 0; --pending) b.append(u'\n');
    b.append(item.text.view());
  }
  return b.releaseString();
}

}  // namespace

void installInnerTextProvider() {
  static bool installed = false;
  if (installed) return;
  installed = true;
  html::HTMLElement::setInnerTextProvider([](const html::HTMLElement& element) -> std::optional<String> {
    if (!element.layoutObject()) return std::nullopt;
    std::vector<Item> items;
    collect(element, items);
    return finish(items);
  });
}

}  // namespace web::layout
