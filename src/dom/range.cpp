// Range and StaticRange (DOM Standard §5 "Ranges").
// Owner: dom-ranges-selection.
//
// Section numbers cite https://dom.spec.whatwg.org/ (live standard): §5.1 boundary points, §5.2 AbstractRange,
// §5.3 StaticRange, §5.4 Range. The live-range update rules of §4.2.3 (insert, remove), §4.10 (replace data) and
// §4.11 (split a Text node, normalize) are the didInsertNode/nodeWillBeRemoved/didReplaceData/didSplitText/
// didMergeText hooks at the end; Node and CharacterData call them for every Range in Range::allLiveRanges() whose
// boundary nodes belong to the mutated document.
#include <algorithm>
#include <functional>

#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"

namespace web::dom {

namespace {

unsigned depthOf(const Node* n) {
  unsigned d = 0;
  for (; n->parentNode(); n = n->parentNode()) ++d;
  return d;
}

// The child of `node` at `offset` (the node a boundary point (node, offset) sits before), or null.
Node* childAtOffset(const Node& node, unsigned offset) {
  if (!node.isContainerNode()) return nullptr;
  return NodeTraversal::childAt(static_cast<const ContainerNode&>(node), offset);
}

BoundaryPoint point(Node* node, unsigned offset) { return BoundaryPoint{RefPtr<Node>(node), offset}; }

// Removes [offset, offset+count) from `node`, clamped to the current data (script may have run since the
// offsets were captured, so the arithmetic of the algorithms below must never reach an IndexSizeError).
void eraseData(CharacterData& node, unsigned offset, unsigned count, ExceptionState& es) {
  unsigned len = node.length();
  if (offset > len) offset = len;
  if (count > len - offset) count = len - offset;
  node.replaceData(offset, count, String::emptyString(), es);
}

String dataSubstring(const CharacterData& node, unsigned offset, unsigned count) {
  unsigned len = node.length();
  if (offset > len) offset = len;
  if (count > len - offset) count = len - offset;
  return node.data().substring(offset, count);
}

// DOM §5.4 "clone a node" for the CharacterData steps of cloneContents/extractContents: a shallow clone
// whose data is replaced by `data`.
RefPtr<Node> cloneWithData(CharacterData& node, const String& data) {
  RefPtr<Node> clone = node.cloneNode(false);
  if (clone && clone->isCharacterDataNode()) static_cast<CharacterData&>(*clone).setData(data);
  return clone;
}

}  // namespace

// --- boundary points (DOM §5.1) ---------------------------------------------------------------------------

unsigned nodeLength(const Node& node) {
  // DOM §4.2 "length": 0 for doctypes and attributes, data length for CharacterData, else the child count.
  if (node.isCharacterDataNode()) return static_cast<const CharacterData&>(node).length();
  if (node.isDocumentTypeNode() || node.isAttributeNode()) return 0;
  return static_cast<unsigned>(node.childCount());
}

unsigned nodeIndex(const Node& node) { return NodeTraversal::index(node); }

int compareBoundaryPoints(const BoundaryPoint& a, const BoundaryPoint& b) {
  // DOM §5.1 "position of a boundary point relative to another".
  const Node* na = a.node.get();
  const Node* nb = b.node.get();
  if (!na || !nb) return na == nb ? 0 : (na ? 1 : -1);
  // Step 2: same node, compare offsets.
  if (na == nb) return a.offset < b.offset ? -1 : a.offset > b.offset ? 1 : 0;
  // Level the two nodes, remembering the child of the shallower node on the deeper node's path.
  const Node* x = na;
  const Node* y = nb;
  const Node* cx = nullptr;
  const Node* cy = nullptr;
  unsigned dx = depthOf(x), dy = depthOf(y);
  for (; dx > dy; --dx) {
    cx = x;
    x = x->parentNode();
  }
  for (; dy > dx; --dy) {
    cy = y;
    y = y->parentNode();
  }
  if (x == y) {
    // Steps 3-4: one node is an ancestor of the other.
    if (cx) return nodeIndex(*cx) < b.offset ? -1 : 1;  // nb is an ancestor of na
    return nodeIndex(*cy) < a.offset ? 1 : -1;          // na is an ancestor of nb
  }
  while (x->parentNode() != y->parentNode()) {
    x = x->parentNode();
    y = y->parentNode();
  }
  if (!x->parentNode()) return std::less<const Node*>()(x, y) ? -1 : 1;  // different trees: undefined in the spec
  // Step 3 (nodeA follows nodeB) / step 5: siblings under the common ancestor in tree order.
  for (const Node* s = x->nextSibling(); s; s = s->nextSibling())
    if (s == y) return -1;
  return 1;
}

// --- StaticRange (DOM §5.3) --------------------------------------------------------------------------------

RefPtr<StaticRange> StaticRange::create(const BoundaryPoint& start, const BoundaryPoint& end, ExceptionState& es) {
  if (!start.node || !end.node) {
    es.throwTypeError("StaticRange boundary containers must be Nodes.");
    return nullptr;
  }
  // "If either init's startContainer or endContainer is a DocumentType or Attr node, then throw an InvalidNodeTypeError".
  if (start.node->isDocumentTypeNode() || start.node->isAttributeNode() || end.node->isDocumentTypeNode() || end.node->isAttributeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The container is a DocumentType or Attr node.");
    return nullptr;
  }
  auto r = adoptRef(new StaticRange());
  r->start_ = start;
  r->end_ = end;
  return r;
}

bool StaticRange::valid() const {
  // DOM §5.3 "valid": same root, offsets within the container lengths, start not after end.
  if (!start_.node || !end_.node) return false;
  if (start_.node->getRootNode() != end_.node->getRootNode()) return false;
  if (start_.offset > nodeLength(*start_.node) || end_.offset > nodeLength(*end_.node)) return false;
  return compareBoundaryPoints(start_, end_) <= 0;
}

// --- Range construction and registration ----------------------------------------------------------------------

static std::set<Range*>& liveRangeRegistry() {
  static std::set<Range*> registry;
  return registry;
}
const std::set<Range*>& Range::allLiveRanges() { return liveRangeRegistry(); }

Range::Range(Document& document) : document_(&document) {
  liveRangeRegistry().insert(this);
  start_ = {&document, 0};
  end_ = {&document, 0};
  registerWith(document);
}

Range::~Range() {
  liveRangeRegistry().erase(this);
  if (registered_) registered_->detachRange(*this);
}

RefPtr<Range> Range::create(Document& document) { return adoptRef(new Range(document)); }

void Range::registerWith(Document& document) {
  if (registered_.get() == &document) return;
  if (registered_) registered_->detachRange(*this);
  document.attachRange(*this);
  registered_ = &document;
}

void Range::changed() {
  if (selection_) selection_->didChange();
}

void Range::setBoth(const BoundaryPoint& start, const BoundaryPoint& end) {
  // Live-range updates are driven by the document that owns the boundary nodes (their tree's node document).
  registerWith(start.node->document());
  BoundaryPoint s = start, e = end;  // `start`/`end` may alias start_/end_
  bool differs = !(s == start_) || !(e == end_);
  start_ = std::move(s);
  end_ = std::move(e);
  if (differs) changed();
}

Node* Range::commonAncestorContainer() const {
  // DOM §5.4 "commonAncestorContainer": the first inclusive ancestor of the start node that is an inclusive
  // ancestor of the end node.
  return NodeTraversal::commonAncestor(*start_.node, *end_.node);
}

// --- setters (DOM §5.4 "set the start or end") -----------------------------------------------------------------

void Range::setBoundary(Node& node, unsigned offset, bool isStart, ExceptionState& es) {
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  if (offset > nodeLength(node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError,
                         "The offset " + String::number(offset) + " is larger than the node's length (" + String::number(nodeLength(node)) + ").");
    return;
  }
  BoundaryPoint bp = point(&node, offset);
  bool differentRoot = start_.node->getRootNode() != node.getRootNode();
  if (isStart) {
    if (differentRoot || compareBoundaryPoints(bp, end_) > 0)
      setBoth(bp, bp);
    else
      setBoth(bp, end_);
  } else {
    if (differentRoot || compareBoundaryPoints(bp, start_) < 0)
      setBoth(bp, bp);
    else
      setBoth(start_, bp);
  }
}

void Range::setStart(Node& node, unsigned offset, ExceptionState& es) { setBoundary(node, offset, true, es); }
void Range::setEnd(Node& node, unsigned offset, ExceptionState& es) { setBoundary(node, offset, false, es); }

// DOM §5.4 setStartBefore/After, setEndBefore/After: "If parent is null, then throw an InvalidNodeTypeError".
#define RANGE_SET_RELATIVE(NAME, SETTER, DELTA)                                            \
  void Range::NAME(Node& node, ExceptionState& es) {                                       \
    ContainerNode* parent = node.parentNode();                                             \
    if (!parent) {                                                                         \
      es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent."); \
      return;                                                                              \
    }                                                                                      \
    SETTER(*parent, nodeIndex(node) + DELTA, es);                                          \
  }
RANGE_SET_RELATIVE(setStartBefore, setStart, 0)
RANGE_SET_RELATIVE(setStartAfter, setStart, 1)
RANGE_SET_RELATIVE(setEndBefore, setEnd, 0)
RANGE_SET_RELATIVE(setEndAfter, setEnd, 1)
#undef RANGE_SET_RELATIVE

void Range::collapse(bool toStart) {
  // DOM §5.4 collapse(toStart).
  if (toStart)
    setBoth(start_, start_);
  else
    setBoth(end_, end_);
}

void Range::selectNode(Node& node, ExceptionState& es) {
  // DOM §5.4 "select" a node within a range.
  ContainerNode* parent = node.parentNode();
  if (!parent) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  unsigned index = nodeIndex(node);
  setBoth(point(parent, index), point(parent, index + 1));
}

void Range::selectNodeContents(Node& node, ExceptionState& es) {
  // DOM §5.4 selectNodeContents.
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  setBoth(point(&node, 0), point(&node, nodeLength(node)));
}

short Range::compareBoundaryPointsWith(CompareHow how, const Range& source, ExceptionState& es) const {
  // DOM §5.4 compareBoundaryPoints(how, sourceRange).
  if (how > kEndToStart) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The comparison method provided must be one of START_TO_START, START_TO_END, END_TO_END or END_TO_START.");
    return 0;
  }
  if (start_.node->getRootNode() != source.start_.node->getRootNode()) {
    es.throwDOMException(DOMExceptionCode::WrongDocumentError, "The two Ranges are not in the same tree.");
    return 0;
  }
  switch (how) {
    case kStartToStart: return static_cast<short>(compareBoundaryPoints(start_, source.start_));
    case kStartToEnd: return static_cast<short>(compareBoundaryPoints(end_, source.start_));
    case kEndToEnd: return static_cast<short>(compareBoundaryPoints(end_, source.end_));
    case kEndToStart: return static_cast<short>(compareBoundaryPoints(start_, source.end_));
  }
  return 0;
}

// --- contents (DOM §5.4 deleteContents / extractContents / cloneContents) ----------------------------------------

namespace {
// First node of the walk over the range: the node just after the start boundary point in tree order.
Node* firstNodeAfterStart(const BoundaryPoint& start) {
  Node* sn = start.node.get();
  if (Node* c = childAtOffset(*sn, start.offset)) return c;
  return NodeTraversal::nextSkippingChildren(*sn);
}
// The node at which the walk stops: the node just after the end boundary point (a character-data end node is
// itself partially contained, so the walk stops before it).
Node* stopNode(const BoundaryPoint& end) {
  Node* en = end.node.get();
  if (en->isCharacterDataNode()) return en;
  if (Node* c = childAtOffset(*en, end.offset)) return c;
  return NodeTraversal::nextSkippingChildren(*en);
}
}  // namespace

// Where the range collapses to after deleteContents/extractContents (DOM §5.4 "new node" and "new offset").
static bool collapseTarget(const BoundaryPoint& start, const Node& originalEnd, BoundaryPoint& out) {
  Node* sn = start.node.get();
  if (sn->contains(&originalEnd)) {
    out = start;
    return true;
  }
  Node* reference = sn;
  while (reference->parentNode() && !reference->parentNode()->contains(&originalEnd)) reference = reference->parentNode();
  if (!reference->parentNode()) return false;
  out = point(reference->parentNode(), nodeIndex(*reference) + 1);
  return true;
}

void Range::deleteContents(ExceptionState& es) {
  // 1. If this is collapsed, return.
  if (collapsed()) return;
  RefPtr<Node> originalStart = start_.node, originalEnd = end_.node;
  unsigned startOffset = start_.offset, endOffset = end_.offset;
  // 3. Same CharacterData node: replace data with "" and return.
  if (originalStart == originalEnd && originalStart->isCharacterDataNode()) {
    eraseData(static_cast<CharacterData&>(*originalStart), startOffset, endOffset - startOffset, es);
    return;
  }
  // 4. Nodes to remove: the contained nodes whose parent is not contained, in tree order. Walking from the node after
  // the start boundary point to the node after the end boundary point, every node that is not an ancestor of the end
  // is contained (its subtree lies between the two points), so it is taken whole and its subtree skipped.
  std::vector<RefPtr<Node>> toRemove;
  Node* stop = stopNode(end_);
  for (Node* n = firstNodeAfterStart(start_); n && n != stop;) {
    if (n->contains(originalEnd.get())) {
      n = NodeTraversal::next(*n);  // partially contained ancestor of the end: look at its children
    } else {
      toRemove.push_back(n);
      n = NodeTraversal::nextSkippingChildren(*n);
    }
  }
  // 5-6. Where the range collapses to afterwards.
  BoundaryPoint after;
  if (!collapseTarget(start_, *originalEnd, after)) return;
  // 7. Truncate the start node, 8. remove the contained nodes, 9. truncate the end node.
  if (originalStart->isCharacterDataNode()) {
    CharacterData& cd = static_cast<CharacterData&>(*originalStart);
    eraseData(cd, startOffset, cd.length() - std::min(startOffset, cd.length()), es);
  }
  for (RefPtr<Node>& node : toRemove)
    if (node->parentNode()) node->remove();
  if (originalEnd->isCharacterDataNode()) eraseData(static_cast<CharacterData&>(*originalEnd), 0, endOffset, es);
  // 10. Set the start and end to (new node, new offset).
  setBoth(after, after);
}

// DOM §5.4 extractContents and cloneContents share their structure; `extract` selects the moving variant.
// The algorithm recurses through the chain of partially contained ancestors; each subrange's contents are appended
// straight into the clone (`out`) instead of a separate subfragment, which is the same tree without the quadratic
// re-parenting of a growing subtree. kMaxContentsDepth turns a hostile, extremely deep tree into an
// InvalidStateError instead of a stack overflow. Returns false with an exception set on failure.
bool Range::contentsImpl(bool extract, unsigned depth, ContainerNode& out, ExceptionState& es) {
  constexpr unsigned kMaxContentsDepth = 512;
  // 2. If this is collapsed, there is nothing to copy.
  if (collapsed()) return true;
  if (depth > kMaxContentsDepth) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The range is nested too deeply.");
    return false;
  }
  RefPtr<Node> originalStart = start_.node, originalEnd = end_.node;
  unsigned startOffset = start_.offset, endOffset = end_.offset;
  // 5. Same CharacterData node: copy (and for extract, remove) the substring.
  if (originalStart == originalEnd && originalStart->isCharacterDataNode()) {
    CharacterData& cd = static_cast<CharacterData&>(*originalStart);
    out.appendChild(cloneWithData(cd, dataSubstring(cd, startOffset, endOffset - startOffset)), es);
    if (extract) eraseData(cd, startOffset, endOffset - startOffset, es);
    return !es.hadException();
  }
  // 6. Common ancestor.
  Node* common = originalStart.get();
  while (common && !common->contains(originalEnd.get())) common = common->parentNode();
  if (!common) return true;
  // 7-8. First/last partially contained child: the child of the common ancestor containing the start (end) node, unless
  // that node is itself the common ancestor.
  RefPtr<Node> firstPartial, lastPartial;
  if (common != originalStart.get())
    for (Node* c = common->firstChild(); c; c = c->nextSibling())
      if (c->contains(originalStart.get())) {
        firstPartial = c;
        break;
      }
  if (common != originalEnd.get())
    for (Node* c = common->lastChild(); c; c = c->previousSibling())
      if (c->contains(originalEnd.get())) {
        lastPartial = c;
        break;
      }
  // 9. Contained children: those of the common ancestor strictly between the two boundary paths.
  std::vector<RefPtr<Node>> contained;
  Node* firstContained = firstPartial ? firstPartial->nextSibling() : childAtOffset(*originalStart, startOffset);
  Node* afterContained = lastPartial ? lastPartial.get() : childAtOffset(*originalEnd, endOffset);
  for (Node* c = firstContained; c && c != afterContained; c = c->nextSibling()) contained.push_back(c);
  // 10. A contained DocumentType cannot be moved or cloned into a fragment.
  for (auto& c : contained)
    if (c->isDocumentTypeNode()) {
      es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The range contains a DocumentType node.");
      return false;
    }
  // 11-12. Where the range collapses to afterwards (extract only).
  BoundaryPoint after;
  if (extract && !collapseTarget(start_, *originalEnd, after)) return true;
  // 13-14. The start side: a CharacterData start node contributes its tail, another partially contained ancestor a
  // shallow clone filled from a subrange.
  if (firstPartial && firstPartial->isCharacterDataNode()) {
    CharacterData& cd = static_cast<CharacterData&>(*originalStart);
    unsigned count = cd.length() - std::min(startOffset, cd.length());
    out.appendChild(cloneWithData(cd, dataSubstring(cd, startOffset, count)), es);
    if (extract) eraseData(cd, startOffset, count, es);
  } else if (firstPartial) {
    RefPtr<Node> clone = firstPartial->cloneNode(false);
    out.appendChild(clone, es);
    RefPtr<Range> sub = Range::create(*document_);
    sub->setBoth(point(originalStart.get(), startOffset), point(firstPartial.get(), nodeLength(*firstPartial)));
    if (!clone->isContainerNode() || !sub->contentsImpl(extract, depth + 1, static_cast<ContainerNode&>(*clone), es)) return false;
  }
  if (es.hadException()) return false;
  // 15. The fully contained children move (extract) or are deep-cloned (clone).
  for (auto& c : contained) {
    out.appendChild(extract ? c : c->cloneNode(true, es), es);
    if (es.hadException()) return false;
  }
  // 16-17. The end side.
  if (lastPartial && lastPartial->isCharacterDataNode()) {
    CharacterData& cd = static_cast<CharacterData&>(*originalEnd);
    out.appendChild(cloneWithData(cd, dataSubstring(cd, 0, endOffset)), es);
    if (extract) eraseData(cd, 0, endOffset, es);
  } else if (lastPartial) {
    RefPtr<Node> clone = lastPartial->cloneNode(false);
    out.appendChild(clone, es);
    RefPtr<Range> sub = Range::create(*document_);
    sub->setBoth(point(lastPartial.get(), 0), point(originalEnd.get(), endOffset));
    if (!clone->isContainerNode() || !sub->contentsImpl(extract, depth + 1, static_cast<ContainerNode&>(*clone), es)) return false;
  }
  if (es.hadException()) return false;
  // 18. Set the start and end to (new node, new offset) (extract only).
  if (extract) setBoth(after, after);
  return true;
}

RefPtr<DocumentFragment> Range::extractContents(ExceptionState& es) {
  // 1. fragment, in the start node's node document.
  RefPtr<DocumentFragment> fragment = DocumentFragment::create(start_.node->document());
  return contentsImpl(true, 0, *fragment, es) ? fragment : nullptr;
}
RefPtr<DocumentFragment> Range::cloneContents(ExceptionState& es) {
  RefPtr<DocumentFragment> fragment = DocumentFragment::create(start_.node->document());
  return contentsImpl(false, 0, *fragment, es) ? fragment : nullptr;
}

void Range::insertNode(RefPtr<Node> node, ExceptionState& es) {
  // DOM §5.4 insertNode(node).
  if (!node) {
    es.throwTypeError("Failed to execute 'insertNode' on 'Range': parameter 1 is not of type 'Node'.");
    return;
  }
  Node* sn = start_.node.get();
  // 1. A ProcessingInstruction/Comment start node, a parentless Text start node, or inserting the start node itself.
  if (sn->nodeType() == NodeType::ProcessingInstruction || sn->nodeType() == NodeType::Comment || (sn->isTextNode() && !sn->parentNode()) ||
      node.get() == sn) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "Nodes of type '" + node->nodeName() + "' may not be inserted inside nodes of type '" + sn->nodeName() + "'.");
    return;
  }
  // 2-4. Reference node: the Text start node itself, else the child at the start offset.
  RefPtr<Node> reference = sn->isTextNode() ? RefPtr<Node>(sn) : RefPtr<Node>(childAtOffset(*sn, start_.offset));
  // 5. Parent.
  RefPtr<Node> parent = reference ? RefPtr<Node>(reference->parentNode()) : RefPtr<Node>(sn);
  if (!parent || !parent->isContainerNode()) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "This node type does not support children.");
    return;
  }
  // 6. Ensure pre-insertion validity of node into parent before reference node.
  if (!static_cast<ContainerNode&>(*parent).checkPreInsertionValidity(*node, reference.get(), es)) return;
  // 7. Split a Text start node at the start offset.
  if (sn->isTextNode()) {
    reference = static_cast<Text*>(sn)->splitText(start_.offset, es);
    if (!reference) return;
  }
  // 8. If node is reference node, set reference node to its next sibling.
  if (node == reference) reference = reference->nextSibling();
  // 9. Remove node from its parent.
  if (node->parentNode()) node->remove();
  // 10-11. New offset: after the inserted nodes.
  unsigned newOffset = reference ? nodeIndex(*reference) : nodeLength(*parent);
  newOffset += node->isDocumentFragment() ? nodeLength(*node) : 1;
  // 12. Pre-insert.
  parent->insertBefore(node, reference.get(), es);
  if (es.hadException()) return;
  // 13. If the range was collapsed, its end moves after the inserted node(s).
  if (collapsed()) setBoth(start_, point(parent.get(), newOffset));
}

