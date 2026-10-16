// Computed-value serializers of the box group (CSS Display 3 §2). Created by w0-style with the seed display field;
// owned by props-box-display.
#include "style/computed/computed_value.h"

namespace web::style {

// Chrome serializes the computed display with the legacy single keyword (`block`, `inline-flex`, ...).
RefPtr<const css::CSSValue> computedValueDisplay(const ComputedStyle& style, const ComputedValueContext&) {
  return computedKeyword(keywordFor(style.display()));
}

}  // namespace web::style
