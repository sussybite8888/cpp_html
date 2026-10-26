// Selection (W3C Selection API).
// Owner: dom-ranges-selection.
//
// Section references are to https://w3c.github.io/selection-api/ . The Selection holds at most one live Range
// ("this's range") and a direction; Range back-points at its Selection so boundary-point changes (including live
// updates from tree mutations) schedule "selectionchange". Chrome parity deviations are called out inline:
//  * a node inside a shadow tree is accepted when it is connected to this document (Chrome's IsValidForPosition),
//    and anchorNode/focusNode/anchorOffset/focusOffset report the position retargeted into the document's scope
//    (Chrome's ShadowAdjustedNode/Offset); getComposedRanges() exposes the real boundary points;
//  * toString() is the range's text (Range.toString); Chrome's layout-aware rendition (innerText-style newlines,
//    user-select: none) belongs to the browser module's editor.
#include <algorithm>

#include "base/string_utils.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/document_type.h"
#include "dom/node_traversal.h"
#include "dom/range.h"
#include "dom/shadow_root.h"

namespace web::dom {

namespace {

BoundaryPoint pointOf(Node* node, unsigned offset) { return BoundaryPoint{RefPtr<Node>(node), offset}; }

// Moves a boundary point out of shadow trees: (node, offset) becomes (host's parent, host's index) for every shadow
// root above it that `keep` rejects. With the default `keep` every shadow tree is left. `after` selects the point
// after the host (end boundary of getComposedRanges) instead of before it.
template <typename Keep>
BoundaryPoint retarget(BoundaryPoint bp, bool after, Keep keep) {
  while (bp.node) {
    Node* root = bp.node->getRootNode();
    if (!root->isShadowRoot() || keep(static_cast<const ShadowRoot*>(root))) break;
    Element& host = static_cast<ShadowRoot*>(root)->host();
    if (host.parentNode())
      bp = pointOf(host.parentNode(), nodeIndex(host) + (after ? 1 : 0));
    else
      bp = pointOf(&host, 0);
  }
  return bp;
}

Selection::ModifyHook& modifyHook() {
  static Selection::ModifyHook hook;
  return hook;
}

bool equalsIgnoringCase(const String& value, const char* lower) {
  std::string s = value.toUtf8();
  std::string t(lower);
  if (s.size() != t.size()) return false;
  for (size_t i = 0; i < s.size(); ++i)
    if ((s[i] >= 'A' && s[i] <= 'Z' ? s[i] + 32 : s[i]) != t[i]) return false;
  return true;
}

bool oneOfIgnoringCase(const String& value, std::initializer_list<const char*> options) {
  for (const char* o : options)
    if (equalsIgnoringCase(value, o)) return true;
  return false;
}

}  // namespace

Selection::Selection(Document& document) : document_(&document) {}

Selection::~Selection() {
  if (range_) range_->selection_ = nullptr;
}

// A node may be selected when its shadow-including root is this selection's document (Selection API "the root of
// the range's boundary points is the document associated with this", extended to connected shadow trees).
bool Selection::isInDocument(const Node& node) const { return node.shadowIncludingRoot() == document_; }

void Selection::setRange(RefPtr<Range> range, bool backward) {
  // "selectionchange" only fires when the selection actually changed (Chrome, and the WPT document-selectionchange
  // tests): a new range with the same boundary points and direction is not a change.
  bool collapsed = range && range->collapsed();
  bool same = range_ == range;
  if (!same && range_ && range)
    same = range_->start() == range->start() && range_->end() == range->end() && (collapsed || backward_ == backward);
  if (!range_ && !range) same = true;
  if (range_ && range_ != range) range_->selection_ = nullptr;
  range_ = std::move(range);
  backward_ = backward;
  if (range_) range_->selection_ = this;
  if (!same) didChange();
}

// Selection API "anchor"/"focus": the range's start or end depending on direction (directionless counts as forwards).
BoundaryPoint Selection::anchorPoint() const { return backward_ ? range_->end() : range_->start(); }
BoundaryPoint Selection::focusPoint() const { return backward_ ? range_->start() : range_->end(); }

Node* Selection::anchorNode() const {
  if (!range_) return nullptr;
  return retarget(anchorPoint(), false, [](const ShadowRoot*) { return false; }).node.get();
}
unsigned Selection::anchorOffset() const {
  if (!range_) return 0;
  return retarget(anchorPoint(), false, [](const ShadowRoot*) { return false; }).offset;
}
Node* Selection::focusNode() const {
  if (!range_) return nullptr;
  return retarget(focusPoint(), false, [](const ShadowRoot*) { return false; }).node.get();
}
unsigned Selection::focusOffset() const {
  if (!range_) return 0;
  return retarget(focusPoint(), false, [](const ShadowRoot*) { return false; }).offset;
}

bool Selection::isCollapsed() const { return !range_ || range_->collapsed(); }

String Selection::type() const { return !range_ ? "None" : range_->collapsed() ? "Caret" : "Range"; }

String Selection::direction() const {
  // Selection API "direction": a collapsed or empty selection is directionless ("none").
  if (!range_ || range_->collapsed()) return "none";
  return backward_ ? "backward" : "forward";
}

Range* Selection::getRangeAt(unsigned index, ExceptionState& es) const {
  // "If index is not 0, or the selection is empty, throw an IndexSizeError".
  if (index != 0 || !range_) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, String::number(index) + " is not a valid index.");
    return nullptr;
  }
  return range_.get();
}

