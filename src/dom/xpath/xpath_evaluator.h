// XPathEvaluator (DOM §8.4 mixin XPathEvaluatorBase, implemented by Document
// and the XPathEvaluator interface). Owner after wave 0: dom-xpath.
#pragma once

#include "dom/xpath/xpath_expression.h"

namespace web::dom {

class XPathEvaluator final : public RefCounted<XPathEvaluator>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<XPathEvaluator> create() { return adoptRef(new XPathEvaluator()); }
  // XPathEvaluatorBase; Document's members map to these static forms.
  static RefPtr<XPathExpression> createExpression(const String& expression, XPathNSResolver* resolver, ExceptionState& es);
  // createNSResolver(nodeResolver) returns its argument (DOM §8.4).
  static Node* createNSResolver(Node& nodeResolver) { return &nodeResolver; }
  static RefPtr<XPathResult> evaluate(const String& expression, Node& contextNode, XPathNSResolver* resolver, uint16_t type,
                                      XPathResult* result, ExceptionState& es);

 private:
  XPathEvaluator() = default;
};

}  // namespace web::dom
