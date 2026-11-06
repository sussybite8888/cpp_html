// Wave-0 stub of ContainerLayoutHook (docs/design/layout.md §11): size containers lay out with the styles they
// already have. Created by w0-layout; replaced by style-layout-container-queries.
#include "layout/container/container_hook.h"

#include "layout/constraint_space.h"
#include "layout/layout_input_node.h"
#include "style/computed_style.h"
#include "style/types/anchor.h"

namespace web::layout {

void ContainerLayoutHook::run(const BlockNode&, const ConstraintSpace&) {}

bool isSizeContainer(const style::ComputedStyle& s) {
  return (s.containerType() & (style::kContainerTypeSize | style::kContainerTypeInlineSize)) != 0;
}

}  // namespace web::layout