void Range::surroundContents(RefPtr<Node> newParent, ExceptionState& es) {
  // DOM §5.4 surroundContents(newParent).
  if (!newParent) {
    es.throwTypeError("Failed to execute 'surroundContents' on 'Range': parameter 1 is not of type 'Node'.");
    return;
  }
  // 1. A non-Text node partially contained in the range (an inclusive ancestor of exactly one boundary node).
  Node* common = commonAncestorContainer();
  for (Node* n = start_.node.get(); n && n != common; n = n->parentNode())
    if (!n->isTextNode() && !n->contains(end_.node.get())) {
      es.throwDOMException(DOMExceptionCode::InvalidStateError, "The Range has partially selected a non-Text node.");
      return;
    }
  for (Node* n = end_.node.get(); n && n != common; n = n->parentNode())
    if (!n->isTextNode() && !n->contains(start_.node.get())) {
      es.throwDOMException(DOMExceptionCode::InvalidStateError, "The Range has partially selected a non-Text node.");
      return;
    }
  // 2. newParent may not be a Document, DocumentType or DocumentFragment.
  if (newParent->isDocumentNode() || newParent->isDocumentTypeNode() || newParent->isDocumentFragment()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of an invalid type.");
    return;
  }
  // 3. fragment = extract.
  RefPtr<DocumentFragment> fragment = extractContents(es);
  if (es.hadException() || !fragment) return;
  // 4. Replace all of newParent's children with null.
  if (newParent->hasChildNodes()) newParent->replaceAllChildren(nullptr);
  // 5. Insert newParent into this range; 6. append fragment to newParent.
  insertNode(newParent, es);
  if (es.hadException()) return;
  newParent->appendChild(fragment, es);
  if (es.hadException()) return;
  // 7. Select newParent within this range.
  selectNode(*newParent, es);
}

