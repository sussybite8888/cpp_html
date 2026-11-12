// Rich text editing commands on the DOM of an editing host (the execCommand spec's algorithms as Chrome's editing
// commands shape the result: Blink's DeleteSelectionCommand, InsertTextCommand, InsertLineBreakCommand,
// InsertParagraphSeparatorCommand, ApplyStyleCommand and friends). Every change goes through an EditRecorder so the
// Editor's undo steps can revert and reapply it.
#include <algorithm>

#include "base/exception_state.h"
#include "browser/editing/editing_internal.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "style/computed_style.h"

namespace web::browser::editing {

namespace {

constexpr int kBudget = 200000;  // nodes visited per walk: a bound for hostile documents

dom::Node* childAt(dom::Node& n, unsigned i) {
  return n.isContainerNode() ? dom::NodeTraversal::childAt(static_cast<dom::ContainerNode&>(n), i) : nullptr;
}

RefPtr<dom::Element> makeElement(dom::Document& d, const char* tag) {
  ExceptionState es;
  RefPtr<dom::Element> e = d.createElement(AtomicString(tag), es);
  return es.hadException() ? nullptr : e;
}

dom::QualifiedName attr(const AtomicString& name) { return dom::QualifiedName::attribute(name); }

bool isBr(const dom::Node* n) { return n && isHTMLTag(*n, "br"); }
bool isWhitespace(char16_t c) { return c == u' ' || c == 0xA0 || c == u'\t' || c == u'\n' || c == u'\r'; }

// A text is rendered when its parent box is (a text split off by this command has no box of its own yet).
bool isRendered(const dom::Node& text) {
  if (text.layoutObject()) return true;
  const dom::Node* parent = text.parentNode();
  return parent && parent->layoutObject() && hasVisibleContent(text);
}

enum class Leaf : uint8_t { None, Content, Break };

// What lies before the caret on its line inside `block`: content, a <br> (the line starts after it), or nothing.
Leaf leafBefore(const Position& caret, const dom::Element& block) {
  dom::Node* n = nullptr;
  if (caret.node->isTextNode()) {
    const String& data = static_cast<dom::Text&>(*caret.node).data();
    for (unsigned i = 0; i < caret.offset && i < data.length(); ++i)
      if (!isWhitespace(data[i]) || data[i] == 0xA0) return Leaf::Content;
    n = dom::NodeTraversal::previous(*caret.node, &block);
  } else if (caret.offset > 0) {
    n = childAt(*caret.node, caret.offset - 1);
    if (n && !isAtomic(*n)) {
      if (dom::Node* last = dom::NodeTraversal::lastWithin(*n)) n = last;
    }
  } else {
    n = dom::NodeTraversal::previous(*caret.node, &block);
  }
  for (int budget = 4096; n && n != &block && budget-- > 0; n = dom::NodeTraversal::previous(*n, &block)) {
    if (n->contains(caret.node.get())) continue;  // an ancestor: its earlier children were seen
    if (enclosingBlock(*n, const_cast<dom::Element*>(&block)) != &block && !n->contains(&block)) return Leaf::None;
    if (n->isTextNode() && hasVisibleContent(*n)) return Leaf::Content;
    if (isBr(n)) return Leaf::Break;
    if (isAtomic(*n)) return Leaf::Content;
    if (n->isElementNode() && isBlockLevel(*n)) return Leaf::None;
  }
  return Leaf::None;
}

// The first visible thing after the caret inside `block` (null when nothing visible follows in the block).
dom::Node* leafAfter(const Position& caret, const dom::Element& block) {
  dom::Node* n = nullptr;
  if (caret.node->isTextNode()) {
    const String& data = static_cast<dom::Text&>(*caret.node).data();
    for (unsigned i = caret.offset; i < data.length(); ++i)
      if (!isWhitespace(data[i]) || data[i] == 0xA0) return caret.node.get();
    n = dom::NodeTraversal::nextSkippingChildren(*caret.node, &block);
  } else {
    n = childAt(*caret.node, caret.offset);
    if (!n) n = dom::NodeTraversal::nextSkippingChildren(*caret.node, &block);
  }
  for (int budget = 4096; n && budget-- > 0; n = dom::NodeTraversal::next(*n, &block)) {
    if (n->isTextNode() && hasVisibleContent(*n)) return n;
    if (isBr(n) || isAtomic(*n)) return n;
    if (n->isElementNode() && isBlockLevel(*n)) return nullptr;
  }
  return nullptr;
}

// The DOM "replace data" of the differing middle only, so live ranges outside the change keep their offsets.
void applyText(dom::Text& t, const String& data) {
  const String old = t.data();
  const size_t max = std::min(old.length(), data.length());
  size_t prefix = 0, suffix = 0;
  while (prefix < max && old[prefix] == data[prefix]) ++prefix;
  while (suffix < max - prefix && old[old.length() - 1 - suffix] == data[data.length() - 1 - suffix]) ++suffix;
  ExceptionState es;
  t.replaceData(static_cast<unsigned>(prefix), static_cast<unsigned>(old.length() - prefix - suffix),
                data.substring(prefix, data.length() - prefix - suffix), es);
}

void applyAttribute(dom::Element& e, const AtomicString& name, const AtomicString& value) {
  if (value.isNull()) e.removeAttribute(attr(name));
  else e.setAttribute(attr(name), value);
}

// Whether something visible follows `n` (outside it) before the end of `block` or the next block boundary.
bool visibleAfter(const dom::Node& n, const dom::Node& block) {
  int budget = kBudget;
  for (const dom::Node* m = dom::NodeTraversal::nextSkippingChildren(n, &block); m && budget-- > 0;) {
    if (m->isTextNode()) {
      if (hasVisibleContent(*m)) return true;
    } else if (isBr(m) || isAtomic(*m)) {
      return true;
    } else if (isBlockLevel(*m)) {
      return false;
    }
    m = dom::NodeTraversal::next(*m, &block);
  }
  return false;
}

// The first caret position inside a container: its first text, else before its first atomic child or <br>.
Position firstPositionIn(dom::Node& container) {
  dom::Node* n = &container;
  for (int guard = 0; guard < 256; ++guard) {
    dom::Node* c = n->firstChild();
    while (c && c->isTextNode() && !hasVisibleContent(*c) && c->nextSibling()) c = c->nextSibling();
    if (!c) return {n, 0};
    if (c->isTextNode()) return {c, 0};
    if (!c->isElementNode() || isAtomic(*c) || isBr(c)) return {n, childIndex(*c)};
    n = c;
  }
  return {n, 0};
}

// A shallow copy of an element for the half of a split (Blink's CloneElementWithoutChildren: attributes kept).
RefPtr<dom::Node> shallowClone(dom::Node& n) {
  ExceptionState es;
  RefPtr<dom::Node> clone = n.cloneNode(false, es);
  return es.hadException() ? nullptr : clone;
}

// Splits the ancestors between `pos` and `ancestor` (exclusive) so that the position becomes a boundary between two
// children of `ancestor` (Blink's SplitTreeToNode); returns that child index.
std::optional<unsigned> splitTreeAt(EditRecorder& rec, const Position& pos, dom::Node& ancestor) {
  if (!isValidPosition(pos) || !ancestor.contains(pos.node.get()) || (pos.node == &ancestor && pos.node->isTextNode()))
    return std::nullopt;
  RefPtr<dom::Node> c;
  unsigned k;
  if (pos.node->isTextNode()) {
    auto& t = static_cast<dom::Text&>(*pos.node);
    c = t.parentNode();
    k = childIndex(t);
    if (pos.offset >= t.length() && t.length() > 0) ++k;
    else if (pos.offset > 0 && !rec.splitText(t, pos.offset)) return std::nullopt;
    else if (pos.offset > 0) ++k;
  } else {
    c = pos.node;
    k = std::min(pos.offset, dom::nodeLength(*pos.node));
  }
  for (int guard = 0; c && c != &ancestor && guard < 4096; ++guard) {
    RefPtr<dom::ContainerNode> parent = c->parentNode();
    if (!parent) return std::nullopt;
    const unsigned index = childIndex(*c);
    if (k == 0) {
      k = index;
    } else if (k >= dom::nodeLength(*c)) {
      k = index + 1;
    } else {
      RefPtr<dom::Node> clone = shallowClone(*c);
      if (!clone || !rec.insertBefore(*parent, *clone, c->nextSibling())) return std::nullopt;
      while (dom::Node* moving = childAt(*c, k))
        if (!rec.insertBefore(*clone, *moving, nullptr)) return std::nullopt;
      k = index + 1;
    }
    c = parent;
  }
  if (c != &ancestor) return std::nullopt;
  return k;
}

// Where a node goes when it is inserted at `at`: a text position is split (Blink's InsertNodeAt).
std::optional<std::pair<RefPtr<dom::Node>, RefPtr<dom::Node>>> insertionPoint(EditRecorder& rec, const Position& at) {
  if (!isValidPosition(at)) return std::nullopt;
  if (at.node->isTextNode()) {
    auto& t = static_cast<dom::Text&>(*at.node);
    RefPtr<dom::Node> parent = t.parentNode();
    if (!parent) return std::nullopt;
    if (at.offset == 0) return std::make_pair(parent, RefPtr<dom::Node>(&t));
    if (at.offset >= t.length()) return std::make_pair(parent, RefPtr<dom::Node>(t.nextSibling()));
    RefPtr<dom::Text> after = rec.splitText(t, at.offset);
    if (!after) return std::nullopt;
    return std::make_pair(parent, RefPtr<dom::Node>(after));
  }
  if (isAtomic(*at.node) || isBr(at.node.get()) || !at.node->isContainerNode()) {
    RefPtr<dom::Node> parent = at.node->parentNode();
    if (!parent) return std::nullopt;
    return std::make_pair(parent, RefPtr<dom::Node>(at.offset > 0 ? at.node->nextSibling() : at.node.get()));
  }
  return std::make_pair(at.node, RefPtr<dom::Node>(childAt(*at.node, at.offset)));
}

RefPtr<dom::Element> appendPlaceholder(EditRecorder& rec, dom::Element& block) {
  RefPtr<dom::Element> br = makeElement(block.document(), "br");
  if (br && rec.insertBefore(block, *br, nullptr)) return br;
  return nullptr;
}

// Removes a <br> after `n` that only held an empty line open, now that `n` filled it (Blink's
// RemovePlaceholderAt / LineBreakExistsAtVisiblePosition).
void removePlaceholderAfter(EditRecorder& rec, dom::Node& n, dom::Element& host) {
  dom::Element* block = enclosingBlock(n, &host);
  int budget = 64;
  for (dom::Node* m = dom::NodeTraversal::nextSkippingChildren(n, block); m && budget-- > 0;) {
    if (m->isTextNode()) {
      if (hasVisibleContent(*m)) return;
      m = dom::NodeTraversal::nextSkippingChildren(*m, block);
      continue;
    }
    if (isBr(m)) {
      if (!visibleAfter(*m, *block)) rec.remove(*m);
      return;
    }
    if (isAtomic(*m) || isBlockLevel(*m)) return;
    m = dom::NodeTraversal::next(*m, block);
  }
}

// The node at `start` from which the paragraph after a deleted range continues, and the move of that paragraph's
// inline content to the caret (Blink's MergeParagraphs / MoveParagraph): the content up to the next block or <br> moves
// after the caret, the <br> that ended it goes, and containers it leaves empty are removed.
void mergeParagraphs(EditRecorder& rec, dom::Element& host, const Position& caret, dom::Element& startBlock, dom::Element& endBlock) {
  dom::Node* n = caret.node->isCharacterDataNode() ? dom::NodeTraversal::nextSkippingChildren(*caret.node, &host)
                 : childAt(*caret.node, caret.offset) ? childAt(*caret.node, caret.offset)
                                                      : dom::NodeTraversal::nextSkippingChildren(*caret.node, &host);
  for (int guard = 0; n && guard < 4096; ++guard) {
    if (n->isTextNode() && !hasVisibleContent(*n) && n->nextSibling()) n = n->nextSibling();
    else if (n->isElementNode() && isBlockLevel(*n) && !isAtomic(*n) && n->firstChild() && !nonEditableIslandOf(*n, host))
      n = n->firstChild();
    else break;
  }
  // A block-level non-editable island (contenteditable=false) is never merged into or out of: its content is not
  // editable, so the paragraph after the range stays where it is (Chrome keeps the island's block). An inline island
  // moves whole with its paragraph.
  if (dom::Element* island = n ? nonEditableIslandOf(*n, host) : nullptr; island && (island != n || isBlockLevel(*island)))
    n = nullptr;
  if (n && host.contains(n) && !n->contains(caret.node.get())) {
    std::vector<RefPtr<dom::Node>> run;
    RefPtr<dom::Node> terminator;
    for (dom::Node* m = n; m && run.size() < 100000; m = m->nextSibling()) {
      if (isBr(m)) {
        terminator = m;
        break;
      }
      if (m->isElementNode() && isBlockLevel(*m)) break;
      run.push_back(m);
    }
    RefPtr<dom::Node> oldParent = n->parentNode();
    RefPtr<dom::Node> parent, next;
    if (caret.node->isCharacterDataNode()) {
      parent = caret.node->parentNode();
      next = caret.node->nextSibling();
    } else {
      parent = caret.node;
      next = childAt(*caret.node, caret.offset);
    }
    // Out of inline ancestors that end at the caret: the moved content keeps its own formatting.
    while (!next && parent && parent != &startBlock && parent != &host && parent->isElementNode() && !isBlockLevel(*parent) &&
           parent->parentNode()) {
      next = parent->nextSibling();
      parent = parent->parentNode();
    }
    bool ok = parent != nullptr;
    for (const RefPtr<dom::Node>& m : run) ok = ok && !m->contains(parent.get());
    if (ok) {
      for (const RefPtr<dom::Node>& m : run) rec.insertBefore(*parent, *m, next && next->parentNode() == parent.get() ? next.get() : nullptr);
      if (terminator) rec.remove(*terminator);
      for (RefPtr<dom::Node> c = oldParent; c && c != &host && c->isElementNode() && !c->contains(caret.node.get());) {
        if (hasVisibleContent(*c)) break;
        RefPtr<dom::Node> up = c->parentNode();
        rec.remove(*c);
        c = up;
      }
    }
  }
  if (endBlock.isConnected() && &endBlock != &host && !endBlock.contains(caret.node.get()) && !hasVisibleContent(endBlock)) {
    RefPtr<dom::Node> up = endBlock.parentNode();
    rec.remove(endBlock);
    for (; up && up != &host && up->isElementNode() && !up->contains(caret.node.get()) && !hasVisibleContent(*up);) {
      RefPtr<dom::Node> next = up->parentNode();
      rec.remove(*up);
      up = next;
    }
  }
}

}  // namespace

// --- EditRecorder ----------------------------------------------------------------------------------------------------------

bool EditRecorder::insertBefore(dom::Node& parent, dom::Node& node, dom::Node* next) {
  if (next && next->parentNode() != &parent) next = nullptr;
  if (next == &node) return true;
  RefPtr<dom::Node> keep(&node);
  if (node.parentNode() && !remove(node)) return false;
  ExceptionState es;
  parent.insertBefore(keep, next, es);
  if (es.hadException()) return false;
  DomOp op;
  op.kind = DomOp::Kind::Insert;
  op.parent = &parent;
  op.node = &node;
  op.next = next;
  ops_.push_back(std::move(op));
  return true;
}

bool EditRecorder::remove(dom::Node& node) {
  RefPtr<dom::Node> parent = node.parentNode();
  if (!parent) return false;
  RefPtr<dom::Node> keep(&node), next(node.nextSibling());
  ExceptionState es;
  parent->removeChild(node, es);
  if (es.hadException()) return false;
  DomOp op;
  op.kind = DomOp::Kind::Remove;
  op.parent = parent;
  op.node = keep;
  op.next = next;
  ops_.push_back(std::move(op));
  return true;
}

void EditRecorder::setText(dom::Text& text, const String& data) {
  if (text.data() == data) return;
  DomOp op;
  op.kind = DomOp::Kind::SetText;
  op.node = &text;
  op.oldText = text.data();
  op.newText = data;
  applyText(text, data);
  ops_.push_back(std::move(op));
}

void EditRecorder::setAttribute(dom::Element& e, const AtomicString& name, const AtomicString& value) {
  const AtomicString old = e.getAttribute(attr(name));
  if (old == value && old.isNull() == value.isNull()) return;
  DomOp op;
  op.kind = DomOp::Kind::SetAttribute;
  op.node = &e;
  op.name = name;
  op.oldValue = old;
  op.newValue = value;
  applyAttribute(e, name, value);
  ops_.push_back(std::move(op));
}

RefPtr<dom::Text> EditRecorder::splitText(dom::Text& text, unsigned offset) {
  if (!text.parentNode() || offset > text.length()) return nullptr;
  const String data = text.data();
  RefPtr<dom::Text> after = text.document().createTextNode(data.substring(offset));
  if (!insertBefore(*text.parentNode(), *after, text.nextSibling())) return nullptr;
  setText(text, data.substring(0, offset));
  return after;
}

void EditRecorder::unwrap(dom::Element& element) {
  RefPtr<dom::Node> parent = element.parentNode();
  if (!parent) return;
  RefPtr<dom::Element> keep(&element);
  while (dom::Node* child = element.firstChild())
    if (!insertBefore(*parent, *child, &element)) return;
  remove(element);
}

void EditRecorder::wrap(dom::Node& first, dom::Node& last, dom::Element& wrapper) {
  RefPtr<dom::Node> parent = first.parentNode();
  if (!parent || last.parentNode() != parent.get()) return;
  std::vector<RefPtr<dom::Node>> nodes;
  for (dom::Node* n = &first; n; n = n->nextSibling()) {
    nodes.push_back(n);
    if (n == &last) break;
  }
  if (!insertBefore(*parent, wrapper, &first)) return;
  for (const RefPtr<dom::Node>& n : nodes) insertBefore(wrapper, *n, nullptr);
}

bool replayOps(const std::vector<DomOp>& ops, bool undo) {
  auto apply = [](const DomOp& op, bool reverse) {
    ExceptionState es;
    const bool insert = (op.kind == DomOp::Kind::Insert) != reverse;
    switch (op.kind) {
      case DomOp::Kind::Insert:
      case DomOp::Kind::Remove:
        if (insert) {
          dom::Node* next = op.next && op.next->parentNode() == op.parent.get() ? op.next.get() : nullptr;
          if (op.node->parentNode()) {
            RefPtr<dom::Node> keep = op.node;
            op.node->parentNode()->removeChild(*op.node, es);
            if (es.hadException()) return false;
          }
          op.parent->insertBefore(op.node, next, es);
        } else {
          if (op.node->parentNode() != op.parent.get()) return false;
          op.parent->removeChild(*op.node, es);
        }
        return !es.hadException();
      case DomOp::Kind::SetText:
        applyText(static_cast<dom::Text&>(*op.node), reverse ? op.oldText : op.newText);
        return true;
      case DomOp::Kind::SetAttribute:
        applyAttribute(static_cast<dom::Element&>(*op.node), op.name, reverse ? op.oldValue : op.newValue);
        return true;
    }
    return false;
  };
  bool ok = true;
  if (undo) {
    for (size_t i = ops.size(); i-- > 0;) ok = apply(ops[i], true) && ok;
  } else {
    for (const DomOp& op : ops) ok = apply(op, false) && ok;
  }
  return ok;
}

// --- white space ------------------------------------------------------------------------------------------------------

// Blink's RebalanceWhitespaceOnTextSubstring / StringWithRebalancedWhitespace: in a run of collapsible white space a
// space follows a no-break space and vice versa, and the run starts (ends) with a no-break space at the start (end) of
// its text node, so that every space the user typed stays visible.
void rebalanceWhitespace(EditRecorder& rec, const Position& at) {
  if (!isValidPosition(at) || !at.node->isTextNode() || !collapsesWhiteSpace(*at.node)) return;
  auto& t = static_cast<dom::Text&>(*at.node);
  const String data = t.data();
  size_t a = std::min<size_t>(at.offset, data.length()), b = a;
  while (a > 0 && isWhitespace(data[a - 1])) --a;
  while (b < data.length() && isWhitespace(data[b])) ++b;
  if (a == b) return;
  const bool startOfParagraph = a == 0, endOfParagraph = b == data.length();
  StringBuilder out;
  out.append(data.view().substr(0, a));
  bool previousWasSpace = false;
  for (size_t i = a; i < b; ++i) {
    if (previousWasSpace || (i == a && startOfParagraph) || (i + 1 == b && endOfParagraph)) {
      out.append(char16_t(0xA0));
      previousWasSpace = false;
    } else {
      out.append(u' ');
      previousWasSpace = true;
    }
  }
  out.append(data.view().substr(b));
  rec.setText(t, out.toString());
}

// --- delete ------------------------------------------------------------------------------------------------------------

// The execCommand spec's "delete the selection" as Chrome's DeleteSelectionCommand shapes it: the characters and the
// nodes the range contains go (DOM §5.5 contained nodes, partially selected text trimmed), the paragraph after the
// range joins the one before it, an emptied block keeps a placeholder <br>, white space at the join is rebalanced.
Position deleteContents(EditRecorder& rec, dom::Element& host, const Position& startIn, const Position& endIn) {
  Position start = startIn, end = endIn;
  if (!isValidPosition(start) || !isValidPosition(end)) return startIn;
  if (comparePositions(start, end) > 0) std::swap(start, end);
  if (comparePositions(start, end) == 0 || !host.contains(start.node.get()) || !host.contains(end.node.get())) return start;
  // A non-editable island (contenteditable=false inside the host) the range reaches into goes whole: its own content
  // is never edited (HTML §6.8.5).
  if (dom::Element* island = nonEditableIslandOf(*start.node, host)) start = {island->parentNode(), childIndex(*island)};
  if (dom::Element* island = nonEditableIslandOf(*end.node, host)) end = {island->parentNode(), childIndex(*island) + 1};
  // A start between blocks moves into the first block it precedes (Blink's canonical position), so that block keeps a
  // placeholder line instead of the whole content going (select all, delete: <p><br></p>).
  for (int guard = 0; guard < 256 && start.node->isElementNode(); ++guard) {
    dom::Node* next = childAt(*start.node, start.offset);
    if (!next || !next->isElementNode() || !isBlockLevel(*next) || isAtomic(*next) || nonEditableIslandOf(*next, host)) break;
    start = {next, 0};
  }
  RefPtr<dom::Element> startBlock = enclosingBlock(*start.node, &host);
  RefPtr<dom::Element> endBlock = enclosingBlock(*end.node, &host);
  if (start.node == end.node && start.node->isTextNode()) {
    auto& t = static_cast<dom::Text&>(*start.node);
    const String d = t.data();
    rec.setText(t, d.substring(0, start.offset) + d.substring(end.offset).view());
  } else {
    std::vector<RefPtr<dom::Node>> contained;
    dom::Node* n = start.node->isCharacterDataNode() ? dom::NodeTraversal::nextSkippingChildren(*start.node)
                   : childAt(*start.node, start.offset) ? childAt(*start.node, start.offset)
                                                        : dom::NodeTraversal::nextSkippingChildren(*start.node);
    dom::Node* stop = end.node->isCharacterDataNode() ? end.node.get()
                      : childAt(*end.node, end.offset) ? childAt(*end.node, end.offset)
                                                       : dom::NodeTraversal::nextSkippingChildren(*end.node);
    int budget = kBudget;
    while (n && n != stop && budget-- > 0) {
      if (n->contains(end.node.get())) {  // partially contained: only its children before the end go
        n = n->firstChild();
        continue;
      }
      contained.push_back(n);
      n = dom::NodeTraversal::nextSkippingChildren(*n);
    }
    if (start.node->isTextNode()) {
      auto& t = static_cast<dom::Text&>(*start.node);
      rec.setText(t, t.data().substring(0, start.offset));
    }
    if (end.node->isTextNode()) {
      auto& t = static_cast<dom::Text&>(*end.node);
      rec.setText(t, t.data().substring(end.offset));
      if (t.length() == 0 && t.parentNode()) rec.remove(t);
    }
    for (const RefPtr<dom::Node>& c : contained)
      if (c->parentNode()) rec.remove(*c);
  }
  Position caret = start;
  if (startBlock != endBlock && startBlock->isConnected() && endBlock->isConnected())
    mergeParagraphs(rec, host, caret, *startBlock, *endBlock);
  if (caret.node->isTextNode() && static_cast<dom::Text&>(*caret.node).length() == 0 && caret.node->parentNode()) {
    RefPtr<dom::Node> parent = caret.node->parentNode();
    const unsigned index = childIndex(*caret.node);
    rec.remove(*caret.node);
    caret = {parent, index};
  }
  // The caret's line: an emptied line keeps a placeholder <br>; a <br> left alone at the end of a line with content is
  // dropped (Blink's DeleteSelectionCommand placeholder handling).
  if (isValidPosition(caret) && caret.node->isConnected() && host.contains(caret.node.get())) {
    dom::Element* block = enclosingBlock(*caret.node, &host);
    const Leaf before = leafBefore(caret, *block);
    dom::Node* after = leafAfter(caret, *block);
    if (before == Leaf::Content && isBr(after) && !visibleAfter(*after, *block)) {
      rec.remove(*after);
    } else if (before != Leaf::Content && !after && (block != &host || before == Leaf::Break)) {
      if (auto point = insertionPoint(rec, caret)) {
        RefPtr<dom::Element> br = makeElement(host.document(), "br");
        if (br && rec.insertBefore(*point->first, *br, point->second.get())) caret = {point->first, childIndex(*br)};
      }
    }
  }
  rebalanceWhitespace(rec, caret);
  if (!isValidPosition(caret)) caret = {&host, 0};
  return caret;
}

// --- insert ------------------------------------------------------------------------------------------------------------

// Blink's InsertTextCommand: the text joins the text node at (or next to) the position, a placeholder <br> it fills
// goes, and collapsible white space around it is rebalanced. `text` holds no paragraph separators in a context that
// collapses them (the Editor splits those into paragraphs).
EditRange insertText(EditRecorder& rec, dom::Element& host, const Position& at, const String& text) {
  if (!isValidPosition(at) || !host.contains(at.node.get())) return {at, at};
  RefPtr<dom::Text> t;
  unsigned offset = 0;
  if (at.node->isTextNode()) {
    t = static_cast<dom::Text*>(at.node.get());
    offset = at.offset;
  } else {
    RefPtr<dom::Node> container = at.node;
    unsigned k = at.offset;
    if (isAtomic(*container) || isBr(container.get()) || !container->isContainerNode()) {
      if (!container->parentNode()) return {at, at};
      k = childIndex(*container) + (at.offset > 0 ? 1 : 0);
      container = container->parentNode();
    }
    dom::Node* before = k > 0 ? childAt(*container, k - 1) : nullptr;
    dom::Node* after = childAt(*container, k);
    if (before && before->isTextNode() && isEditable(*before)) {
      t = static_cast<dom::Text*>(before);
      offset = t->length();
    } else if (after && after->isTextNode() && isEditable(*after)) {
      t = static_cast<dom::Text*>(after);
      offset = 0;
    } else {
      t = host.document().createTextNode(String::emptyString());
      if (!rec.insertBefore(*container, *t, after)) return {at, at};
    }
  }
  const String data = t->data();
  offset = std::min(offset, t->length());
  rec.setText(*t, data.substring(0, offset) + text.view() + data.substring(offset).view());
  const unsigned end = offset + static_cast<unsigned>(text.length());
  if (!text.isEmpty()) removePlaceholderAfter(rec, *t, host);
  rebalanceWhitespace(rec, {t, offset});
  rebalanceWhitespace(rec, {t, end});
  return {{t, offset}, {t, end}};
}

// Blink's InsertLineBreakCommand: a <br> (a newline where white space keeps newlines); at the end of a paragraph a
// second one holds the new empty line open.
Position insertLineBreak(EditRecorder& rec, dom::Element& host, const Position& at) {
  if (!isValidPosition(at) || !host.contains(at.node.get())) return at;
  if (preservesNewlines(*at.node)) {
    EditRange r = insertText(rec, host, at, u"\n");
    if (r.end.node->isTextNode() && r.end.offset == dom::nodeLength(*r.end.node) &&
        !visibleAfter(*r.end.node, *enclosingBlock(*r.end.node, &host)))
      insertText(rec, host, r.end, u"\n");
    return r.end;
  }
  auto point = insertionPoint(rec, at);
  if (!point) return at;
  RefPtr<dom::Element> br = makeElement(host.document(), "br");
  if (!br || !rec.insertBefore(*point->first, *br, point->second.get())) return at;
  if (!visibleAfter(*br, *enclosingBlock(*br, &host))) {
    if (RefPtr<dom::Element> extra = makeElement(host.document(), "br")) rec.insertBefore(*point->first, *extra, br->nextSibling());
  }
  return {point->first, childIndex(*br) + 1};
}

// Blink's InsertParagraphSeparatorCommand: the block holding the position splits in two (a heading ended at its end
// continues as the default paragraph separator, <div>); text straight in the editing host (or a table cell) goes into a
// new <div> from the position on; an empty list item ends the list. Each half keeps a placeholder <br> when empty.
Position insertParagraph(EditRecorder& rec, dom::Element& host, const Position& at) {
  if (!isValidPosition(at) || !host.contains(at.node.get())) return at;
  dom::Document& doc = host.document();
  RefPtr<dom::Element> block = enclosingBlock(*at.node, &host);
  static const char* const kUnsplittable[] = {"td", "th", "tr", "tbody", "thead", "tfoot", "table", "caption", "body", "html"};
  bool splittable = block != &host && block->parentNode();
  for (const char* tag : kUnsplittable) splittable = splittable && !isHTMLTag(*block, tag);
  if (splittable && isHTMLTag(*block, "li") && !hasVisibleContent(*block, false)) {
    // An empty list item: the list ends and a paragraph follows it (Blink's BreakOutOfEmptyListItem).
    RefPtr<dom::Node> list = block->parentNode();
    RefPtr<dom::Element> div = makeElement(doc, "div");
    if (!div || !list->parentNode() || !host.contains(list->parentNode()) || list == &host) return at;
    rec.remove(*block);
    if (!rec.insertBefore(*list->parentNode(), *div, list->nextSibling())) return at;
    appendPlaceholder(rec, *div);
    if (list->isElementNode() && !hasVisibleContent(*list)) rec.remove(*list);
    return {div, 0};
  }
  if (!splittable) {
    std::optional<unsigned> k = splitTreeAt(rec, at, *block);
    if (!k) return at;
    RefPtr<dom::Element> div = makeElement(doc, "div");
    if (!div || !rec.insertBefore(*block, *div, childAt(*block, *k))) return at;
    for (dom::Node* n = div->nextSibling(); n && !(n->isElementNode() && isBlockLevel(*n));) {
      dom::Node* next = n->nextSibling();
      if (isBr(n)) {
        rec.remove(*n);
        break;
      }
      rec.insertBefore(*div, *n, nullptr);
      n = next;
    }
    if (!hasVisibleContent(*div)) appendPlaceholder(rec, *div);
    // The paragraph before keeps its (now empty) line.
    dom::Node* prev = div->previousSibling();
    while (prev && prev->isTextNode() && !hasVisibleContent(*prev)) prev = prev->previousSibling();
    if (!prev || (prev->isElementNode() && isBlockLevel(*prev))) {
      if (RefPtr<dom::Element> br = makeElement(doc, "br")) rec.insertBefore(*block, *br, div.get());
    }
    return firstPositionIn(*div);
  }
  std::optional<unsigned> k = splitTreeAt(rec, at, *block);
  if (!k) return at;
  bool atEnd = true;
  for (dom::Node* n = childAt(*block, *k); n && atEnd; n = n->nextSibling()) atEnd = !hasVisibleContent(*n) && !isBr(n);
  static const char* const kHeadings[] = {"h1", "h2", "h3", "h4", "h5", "h6"};
  bool heading = false;
  for (const char* tag : kHeadings) heading = heading || isHTMLTag(*block, tag);
  RefPtr<dom::Node> second = heading && atEnd ? RefPtr<dom::Node>(makeElement(doc, "div")) : shallowClone(*block);
  if (!second || !rec.insertBefore(*block->parentNode(), *second, block->nextSibling())) return at;
  while (dom::Node* moving = childAt(*block, *k))
    if (!rec.insertBefore(*second, *moving, nullptr)) break;
  if (!hasVisibleContent(*block)) appendPlaceholder(rec, *block);
  if (!hasVisibleContent(*second)) appendPlaceholder(rec, static_cast<dom::Element&>(*second));
  return firstPositionIn(*second);
}

// --- inline styles and links -------------------------------------------------------------------------------------------

namespace {

const char* tagFor(InlineStyle s) {
  switch (s) {
    case InlineStyle::Bold: return "b";
    case InlineStyle::Italic: return "i";
    case InlineStyle::Underline: return "u";
    case InlineStyle::StrikeThrough: return "strike";
  }
  return "span";
}

bool isStyleElement(const dom::Node& n, InlineStyle s) {
  switch (s) {
    case InlineStyle::Bold: return isHTMLTag(n, "b") || isHTMLTag(n, "strong");
    case InlineStyle::Italic: return isHTMLTag(n, "i") || isHTMLTag(n, "em");
    case InlineStyle::Underline: return isHTMLTag(n, "u");
    case InlineStyle::StrikeThrough: return isHTMLTag(n, "s") || isHTMLTag(n, "strike");
  }
  return false;
}

bool isLink(const dom::Node& n) { return isHTMLTag(n, "a") && static_cast<const dom::Element&>(n).hasAttribute(attr(AtomicString("href"))); }

// Splits the text nodes at the range's ends so that the range covers whole text nodes.
EditRange splitBoundaries(EditRecorder& rec, Position s, Position e) {
  if (e.node->isTextNode() && e.offset > 0 && e.offset < dom::nodeLength(*e.node))
    rec.splitText(static_cast<dom::Text&>(*e.node), e.offset);
  if (s.node->isTextNode() && s.offset > 0 && s.offset < dom::nodeLength(*s.node)) {
    RefPtr<dom::Text> after = rec.splitText(static_cast<dom::Text&>(*s.node), s.offset);
    if (after) {
      if (e.node == s.node) e = {after, e.offset - s.offset};
      s = {after, 0};
    }
  }
  return {s, e};
}

// The text nodes the range covers (after splitBoundaries), rendered and editable, in tree order.
std::vector<RefPtr<dom::Text>> textsIn(dom::Element& host, const EditRange& r) {
  std::vector<RefPtr<dom::Text>> out;
  int budget = kBudget;
  for (dom::Node* n = r.start.node.get(); n && budget-- > 0; n = dom::NodeTraversal::next(*n, &host)) {
    if (comparePositions({n, 0}, r.end) >= 0) break;
    if (n->isTextNode()) {
      const unsigned len = dom::nodeLength(*n);
      const bool beforeEnd = true;
      const bool afterStart = comparePositions({n, len}, r.start) > 0;
      if (!beforeEnd) break;
      if (afterStart && len > 0 && isRendered(*n) && isEditable(*n)) out.push_back(static_cast<dom::Text*>(n));
    }
    if (n == r.end.node.get() && n->isTextNode()) break;
  }
  return out;
}

// Groups the units to wrap: each text climbs to its highest inline ancestor that lies wholly inside the range, and
// adjacent siblings share one wrapper.
std::vector<std::vector<RefPtr<dom::Node>>> wrapGroups(dom::Element& host, const EditRange& r, const std::vector<RefPtr<dom::Text>>& texts) {
  std::vector<std::vector<RefPtr<dom::Node>>> groups;
  for (const RefPtr<dom::Text>& t : texts) {
    RefPtr<dom::Node> unit = t;
    for (dom::Node* p = unit->parentNode(); p && p != &host && p->isElementNode() && !isBlockLevel(*p) && p->parentNode();
         p = p->parentNode()) {
      const unsigned i = childIndex(*p);
      if (comparePositions({p->parentNode(), i}, r.start) < 0 || comparePositions({p->parentNode(), i + 1}, r.end) > 0) break;
      unit = p;
    }
    if (!groups.empty()) {
      const RefPtr<dom::Node>& last = groups.back().back();
      if (last == unit || last->contains(unit.get())) continue;
      if (last->nextSibling() == unit.get()) {
        groups.back().push_back(unit);
        continue;
      }
    }
    groups.push_back({unit});
  }
  return groups;
}

EditRange wrapGroupsIn(EditRecorder& rec, dom::Element& host, const std::vector<std::vector<RefPtr<dom::Node>>>& groups,
                       const char* tag, const String& href, const EditRange& fallback) {
  EditRange out = fallback;
  bool first = true;
  for (const auto& g : groups) {
    RefPtr<dom::Element> wrapper = makeElement(host.document(), tag);
    if (!wrapper) continue;
    if (!href.isNull()) rec.setAttribute(*wrapper, AtomicString("href"), AtomicString(href));
    rec.wrap(*g.front(), *g.back(), *wrapper);
    if (!wrapper->parentNode()) continue;
    if (first) out.start = {wrapper->parentNode(), childIndex(*wrapper)};
    out.end = {wrapper->parentNode(), childIndex(*wrapper) + 1};
    first = false;
  }
  return out;
}

}  // namespace

bool hasInlineStyle(const dom::Node& node, InlineStyle s) {
  const dom::Element* e = node.isElementNode() ? static_cast<const dom::Element*>(&node) : node.parentElement();
  if (!e) return false;
  if (const style::ComputedStyle* cs = e->computedStyle().get()) {
    switch (s) {
      case InlineStyle::Bold: return cs->fontDescription().weight >= 600;  // Blink's IsFontWeightBold threshold
      case InlineStyle::Italic: return cs->fontDescription().style != fonts::FontStyle::Normal;
      case InlineStyle::Underline:
        return cs->appliedTextDecorations().linesInEffect() & style::AppliedTextDecoration::kUnderline;
      case InlineStyle::StrikeThrough:
        return cs->appliedTextDecorations().linesInEffect() & style::AppliedTextDecoration::kLineThrough;
    }
  }
  for (const dom::Element* a = e; a; a = a->parentElement())
    if (isStyleElement(*a, s)) return true;
  return false;
}

bool rangeHasInlineStyle(dom::Element& host, const Position& start, const Position& end, InlineStyle s) {
  if (!isValidPosition(start) || !isValidPosition(end)) return false;
  if (comparePositions(start, end) >= 0) return hasInlineStyle(*start.node, s);
  int budget = kBudget, texts = 0;
  for (dom::Node* n = start.node.get(); n && budget-- > 0; n = dom::NodeTraversal::next(*n, &host)) {
    if (comparePositions({n, 0}, end) >= 0) break;
    if (!n->isTextNode() || !isRendered(*n) || !hasVisibleContent(*n)) continue;
    if (n == start.node.get() && start.offset >= dom::nodeLength(*n)) continue;
    ++texts;
    if (!hasInlineStyle(*n, s)) return false;
  }
  return texts > 0 || hasInlineStyle(*start.node, s);
}

// The execCommand spec's "set the selection's value" for bold, italic, underline and strikeThrough with styleWithCSS
// off (Chrome's ApplyStyleCommand): applying wraps the unstyled text in <b>/<i>/<u>/<strike>; removing takes the text
// out of every styling element (splitting it around the text) and, when CSS still applies the style, overrides it
// with a span (bold and italic).
EditRange applyInlineStyle(EditRecorder& rec, dom::Element& host, const Position& start, const Position& end, InlineStyle s, bool on) {
  if (!isValidPosition(start) || !isValidPosition(end) || comparePositions(start, end) >= 0) return {start, end};
  EditRange r = splitBoundaries(rec, start, end);
  std::vector<RefPtr<dom::Text>> texts = textsIn(host, r);
  if (texts.empty()) return r;
  EditRange whole{{texts.front(), 0}, {texts.back(), texts.back()->length()}};
  if (on) {
    std::vector<RefPtr<dom::Text>> unstyled;
    for (const RefPtr<dom::Text>& t : texts)
      if (!hasInlineStyle(*t, s)) unstyled.push_back(t);
    wrapGroupsIn(rec, host, wrapGroups(host, whole, unstyled), tagFor(s), String(), whole);
    return whole;
  }
  for (const RefPtr<dom::Text>& t : texts) {
    for (int guard = 0; guard < 32; ++guard) {
      dom::Element* styled = nullptr;
      for (dom::Element* a = t->parentElement(); a && a != &host && host.contains(a); a = a->parentElement())
        if (isStyleElement(*a, s)) styled = a;
      if (!styled || !styled->parentNode()) break;
      RefPtr<dom::Node> outer = styled->parentNode();
      RefPtr<dom::Node> container = t->parentNode();
      const unsigned i = childIndex(*t);
      if (!splitTreeAt(rec, {container, i + 1}, *outer)) break;
      std::optional<unsigned> k = splitTreeAt(rec, {t->parentNode(), childIndex(*t)}, *outer);
      dom::Node* middle = k ? childAt(*outer, *k) : nullptr;
      if (!middle || !middle->isElementNode() || !isStyleElement(*middle, s)) break;
      rec.unwrap(static_cast<dom::Element&>(*middle));
    }
  }
  host.document().updateStyleAndLayoutIfNeeded();
  for (const RefPtr<dom::Text>& t : texts) {
    if ((s != InlineStyle::Bold && s != InlineStyle::Italic) || !t->parentNode() || !hasInlineStyle(*t, s)) continue;
    RefPtr<dom::Element> span = makeElement(host.document(), "span");
    if (!span) continue;
    rec.setAttribute(*span, AtomicString("style"), AtomicString(s == InlineStyle::Bold ? "font-weight: normal;" : "font-style: normal;"));
    rec.wrap(*t, *t, *span);
  }
  return {{texts.front(), 0}, {texts.back(), texts.back()->length()}};
}

// The execCommand spec's createLink (Chrome's CreateLinkCommand): a collapsed selection gets the URL inserted as the
// link's text; otherwise links the range touches are removed and the covered text is wrapped in <a href>.
EditRange createLink(EditRecorder& rec, dom::Element& host, const Position& start, const Position& end, const String& url) {
  if (!isValidPosition(start) || !isValidPosition(end)) return {start, end};
  if (comparePositions(start, end) >= 0) {
    auto point = insertionPoint(rec, start);
    RefPtr<dom::Element> a = makeElement(host.document(), "a");
    if (!point || !a) return {start, start};
    rec.setAttribute(*a, AtomicString("href"), AtomicString(url));
    RefPtr<dom::Text> text = host.document().createTextNode(url);
    rec.insertBefore(*a, *text, nullptr);
    if (!rec.insertBefore(*point->first, *a, point->second.get())) return {start, start};
    return {{text, 0}, {text, text->length()}};
  }
  EditRange r = unlink(rec, host, start, end);
  r = splitBoundaries(rec, r.start, r.end);
  std::vector<RefPtr<dom::Text>> texts = textsIn(host, r);
  if (texts.empty()) return r;
  EditRange whole{{texts.front(), 0}, {texts.back(), texts.back()->length()}};
  wrapGroupsIn(rec, host, wrapGroups(host, whole, texts), "a", url, whole);
  return whole;
}

// The execCommand spec's unlink: every editable <a href> the range touches is replaced by its children (a link inside a
// contenteditable=false island stays, as with the inline styles).
EditRange unlink(EditRecorder& rec, dom::Element& host, const Position& start, const Position& end) {
  if (!isValidPosition(start) || !isValidPosition(end)) return {start, end};
  std::vector<RefPtr<dom::Element>> links;
  auto addAncestors = [&](dom::Node* n) {
    for (dom::Element* a = n->isElementNode() ? static_cast<dom::Element*>(n) : n->parentElement(); a && a != &host && host.contains(a);
         a = a->parentElement())
      if (isLink(*a) && !nonEditableIslandOf(*a, host) && std::find(links.begin(), links.end(), a) == links.end()) links.push_back(a);
  };
  addAncestors(start.node.get());
  addAncestors(end.node.get());
  int budget = kBudget;
  for (dom::Node* n = start.node.get(); n && budget-- > 0; n = dom::NodeTraversal::next(*n, &host)) {
    if (comparePositions({n, 0}, end) >= 0) break;
    if (isLink(*n) && !nonEditableIslandOf(*n, host) && std::find(links.begin(), links.end(), n) == links.end())
      links.push_back(static_cast<dom::Element*>(n));
  }
  // The positions are kept in text nodes where possible: unwrapping moves nodes but not text inside them.
  for (const RefPtr<dom::Element>& a : links) rec.unwrap(*a);
  Position s = isValidPosition(start) && start.node->isConnected() ? start : Position{&host, 0};
  Position e = isValidPosition(end) && end.node->isConnected() ? end : s;
  return {s, e};
}

}  // namespace web::browser::editing
