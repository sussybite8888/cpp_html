// Builder dispatch (CSS Cascade 5 §7.3 CSS-wide keywords, docs/design/style.md §5). Created by w0-style; owned by
// style-cascade.
#include "style/builder/style_builder.h"

#include "css/properties/property_registry.h"
#include "style/builder/converters.h"
#include "style/style_resolver.h"

namespace web::style::builder {

#include "generated/style/style_builder_generated.inc"

// CSS Cascade 5 §7.3: initial / inherit / unset (revert, revert-layer and revert-rule are resolved by StyleCascade;
// one that reaches the builder had nothing to roll back to and behaves as unset). Typed fields go through their
// generated appliers; other properties store their computed CSSValue generically (style.md §2.1).
void applyProperty(css::PropertyId id, StyleResolverState& state, const css::CSSValue& value) {
  // Blink parses -webkit-text-decorations-in-effect but its value is the StyleAdjuster's propagation (Chrome 156).
  if (id == css::PropertyId::WebkitTextDecorationsInEffect) return;
  const GeneratedApplier* applier = generatedApplier(id);
  if (value.kind() == css::CSSValue::Kind::Unparsed || value.kind() == css::CSSValue::Kind::PendingSubstitution) {
    // Substitution happens in the cascade; a reference left here is invalid at computed-value time.
    applyProperty(id, state, css::CSSWideKeywordValue::get(css::CSSWideKeyword::Unset));
    return;
  }
  if (value.kind() == css::CSSValue::Kind::CSSWide) {
    css::CSSWideKeyword kw = value.to<css::CSSWideKeywordValue>().keyword();
    if (kw != css::CSSWideKeyword::Initial && kw != css::CSSWideKeyword::Inherit) {
      kw = css::isInherited(id) ? css::CSSWideKeyword::Inherit : css::CSSWideKeyword::Initial;
    }
    if (kw == css::CSSWideKeyword::Inherit && !state.parentStyle()) kw = css::CSSWideKeyword::Initial;
    if (applier) {
      kw == css::CSSWideKeyword::Initial ? applier->applyInitial(state) : applier->applyInherit(state);
      // list-style-image keeps its generic computed value (what getComputedStyle prints) in a companion field the
      // generated applier does not know: `initial` must clear it too, else the inherited value is reported.
      if (id == css::PropertyId::ListStyleImage) {
        state.style().setListStyleImageValue(kw == css::CSSWideKeyword::Initial ? StyleValueRef()
                                                                                : state.parentStyle()->listStyleImageValue());
      }
    } else if (kw == css::CSSWideKeyword::Initial) {
      state.style().setGenericValue(id, nullptr);
    } else {
      if (!css::isInherited(id)) state.markExplicitInheritance();
      const css::CSSValue* inherited = state.parentStyle()->genericValue(id);
      state.style().setGenericValue(id, inherited ? RefPtr<const css::CSSValue>(inherited) : nullptr);
    }
    return;
  }
  if (applier) {
    applier->applyValue(state, value);
  } else {
    state.style().setGenericValue(
        id, computeLineWidthKeywords(id, computeGenericValue(state, value), state.lengthConversion().zoom()));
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
