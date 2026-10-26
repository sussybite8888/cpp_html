// XPathExpression and XPathNSResolver (DOM §8.1-§8.2, DOM Level 3 XPath).
// Owner after wave 0: dom-xpath (wave-0 stubs in xpath_stubs.cpp).
#pragma once

#include <memory>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "dom/xpath/xpath_result.h"

namespace web::dom {

class Node;
namespace xpath {
struct Expr;
}

// IDL callback interface XPathNSResolver { DOMString? lookupNamespaceURI(DOMString? prefix); }.
// The js module implements a JS-backed subclass; a Node passed as resolver
// uses NodeXPathNSResolver (Node.lookupNamespaceURI). A throwing callback
// sets ExceptionState::Kind::JSException.
class XPathNSResolver : public RefCounted<XPathNSResolver> {
 public:
  ~XPathNSResolver() override = default;
  // Returns a null String for "no namespace".
  virtual String lookupNamespaceURI(const String& prefix, ExceptionState& es) = 0;
};

class NodeXPathNSResolver final : public XPathNSResolver {
 public:
  static RefPtr<NodeXPathNSResolver> create(Node& node) { return adoptRef(new NodeXPathNSResolver(node)); }
  String lookupNamespaceURI(const String& prefix, ExceptionState& es) override;

 private:
  explicit NodeXPathNSResolver(Node& node) : node_(&node) {}
  RefPtr<Node> node_;
};

class XPathExpression final : public RefCounted<XPathExpression>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // Compiles `expression` (XPath 1.0); throws SyntaxError (DOMException) or
  // NamespaceError for an unresolvable prefix.
  static RefPtr<XPathExpression> create(const String& expression, XPathNSResolver* resolver, ExceptionState& es);
  // `result` may be reused (the spec allows returning it).
  RefPtr<XPathResult> evaluate(Node& contextNode, uint16_t type, XPathResult* result, ExceptionState& es) const;
  const String& source() const { return source_; }

 private:
  XPathExpression(const String& source, std::shared_ptr<const xpath::Expr> program);
  String source_;
  std::shared_ptr<const xpath::Expr> program_;  // compiled once; prefixes already resolved
};

}  // namespace web::dom
