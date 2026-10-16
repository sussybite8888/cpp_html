// Custom appliers of the layout group (CSS Lists 3 §3.1). Created by w0-style with the seed list-style-type field;
// owned by props-layout (flex, grid, alignment, tables, counters, content, anchors, containers).
#include "style/builder/converters.h"
#include "style/style_resolver.h"

namespace web::style::builder {

// list-style-type: <counter-style> | <string> | none.
void applyValueListStyleType(StyleResolverState& s, const css::CSSValue& v) {
  if (v.kind() == css::CSSValue::Kind::String) {
    return s.style().setListStyleType(ListStyleType::fromString(v.to<css::CSSStringValue>().value()));
  }
  if (keywordOf(v) == css::Keyword::None) return s.style().setListStyleType(ListStyleType::none());
  AtomicString name = convertCustomIdent(s, v);
  if (s.takeComputedValueInvalid()) {  // unset: list-style-type is inherited
    return s.style().setListStyleType(s.parentStyle() ? s.parentStyle()->listStyleType()
                                                      : ListStyleType::counterStyle("disc"));
  }
  s.style().setListStyleType(ListStyleType::counterStyle(name));
}

}  // namespace web::style::builder
