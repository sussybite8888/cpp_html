// XPath 1.0 (DOM Level 3 XPath / DOM §8). Owner: dom-xpath.
// Wave-0 stubs by w0-existing: results of every type and their accessor
// rules (TypeError on the wrong accessor, InvalidStateError on a stale
// iterator) are real; compilation keeps the source and evaluation returns an
// empty result of the requested type until dom-xpath implements XPath 1.0.
#include "dom/document.h"
#include "dom/xpath/xpath_evaluator.h"

namespace web::dom {

// --- XPathResult ---------------------------------------------------------------------------

RefPtr<XPathResult> XPathResult::create() { return adoptRef(new XPathResult()); }
RefPtr<XPathResult> XPathResult::createNumber(double value) {
  RefPtr<XPathResult> r = create();
  r->type_ = NUMBER_TYPE;
  r->number_ = value;
  return r;
}
RefPtr<XPathResult> XPathResult::createString(const String& value) {
  RefPtr<XPathResult> r = create();
  r->type_ = STRING_TYPE;
  r->string_ = value;
  return r;
}
RefPtr<XPathResult> XPathResult::createBoolean(bool value) {
  RefPtr<XPathResult> r = create();
  r->type_ = BOOLEAN_TYPE;
  r->boolean_ = value;
  return r;
}
RefPtr<XPathResult> XPathResult::createNodeSet(uint16_t type, std::vector<RefPtr<Node>> nodes, uint64_t domTreeVersion) {
  RefPtr<XPathResult> r = create();
  r->type_ = type >= UNORDERED_NODE_ITERATOR_TYPE && type <= FIRST_ORDERED_NODE_TYPE ? type : UNORDERED_NODE_ITERATOR_TYPE;
  for (auto& n : nodes) {
    if (!r->document_) r->document_ = &n->document();
    r->nodes_.emplace_back(std::move(n));
  }
  r->domTreeVersion_ = domTreeVersion;
  return r;
}

double XPathResult::numberValue(ExceptionState& es) const {
  if (type_ != NUMBER_TYPE) es.throwTypeError("The result type is not a number.");
  return number_;
}
String XPathResult::stringValue(ExceptionState& es) const {
  if (type_ != STRING_TYPE) es.throwTypeError("The result type is not a string.");
  return string_;
}
bool XPathResult::booleanValue(ExceptionState& es) const {
  if (type_ != BOOLEAN_TYPE) es.throwTypeError("The result type is not a boolean.");
  return boolean_;
}
Node* XPathResult::singleNodeValue(ExceptionState& es) const {
  if (type_ != ANY_UNORDERED_NODE_TYPE && type_ != FIRST_ORDERED_NODE_TYPE) {
    es.throwTypeError("The result type is not a single node.");
    return nullptr;
  }
  return nodes_.empty() ? nullptr : nodes_.front().get();
}
bool XPathResult::invalidIteratorState() const {
  return isIteratorType() && document_ && document_->domTreeVersion() != domTreeVersion_;
}
unsigned XPathResult::snapshotLength(ExceptionState& es) const {
  if (!isSnapshotType()) {
    es.throwTypeError("The result type is not a snapshot.");
    return 0;
  }
  return static_cast<unsigned>(nodes_.size());
}
Node* XPathResult::iterateNext(ExceptionState& es) {
  if (!isIteratorType()) {
    es.throwTypeError("The result type is not an iterator.");
    return nullptr;
  }
  if (invalidIteratorState()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The document has mutated since the result was returned.");
    return nullptr;
  }
  return iteratorIndex_ < nodes_.size() ? nodes_[iteratorIndex_++].get() : nullptr;
}
Node* XPathResult::snapshotItem(unsigned index, ExceptionState& es) const {
  if (!isSnapshotType()) {
    es.throwTypeError("The result type is not a snapshot.");
    return nullptr;
  }
  return index < nodes_.size() ? nodes_[index].get() : nullptr;
}
void XPathResult::traceJS(JSTracer& tracer) const {
  for (const auto& n : nodes_) tracer.trace(n);
}

// --- XPathExpression / resolver ----------------------------------------------------------

String NodeXPathNSResolver::lookupNamespaceURI(const String& prefix, ExceptionState&) {
  AtomicString ns = node_->lookupNamespaceURI(prefix.isEmpty() ? AtomicString::null() : AtomicString(prefix));
  return ns.isNull() ? String() : ns.string();
}

RefPtr<XPathExpression> XPathExpression::create(const String& expression, XPathNSResolver*, ExceptionState&) {
  return adoptRef(new XPathExpression(expression));
}

RefPtr<XPathResult> XPathExpression::evaluate(Node& contextNode, uint16_t type, XPathResult*, ExceptionState& es) const {
  if (type > XPathResult::FIRST_ORDERED_NODE_TYPE) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The requested result type is not supported.");
    return nullptr;
  }
  switch (type) {
    case XPathResult::NUMBER_TYPE: return XPathResult::createNumber(0);
    case XPathResult::STRING_TYPE: return XPathResult::createString(String::emptyString());
    case XPathResult::BOOLEAN_TYPE: return XPathResult::createBoolean(false);
    case XPathResult::ANY_TYPE: type = XPathResult::UNORDERED_NODE_ITERATOR_TYPE; break;
    default: break;
  }
  return XPathResult::createNodeSet(type, {}, contextNode.document().domTreeVersion());
}

// --- XPathEvaluator -----------------------------------------------------------------------

RefPtr<XPathExpression> XPathEvaluator::createExpression(const String& expression, XPathNSResolver* resolver, ExceptionState& es) {
  return XPathExpression::create(expression, resolver, es);
}

RefPtr<XPathResult> XPathEvaluator::evaluate(const String& expression, Node& contextNode, XPathNSResolver* resolver, uint16_t type,
                                             XPathResult* result, ExceptionState& es) {
  RefPtr<XPathExpression> compiled = XPathExpression::create(expression, resolver, es);
  if (!compiled) return nullptr;
  return compiled->evaluate(contextNode, type, result, es);
}

}  // namespace web::dom