void Selection::addRange(Range& range) {
  // addRange(range): abort if the range is not in this document or the selection already has a range.
  if (!range.startContainer() || !isInDocument(*range.startContainer())) return;
  if (range_) return;
  setRange(&range, false);
}

void Selection::removeRange(Range& range, ExceptionState& es) {
  // removeRange(range): "If this's range is not range, throw a NotFoundError".
  if (range_.get() != &range) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The given range isn't in the selection.");
    return;
  }
  setRange(nullptr, false);
}

void Selection::removeAllRanges() {
  if (range_) setRange(nullptr, false);
}

void Selection::collapse(Node* node, unsigned offset, ExceptionState& es) {
  // collapse(node, offset): null node removes all ranges.
  if (!node) {
    removeAllRanges();
    return;
  }
  if (node->isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  if (offset > nodeLength(*node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is larger than the node's length.");
    return;
  }
  if (!isInDocument(*node)) return;
  RefPtr<Range> r = Range::create(*document_);
  r->setBoth(pointOf(node, offset), pointOf(node, offset));
  setRange(r, false);
}

void Selection::collapseToStart(ExceptionState& es) {
  // collapseToStart(): "If the selection is empty, throw an InvalidStateError".
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "There is no selection.");
    return;
  }
  BoundaryPoint start = range_->start();
  collapse(start.node.get(), start.offset, es);
}

void Selection::collapseToEnd(ExceptionState& es) {
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "There is no selection.");
    return;
  }
  BoundaryPoint end = range_->end();
  collapse(end.node.get(), end.offset, es);
}

void Selection::extend(Node& node, unsigned offset, ExceptionState& es) {
  // extend(node, offset): keeps the anchor and moves the focus. Order (WPT extend.js): a node outside the document is
  // ignored, then an empty selection, a DocumentType and a too-large offset throw.
  if (!isInDocument(node)) return;
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "This Selection object doesn't have any Ranges.");
    return;
  }
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  if (offset > nodeLength(node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset " + String::number(offset) + " is larger than the node's length.");
    return;
  }
  BoundaryPoint oldAnchor = anchorPoint();
  BoundaryPoint newFocus = pointOf(&node, offset);
  RefPtr<Range> r = Range::create(*document_);
  bool backward = false;
  if (node.getRootNode() != range_->start().node->getRootNode()) {
    // A focus in another tree cannot form a range with the anchor: the selection collapses to the new focus.
    r->setBoth(newFocus, newFocus);
  } else if (compareBoundaryPoints(oldAnchor, newFocus) <= 0) {
    r->setBoth(oldAnchor, newFocus);
  } else {
    r->setBoth(newFocus, oldAnchor);
    backward = true;
  }
  setRange(r, backward);
}

