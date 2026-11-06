#include "paint/box/outline_painter.h"

#include <algorithm>
#include <cmath>

#include "paint/box/border_painter.h"

namespace web::paint::box {

namespace {

css::Keyword outlineKeyword(style::EOutlineStyle s) {
  using S = style::EOutlineStyle;
  switch (s) {
    case S::Dotted: return css::Keyword::Dotted;
    case S::Dashed: return css::Keyword::Dashed;
    case S::Solid: return css::Keyword::Solid;
    case S::Double: return css::Keyword::Double;
    case S::Groove: return css::Keyword::Groove;
    case S::Ridge: return css::Keyword::Ridge;
    case S::Inset: return css::Keyword::Inset;
    case S::Outset: return css::Keyword::Outset;
    case S::Auto: case S::None: break;
  }
  return css::Keyword::None;
}

// A band of `width` whose inner edge is `inner` (a ring of one solid color).
void fillOutlineBand(DisplayListBuilder& b, const gfx::RoundedRect& inner, float width, gfx::Color color) {
  gfx::RoundedRect outer = outsetRoundedRect(inner, width);
  gfx::Path p = outer.toPath();
  if (!inner.rect.isEmpty()) p.addPath(inner.toPath());
  b.fillPath(std::move(p), gfx::FillRule::EvenOdd, gfx::Paint::solid(color));
}

}  // namespace

FocusRingWidths focusRingWidths(float zoom) {
  float total = 3 * (std::isfinite(zoom) && zoom > 0 ? zoom : 1.0f);
  return {total / 3 * 2, total / 3};
}

float outlineReach(const style::ComputedStyle& s) {
  if (s.outlineStyle() == style::EOutlineStyle::None) return 0;
  float offset = std::isfinite(s.outlineOffset()) ? s.outlineOffset() : 0;
  if (s.outlineStyle() == style::EOutlineStyle::Auto) {
    FocusRingWidths w = focusRingWidths(s.effectiveZoom());
    return std::max(0.0f, offset + std::ceil(w.inner) + w.outer);
  }
  float width = std::isfinite(s.outlineWidth()) ? s.outlineWidth() : 0;
  return width > 0 ? std::max(0.0f, offset + width) : 0;
}

void paintOutline(PaintContext& ctx, const style::ComputedStyle& s, const gfx::RoundedRect& borderEdge, gfx::Color currentColor) {
  style::EOutlineStyle os = s.outlineStyle();
  if (os == style::EOutlineStyle::None) return;
  gfx::Color color = s.outlineColor().resolve(currentColor);
  if (color.isTransparent()) return;
  float offset = std::isfinite(s.outlineOffset()) ? s.outlineOffset() : 0;
  DisplayListBuilder& b = ctx.builder();
  if (os == style::EOutlineStyle::Auto) {
    if (!ctx.options().paintFocusRings) return;
    // Blink PaintFocusRing: a white inner ring against the element and the outline color outside it.
    FocusRingWidths w = focusRingWidths(s.effectiveZoom());
    gfx::RoundedRect edge = outsetRoundedRect(borderEdge, offset);
    fillOutlineBand(b, edge, std::ceil(w.inner), gfx::Color::white());
    fillOutlineBand(b, outsetRoundedRect(edge, std::ceil(w.inner)), w.outer, color);
    return;
  }
  float width = s.outlineWidth();
  if (!(width > 0) || !std::isfinite(width)) return;
  BorderRing ring;
  ring.inner = outsetRoundedRect(borderEdge, offset);
  ring.outer = outsetRoundedRect(ring.inner, width);
  css::Keyword kw = outlineKeyword(os);
  for (BorderEdge& e : ring.edges) e = BorderEdge{color, kw, width};
  paintBorderRing(b, ring);
}

}  // namespace web::paint::box
