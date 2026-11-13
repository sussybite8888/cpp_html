// Custom computed-value serializers ("computed": "custom" fields) of the svg property group (docs/design/style.md §5):
// the Chrome 156 forms of tests/probes/props-svg. Owned by props-svg.
#include "style/computed/computed_value.h"
#include "style/types/svg.h"

namespace web::style {

RefPtr<const css::CSSValue> computedValueFillOpacity(const ComputedStyle& s, const ComputedValueContext&) { return computedNumber(s.fillOpacity()); }
RefPtr<const css::CSSValue> computedValueStrokeOpacity(const ComputedStyle& s, const ComputedValueContext&) { return computedNumber(s.strokeOpacity()); }
RefPtr<const css::CSSValue> computedValueStopOpacity(const ComputedStyle& s, const ComputedValueContext&) { return computedNumber(s.stopOpacity()); }
RefPtr<const css::CSSValue> computedValueFloodOpacity(const ComputedStyle& s, const ComputedValueContext&) { return computedNumber(s.floodOpacity()); }
RefPtr<const css::CSSValue> computedValueFill(const ComputedStyle& s, const ComputedValueContext&) { return paintToCSSValue(s.fill(), s); }
RefPtr<const css::CSSValue> computedValueStroke(const ComputedStyle& s, const ComputedValueContext&) { return paintToCSSValue(s.stroke(), s); }
RefPtr<const css::CSSValue> computedValueStrokeWidth(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.strokeWidth(), c); }
RefPtr<const css::CSSValue> computedValueStrokeDashoffset(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.strokeDashoffset(), c); }
RefPtr<const css::CSSValue> computedValueStrokeDasharray(const ComputedStyle& s, const ComputedValueContext& c) { return dashArrayToCSSValue(s.strokeDasharray(), c); }
RefPtr<const css::CSSValue> computedValueMarkerStart(const ComputedStyle& s, const ComputedValueContext&) { return markerToCSSValue(s.markerStart()); }
RefPtr<const css::CSSValue> computedValueMarkerMid(const ComputedStyle& s, const ComputedValueContext&) { return markerToCSSValue(s.markerMid()); }
RefPtr<const css::CSSValue> computedValueMarkerEnd(const ComputedStyle& s, const ComputedValueContext&) { return markerToCSSValue(s.markerEnd()); }
RefPtr<const css::CSSValue> computedValuePaintOrder(const ComputedStyle& s, const ComputedValueContext&) { return paintOrderToCSSValue(s.paintOrder()); }
RefPtr<const css::CSSValue> computedValueCx(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.cx(), c); }
RefPtr<const css::CSSValue> computedValueCy(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.cy(), c); }
RefPtr<const css::CSSValue> computedValueR(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.r(), c); }
RefPtr<const css::CSSValue> computedValueRx(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.rx(), c); }
RefPtr<const css::CSSValue> computedValueRy(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.ry(), c); }
RefPtr<const css::CSSValue> computedValueX(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.x(), c); }
RefPtr<const css::CSSValue> computedValueY(const ComputedStyle& s, const ComputedValueContext& c) { return computedLength(s.y(), c); }
RefPtr<const css::CSSValue> computedValueD(const ComputedStyle& s, const ComputedValueContext&) { return pathToCSSValue(s.d()); }

}  // namespace web::style
