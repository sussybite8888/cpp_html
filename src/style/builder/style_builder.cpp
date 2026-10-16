// Builder dispatch (CSS Cascade 5 §7.3, docs/design/style.md §5). Created by w0-style; owned by style-cascade.
#include "style/builder/style_builder.h"

#include "css/properties/property_registry.h"
#include "style/builder/converters.h"
#include "style/style_resolver.h"

namespace web::style::builder {

#include "generated/style/style_builder_generated.inc"

void applyProperty(css::PropertyId id, StyleResolverState& state, const css::CSSValue& value) {
  const GeneratedApplier* applier = generatedApplier(id);
  if (value.kind() == css::CSSValue::Kind::Unparsed || value.kind() == css::CSSValue::Kind::PendingSubstitution) {
    applyProperty(id, state, css::CSSWideKeywordValue::get(css::CSSWideKeyword::Unset));
    return;
  }
  if (value.kind() == css::CSSValue::Kind::CSSWide) {
    css::CSSWideKeyword kw = value.to<css::CSSWideKeywordValue>().keyword();
    // revert / revert-layer are resolved by StyleCascade; reaching here means "nothing to roll back to" = unset.
    if (kw != css::CSSWideKeyword::Initial && kw != css::CSSWideKeyword::Inherit) {
      kw = css::isInherited(id) ? css::CSSWideKeyword::Inherit : css::CSSWideKeyword::Initial;
    }
    if (kw == css::CSSWideKeyword::Inherit && !state.parentStyle()) kw = css::CSSWideKeyword::Initial;
    if (applier) {
      kw == css::CSSWideKeyword::Initial ? applier->applyInitial(state) : applier->applyInherit(state);
    } else if (kw == css::CSSWideKeyword::Initial) {
      state.style().setGenericValue(id, nullptr);
    } else {
      state.style().setGenericValue(id, state.parentStyle()->genericValue(id));
    }
    return;
  }
  if (applier) {
    applier->applyValue(state, value);
  } else {
    state.style().setGenericValue(id, computeGenericValue(state, value));
  }
}

void applyCustomProperty(const AtomicString& name, StyleResolverState& state, const css::CSSValue& value) {
  if (value.kind() == css::CSSValue::Kind::CSSWide) {
    css::CSSWideKeyword kw = value.to<css::CSSWideKeywordValue>().keyword();
    if (kw == css::CSSWideKeyword::Initial) {  // the guaranteed-invalid value
      state.style().setCustomProperty(name, nullptr, true);
    } else {  // inherit, unset (custom properties inherit), revert with nothing left
      const css::CSSValue* inherited = state.parentStyle() ? state.parentStyle()->customProperties().get(name) : nullptr;
      state.style().setCustomProperty(name, inherited, true);
    }
    return;
  }
  state.style().setCustomProperty(name, &value, true);
}

}  // namespace web::style::builder
