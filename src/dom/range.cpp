// Range and StaticRange (DOM §5).
// Owner: dom-ranges-selection (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include <algorithm>
#include "base/string_utils.h"
#include "dom/abort_controller.h"
#include "dom/attr.h"
#include "dom/character_data.h"
#include "dom/custom_elements.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/events/ui_events.h"
#include "dom/mutation_observer.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/traversal_api.h"
#include "generated/dom/attribute_names.h"

namespace web::dom {

// --- Range (skeleton) -------------------------------------------------------------------------

unsigned nodeLength(const Node& node) {
  if (node.isCharacterDataNode()) return static_cast<const CharacterData&>(node).length();
  if (node.isDocumentTypeNode() || node.isAttributeNode()) return 0;
  return static_cast<unsigned>(node.childCount());
}

unsigned nodeIndex(const Node& node) { return NodeTraversal::index(node); }

int compareBoundaryPoints(const BoundaryPoint& a, const BoundaryPoint& b) {
  if (a.node == b.node) return a.offset < b.offset ? -1 : a.offset > b.offset ? 1 : 0;
  if (NodeTraversal::precedes(*b.node, *a.node)) return -compareBoundaryPoints(b, a);
  if (a.node->contains(b.node.get())) {
    Node* child = b.node.get();
    while (child->parentNode() != a.node.get()) child = child->parentNode();
    return nodeIndex(*child) < a.offset ? 1 : -1;
  }
  return -1;
}

RefPtr<StaticRange> StaticRange::create(const BoundaryPoint& start, const BoundaryPoint& end, ExceptionState& es) {
  if (start.node->isDocumentTypeNode() || start.node->isAttributeNode() || end.node->isDocumentTypeNode() || end.node->isAttributeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "Invalid node type.");
    return nullptr;
  }
  auto r = adoptRef(new StaticRange());
  r->start_ = start;
  r->end_ = end;
  return r;
}

bool StaticRange::valid() const {
  if (start_.node->getRootNode() != end_.node->getRootNode()) return false;
  if (start_.offset > nodeLength(*start_.node) || end_.offset > nodeLength(*end_.node)) return false;
  return compareBoundaryPoints(start_, end_) <= 0;
}

Range::Range(Document& document) : document_(&document) {
  start_ = {&document, 0};
  end_ = {&document, 0};
  document.attachRange(*this);
}
Range::~Range() { document_->detachRange(*this); }
RefPtr<Range> Range::create(Document& document) { return adoptRef(new Range(document)); }

Node* Range::commonAncestorContainer() const { return NodeTraversal::commonAncestor(*start_.node, *end_.node); }