RefPtr<Range> Range::cloneRange() const {
  // DOM §5.4 cloneRange().
  RefPtr<Range> r = create(*document_);
  r->setBoth(start_, end_);
  return r;
}

// --- comparisons (DOM §5.4) -------------------------------------------------------------------------------------

bool Range::isPointInRange(const Node& node, unsigned offset, ExceptionState& es) const {
  // 1. Different root: false. 2. DocumentType: InvalidNodeTypeError. 3. Offset too large: IndexSizeError.
  if (node.getRootNode() != start_.node->getRootNode()) return false;
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return false;
  }
  if (offset > nodeLength(node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is larger than the node's length.");
    return false;
  }
  BoundaryPoint bp = point(const_cast<Node*>(&node), offset);
  return compareBoundaryPoints(bp, start_) >= 0 && compareBoundaryPoints(bp, end_) <= 0;
}

short Range::comparePoint(const Node& node, unsigned offset, ExceptionState& es) const {
  if (node.getRootNode() != start_.node->getRootNode()) {
    es.throwDOMException(DOMExceptionCode::WrongDocumentError, "The node provided is in a different tree than the Range.");
    return 0;
  }
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return 0;
  }
  if (offset > nodeLength(node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is larger than the node's length.");
    return 0;
  }
  BoundaryPoint bp = point(const_cast<Node*>(&node), offset);
  if (compareBoundaryPoints(bp, start_) < 0) return -1;
  if (compareBoundaryPoints(bp, end_) > 0) return 1;
  return 0;
}

