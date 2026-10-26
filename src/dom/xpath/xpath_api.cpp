// DOM §8 XPath interfaces: XPathResult, XPathNSResolver (node form),
// XPathExpression and XPathEvaluator over the XPath 1.0 engine in
// xpath_parser.cpp / xpath_eval.cpp. Owner: dom-xpath.
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/xpath/xpath_ast.h"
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
RefPtr<XPathResult> XPathResult::createNodeSet(uint16_t type, std::vector<RefPtr<Node>> nodes, uint64_t domTreeVersion,
                                               Document* document) {
  RefPtr<XPathResult> r = create();
  r->type_ = type >= UNORDERED_NODE_ITERATOR_TYPE && type <= FIRST_ORDERED_NODE_TYPE ? type : UNORDERED_NODE_ITERATOR_TYPE;
  r->document_ = document;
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

// --- XPathNSResolver ----------------------------------------------------------------------

String NodeXPathNSResolver::lookupNamespaceURI(const String& prefix, ExceptionState&) {
  AtomicString ns = node_->lookupNamespaceURI(prefix.isEmpty() ? AtomicString::null() : AtomicString(prefix));
  return ns.isNull() ? String() : ns.string();
}

// --- XPathExpression -----------------------------------------------------------------------

namespace {

void raise(const xpath::Error& e, ExceptionState& es) {
  switch (e.kind) {
    case xpath::Error::Kind::Syntax: es.throwDOMException(DOMExceptionCode::SyntaxError, e.message); break;
    case xpath::Error::Kind::Namespace: es.throwDOMException(DOMExceptionCode::NamespaceError, e.message); break;
    case xpath::Error::Kind::Type: es.throwTypeError(e.message); break;
    case xpath::Error::Kind::Resource: es.throwDOMException(DOMExceptionCode::QuotaExceededError, e.message); break;
    case xpath::Error::Kind::Propagated: break;  // the resolver already set es
  }
}

}  // namespace

XPathExpression::XPathExpression(const String& source, std::shared_ptr<const xpath::Expr> program)
    : source_(source), program_(std::move(program)) {}

RefPtr<XPathExpression> XPathExpression::create(const String& expression, XPathNSResolver* resolver, ExceptionState& es) {
  try {
    xpath::PrefixResolver lookup = [&](const String& prefix) -> String {
      if (!resolver) return String();
      String uri = resolver->lookupNamespaceURI(prefix, es);
      if (es.hadException()) throw xpath::Error{xpath::Error::Kind::Propagated, String()};
      return uri;
    };
    std::shared_ptr<const xpath::Expr> program(xpath::parse(expression.view(), lookup).release());
    return adoptRef(new XPathExpression(expression, std::move(program)));
  } catch (const xpath::Error& e) {
    raise(e, es);
    return nullptr;
  }
}

RefPtr<XPathResult> XPathExpression::evaluate(Node& contextNode, uint16_t type, XPathResult*, ExceptionState& es) const {
  if (type > XPathResult::FIRST_ORDERED_NODE_TYPE) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The requested result type is not supported.");
    return nullptr;
  }
  if (contextNode.isDocumentTypeNode() || contextNode.isDocumentFragment()) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError, "The node provided is not a valid XPath context node type.");
    return nullptr;
  }
  Document& doc = contextNode.document();
  try {
    xpath::Value v = xpath::evaluate(*program_, contextNode);
    if (type == XPathResult::ANY_TYPE) {
      switch (v.type) {
        case xpath::Value::Type::NodeSet: type = XPathResult::UNORDERED_NODE_ITERATOR_TYPE; break;
        case xpath::Value::Type::Number: type = XPathResult::NUMBER_TYPE; break;
        case xpath::Value::Type::String: type = XPathResult::STRING_TYPE; break;
        case xpath::Value::Type::Boolean: type = XPathResult::BOOLEAN_TYPE; break;
      }
    }
    switch (type) {
      case XPathResult::NUMBER_TYPE: return XPathResult::createNumber(xpath::valueToNumber(v));
      case XPathResult::STRING_TYPE: return XPathResult::createString(xpath::valueToString(v));
      case XPathResult::BOOLEAN_TYPE: return XPathResult::createBoolean(xpath::valueToBoolean(v));
      default: break;
    }
    if (v.type != xpath::Value::Type::NodeSet) {
      es.throwTypeError("The expression cannot be converted to return the specified type.");
      return nullptr;
    }
    std::vector<RefPtr<Node>> nodes;
    const bool single = type == XPathResult::ANY_UNORDERED_NODE_TYPE || type == XPathResult::FIRST_ORDERED_NODE_TYPE;
    nodes.reserve(single ? 1 : v.nodes.size());
    for (Node* n : v.nodes) {
      nodes.emplace_back(n);
      if (single) break;
    }
    return XPathResult::createNodeSet(type, std::move(nodes), doc.domTreeVersion(), &doc);
  } catch (const xpath::Error& e) {
    raise(e, es);
    return nullptr;
  }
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
