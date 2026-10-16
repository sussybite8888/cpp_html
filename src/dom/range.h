// Range, StaticRange, AbstractRange (DOM §5) and Selection (Selection API).
//
// Live Ranges register with their Document and are updated by the mutation
// algorithms (DOM §4.2.3 "live range pre-remove steps" and the insert/
// replace-data steps). Selection holds one live range (or none); the
// browser's editing code manipulates it and layout paints it.
#pragma once

#include <vector>

#include "dom/node.h"

namespace web::dom {

class Document;
class DocumentFragment;
class Element;
class Text;

struct BoundaryPoint {
  RefPtr<Node> node;
  unsigned offset = 0;
  bool operator==(const BoundaryPoint& o) const { return node == o.node && offset == o.offset; }
};
// DOM §5.1: -1 before, 0 equal, 1 after. Nodes must share a root.
int compareBoundaryPoints(const BoundaryPoint& a, const BoundaryPoint& b);
unsigned nodeLength(const Node& node);  // DOM "length" of a node
unsigned nodeIndex(const Node& node);   // index in parent

class AbstractRange : public RefCounted<AbstractRange>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ~AbstractRange() override = default;
  Node* startContainer() const { return start_.node.get(); }
  unsigned startOffset() const { return start_.offset; }
  Node* endContainer() const { return end_.node.get(); }
  unsigned endOffset() const { return end_.offset; }
  bool collapsed() const { return start_ == end_; }
  const BoundaryPoint& start() const { return start_; }
  const BoundaryPoint& end() const { return end_; }
  virtual bool isLiveRange() const { return false; }

 protected:
  BoundaryPoint start_, end_;
};

class StaticRange final : public AbstractRange {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<StaticRange> create(const BoundaryPoint& start, const BoundaryPoint& end, ExceptionState& es);
  bool valid() const;  // StaticRange.valid (DOM §5.4)
};

class Range final : public AbstractRange {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Range> create(Document& document);  // collapsed at (document, 0)
  ~Range() override;
  bool isLiveRange() const override { return true; }
  Document& ownerDocument() const { return *document_; }
  Node* commonAncestorContainer() const;

  void setStart(Node& node, unsigned offset, ExceptionState& es);
  void setEnd(Node& node, unsigned offset, ExceptionState& es);
  void setStartBefore(Node& node, ExceptionState& es);
  void setStartAfter(Node& node, ExceptionState& es);
  void setEndBefore(Node& node, ExceptionState& es);
  void setEndAfter(Node& node, ExceptionState& es);
  void collapse(bool toStart);
  void selectNode(Node& node, ExceptionState& es);
  void selectNodeContents(Node& node, ExceptionState& es);
  enum CompareHow : uint16_t { kStartToStart = 0, kStartToEnd = 1, kEndToEnd = 2, kEndToStart = 3 };
  short compareBoundaryPointsWith(CompareHow how, const Range& source, ExceptionState& es) const;
  void deleteContents(ExceptionState& es);
  RefPtr<DocumentFragment> extractContents(ExceptionState& es);
  RefPtr<DocumentFragment> cloneContents(ExceptionState& es);
  void insertNode(RefPtr<Node> node, ExceptionState& es);
  void surroundContents(RefPtr<Node> newParent, ExceptionState& es);
  RefPtr<Range> cloneRange() const;
  void detach() {}  // no-op per spec
  bool isPointInRange(const Node& node, unsigned offset, ExceptionState& es) const;
  short comparePoint(const Node& node, unsigned offset, ExceptionState& es) const;
  bool intersectsNode(const Node& node) const;
  String toString() const;
  // createContextualFragment / getClientRects / getBoundingClientRect are
  // implemented by html and layout respectively (manifest-mapped).

  // Internal setters used by mutation fix-ups (no validation).
  void setStartInternal(Node& node, unsigned offset) { start_ = {&node, offset}; }
  void setEndInternal(Node& node, unsigned offset) { end_ = {&node, offset}; }
  // Live range pre-remove / insert / replace-data / split steps.
  void nodeWillBeRemoved(Node& node);
  void didInsertNode(Node& parent, unsigned index, unsigned count);
  void didReplaceData(Node& node, unsigned offset, unsigned count, unsigned dataLength);
  void didSplitText(Text& oldNode, Text& newNode, unsigned offset);
  void didMergeText(Text& removed, Text& into, unsigned offsetInto);

 private:
  explicit Range(Document& document);
  void setBoundary(BoundaryPoint& bp, Node& node, unsigned offset, bool isStart, ExceptionState& es);
  RefPtr<Document> document_;
};

// Selection API. One per Document (document.getSelection()).
class Selection final : public RefCounted<Selection>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit Selection(Document& document);
  Node* anchorNode() const;
  unsigned anchorOffset() const;
  Node* focusNode() const;
  unsigned focusOffset() const;
  bool isCollapsed() const;
  unsigned rangeCount() const { return range_ ? 1 : 0; }
  String type() const;  // "None" | "Caret" | "Range"
  String direction() const;  // "forward" | "backward" | "none"
  Range* getRangeAt(unsigned index, ExceptionState& es) const;
  void addRange(Range& range);
  void removeRange(Range& range, ExceptionState& es);
  void removeAllRanges();
  void empty() { removeAllRanges(); }
  void collapse(Node* node, unsigned offset, ExceptionState& es);
  void setPosition(Node* node, unsigned offset, ExceptionState& es) { collapse(node, offset, es); }
  void collapseToStart(ExceptionState& es);
  void collapseToEnd(ExceptionState& es);
  void extend(Node& node, unsigned offset, ExceptionState& es);
  void setBaseAndExtent(Node& anchor, unsigned anchorOffset, Node& focus, unsigned focusOffset, ExceptionState& es);
  void selectAllChildren(Node& node, ExceptionState& es);
  void modify(const String& alter, const String& direction, const String& granularity);  // browser/editing
  void deleteFromDocument(ExceptionState& es);
  bool containsNode(const Node& node, bool allowPartialContainment) const;
  String toString() const;
  // Non-spec: the anchor/focus direction flag.
  bool isBackward() const { return backward_; }
  Range* range() const { return range_.get(); }
  // Fires selectionchange (queued) when the selection changes.
  void didChange();
  const ScriptWrappable* wrapperOwner() const override;

 private:
  Document* document_;
  RefPtr<Range> range_;
  bool backward_ = false;
};

}  // namespace web::dom
