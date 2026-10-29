// Builder dispatch (generated table) and CSS-wide keyword handling (CSS Cascade 5 §7.3, docs/design/style.md §5).
// Created by w0-style; owned by style-cascade.
#pragma once

#include "css/values/css_value.h"
#include "generated/css/property_ids.h"

namespace web::style {

class StyleResolverState;

namespace builder {

// One generated entry per longhand with a typed field (style_builder_generated.inc).
struct GeneratedApplier {
  void (*applyInitial)(StyleResolverState&);
  void (*applyInherit)(StyleResolverState&);  // only called with a parent style
  void (*applyValue)(StyleResolverState&, const css::CSSValue&);
};
const GeneratedApplier* generatedApplier(css::PropertyId);  // null: generic storage

// Applies one cascaded longhand value: CSS-wide keywords, then the typed field's converter, else the generic
// computed value (style.md §2.1). StyleCascade substitutes var()/env()/attr()/if()/custom functions first; a value
// that still holds references here is invalid at computed-value time and applies as `unset`.
void applyProperty(css::PropertyId, StyleResolverState&, const css::CSSValue&);
// Custom properties (CSS Variables 1 §2): stored unsubstituted; CSS-wide keywords per §2.3.
void applyCustomProperty(const AtomicString& name, StyleResolverState&, const css::CSSValue&);

}  // namespace builder
}  // namespace web::style
