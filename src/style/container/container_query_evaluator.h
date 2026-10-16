// Container query evaluation glue (CSS Conditional 5 §2, docs/design/style.md §9). Declared by w0-style; body by
// style-layout-container-queries. Style never calls layout: layout's ContainerLayoutHook calls
// StyleEngine::recalcStyleForContainer with the laid-out size.
#pragma once

#include <optional>

#include "css/conditional/container_query.h"
#include "gfx/writing_mode.h"

namespace web::style {

struct ContainerSize {
  std::optional<double> width, height, inlineSize, blockSize;
  gfx::WritingMode writingMode = gfx::WritingMode::HorizontalTb;
  bool operator==(const ContainerSize&) const = default;
};

// One per container element, kept in ElementRareData through style's opaque slot.
class ContainerQueryEvaluator {
 public:
  bool evaluate(const css::ContainerQuery&, const ContainerSize&, const css::ContainerInfo::ScrollState&) const;
  bool dependsOnSize() const { return dependsOnSize_; }
  bool dependsOnStyle() const { return dependsOnStyle_; }
  bool dependsOnScrollState() const { return dependsOnScrollState_; }
  ContainerSize lastSize() const { return lastSize_; }  // skip the re-cascade when the size did not change

 private:
  mutable bool dependsOnSize_ = false, dependsOnStyle_ = false, dependsOnScrollState_ = false;
  mutable ContainerSize lastSize_;
};

}  // namespace web::style
