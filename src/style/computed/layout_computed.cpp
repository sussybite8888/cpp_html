// Computed-value serializers of the layout group (CSS Lists 3 §3.1). Created by w0-style with the seed
// list-style-type field; owned by props-layout.
#include "style/computed/computed_value.h"

namespace web::style {

RefPtr<const css::CSSValue> computedValueListStyleType(const ComputedStyle& style, const ComputedValueContext&) {
  const ListStyleType& t = style.listStyleType();
  switch (t.kind) {
    case ListStyleType::Kind::None: return computedKeyword(css::Keyword::None);
    case ListStyleType::Kind::CounterStyle: return computedCustomIdent(t.name);
    case ListStyleType::Kind::String: return computedString(t.string);
  }
  return computedKeyword(css::Keyword::None);
}

}  // namespace web::style
