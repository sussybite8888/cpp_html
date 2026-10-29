// Computed-value dispatch for getComputedStyle (CSSOM §9 "resolved values", docs/design/style.md §5). Created by
// w0-style; owned by style-cascade. Every number serializes through css::serializeNumber (the css value classes do
// so in cssText()).
#pragma once

#include <optional>

#include "css/values/css_value.h"
#include "dom/element.h"
#include "style/computed_style.h"

namespace web::style {

struct ComputedValueContext {
  const dom::Element* element = nullptr;
  dom::PseudoKey pseudo;
  float zoom = 1;                 // the style's effective zoom: resolved lengths are reported unzoomed
  bool forResolvedValue = false;  // getComputedStyle (true) vs internal uses
};

// The computed value of `id` in `style`: the typed field's serializer, the generic computed value (with colors
// resolved against `color` and lengths unzoomed for getComputedStyle), or the property's initial value.
RefPtr<const css::CSSValue> computedValueForProperty(css::PropertyId, const ComputedStyle&,
                                                     const ComputedValueContext&);

// Installed by layout: resolved values that need layout (CSSOM §9).
class ResolvedValueProvider {
 public:
  virtual ~ResolvedValueProvider() = default;
  virtual std::optional<String> resolvedValue(dom::Element&, dom::Element::PseudoId, css::PropertyId,
                                              const ComputedStyle&) = 0;  // width, height, margin-*, padding-*,
                                              // inset properties of positioned boxes, transform (matrix()),
                                              // grid-template-rows/columns (used track sizes)
};
void setResolvedValueProvider(ResolvedValueProvider*);
ResolvedValueProvider* resolvedValueProvider();

// Default serializers used by the generated computed_value_generated.inc (one per converter kind).
RefPtr<const css::CSSValue> computedKeyword(css::Keyword);
RefPtr<const css::CSSValue> computedLength(const Length&, const ComputedValueContext&);
RefPtr<const css::CSSValue> computedLengthSize(const LengthSize&, const ComputedValueContext&);
RefPtr<const css::CSSValue> computedPixels(float px, const ComputedValueContext&);
RefPtr<const css::CSSValue> computedNumber(float);
RefPtr<const css::CSSValue> computedInteger(int);
RefPtr<const css::CSSValue> computedIntegerOrAuto(std::optional<int>);
RefPtr<const css::CSSValue> computedTime(double seconds);
RefPtr<const css::CSSValue> computedAngle(double degrees);
// CSSOM §9: the resolved value of a color is its used value (currentcolor and mixes resolved against `color`), in
// the color's own serialization form (rgb() for legacy sRGB colors, lab()/color() otherwise; CSS Color 4 §15).
RefPtr<const css::CSSValue> computedColor(const StyleColor&, const ComputedStyle&);
RefPtr<const css::CSSValue> computedImage(const StyleImage*);
RefPtr<const css::CSSValue> computedCustomIdent(const AtomicString&);
RefPtr<const css::CSSValue> computedString(const String&);
RefPtr<const css::CSSValue> computedStoredValue(const StyleValueRef&);
// The registry's initial value of a property without a typed field, parsed once (Chrome's computed initial value
// when the registry's initial text is not a value; null if neither parses).
RefPtr<const css::CSSValue> initialGenericValue(css::PropertyId);
// `value` with every color resolved for `style` (currentcolor, color-mix() / relative colors with currentcolor,
// system colors) and every px length divided by `zoom`: the getComputedStyle form of a generic value.
RefPtr<const css::CSSValue> resolvedGenericValue(const css::CSSValue&, const ComputedStyle&, float zoom);

}  // namespace web::style
