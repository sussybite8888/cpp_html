// XPathResult (DOM §8.3 "Interface XPathResult", DOM Level 3 XPath).
// Owner after wave 0: dom-xpath (wave-0 stubs in xpath_stubs.cpp).
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "dom/node.h"

namespace web::dom {

class XPathResult final : public RefCounted<XPathResult>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum Type : uint16_t {
    ANY_TYPE = 0,
    NUMBER_TYPE = 1,
    STRING_TYPE = 2,
    BOOLEAN_TYPE = 3,
    UNORDERED_NODE_ITERATOR_TYPE = 4,
    ORDERED_NODE_ITERATOR_TYPE = 5,
    UNORDERED_NODE_SNAPSHOT_TYPE = 6,
    ORDERED_NODE_SNAPSHOT_TYPE = 7,
    ANY_UNORDERED_NODE_TYPE = 8,
    FIRST_ORDERED_NODE_TYPE = 9,
  };
  static RefPtr<XPathResult> create();
  static RefPtr<XPathResult> createNumber(double value);
  static RefPtr<XPathResult> createString(const String& value);
  static RefPtr<XPathResult> createBoolean(bool value);
  // A node-set result of `type` (one of the node types above); `nodes` in
  // document order for ordered types.
  static RefPtr<XPathResult> createNodeSet(uint16_t type, std::vector<RefPtr<Node>> nodes, uint64_t domTreeVersion,
                                        Document* document = nullptr);

  uint16_t resultType() const { return type_; }
  double numberValue(ExceptionState& es) const;
  String stringValue(ExceptionState& es) const;
  bool booleanValue(ExceptionState& es) const;
  Node* singleNodeValue(ExceptionState& es) const;
  // True when the document changed since an iterator result was created.
  bool invalidIteratorState() const;
  unsigned snapshotLength(ExceptionState& es) const;
  Node* iterateNext(ExceptionState& es);
  Node* snapshotItem(unsigned index, ExceptionState& es) const;
  void traceJS(JSTracer& tracer) const override;

 private:
  XPathResult() = default;
  bool isIteratorType() const { return type_ == UNORDERED_NODE_ITERATOR_TYPE || type_ == ORDERED_NODE_ITERATOR_TYPE; }
  bool isSnapshotType() const { return type_ == UNORDERED_NODE_SNAPSHOT_TYPE || type_ == ORDERED_NODE_SNAPSHOT_TYPE; }
  uint16_t type_ = ANY_TYPE;
  double number_ = 0;
  String string_ = String::emptyString();
  bool boolean_ = false;
  std::vector<WrapperRef<Node>> nodes_;
  size_t iteratorIndex_ = 0;
  uint64_t domTreeVersion_ = 0;
  Document* document_ = nullptr;
};

}  // namespace web::dom
