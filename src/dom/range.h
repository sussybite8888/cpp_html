// Range, StaticRange, AbstractRange (DOM §5) and Selection (Selection API).
//
// A live Range registers with the Document that owns its boundary nodes (Document::attachRange). Node and
// CharacterData call the hooks nodeWillBeRemoved / didInsertNode / didReplaceData / didSplitText / didMergeText on
// every Range in Range::allLiveRanges() whose boundary nodes belong to the mutated document (a range stays in the
// registry of the document it was set in after its nodes are adopted elsewhere), which implement the live-range steps of the DOM insert, remove, replace
// data, split and normalize algorithms. Selection holds one live Range (or none) and a direction; the browser's
// editing code manipulates it and layout paints it. selectionchange is scheduled by Selection::didChange().
#pragma once

#include <functional>
#include <set>
#include <vector>

#include "dom/node.h"

namespace web::dom {

class Document;
class DocumentFragment;
class Element;
class Selection;
class ShadowRoot;
class Text;

struct BoundaryPoint {
  RefPtr<Node> node;
  unsigned offset = 0;
  bool operator==(const BoundaryPoint& o) const { return node == o.node && offset == o.offset; }
};
// DOM §5.1 "position of a boundary point relative to another": -1 before, 0 equal, 1 after. Callers
// pass points in one tree; for points in different trees (undefined in the spec) the result is a
// deterministic, antisymmetric, non-crashing order so hostile input is safe.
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
  // The StaticRange(init) constructor (DOM §5.4): InvalidNodeTypeError for a DocumentType or Attr container.
  static RefPtr<StaticRange> create(const BoundaryPoint& start, const BoundaryPoint& end, ExceptionState& es);
  bool valid() const;  // StaticRange.valid (DOM §5.4)
};

class Range final : public AbstractRange {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Range> create(Document& document);  // collapsed at (document, 0)
  // Every live Range of the process regardless of document. DOM §5.4 updates "each live range", so a range whose
  // boundary node was adopted into another document is still updated; Document::liveRanges() only covers the
  // document a range registered with (see the contract change request in the dom-ranges-selection report).
  static const std::set<Range*>& allLiveRanges();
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

  // Internal setters (no validation, no selection notification) for code that already validated.
  void setStartInternal(Node& node, unsigned offset) { start_ = {&node, offset}; }
  void setEndInternal(Node& node, unsigned offset) { end_ = {&node, offset}; }
  // The Selection this range is the range of, if any (Selection API: a range "associated with" a selection).
  Selection* selection() const { return selection_; }
  // Live range pre-remove / insert / replace-data / split steps.
  void nodeWillBeRemoved(Node& node);
  void didInsertNode(Node& parent, unsigned index, unsigned count);
  void didReplaceData(Node& node, unsigned offset, unsigned count, unsigned dataLength);
  void didSplitText(Text& oldNode, Text& newNode, unsigned offset);
  void didMergeText(Text& removed, Text& into, unsigned offsetInto);

 private:
  explicit Range(Document& document);
  friend class Selection;
  void setBoundary(Node& node, unsigned offset, bool isStart, ExceptionState& es);
  bool contentsImpl(bool extract, unsigned depth, ContainerNode& out, ExceptionState& es);
  // Sets both boundary points, registers with the boundary nodes' document and notifies the selection.
  void setBoth(const BoundaryPoint& start, const BoundaryPoint& end);
  void registerWith(Document& document);
  void changed();  // tells the associated Selection that this range's boundary points changed
  RefPtr<Document> document_;    // node document of the range (DOM §5.5): where new nodes are created
  RefPtr<Document> registered_;  // document whose liveRanges() holds this range (follows the boundary nodes)
  Selection* selection_ = nullptr;
};

// Selection API. One per Document (document.getSelection()).
class Selection final : public RefCounted<Selection>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit Selection(Document& document);
  ~Selection();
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
  // Selection.modify (non-standard, Chrome): validates the arguments, then delegates to the hook the
  // browser's editor installs (layout-based caret movement is outside the dom module).
  void modify(const String& alter, const String& direction, const String& granularity);
  using ModifyHook = std::function<void(Selection&, const String& alter, const String& direction, const String& granularity)>;
  static void setModifyHook(ModifyHook hook);
  // Selection API getComposedRanges({shadowRoots}): the selection as StaticRanges whose boundary points
  // are retargeted out of every shadow tree not reachable from `shadowRoots`.
  std::vector<RefPtr<StaticRange>> getComposedRanges(const std::vector<ShadowRoot*>& shadowRoots) const;
  void deleteFromDocument(ExceptionState& es);
  bool containsNode(const Node& node, bool allowPartialContainment) const;
  String toString() const;
  // Non-spec: the anchor/focus direction flag.
  bool isBackward() const { return backward_; }
  Range* range() const { return range_.get(); }
  // Selection API "schedule a selectionchange event": queues one coalesced task that fires the event at the document.
  void didChange();
  const ScriptWrappable* wrapperOwner() const override;

 private:
  bool isInDocument(const Node& node) const;  // node's shadow-including root is the associated document
  void setRange(RefPtr<Range> range, bool backward);
  BoundaryPoint anchorPoint() const;
  BoundaryPoint focusPoint() const;

  Document* document_;
  RefPtr<Range> range_;
  bool backward_ = false;
  bool changeScheduled_ = false;  // Selection API "has scheduled selectionchange event"
};

}  // namespace web::dom
