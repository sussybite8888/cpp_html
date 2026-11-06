// <fieldset>, <legend> and the form controls that share the Fieldset formatting context kind (docs/design/layout.md
// §11 Forms). Owned by layout-replaced-forms.
#include "dom/element.h"
#include "layout/forms/form_control_layout.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"

namespace web::layout {

namespace {
bool isControl(const BlockNode& node) {
  const dom::Node* n = node.box()->node();
  return n && n->isElementNode() && !node.box()->isPseudoElement() && formControlHasOwnLayout(static_cast<const dom::Element&>(*n));
}
}  // namespace

RefPtr<const LayoutResult> layoutFieldset(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  if (isControl(node)) return layoutFormControl(node, space, token);
  return layoutBlockFlow(node, space, token);
}

MinMaxSizesResult computeMinMaxSizesFieldset(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  if (isControl(node)) return computeMinMaxSizesFormControl(node, space, type);
  return computeMinMaxSizesBlockFlow(node, space, type);
}

WEB_LAYOUT_BLOCK_FLOW_FALLBACK(Frameset)

}  // namespace web::layout
