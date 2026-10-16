// CaretPosition (CSSOM View §7, document.caretPositionFromPoint).
// Owner after wave 0: dom-geometry. getClientRect() is computed by layout
// through the bindings manifest (layout/cssom_view.h), not declared here.
#pragma once

#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "dom/node.h"

namespace web::dom {

class CaretPosition final : public RefCounted<CaretPosition>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<CaretPosition> create(Node& offsetNode, unsigned offset) { return adoptRef(new CaretPosition(offsetNode, offset)); }
  Node& offsetNode() const { return *offsetNode_; }
  unsigned offset() const { return offset_; }
  void traceJS(JSTracer& tracer) const override { tracer.trace(offsetNode_); }

 private:
  CaretPosition(Node& node, unsigned offset) : offsetNode_(&node), offset_(offset) {}
  WrapperRef<Node> offsetNode_;
  unsigned offset_;
};

}  // namespace web::dom
