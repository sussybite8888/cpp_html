// <fieldset>, <legend> and the form controls that share the Fieldset formatting context kind (docs/design/layout.md
// §11 Forms; HTML §15.5.14; Blink's FieldsetLayoutAlgorithm). Owned by layout-replaced-forms.
//
// The fieldset algorithm: the rendered legend sits on the block-start border, centered on it when it is thinner than the
// border and pushing the content down when it is taller (the padding then starts below the legend's margin box); the
// anonymous content box fills the rest, inside the padding. The legend shrink-wraps and is aligned by auto margins or
// `justify-self` (the `align` attribute of <legend> maps to it in html.css).
#include <algorithm>

#include "dom/element.h"
#include "layout/fragment/box_fragment_builder.h"
#include "layout/forms/fieldset_layout.h"
#include "layout/forms/form_control_layout.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"

namespace web::layout {

namespace {

bool isControl(const BlockNode& node) {
  const dom::Node* n = node.box()->node();
  return n && n->isElementNode() && !node.box()->isPseudoElement() && formControlHasOwnLayout(static_cast<const dom::Element&>(*n));
}

struct Parts {
  LayoutBox* legend = nullptr;
  LayoutBox* content = nullptr;
  bool wellFormed = true;  // only the legend and the content box: the shape arrangeFieldsetChildren makes
};

Parts partsOf(const LayoutBox& fieldset) {
  Parts parts;
  for (LayoutObject* c = fieldset.firstChild(); c; c = c->nextSibling()) {
    if (!c->isBox()) {
      parts.wellFormed = false;
    } else if (c->isAnonymousBox() && !parts.content && c->style().display() == style::EDisplay::FlowRoot) {
      parts.content = static_cast<LayoutBox*>(c);
    } else if (!parts.legend && renderedLegendOf(fieldset) == c) {
      parts.legend = static_cast<LayoutBox*>(c);
    } else {
      parts.wellFormed = false;
    }
  }
  return parts;
}

// CSS Align 3 §6.2 `justify-self` of the legend along the inline axis of the fieldset: 0 start, 1 center, 2 end.
int legendAlignment(const style::ComputedStyle& legend, WritingDirectionMode wd) {
  using P = style::ItemPosition;
  switch (legend.justifySelf().position) {
    case P::Center: case P::AnchorCenter: return 1;
    case P::End: case P::SelfEnd: case P::FlexEnd: return 2;
    case P::Right: return wd.isLtr() ? 2 : 0;
    case P::Left: return wd.isLtr() ? 0 : 2;
    default: return 0;
  }
}

ConstraintSpace legendSpaceFor(const BlockNode& fieldset, const ConstraintSpace& space, const LayoutBox& legend, LayoutUnit contentInline) {
  const WritingDirectionMode own(legend.style().writingDirection());
  ConstraintSpaceBuilder b(space, own, true);
  if (own.isHorizontal() != space.writingDirection().isHorizontal())
    b.setOrthogonalFallbackInlineSize(orthogonalFallbackInlineSize(fieldset.style(), legend));
  b.setAvailableSize({contentInline, kIndefiniteSize});
  b.setPercentageResolutionSize({contentInline, kIndefiniteSize});
  b.setInlineAutoBehavior(AutoSizeBehavior::FitContent);  // the rendered legend shrink-wraps
  return b.toConstraintSpace();
}

}  // namespace

RefPtr<const LayoutResult> layoutFieldset(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  if (isControl(node)) return layoutFormControl(node, space, token);
  const Parts parts = partsOf(*node.box());
  if (!parts.wellFormed) return layoutBlockFlow(node, space, token);
  const WritingDirectionMode wd = space.writingDirection();
  const style::ComputedStyle& style = node.style();
  const BoxStrut borders = computeBorders(space, node), padding = computePadding(space, style);
  const BoxStrut bp = borders + padding;
  const LayoutUnit inlineSize = computeInlineSizeForFragment(space, node, bp);
  const LayoutUnit contentInline = (inlineSize - bp.inlineSum()).clampNegativeToZero();
  BoxFragmentBuilder builder(node, space, wd);
  builder.setBorders(borders);
  builder.setPadding(padding);
  builder.setInlineSize(inlineSize);

  // The rendered legend (HTML §15.5.14: "the element's first child that is a legend element").
  RefPtr<const LayoutResult> legendResult;
  BoxStrut legendMargins;
  LayoutUnit legendInlineOffset, legendBlockOffset, contentStartEdge = borders.blockStart;
  LayoutUnit borderOffset;
  if (parts.legend) {
    const ConstraintSpace legendSpace = legendSpaceFor(node, space, *parts.legend, contentInline);
    legendResult = BlockNode(parts.legend).layout(legendSpace);
    const LogicalSize legendSize = toLogicalSize(legendResult->fragment().size(), wd.mode);
    legendMargins = computeMarginsInContainer(parts.legend->style(), contentInline, wd);
    // Auto inline margins center or end-align the legend; otherwise `justify-self` does.
    const LayoutUnit autoStart = legendMargins.inlineStart;
    const LayoutUnit free = (contentInline - legendSize.inlineSize - legendMargins.inlineSum()).clampNegativeToZero();
    resolveInlineAutoMargins(parts.legend->style(), style, wd, contentInline, legendSize.inlineSize, legendMargins);
    LayoutUnit offset = legendMargins.inlineStart;
    if (legendMargins.inlineStart == autoStart) {
      const int alignment = legendAlignment(parts.legend->style(), wd);
      offset += alignment == 1 ? free / 2 : alignment == 2 ? free : LayoutUnit();
    }
    legendInlineOffset = borders.inlineStart + padding.inlineStart + offset;
    // Measured in Chrome 156: the legend's block-start margin is not applied, and its block-end margin only pushes the
    // content when the legend is taller than the border.
    const LayoutUnit extent = legendSize.blockSize + legendMargins.blockEnd;
    if (extent > borders.blockStart) {
      // Taller than the border: the legend starts at the top and the padding starts below its margin box.
      contentStartEdge = extent;
      legendBlockOffset = LayoutUnit();
      borderOffset = (legendSize.blockSize - borders.blockStart) / 2;
    } else {
      legendBlockOffset = (borders.blockStart - legendSize.blockSize) / 2;
    }
  }

  // The content box, inside the padding. A definite block size (a specified height, which counts the legend's overhang
  // as part of the border box) is the content box's fixed size.
  BoxStrut effective = bp;
  effective.blockStart = contentStartEdge + padding.blockStart;
  const LayoutUnit definiteBlock = computeBlockSizeForFragment(space, node, bp, kIndefiniteSize, inlineSize);
  RefPtr<const LayoutResult> contentResult;
  LayoutUnit contentBlock;
  if (parts.content) {
    ConstraintSpaceBuilder b(space, WritingDirectionMode(parts.content->style().writingDirection()), true);
    const LayoutUnit fillBlock =
        definiteBlock == kIndefiniteSize ? kIndefiniteSize : (definiteBlock - effective.blockSum()).clampNegativeToZero();
    b.setAvailableSize({contentInline, fillBlock});
    b.setPercentageResolutionSize({contentInline, fillBlock});
    b.setInlineAutoBehavior(AutoSizeBehavior::StretchImplicit);
    if (fillBlock != kIndefiniteSize) b.setIsFixedBlockSize(true);
    b.setIsFixedInlineSize(true);
    contentResult = BlockNode(parts.content).layout(b.toConstraintSpace());
    contentBlock = toLogicalSize(contentResult->fragment().size(), wd.mode).blockSize;
  }
  const LayoutUnit intrinsicBlock = effective.blockSum() + contentBlock;
  // The sizes of CSS (height, min-height, ...) are those of the real border box; the legend only grows an auto height.
  const LayoutUnit specified = computeBlockSizeForFragment(space, node, bp, intrinsicBlock - bp.blockSum() + bp.blockSum(), inlineSize);
  LayoutUnit blockSize = specified == kIndefiniteSize ? intrinsicBlock : specified;
  if (definiteBlock == kIndefiniteSize) blockSize = gfx::layoutMax(blockSize, intrinsicBlock);
  builder.setFragmentBlockSize(blockSize);
  builder.setIntrinsicBlockSize(intrinsicBlock);

  // Fragment children: the legend, then the content box.
  auto data = std::make_unique<FieldsetFragmentData>();
  if (legendResult) {
    builder.addResult(*legendResult, {legendInlineOffset, legendBlockOffset});
    const LogicalSize legendSize = toLogicalSize(legendResult->fragment().size(), wd.mode);
    data->hasLegend = true;
    data->legendBorderBox = PhysicalRect{{legendInlineOffset, legendBlockOffset}, {legendSize.inlineSize, legendSize.blockSize}};
    if (!wd.isHorizontal()) data->legendBorderBox = PhysicalRect{{legendBlockOffset, legendInlineOffset}, {legendSize.blockSize, legendSize.inlineSize}};
  }
  if (contentResult) {
    builder.addResult(*contentResult, {borders.inlineStart + padding.inlineStart, contentStartEdge + padding.blockStart});
    std::optional<LayoutUnit> first, last;
    const LayoutUnit base = contentStartEdge + padding.blockStart;
    if (contentResult->fragment().firstBaseline()) first = base + *contentResult->fragment().firstBaseline();
    if (contentResult->fragment().lastBaseline()) last = base + *contentResult->fragment().lastBaseline();
    builder.setBaselines(first, last);
  }
  data->borderBlockStartOffset = borderOffset;
  data->borderBlockStartExtent = borders.blockStart;
  builder.setExtensionData(std::move(data));
  return builder.toBoxFragment();
}

MinMaxSizesResult computeMinMaxSizesFieldset(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  if (isControl(node)) return computeMinMaxSizesFormControl(node, space, type);
  const Parts parts = partsOf(*node.box());
  if (!parts.wellFormed) return computeMinMaxSizesBlockFlow(node, space, type);
  const WritingMode mode = space.writingDirection().mode;
  const BoxStrut bp = computeBorders(space, node) + computePadding(space, node.style());
  MinMaxSizesResult result;
  bool dependsOnBlock = false;
  if (parts.legend) {
    const MinMaxSizesResult legend = BlockNode(parts.legend).computeMinMaxSizes(mode, type, space);
    const BoxStrut margins = computeMarginsInContainer(parts.legend->style(), LayoutUnit(), space.writingDirection());
    MinMaxSizes sizes = legend.sizes;
    sizes += margins.inlineSum();
    result.sizes.encompass(sizes);
    dependsOnBlock |= legend.dependsOnBlockConstraints;
  }
  if (parts.content) {
    const MinMaxSizesResult content = BlockNode(parts.content).computeMinMaxSizes(mode, type, space);
    result.sizes.encompass(content.sizes);
    dependsOnBlock |= content.dependsOnBlockConstraints;
  }
  result.sizes += bp.inlineSum();
  result.dependsOnBlockConstraints = dependsOnBlock;
  return result;
}

// HTML §15.6 frameset: the child frames tile the viewport by `rows` and `cols`; a frameset page has no box tree beyond
// them, so it lays out as a block until a browser-level frame tiling exists.
WEB_LAYOUT_BLOCK_FLOW_FALLBACK(Frameset)

}  // namespace web::layout
