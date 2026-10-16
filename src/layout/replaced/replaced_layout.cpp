// Replaced elements (CSS 2.1 §10.3.2 / §10.6.2, CSS Images 3 §5): wave 0 sizes the box from its natural size and
// ratio (300x150 default) and lays out no children. Created by w0-layout; replaced by layout-replaced-forms.
#include "layout/fragment/box_fragment_builder.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"

namespace web::layout {

RefPtr<const LayoutResult> layoutReplaced(const BlockNode& node, const ConstraintSpace& space,
                                          const BlockBreakToken*) {
  BoxFragmentBuilder builder(node, space, space.writingDirection());
  const BoxStrut borders = computeBorders(space, node), padding = computePadding(space, node.style());
  const BoxStrut bp = borders + padding;
  builder.setBorders(borders);
  builder.setPadding(padding);
  const LayoutUnit inlineSize = computeInlineSizeForFragment(space, node, bp);
  const LayoutUnit blockSize = computeBlockSizeForFragment(space, node, bp, kIndefiniteSize, inlineSize);
  builder.setInlineSize(inlineSize);
  builder.setFragmentBlockSize(blockSize);
  builder.setIntrinsicBlockSize(blockSize);
  builder.setIsMonolithic(true);
  return builder.toBoxFragment();
}

MinMaxSizesResult computeMinMaxSizesReplaced(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType) {
  const BoxStrut bp = computeBorders(space, node) + computePadding(space, node.style());
  const LayoutUnit inlineSize = computeReplacedSize(node, space, bp).inlineSize;
  return {{inlineSize, inlineSize}, false};
}

}  // namespace web::layout
