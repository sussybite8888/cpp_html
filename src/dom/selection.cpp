// Selection (Selection API).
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

// --- Selection (skeleton) -------------------------------------------------------------------------

Selection::Selection(Document& document) : document_(&document) {}
Node* Selection::anchorNode() const { return range_ ? (backward_ ? range_->endContainer() : range_->startContainer()) : nullptr; }
unsigned Selection::anchorOffset() const { return range_ ? (backward_ ? range_->endOffset() : range_->startOffset()) : 0; }
Node* Selection::focusNode() const { return range_ ? (backward_ ? range_->startContainer() : range_->endContainer()) : nullptr; }
unsigned Selection::focusOffset() const { return range_ ? (backward_ ? range_->startOffset() : range_->endOffset()) : 0; }
bool Selection::isCollapsed() const { return !range_ || range_->collapsed(); }
String Selection::type() const { return !range_ ? "None" : range_->collapsed() ? "Caret" : "Range"; }
String Selection::direction() const { return !range_ ? "none" : backward_ ? "backward" : "forward"; }
Range* Selection::getRangeAt(unsigned index, ExceptionState& es) const {
  if (index != 0 || !range_) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, String::number(index) + " is not a valid index.");
    return nullptr;
  }
  return range_.get();
}
void Selection::addRange(Range& range) {
  if (range_) return;
  range_ = &range;
  backward_ = false;
  didChange();
}
void Selection::removeRange(Range& range, ExceptionState& es) {
  if (range_.get() != &range) {
    es.throwDOMException(DOMExceptionCode::NotFoundError, "The given range isn't in the selection.");
    return;
  }
  range_ = nullptr;
  didChange();
}
void Selection::removeAllRanges() {
  range_ = nullptr;
  didChange();
}
void Selection::collapse(Node* node, unsigned offset, ExceptionState& es) {
  if (!node) {
    removeAllRanges();
    return;
  }
  if (offset > nodeLength(*node)) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "Offset out of range.");
    return;
  }
  if (node->getRootNode() != document_) return;
  RefPtr<Range> r = Range::create(*document_);
  r->setStart(*node, offset, es);
  r->setEnd(*node, offset, es);
  range_ = r;
  backward_ = false;
  didChange();
}
void Selection::collapseToStart(ExceptionState& es) {
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "There is no selection.");
    return;
  }
  collapse(range_->startContainer(), range_->startOffset(), es);
}
void Selection::collapseToEnd(ExceptionState& es) {
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "There is no selection.");
    return;
  }
  collapse(range_->endContainer(), range_->endOffset(), es);
}
void Selection::extend(Node& node, unsigned offset, ExceptionState& es) {
  if (!range_) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "There is no selection.");
    return;
  }
  BoundaryPoint anchor{anchorNode(), anchorOffset()}, focus{&node, offset};
  RefPtr<Range> r = Range::create(*document_);
  if (compareBoundaryPoints(anchor, focus) <= 0) {
    r->setStart(*anchor.node, anchor.offset, es);
    r->setEnd(node, offset, es);
    backward_ = false;
  } else {
    r->setStart(node, offset, es);
    r->setEnd(*anchor.node, anchor.offset, es);
    backward_ = true;
  }
  range_ = r;
  didChange();
}
void Selection::setBaseAndExtent(Node& anchor, unsigned anchorOffset, Node& focus, unsigned focusOffset, ExceptionState& es) {
  collapse(&anchor, anchorOffset, es);
  if (!es.hadException()) extend(focus, focusOffset, es);
}
void Selection::selectAllChildren(Node& node, ExceptionState& es) {
  RefPtr<Range> r = Range::create(*document_);
  r->selectNodeContents(node, es);
  range_ = r;
  backward_ = false;
  didChange();
}
void Selection::modify(const String&, const String&, const String&) {}
void Selection::deleteFromDocument(ExceptionState& es) {
  if (range_) range_->deleteContents(es);
}
bool Selection::containsNode(const Node& node, bool allowPartial) const {
  if (!range_) return false;
  if (allowPartial) return range_->intersectsNode(node);
  if (!node.parentNode()) return false;
  BoundaryPoint before{node.parentNode(), nodeIndex(node)}, after{node.parentNode(), nodeIndex(node) + 1};
  return compareBoundaryPoints(range_->start(), before) <= 0 && compareBoundaryPoints(range_->end(), after) >= 0;
}
String Selection::toString() const { return range_ ? range_->toString() : String::emptyString(); }
void Selection::didChange() {
  RefPtr<Document> doc(document_);
  document_->eventLoop().postTask(TaskSource::UserInteraction, [doc] { doc->dispatchSimpleEvent(AtomicString("selectionchange")); },
                                  &document_->taskGroup());
}
const ScriptWrappable* Selection::wrapperOwner() const { return document_; }

}  // namespace web::dom
