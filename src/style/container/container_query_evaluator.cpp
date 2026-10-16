// ContainerQueryEvaluator (CSS Conditional 5 §2.3). Wave-0 stub by w0-style; owned by
// style-layout-container-queries.
#include "style/container/container_query_evaluator.h"

namespace web::style {

// CSS Conditional 5 §2.3 "evaluate a container query": the query's size features are compared against the
// container's content box; the evaluation itself is css::ContainerQuery::evaluate over a filled ContainerInfo.
bool ContainerQueryEvaluator::evaluate(const css::ContainerQuery& query, const ContainerSize& size,
                                       const css::ContainerInfo::ScrollState& scroll) const {
  css::ContainerInfo info;
  info.width = size.width;
  info.height = size.height;
  info.inlineSize = size.inlineSize;
  info.blockSize = size.blockSize;
  info.writingMode = size.writingMode;
  info.horizontalWritingMode = gfx::isHorizontal(size.writingMode);
  info.scrollState = scroll;
  dependsOnSize_ = dependsOnSize_ || query.requiredAxes() != 0;
  dependsOnStyle_ = dependsOnStyle_ || query.needsStyle();
  dependsOnScrollState_ = dependsOnScrollState_ || query.needsScrollState();
  lastSize_ = size;
  return query.evaluate(info);
}

}  // namespace web::style