void Selection::setBaseAndExtent(Node& anchor, unsigned anchorOffset, Node& focus, unsigned focusOffset, ExceptionState& es) {
  // setBaseAndExtent(anchorNode, anchorOffset, focusNode, focusOffset).
  if (anchor.isDocumentTypeNode() || focus.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  if (anchorOffset > nodeLength(anchor) || focusOffset > nodeLength(focus)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The offset is larger than the node's length.");
    return;
  }
  if (!isInDocument(anchor) || !isInDocument(focus)) return;
  BoundaryPoint a = pointOf(&anchor, anchorOffset), f = pointOf(&focus, focusOffset);
  RefPtr<Range> r = Range::create(*document_);
  bool backward = false;
  if (anchor.getRootNode() != focus.getRootNode()) {
    r->setBoth(f, f);  // no common tree: only the focus can be represented
  } else if (compareBoundaryPoints(a, f) <= 0) {
    r->setBoth(a, f);
  } else {
    r->setBoth(f, a);
    backward = true;
  }
  setRange(r, backward);
}

void Selection::selectAllChildren(Node& node, ExceptionState& es) {
  // selectAllChildren(node).
  if (node.isDocumentTypeNode()) {
    es.throwDOMException(DOMExceptionCode::InvalidNodeTypeError, "The node provided is of type 'DocumentType'.");
    return;
  }
  if (!isInDocument(node)) return;
  RefPtr<Range> r = Range::create(*document_);
  // "Let childCount be the number of children of node": a CharacterData node therefore selects (node, 0)-(node, 0).
  r->setBoth(pointOf(&node, 0), pointOf(&node, static_cast<unsigned>(node.childCount())));
  setRange(r, false);
}

void Selection::deleteFromDocument(ExceptionState& es) {
  // deleteFromDocument(): "If this is empty, do nothing. Otherwise invoke deleteContents() on this's range".
  RefPtr<Range> r = range_;
  if (r) r->deleteContents(es);
}

bool Selection::containsNode(const Node& node, bool allowPartialContainment) const {
  // containsNode(node, allowPartialContainment): compare (node, 0) and (node, length) with the range.
  if (!range_ || node.getRootNode() != range_->start().node->getRootNode()) return false;
  Node* n = const_cast<Node*>(&node);
  BoundaryPoint nodeStart = pointOf(n, 0), nodeEnd = pointOf(n, nodeLength(node));
  if (allowPartialContainment) return compareBoundaryPoints(nodeStart, range_->end()) <= 0 && compareBoundaryPoints(nodeEnd, range_->start()) >= 0;
  return compareBoundaryPoints(nodeStart, range_->start()) >= 0 && compareBoundaryPoints(nodeEnd, range_->end()) <= 0;
}

String Selection::toString() const { return range_ ? range_->toString() : String::emptyString(); }

void Selection::modify(const String& alter, const String& direction, const String& granularity) {
  // Non-standard (Chrome): invalid arguments are ignored; the caret movement itself is layout-based and runs in the
  // browser's editor through the hook.
  if (!range_) return;
  if (!oneOfIgnoringCase(alter, {"move", "extend"})) return;
  if (!oneOfIgnoringCase(direction, {"forward", "backward", "left", "right"})) return;
  if (!oneOfIgnoringCase(granularity, {"character", "word", "sentence", "line", "paragraph", "lineboundary", "sentenceboundary",
                                       "paragraphboundary", "documentboundary"}))
    return;
  if (modifyHook()) modifyHook()(*this, alter, direction, granularity);
}

void Selection::setModifyHook(ModifyHook hook) { modifyHook() = std::move(hook); }

std::vector<RefPtr<StaticRange>> Selection::getComposedRanges(const std::vector<ShadowRoot*>& shadowRoots) const {
  // getComposedRanges({shadowRoots}): boundary points inside shadow trees the caller cannot reach (those that are
  // not a shadow-including inclusive ancestor of one of `shadowRoots`) are retargeted to the host's position.
  std::vector<RefPtr<StaticRange>> out;
  if (!range_) return out;
  auto reachable = [&](const ShadowRoot* root) {
    for (const ShadowRoot* given : shadowRoots) {
      for (const Node* n = given; n;) {
        if (n == root) return true;
        n = n->parentNode() ? n->parentNode() : n->isShadowRoot() ? &static_cast<const ShadowRoot*>(n)->host() : nullptr;
      }
    }
    return false;
  };
  IgnoredExceptionState es;
  RefPtr<StaticRange> r = StaticRange::create(retarget(range_->start(), false, reachable), retarget(range_->end(), true, reachable), es);
  if (r) out.push_back(std::move(r));
  return out;
}

void Selection::didChange() {
  // Selection API "schedule a selectionchange event": at most one task per selection is pending; it fires a plain
  // event (no bubbles, not cancelable) at the document on the user interaction task source.
  if (changeScheduled_) return;
  changeScheduled_ = true;
  RefPtr<Selection> self(this);
  RefPtr<Document> doc(document_);
  document_->eventLoop().postTask(
      TaskSource::UserInteraction,
      [self, doc] {
        self->changeScheduled_ = false;
        doc->dispatchSimpleEvent(AtomicString("selectionchange"));
      },
      &document_->taskGroup());
}

const ScriptWrappable* Selection::wrapperOwner() const { return document_; }

}  // namespace web::dom
