// Wave-0 OutOfFlowLayoutPart (docs/design/layout.md §11): CSS 2.1 §10.3.7 / §10.6.4 for horizontal-tb containing
// blocks: insets against the containing block's padding box, the static position when both insets of an axis are
// auto, shrink-to-fit widths, stretching between two non-auto insets. No anchor positioning or alignment yet.
// Created by w0-layout; replaced by layout-positioned.
#include "layout/positioned/out_of_flow_layout_part.h"

#include "layout/fragment/box_fragment_builder.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"

namespace web::layout {

OutOfFlowLayoutPart::OutOfFlowLayoutPart(BoxFragmentBuilder& builder, const ConstraintSpace& space)
    : builder_(builder), space_(space) {}

namespace {

std::optional<LayoutUnit> inset(const style::Length& l, LayoutUnit base) {
  if (!l.isSpecified() || (l.hasPercent() && base < LayoutUnit())) return std::nullopt;
  return resolveLengthOrZero(l, base);
}

void layoutCandidate(BoxFragmentBuilder& builder, const ConstraintSpace& containerSpace, const OutOfFlowCandidate& c) {
  LayoutBox* box = c.node.box();
  const style::ComputedStyle& s = box->style();
  // The containing block is the padding box of the container (CSS 2.1 §10.1 item 4).
  const BoxStrut& b = builder.borders();
  const LayoutUnit cbInline = (builder.inlineSize() - b.inlineSum()).clampNegativeToZero();
  const LayoutUnit cbBlock = (builder.fragmentBlockSize() - b.blockSum()).clampNegativeToZero();
  std::optional<LayoutUnit> left = inset(s.left(), cbInline), right = inset(s.right(), cbInline);
  std::optional<LayoutUnit> top = inset(s.top(), cbBlock), bottom = inset(s.bottom(), cbBlock);
  const PhysicalBoxStrut margins = computePhysicalMargins(s, cbInline);

  ConstraintSpaceBuilder sb(containerSpace, WritingDirectionMode(s.writingDirection()), true);
  LogicalSize available{cbInline, cbBlock};
  if (left && right && s.width().isAuto()) {
    available.inlineSize = (cbInline - *left - *right - margins.horizontalSum()).clampNegativeToZero();
    sb.setIsFixedInlineSize(true);
  }
  if (top && bottom && s.height().isAuto() && !box->isReplaced()) {
    available.blockSize = (cbBlock - *top - *bottom - margins.verticalSum()).clampNegativeToZero();
    sb.setIsFixedBlockSize(true);
  }
  sb.setAvailableSize(available);
  sb.setPercentageResolutionSize({cbInline, cbBlock});
  sb.setInlineAutoBehavior(AutoSizeBehavior::FitContent);
  ConstraintSpace space = sb.toConstraintSpace();
  RefPtr<const LayoutResult> result = c.node.layout(space);
  const PhysicalSize size = result->fragment().size();

  LogicalOffset offset;
  if (left) offset.inlineOffset = b.inlineStart + *left + margins.left;
  else if (right) offset.inlineOffset = b.inlineStart + cbInline - *right - margins.right - size.width;
  else offset.inlineOffset = c.staticPosition.offset.inlineOffset + margins.left;
  if (top) offset.blockOffset = b.blockStart + *top + margins.top;
  else if (bottom) offset.blockOffset = b.blockStart + cbBlock - *bottom - margins.bottom - size.height;
  else offset.blockOffset = c.staticPosition.offset.blockOffset + margins.top;
  box->setStaticPosition(c.staticPosition);
  builder.addResult(*result, offset);
}

}  // namespace

void OutOfFlowLayoutPart::run() {
  const LayoutBox* container = builder_.node().box();
  std::vector<OutOfFlowCandidate> remaining;
  // Laying a candidate out may adopt its own out-of-flow descendants into the builder, so loop until drained.
  while (!builder_.outOfFlowCandidates().empty()) {
    std::vector<OutOfFlowCandidate> batch = std::move(builder_.outOfFlowCandidates());
    builder_.outOfFlowCandidates().clear();
    for (const OutOfFlowCandidate& c : batch) {
      // The view takes every candidate that reached it (its containing block may have been skipped).
      if (container && (container->isView() || c.node.box()->containingBlock() == container))
        layoutCandidate(builder_, space_, c);
      else
        remaining.push_back(c);
    }
  }
  builder_.outOfFlowCandidates() = std::move(remaining);
}

// --- AnchorEvaluator (wave 0: no anchors resolve; anchor() falls back) -------------------------------------------

AnchorEvaluator::AnchorEvaluator(const AnchorQuery& query, const LayoutBox& box, const LayoutBox& cb,
                                 PhysicalRect cbRect, WritingDirectionMode wd)
    : query_(query), box_(box), containingBlock_(cb), containingBlockRect_(cbRect), writingDirection_(wd) {}

std::optional<double> AnchorEvaluator::anchor(const css::CalcNode&) const { return std::nullopt; }

double AnchorEvaluator::lengthToPx(double value, css::Unit unit) const {
  if (unit == css::Unit::Em) return value * box_.style().computedFontSize();
  return css::isAbsolute(unit) ? css::toCanonical(value, unit) : value;
}

std::optional<double> AnchorEvaluator::percentageBase() const {
  return (writingDirection_.isHorizontal() ? containingBlockRect_.width() : containingBlockRect_.height()).toDouble();
}

}  // namespace web::layout
