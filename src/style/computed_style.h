// ComputedStyle: the immutable computed values of one element or pseudo-element (CSS Cascade 5 §4.4), built on the
// generated field groups (docs/design/style.md §2). Created by w0-style; owned by style-cascade.
#pragma once

#include <memory>

#include "fonts/font.h"
#include "fonts/font_database.h"
#include "generated/style/computed_style_base.h"
#include "style/style_types.h"

namespace web::style {

class ComputedStyle final : public ComputedStyleBase {
 public:
  ComputedStyle() = default;  // initial values
  explicit ComputedStyle(const ComputedStyleBase& base) : ComputedStyleBase(base) {}

  static const std::shared_ptr<const ComputedStyle>& initialStyle();  // process-wide
  StyleDifference diff(const ComputedStyle& other) const;

  // Derived helpers used by layout/paint. The generated base provides every field getter (display(), width(),
  // fontDescription(), customProperties(), hasViewportUnits(), hasRemUnits(), hasContainerUnits(), effectiveZoom(),
  // ...).
  bool isDisplayNone() const { return display() == EDisplay::None; }
  bool isDisplayContents() const { return display() == EDisplay::Contents; }
  bool isFloating() const { return floating() != EFloat::None; }
  bool hasOutOfFlowPosition() const { return position() == EPosition::Absolute || position() == EPosition::Fixed; }
  bool isInlineLevel() const;  // CSS Display 3 §2.1
  // ARCHITECTURE.md §10 stacking-context triggers (CSS 2.1 §9.9.1 and the specs that add triggers).
  bool establishesStackingContext() const;
  WritingDirectionMode writingDirection() const { return {writingMode(), direction()}; }
  bool isHorizontalWritingMode() const { return gfx::isHorizontal(writingMode()); }
  fonts::FontList& fontList() const;  // resolved on first use through fonts::FontCache, cached per style
  const fonts::ScaledMetrics& primaryFontMetrics() const;
  float computedFontSize() const { return fontDescription().computedSize; }
  gfx::Color visitedDependentColor(css::PropertyId) const;  // currentcolor resolution for paint
  const css::CSSValue* genericValue(css::PropertyId id) const { return genericValues().get(id); }
  // A custom property's computed value (CSS Variables 1 §2); null for the guaranteed-invalid value.
  const css::CSSValue* customProperty(const AtomicString& name) const { return customProperties().get(name); }
};

class ComputedStyleBuilder final : public ComputedStyleBuilderBase {
 public:
  ComputedStyleBuilder();                                       // initial style
  explicit ComputedStyleBuilder(const ComputedStyle& base);     // copy of base
  static ComputedStyleBuilder inheriting(const ComputedStyle& parent);  // inherited groups shared, others initial

  void setGenericValue(css::PropertyId, RefPtr<const css::CSSValue>);  // null = initial
  void setCustomProperty(const AtomicString& name, RefPtr<const css::CSSValue>, bool inherited);  // null removes
  // Replaces the map by `equal`, a map with the same entries (shares its nodes: later comparisons are O(1)).
  void adoptCustomProperties(const CustomPropertyMap& equal);
  // A web font load (FontFaceSet generation): the new generation and no cached FontList (fetched again on use).
  void refreshFonts(uint32_t fontGeneration);
  void setFontDescription(const fonts::FontDescription& d);  // also drops the cached FontList
  const ComputedStyle& style() const;
  std::shared_ptr<const ComputedStyle> build();
};

// The values of one longhand in two styles are equal (typed fields compare their fields, other properties their
// computed values); used by transitions and tests.
bool propertyEqual(css::PropertyId, const ComputedStyle&, const ComputedStyle&);

}  // namespace web::style
