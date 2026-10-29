// Value types of the text property group (types/text.h).
#include "style/types/text.h"

namespace web::style {

TextShadowList::TextShadowList(std::vector<TextShadow> shadows)
    : list_(shadows.empty() ? nullptr : std::make_shared<const std::vector<TextShadow>>(std::move(shadows))) {}

const std::vector<TextShadow>& TextShadowList::shadows() const {
  static const std::vector<TextShadow> kEmpty;
  return list_ ? *list_ : kEmpty;
}

bool TextShadowList::operator==(const TextShadowList& o) const {
  return list_ == o.list_ || shadows() == o.shadows();
}

}  // namespace web::style