void Range::setBoundary(BoundaryPoint& bp, Node& node, unsigned offset, bool isStart, ExceptionState& es) {
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  if (offset > nodeLength(node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is larger than the node's length (" + String::number(nodeLength(node)) + ").");
    return;
  }
  BoundaryPoint np{&node, offset};
  bp = np;
  bool differentRoot = start_.node->getRootNode() != end_.node->getRootNode();
  if (isStart) {
    if (differentRoot || compareBoundaryPoints(np, end_) > 0) end_ = np;
  } else {
    if (differentRoot || compareBoundaryPoints(np, start_) < 0) start_ = np;
  }
}

void Range::setStart(Node& node, unsigned offset, ExceptionState& es) { setBoundary(start_, node, offset, true, es); }
void Range::setEnd(Node& node, unsigned offset, ExceptionState& es) { setBoundary(end_, node, offset, false, es); }
void Range::setStartBefore(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  setStart(*node.parentNode(), nodeIndex(node), es);
}
void Range::setStartAfter(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  setStart(*node.parentNode(), nodeIndex(node) + 1, es);
}
void Range::setEndBefore(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  setEnd(*node.parentNode(), nodeIndex(node), es);
}
void Range::setEndAfter(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  setEnd(*node.parentNode(), nodeIndex(node) + 1, es);
}
void Range::collapse(bool toStart) {
  if (toStart)
    end_ = start_;
  else
    start_ = end_;
}
void Range::selectNode(Node& node, ExceptionState& es) {
  if (!node.parentNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node has no parent.");
    return;
  }
  unsigned index = nodeIndex(node);
  start_ = {node.parentNode(), index};
  end_ = {node.parentNode(), index + 1};
}
void Range::selectNodeContents(Node& node, ExceptionState& es) {
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  start_ = {&node, 0};
  end_ = {&node, nodeLength(node)};
}
short Range::compareBoundaryPointsWith(CompareHow how, const Range& source, ExceptionState& es) const {
  if (how > kEndToStart) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "Invalid comparison method.");
    return 0;
  }
  if (start_.node->getRootNode() != source.start_.node->getRootNode()) {
    es.throwDOMException(DOMExceptionCode::WrongDocumentError, "The two ranges are in separate documents.");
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
void Range::deleteContents(ExceptionState&) {}
RefPtr<DocumentFragment> Range::extractContents(ExceptionState&) { return DocumentFragment::create(*document_); }
RefPtr<DocumentFragment> Range::cloneContents(ExceptionState&) { return DocumentFragment::create(*document_); }
void Range::insertNode(RefPtr<Node> node, ExceptionState& es) {
  Node* parent = start_.node.get();
  Node* ref = nullptr;
  if (parent->isTextNode()) {
    ref = parent->nextSibling();
    parent = parent->parentNode();
  } else {
    ref = NodeTraversal::childAt(static_cast<ContainerNode&>(*parent), start_.offset);
  }
  if (parent) parent->insertBefore(std::move(node), ref, es);
}
void Range::surroundContents(RefPtr<Node>, ExceptionState& es) { es.throwDOMException(DOMExceptionCode::NotSupportedError, "Not implemented."); }
RefPtr<Range> Range::cloneRange() const {
  RefPtr<Range> r = create(*document_);
  r->start_ = start_;
  r->end_ = end_;
  return r;
}
bool Range::isPointInRange(const Node& node, unsigned offset, ExceptionState& es) const {
  if (node.getRootNode() != start_.node->getRootNode()) return false;
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "DocumentType node.");
    return false;
  }
  if (offset > nodeLength(node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "Offset out of range.");
    return false;
  }
  BoundaryPoint bp{const_cast<Node*>(&node), offset};
  return compareBoundaryPoints(bp, start_) >= 0 && compareBoundaryPoints(bp, end_) <= 0;
}
short Range::comparePoint(const Node& node, unsigned offset, ExceptionState& es) const {
  if (node.getRootNode() != start_.node->getRootNode()) {
    es.throwDOMException(DOMExceptionCode::WrongDocumentError, "Different root.");
    return 0;
  }
  BoundaryPoint bp{const_cast<Node*>(&node), offset};
  if (compareBoundaryPoints(bp, start_) < 0) return -1;
  if (compareBoundaryPoints(bp, end_) > 0) return 1;
  return 0;
}
bool Range::intersectsNode(const Node& node) const {
  if (node.getRootNode() != start_.node->getRootNode()) return false;
  ContainerNode* parent = node.parentNode();
  if (!parent) return true;
  unsigned offset = nodeIndex(node);
  BoundaryPoint before{parent, offset}, after{parent, offset + 1};
  return compareBoundaryPoints(before, end_) < 0 && compareBoundaryPoints(after, start_) > 0;
}
String Range::toString() const {
  StringBuilder sb;
  if (start_.node == end_.node && start_.node->isTextNode()) {
    return static_cast<CharacterData*>(start_.node.get())->data().substring(start_.offset, end_.offset - start_.offset);
  }
  if (start_.node->isTextNode()) sb.append(static_cast<CharacterData*>(start_.node.get())->data().substring(start_.offset));
  for (Node* n = NodeTraversal::next(*start_.node); n && n != end_.node.get(); n = NodeTraversal::next(*n)) {
    if (!n->isTextNode()) continue;
    if (start_.node->contains(n) && !start_.node->isTextNode()) {
      // Only text after the start offset within start container.
      Node* child = n;
      while (child->parentNode() != start_.node.get()) child = child->parentNode();
      if (nodeIndex(*child) < start_.offset) continue;
    }
    if (end_.node->contains(n) && !end_.node->isTextNode()) {
      Node* child = n;
      while (child->parentNode() != end_.node.get()) child = child->parentNode();
      if (nodeIndex(*child) >= end_.offset) continue;
    }
    sb.append(static_cast<CharacterData*>(n)->data());
  }
  if (end_.node->isTextNode() && end_.node != start_.node) sb.append(static_cast<CharacterData*>(end_.node.get())->data().substring(0, end_.offset));
  return sb.releaseString();
}
void Range::nodeWillBeRemoved(Node& node) {
  ContainerNode* parent = node.parentNode();
  if (!parent) return;
  unsigned index = nodeIndex(node);
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (node.contains(bp->node.get())) {
      *bp = {parent, index};
    } else if (bp->node == parent && bp->offset > index) {
      bp->offset--;
    }
  }
}
void Range::didInsertNode(Node& parent, unsigned index, unsigned count) {
  for (BoundaryPoint* bp : {&start_, &end_})
    if (bp->node == &parent && bp->offset > index) bp->offset += count;
}
void Range::didReplaceData(Node& node, unsigned offset, unsigned count, unsigned dataLength) {
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (bp->node != &node) continue;
    if (bp->offset > offset && bp->offset <= offset + count) bp->offset = offset;
    else if (bp->offset > offset + count) bp->offset = bp->offset + dataLength - count;
  }
}
void Range::didSplitText(Text& oldNode, Text& newNode, unsigned offset) {
  for (BoundaryPoint* bp : {&start_, &end_}) {
    if (bp->node == &oldNode && bp->offset > offset) *bp = {&newNode, bp->offset - offset};
    else if (bp->node == oldNode.parentNode() && bp->offset == nodeIndex(oldNode) + 1) bp->offset++;
  }
}
void Range::didMergeText(Text& removed, Text& into, unsigned offsetInto) {
  for (BoundaryPoint* bp : {&start_, &end_})
    if (bp->node == &removed) *bp = {&into, bp->offset + offsetInto};
}

}  // namespace web::dom
