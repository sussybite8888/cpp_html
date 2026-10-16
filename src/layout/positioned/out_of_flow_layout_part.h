// Out-of-flow layout (CSS Position 3 §4, docs/design/layout.md §11): candidates propagate up the builder chain to
// their containing block, where OutOfFlowLayoutPart lays them out. Declared in wave 0 so layout-block-sizing (caller)
// and layout-positioned (implementer) agree. Created by w0-layout; owned afterwards by layout-positioned.
#pragma once

#include <optional>

#include "css/values/calc.h"
#include "layout/geometry/logical.h"
#include "layout/layout_input_node.h"
#include "layout/layout_types.h"

namespace web::layout {

class AnchorQuery;
class BoxFragmentBuilder;
class LayoutInline;

struct OutOfFlowCandidate {
  BlockNode node;
  StaticPosition staticPosition;                 // physicalOffset: relative to the builder holding the candidate
  const LayoutInline* inlineContainer = nullptr;  // containing block is an inline (split-inline rect)
  const LayoutBox* fixedContainer = nullptr;      // for position: fixed when not the viewport
  PhysicalOffset containingBlockOffset;
};

class OutOfFlowLayoutPart {
 public:
  OutOfFlowLayoutPart(BoxFragmentBuilder& containerBuilder, const ConstraintSpace& containerSpace);
  // Lays out every candidate whose containing block is this box, adds their fragments, propagates the rest.
  void run();

 private:
  BoxFragmentBuilder& builder_;
  const ConstraintSpace& space_;
};

// anchor() / anchor-size() for one out-of-flow box (CSS Anchor Positioning 1 §3-§4).
class AnchorEvaluator final : public css::CalcResolver {
 public:
  AnchorEvaluator(const AnchorQuery&, const LayoutBox& outOfFlowBox, const LayoutBox& containingBlock,
                  PhysicalRect containingBlockRect, WritingDirectionMode);
  std::optional<double> anchor(const css::CalcNode&) const override;
  double lengthToPx(double, css::Unit) const override;
  std::optional<double> percentageBase() const override;

 private:
  [[maybe_unused]] const AnchorQuery& query_;  // read by layout-positioned's anchor() resolution
  const LayoutBox& box_;
  [[maybe_unused]] const LayoutBox& containingBlock_;
  PhysicalRect containingBlockRect_;
  WritingDirectionMode writingDirection_;
};

// An anchored box whose default anchor is inside scrollers: the snapshotted scroll adjustment.
struct AnchorScrollData {
  const LayoutBox* anchor = nullptr;
  PhysicalOffset accumulatedScrollOffset;
  bool needsScrollAdjustmentX = false, needsScrollAdjustmentY = false;
};

}  // namespace web::layout
