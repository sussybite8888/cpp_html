// Resolving the paint-time colors, stroke, paint order and shadows of a text style.
#include <algorithm>

#include "css/values/css_value.h"
#include "paint/text/text_internal.h"

namespace web::paint::text {

namespace {

// SVG 2 §13.5 paint-order (Chrome applies it to HTML text too): the listed paint types come first in the listed
// order, the unlisted ones follow in the order fill, stroke, markers. Returns whether the stroke paints before the
// fill. `normal` (and an unset value) is fill then stroke.
bool strokePaintsFirst(const style::ComputedStyle& s) {
  const css::CSSValue* v = s.genericValue(css::PropertyId::PaintOrder);
  if (!v) return false;
  std::vector<css::Keyword> listed;
  if (v->is<css::CSSKeywordValue>()) {
    listed.push_back(v->to<css::CSSKeywordValue>().keyword());
  } else if (v->is<css::CSSValueList>()) {
    for (const auto& item : v->to<css::CSSValueList>().items())
      if (item && item->is<css::CSSKeywordValue>()) listed.push_back(item->to<css::CSSKeywordValue>().keyword());
  }
  auto position = [&](css::Keyword k, int defaultIndex) {
    auto it = std::find(listed.begin(), listed.end(), k);
    return it == listed.end() ? 100 + defaultIndex : static_cast<int>(it - listed.begin());
  };
  return position(css::Keyword::Stroke, 1) < position(css::Keyword::Fill, 0);
}

}  // namespace

TextPaintStyle resolveTextPaintStyle(const style::ComputedStyle& s) {
  TextPaintStyle out;
  out.current = s.color().resolve(gfx::Color::black());
  out.fill = s.webkitTextFillColor().resolve(out.current);
  out.stroke = s.webkitTextStrokeColor().resolve(out.current);
  out.strokeWidth = std::isfinite(s.webkitTextStrokeWidth()) ? std::max(0.0f, s.webkitTextStrokeWidth()) : 0.0f;
  out.strokeFirst = out.strokeWidth > 0 && strokePaintsFirst(s);
  // CSS Text Decoration 3 §4.3: a shadow without a color uses currentcolor.
  for (const style::TextShadow& sh : s.textShadow().shadows()) {
    ShadowLayer layer;
    layer.color = sh.color.resolve(out.current);
    layer.x = std::isfinite(sh.x) ? sh.x : 0;
    layer.y = std::isfinite(sh.y) ? sh.y : 0;
    layer.blur = std::isfinite(sh.blur) ? std::max(0.0f, sh.blur) : 0;
    if (!layer.color.isTransparent()) out.shadows.push_back(layer);
  }
  return out;
}

}  // namespace web::paint::text
