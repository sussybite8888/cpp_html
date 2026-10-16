// Wave-0 stub of ContainerLayoutHook (docs/design/layout.md §11): size containers lay out with the styles they
// already have. Created by w0-layout; replaced by style-layout-container-queries.
#include "layout/container/container_hook.h"

#include "css/values/css_value.h"
#include "layout/constraint_space.h"
#include "layout/layout_input_node.h"
#include "style/computed_style.h"

namespace web::layout {

void ContainerLayoutHook::run(const BlockNode&, const ConstraintSpace&) {}

bool isSizeContainer(const style::ComputedStyle& s) {
  const css::CSSValue* v = s.genericValue(css::PropertyId::ContainerType);
  return v && (v->isKeyword(css::Keyword::Size) || v->isKeyword(css::Keyword::InlineSize));
}

}  // namespace web::layout
