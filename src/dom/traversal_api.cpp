// NodeIterator and TreeWalker (DOM §6).
// Owner: dom-observers-traversal (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
#include "dom/traversal_api.h"

#include <algorithm>

#include "dom/document.h"
#include "dom/node_traversal.h"

namespace web::dom {

// --- NodeIterator / TreeWalker (DOM §6) -------------------------------------------------------------
//
// Filter callbacks may run arbitrary script, including script that removes
// the node being visited, so every algorithm below holds the nodes it keeps
// using in RefPtr locals rather than raw pointers.

namespace {

// DOM §6.3 "filter": shared by both traversers.
uint16_t runFilter(bool& active, unsigned whatToShow, NodeFilter* filter, Node& node, ExceptionState& es) {
  if (active) {  // step 1
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Filter function can't be recursive");
    return NodeFilter::kFilterReject;
  }
  unsigned n = static_cast<unsigned>(node.nodeType());  // step 2-3
  if (n == 0 || n > 31 || !((1u << (n - 1)) & whatToShow)) return NodeFilter::kFilterSkip;
  if (!filter) return NodeFilter::kFilterAccept;
  RefPtr<NodeFilter> keep(filter);
  active = true;  // step 5
  uint16_t r = filter->acceptNode(node, es);
  active = false;  // step 7; a thrown exception is left in `es` (step 8)
  return r;
}

}  // namespace

NodeIterator::NodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter)
    : root_(&root), reference_(&root), whatToShow_(whatToShow), filter_(std::move(filter)) {}

NodeIterator::~NodeIterator() = default;

uint16_t NodeIterator::filterNode(Node& node, ExceptionState& es) { return runFilter(active_, whatToShow_, filter_.get(), node, es); }

// DOM §6.1 "traverse".
Node* NodeIterator::traverse(bool forward, ExceptionState& es) {
  RefPtr<Node> node = reference_;
  bool before = pointerBefore_;
  while (true) {
    if (forward) {
      if (!before) {
        // "the first node following node in iterator collection"
        node = NodeTraversal::next(*node, root_.get());
        if (!node) return nullptr;
      }
      before = false;
    } else {
      if (before) {
        node = NodeTraversal::previous(*node, root_.get());
        if (!node) return nullptr;
      }
      before = true;
    }
    uint16_t r = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (r == NodeFilter::kFilterAccept) break;
  }
  reference_ = node;
  pointerBefore_ = before;
  return node.get();
}

Node* NodeIterator::nextNode(ExceptionState& es) { return traverse(true, es); }
Node* NodeIterator::previousNode(ExceptionState& es) { return traverse(false, es); }

// DOM §6.1 "NodeIterator pre-removing steps": run while `removed` is still
// attached, so the sibling and parent links the steps read are intact.
void NodeIterator::nodeWillBeRemoved(Node& removed) {
  // Step 1: not an inclusive ancestor of the reference, or the root itself.
  if (&removed == root_.get() || !removed.contains(reference_.get())) return;
  // Step 2: with the pointer before the reference, move to the first node
  // after removed's subtree that is inside root.
  if (pointerBefore_) {
    Node* next = NodeTraversal::nextSkippingChildren(removed, root_.get());
    if (next && root_->contains(next)) {
      reference_ = next;
      return;
    }
    pointerBefore_ = false;
  }
  // Step 3: the parent, or the last inclusive descendant of the previous sibling.
  if (Node* previous = removed.previousSibling()) {
    Node* last = NodeTraversal::lastWithin(*previous);
    reference_ = last ? last : previous;
  } else {
    reference_ = removed.parentNode();
  }
}

void NodeIterator::traceJS(JSTracer& tracer) const {
  if (filter_) filter_->traceJS(tracer);
}

TreeWalker::TreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter)
    : root_(&root), current_(&root), whatToShow_(whatToShow), filter_(std::move(filter)) {}

uint16_t TreeWalker::filterNode(Node& node, ExceptionState& es) { return runFilter(active_, whatToShow_, filter_.get(), node, es); }

// DOM §6.2 parentNode().
Node* TreeWalker::parentNode(ExceptionState& es) {
  RefPtr<Node> node = current_;
  while (node && node != root_) {
    node = node->parentNode();
    if (node) {
      uint16_t r = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      if (r == NodeFilter::kFilterAccept) {
        current_ = node;
        return node.get();
      }
    }
  }
  return nullptr;
}

