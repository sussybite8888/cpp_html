// NodeIterator and TreeWalker (DOM §6).
// Owner: dom-observers-traversal (split verbatim from src/dom/dom_stubs.cpp by w0-existing).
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

// --- NodeIterator / TreeWalker ----------------------------------------------------------------------

NodeIterator::NodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter)
    : root_(&root), reference_(&root), whatToShow_(whatToShow), filter_(std::move(filter)) {}
NodeIterator::~NodeIterator() = default;

uint16_t NodeIterator::filterNode(Node& node, ExceptionState& es) {
  if (active_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Filter function can't be recursive");
    return NodeFilter::kFilterReject;
  }
  unsigned n = static_cast<unsigned>(node.nodeType());
  if (!((1u << (n - 1)) & whatToShow_)) return NodeFilter::kFilterSkip;
  if (!filter_) return NodeFilter::kFilterAccept;
  active_ = true;
  uint16_t r = filter_->acceptNode(node, es);
  active_ = false;
  return r;
}

Node* NodeIterator::traverse(bool forward, ExceptionState& es) {
  Node* node = reference_.get();
  bool before = pointerBefore_;
  while (true) {
    if (forward) {
      if (!before) {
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
  return node;
}

Node* NodeIterator::nextNode(ExceptionState& es) { return traverse(true, es); }
Node* NodeIterator::previousNode(ExceptionState& es) { return traverse(false, es); }
void NodeIterator::nodeWillBeRemoved(Node&) {}
void NodeIterator::traceJS(JSTracer& tracer) const {
  if (filter_) filter_->traceJS(tracer);
}

TreeWalker::TreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter)
    : root_(&root), current_(&root), whatToShow_(whatToShow), filter_(std::move(filter)) {}

uint16_t TreeWalker::filterNode(Node& node, ExceptionState& es) {
  if (active_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "Filter function can't be recursive");
    return NodeFilter::kFilterReject;
  }
  unsigned n = static_cast<unsigned>(node.nodeType());
  if (!((1u << (n - 1)) & whatToShow_)) return NodeFilter::kFilterSkip;
  if (!filter_) return NodeFilter::kFilterAccept;
  active_ = true;
  uint16_t r = filter_->acceptNode(node, es);
  active_ = false;
  return r;
}

Node* TreeWalker::parentNode(ExceptionState& es) {
  for (Node* n = current_.get(); n && n != root_.get(); n = n->parentNode()) {
    Node* p = n->parentNode();
    if (!p) break;
    if (filterNode(*p, es) == NodeFilter::kFilterAccept) {
      current_ = p;
      return p;
    }
    if (es.hadException()) return nullptr;
    n = p;
    if (n == root_.get()) break;
    // continue loop with n's parent
    if (!n->parentNode()) break;
    Node* pp = n->parentNode();
    (void)pp;
  }
  return nullptr;
}

Node* TreeWalker::traverseChildren(bool first, ExceptionState& es) {
  Node* node = first ? current_->firstChild() : current_->lastChild();
  while (node) {
    uint16_t r = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (r == NodeFilter::kFilterAccept) {
      current_ = node;
      return node;
    }
    if (r == NodeFilter::kFilterSkip) {
      Node* child = first ? node->firstChild() : node->lastChild();
      if (child) {
        node = child;
        continue;
      }
    }
    while (node) {
      Node* sibling = first ? node->nextSibling() : node->previousSibling();
      if (sibling) {
        node = sibling;
        break;
      }
      Node* parent = node->parentNode();
      if (!parent || parent == root_.get() || parent == current_.get()) return nullptr;
      node = parent;
    }
  }
  return nullptr;
}

Node* TreeWalker::firstChild(ExceptionState& es) { return traverseChildren(true, es); }
Node* TreeWalker::lastChild(ExceptionState& es) { return traverseChildren(false, es); }

Node* TreeWalker::traverseSiblings(bool next, ExceptionState& es) {
  Node* node = current_.get();
  if (node == root_.get()) return nullptr;
  while (true) {
    Node* sibling = next ? node->nextSibling() : node->previousSibling();
    while (sibling) {
      node = sibling;
      uint16_t r = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      if (r == NodeFilter::kFilterAccept) {
        current_ = node;
        return node;
      }
      sibling = next ? node->firstChild() : node->lastChild();
      if (r == NodeFilter::kFilterReject || !sibling) sibling = next ? node->nextSibling() : node->previousSibling();
    }
    node = node->parentNode();
    if (!node || node == root_.get()) return nullptr;
    uint16_t r = filterNode(*node, es);
    if (es.hadException() || r == NodeFilter::kFilterAccept) return nullptr;
  }
}

Node* TreeWalker::nextSibling(ExceptionState& es) { return traverseSiblings(true, es); }
Node* TreeWalker::previousSibling(ExceptionState& es) { return traverseSiblings(false, es); }

Node* TreeWalker::previousNode(ExceptionState& es) {
  Node* node = current_.get();
  while (node != root_.get()) {
    Node* sibling = node->previousSibling();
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
        return node;
      }
      sibling = node->previousSibling();
    }
    if (node == root_.get() || !node->parentNode()) return nullptr;
    node = node->parentNode();
    uint16_t r = filterNode(*node, es);
    if (es.hadException()) return nullptr;
    if (r == NodeFilter::kFilterAccept) {
      current_ = node;
      return node;
    }
  }
  return nullptr;
}

Node* TreeWalker::nextNode(ExceptionState& es) {
  Node* node = current_.get();
  uint16_t result = NodeFilter::kFilterAccept;
  while (true) {
    while (result != NodeFilter::kFilterReject && node->firstChild()) {
      node = node->firstChild();
      result = filterNode(*node, es);
      if (es.hadException()) return nullptr;
      if (result == NodeFilter::kFilterAccept) {
        current_ = node;
        return node;
      }
    }
    Node* sibling = nullptr;
    Node* temp = node;
    while (temp) {
      if (temp == root_.get()) return nullptr;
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
      return node;
    }
  }
}

void TreeWalker::traceJS(JSTracer& tracer) const {
  if (filter_) filter_->traceJS(tracer);
}

}  // namespace web::dom