bool Range::intersectsNode(const Node& node) const {
  // 1. Different root: false. 2-3. Parentless: true. 4-5. (parent, offset) before the end and (parent, offset+1)
  // after the start.
  if (node.getRootNode() != start_.node->getRootNode()) return false;
  ContainerNode* parent = node.parentNode();
  if (!parent) return true;
  unsigned offset = nodeIndex(node);
  return compareBoundaryPoints(point(parent, offset), end_) < 0 && compareBoundaryPoints(point(parent, offset + 1), start_) > 0;
}

String Range::toString() const {
  // DOM §5.4 stringification: the data of the Text nodes contained in the range plus the partial start/end Text.
  Node* sn = start_.node.get();
  Node* en = end_.node.get();
  if (sn == en && sn->isTextNode()) return dataSubstring(static_cast<CharacterData&>(*sn), start_.offset, end_.offset - std::min(start_.offset, end_.offset));
  StringBuilder sb;
  if (sn->isTextNode()) {
    CharacterData& cd = static_cast<CharacterData&>(*sn);
    sb.append(dataSubstring(cd, start_.offset, cd.length()));
  }
  Node* stop = stopNode(end_);
  // Every Text node met before the end boundary is contained (a Text node cannot be an ancestor of the end).
  for (Node* n = firstNodeAfterStart(start_); n && n != stop; n = NodeTraversal::next(*n))
    if (n->isTextNode()) sb.append(static_cast<CharacterData&>(*n).data());
  if (en->isTextNode()) sb.append(dataSubstring(static_cast<CharacterData&>(*en), 0, end_.offset));
  return sb.releaseString();
}