// DOM §6.2 "traverse children" (firstChild / lastChild).
Node* TreeWalker::traverseChildren(bool first, ExceptionState& es) {
  RefPtr<Node> node = first ? current_->firstChild() : current_->lastChild();
  while (node) {
    uint16_t r = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (r == NodeFilter::kFilterAccept) {
      current_ = node;
      return node.get();
    }
    if (r == NodeFilter::kFilterSkip) {
      RefPtr<Node> child = first ? node->firstChild() : node->lastChild();
      if (child) {
        node = child;
        continue;
      }
    }
    while (node) {
      RefPtr<Node> sibling = first ? node->nextSibling() : node->previousSibling();
      if (sibling) {
        node = sibling;
        break;
      }
      RefPtr<Node> parent = node->parentNode();
      if (!parent || parent == root_ || parent == current_) return nullptr;
      node = parent;
    }
  }
  return nullptr;
}

Node* TreeWalker::firstChild(ExceptionState& es) { return traverseChildren(true, es); }
Node* TreeWalker::lastChild(ExceptionState& es) { return traverseChildren(false, es); }

// DOM §6.2 "traverse siblings" (nextSibling / previousSibling).
Node* TreeWalker::traverseSiblings(bool next, ExceptionState& es) {
  RefPtr<Node> node = current_;
  if (node == root_) return nullptr;
  while (true) {
    RefPtr<Node> sibling = next ? node->nextSibling() : node->previousSibling();
    while (sibling) {
      node = sibling;
      uint16_t r = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      if (r == NodeFilter::kFilterAccept) {
        current_ = node;
        return node.get();
      }
      sibling = next ? node->firstChild() : node->lastChild();
      if (r == NodeFilter::kFilterReject || !sibling) sibling = next ? node->nextSibling() : node->previousSibling();
    }
    node = node->parentNode();
    if (!node || node == root_) return nullptr;
    uint16_t r = filterNode(*node, es);
    if (es.hadException() || r == NodeFilter::kFilterAccept) return nullptr;
  }
}

Node* TreeWalker::nextSibling(ExceptionState& es) { return traverseSiblings(true, es); }
Node* TreeWalker::previousSibling(ExceptionState& es) { return traverseSiblings(false, es); }

// DOM §6.2 previousNode().
Node* TreeWalker::previousNode(ExceptionState& es) {
  RefPtr<Node> node = current_;
  while (node != root_) {
    RefPtr<Node> sibling = node->previousSibling();
    while (sibling) {
      node = sibling;
      uint16_t r = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      while (r != NodeFilter::kFilterReject && node->lastChild()) {
        node = node->lastChild();
        r = filterNode(*node, es);
        if (es.hadException()) return nullptr;
      }
      if (r == NodeFilter::kFilterAccept) {
        current_ = node;
        return node.get();
      }
      sibling = node->previousSibling();
    }
    if (node == root_ || !node->parentNode()) return nullptr;
    node = node->parentNode();
    uint16_t r = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (r == NodeFilter::kFilterAccept) {
      current_ = node;
      return node.get();
    }
  }
  return nullptr;
}

// DOM §6.2 nextNode().
Node* TreeWalker::nextNode(ExceptionState& es) {
  RefPtr<Node> node = current_;
  uint16_t result = NodeFilter::kFilterAccept;
  while (true) {
    while (result != NodeFilter::kFilterReject && node->firstChild()) {
      node = node->firstChild();
      result = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      if (result == NodeFilter::kFilterAccept) {
        current_ = node;
        return node.get();
      }
    }
    RefPtr<Node> sibling;
    RefPtr<Node> temp = node;
    while (temp) {
      if (temp == root_) return nullptr;
      sibling = temp->nextSibling();
      if (sibling) {
        node = sibling;
        break;
      }
      temp = temp->parentNode();
    }
    if (!sibling) return nullptr;
    result = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (result == NodeFilter::kFilterAccept) {
      current_ = node;
      return node.get();
    }
  }
}

void TreeWalker::traceJS(JSTracer& tracer) const {
  if (filter_) filter_->traceJS(tracer);
}

}  // namespace web::dom
