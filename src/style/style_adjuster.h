// StyleAdjuster: post-cascade fixups of computed values that depend on the element, its parent box or its
// pseudo-element kind (CSS Display 3 §2.7-§2.8 and Appendix B, CSS 2.1 §9.7, CSS Overflow 3 §3.1, CSS Backgrounds 3
// §3.3, CSS Position 4 §2, CSS Lists 3 §3.1, HTML §15.3.13; docs/design/style.md §4). Owned by style-cascade.
#pragma once

#include "style/computed_style.h"

namespace web::style {

class StyleResolverState;

// Runs every adjustment rule on the state's builder (called once per resolved style, after the cascade).
void adjustComputedStyle(StyleResolverState&);

// CSS Display 3 §2.7: the blockified equivalent of a display type (inline-level types become block-level).
EDisplay blockifiedDisplay(EDisplay);

}  // namespace web::style