// --- live range updates (called by Node and CharacterData for every Range of the document) -------------------

void Range::nodeWillBeRemoved(Node& node) {
  // DOM §4.2.3 "remove" steps 4-7: a boundary point inside the removed subtree moves to (parent, index); one
  // in the parent after the node shifts down.
  ContainerNode* parent = node.parentNode();
  if (!parent) return;
  // Most ranges are unaffected: find out before computing the node's index (O(preceding siblings)).
  auto affected = [&](const BoundaryPoint& bp) { return bp.node == parent || node.contains(bp.node.get()); };
  if (!affected(start_) && !affected(end_)) return;
  unsigned index = nodeIndex(node);
  bool moved = false;
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (node.contains(bp->node.get())) {
      *bp = point(parent, index);
      moved = true;
    } else if (bp->node == parent && bp->offset > index) {
      bp->offset--;
      moved = true;
    }
  }
  if (moved) changed();
}

void Range::didInsertNode(Node& parent, unsigned index, unsigned count) {
  // DOM §4.2.3 "insert" step 6: boundary points in the parent after the insertion index shift up.
  bool moved = false;
  for (BoundaryPoint* bp : {&start_, &end_})
    if (bp->node == &parent && bp->offset > index) {
      bp->offset += count;
      moved = true;
    }
  if (moved) changed();
}

