// NodeIterator, TreeWalker, NodeFilter (DOM §6).
#pragma once

#include <vector>

#include "dom/node.h"

namespace web::dom {

class NodeFilter : public RefCounted<NodeFilter> {
 public:
  enum : uint16_t { kFilterAccept = 1, kFilterReject = 2, kFilterSkip = 3 };
  enum : uint32_t {
    kShowAll = 0xFFFFFFFF, kShowElement = 0x1, kShowAttribute = 0x2, kShowText = 0x4, kShowCDATASection = 0x8,
    kShowProcessingInstruction = 0x40, kShowComment = 0x80, kShowDocument = 0x100, kShowDocumentType = 0x200,
    kShowDocumentFragment = 0x400
  };
  ~NodeFilter() override = default;
  // JS callbacks may throw: es is set and the traversal rethrows.
  virtual uint16_t acceptNode(Node& node, ExceptionState& es) = 0;
  virtual void traceJS(JSTracer&) const {}
};

class NodeIterator final : public RefCounted<NodeIterator>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  NodeIterator(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter);
  ~NodeIterator() override;
  Node& root() const { return *root_; }
  Node* referenceNode() const { return reference_.get(); }
  bool pointerBeforeReferenceNode() const { return pointerBefore_; }
  unsigned whatToShow() const { return whatToShow_; }
  NodeFilter* filter() const { return filter_.get(); }
  Node* nextNode(ExceptionState& es);
  Node* previousNode(ExceptionState& es);
  void detach() {}  // DOM §6.1: a no-op
  // DOM §6.1 "NodeIterator pre-removing steps". Called before `node` is
  // unlinked (node.cpp, through Document::forEachNodeIterator).
  void nodeWillBeRemoved(Node& node);
  void traceJS(JSTracer& tracer) const override;

 private:
  Node* traverse(bool forward, ExceptionState& es);
  uint16_t filterNode(Node& node, ExceptionState& es);
  RefPtr<Node> root_, reference_;
  bool pointerBefore_ = true;
  unsigned whatToShow_;
  RefPtr<NodeFilter> filter_;
  bool active_ = false;
};

class TreeWalker final : public RefCounted<TreeWalker>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  TreeWalker(Node& root, unsigned whatToShow, RefPtr<NodeFilter> filter);
  Node& root() const { return *root_; }
  unsigned whatToShow() const { return whatToShow_; }
  NodeFilter* filter() const { return filter_.get(); }
  Node* currentNode() const { return current_.get(); }
  void setCurrentNode(Node& node) { current_ = &node; }
  Node* parentNode(ExceptionState& es);
  Node* firstChild(ExceptionState& es);
  Node* lastChild(ExceptionState& es);
  Node* previousSibling(ExceptionState& es);
  Node* nextSibling(ExceptionState& es);
  Node* previousNode(ExceptionState& es);
  Node* nextNode(ExceptionState& es);
  void traceJS(JSTracer& tracer) const override;

 private:
  uint16_t filterNode(Node& node, ExceptionState& es);
  Node* traverseChildren(bool first, ExceptionState& es);
  Node* traverseSiblings(bool next, ExceptionState& es);
  RefPtr<Node> root_, current_;
  unsigned whatToShow_;
  RefPtr<NodeFilter> filter_;
  bool active_ = false;
};

}  // namespace web::dom
