// <fieldset> layout (HTML §15.5.14 "The fieldset and legend elements"; Blink's LayoutFieldset / FieldsetLayoutAlgorithm).
// Owned by layout-replaced-forms.
//
// Box tree shape: the rendered legend (the first in-flow <legend> child) is a direct child of the fieldset box; all
// other children live in one anonymous flow-root box, the fieldset's content box. LayoutTreeBuilder::normalizeChildList
// calls arrangeFieldsetChildren to establish it.
#pragma once

#include "layout/fragment/fragment_data.h"
#include "layout/layout_object.h"

namespace web::layout {

class LayoutTreeBuilder;

// Extension data of a fieldset's fragment: where paint draws the legend gap in the block-start border (Blink's
// FieldsetPaintInfo). Offsets are in the fieldset fragment's physical coordinates.
struct FieldsetFragmentData final : FragmentExtensionData {
  bool hasLegend = false;
  PhysicalRect legendBorderBox;      // the rendered legend's border box
  LayoutUnit borderBlockStartOffset;  // how far the block-start border sits below the fragment's top edge
  LayoutUnit borderBlockStartExtent;  // the block-start border's thickness (the style's border width)
};

// Whether the box is the box of an HTML <fieldset> element (not an anonymous or pseudo box).
bool isFieldsetBox(const LayoutBox&);
// The rendered legend of a fieldset box (null when there is none): its first in-flow <legend> child.
LayoutBox* renderedLegendOf(const LayoutBox& fieldset);
// Re-establishes the box tree shape above for a fieldset whose child list changed; returns the content box (null when
// the fieldset has nothing but a legend), whose own child list the caller normalizes.
LayoutBox* arrangeFieldsetChildren(LayoutTreeBuilder&, LayoutBox& fieldset);

}  // namespace web::layout