void Range::didReplaceData(Node& node, unsigned offset, unsigned count, unsigned dataLength) {
  // DOM §4.10 "replace data" steps 8-11.
  bool moved = false;
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (bp->node != &node) continue;
    if (bp->offset > offset && bp->offset <= offset + count) {
      bp->offset = offset;
      moved = true;
    } else if (bp->offset > offset + count) {
      bp->offset = bp->offset + dataLength - count;
      moved = true;
    }
  }
  if (moved) changed();
}

void Range::didSplitText(Text& oldNode, Text& newNode, unsigned offset) {
  // DOM §4.11 "split a Text node" steps 7.2-7.5: called after newNode is inserted after oldNode, before oldNode's
  // data is truncated.
  bool moved = false;
  ContainerNode* parent = oldNode.parentNode();
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (bp->node == &oldNode && bp->offset > offset) {
      *bp = point(&newNode, bp->offset - offset);
      moved = true;
    } else if (parent && bp->node == parent && bp->offset == nodeIndex(oldNode) + 1) {
      bp->offset++;
      moved = true;
    }
  }
  if (moved) changed();
}

void Range::didMergeText(Text& removed, Text& into, unsigned offsetInto) {
  // DOM §4.4 normalize(), per following Text sibling `removed` merged into `into` (called after the data was appended
  // and before `removed` is removed): points in `removed` move into `into`, shifted; points in the parent at
  // `removed`'s index move to the end of the old `into` data.
  bool moved = false;
  ContainerNode* parent = removed.parentNode();
  unsigned removedIndex = parent ? nodeIndex(removed) : 0;
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (bp->node == &removed) {
      *bp = point(&into, bp->offset + offsetInto);
      moved = true;
    } else if (parent && bp->node == parent && bp->offset == removedIndex) {
      *bp = point(&into, offsetInto);
      moved = true;
    }
  }
  if (moved) changed();
}

}  // namespace web::dom
