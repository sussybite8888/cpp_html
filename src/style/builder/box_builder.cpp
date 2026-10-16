// Custom appliers of the box group (CSS Display 3). Created by w0-style with the seed display field; owned by
// props-box-display, which also defines here every later "converter": "custom" field of src/style/fields/box.json.
#include "style/builder/converters.h"
#include "style/style_resolver.h"

namespace web::style::builder {

// CSS Display 3 §2: the two-keyword forms map onto the legacy single keywords the field stores
// (`block flow` = block, `inline flow-root` = inline-block, `inline flex` = inline-flex, `list-item block` = ...).
void applyValueDisplay(StyleResolverState& s, const css::CSSValue& v) {
  if (auto single = enumFromKeyword<EDisplay>(keywordOf(v))) return s.style().setDisplay(*single);
  if (v.kind() != css::CSSValue::Kind::List) return s.style().setDisplay(EDisplay::Inline);  // unset
  bool inlineOutside = false, listItem = false;
  css::Keyword inside = css::Keyword::Flow;
  for (const auto& item : v.to<css::CSSValueList>().items()) {
    switch (css::Keyword k = item ? keywordOf(*item) : css::Keyword::Invalid) {
      case css::Keyword::Inline: inlineOutside = true; break;
      case css::Keyword::Block: case css::Keyword::RunIn: break;
      case css::Keyword::ListItem: listItem = true; break;
      default: inside = k; break;
    }
  }
  EDisplay d = EDisplay::Inline;
  switch (inside) {
    case css::Keyword::Flow: d = listItem ? EDisplay::ListItem : inlineOutside ? EDisplay::Inline : EDisplay::Block; break;
    case css::Keyword::FlowRoot: d = listItem ? EDisplay::ListItem : inlineOutside ? EDisplay::InlineBlock : EDisplay::FlowRoot; break;
    case css::Keyword::Flex: d = inlineOutside ? EDisplay::InlineFlex : EDisplay::Flex; break;
    case css::Keyword::Grid: d = inlineOutside ? EDisplay::InlineGrid : EDisplay::Grid; break;
    case css::Keyword::Table: d = inlineOutside ? EDisplay::InlineTable : EDisplay::Table; break;
    case css::Keyword::Ruby: d = inlineOutside ? EDisplay::Ruby : EDisplay::Block; break;
    case css::Keyword::Math: d = EDisplay::Math; break;
    default: break;
  }
  s.style().setDisplay(d);
}

}  // namespace web::style::builder
