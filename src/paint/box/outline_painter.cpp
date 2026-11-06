#include "paint/box/outline_painter.h"

#include <algorithm>
#include <cmath>

#include "paint/box/border_painter.h"

namespace web::paint::box {

namespace {

constexpr float kFocusRingInsideBorder = 1;   // Blink: the ring may overlap 1px of the border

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
    return std::max(0.0f, offset - kFocusRingInsideBorder + w.outer + std::ceil(w.inner));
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
    // Blink PaintFocusRing, as Chrome 156 draws it: the ring in the outline color is `outer` wide and starts a pixel
    // inside the outline offset (kMaxInsideBorderWidth), with a white ring of `inner` width outside it. A box with square
    // corners gets a 3px base radius, which is why the ring has softly rounded corners.
    FocusRingWidths w = focusRingWidths(s.effectiveZoom());
    gfx::RoundedRect base = borderEdge;
    if (!base.isRounded() && !base.rect.isEmpty()) base.topLeft = base.topRight = base.bottomRight = base.bottomLeft = gfx::Size(3, 3);
    gfx::RoundedRect ringInner = outsetRoundedRect(base, offset - kFocusRingInsideBorder);
    fillOutlineBand(b, ringInner, w.outer, color);
    fillOutlineBand(b, outsetRoundedRect(ringInner, w.outer), std::ceil(w.inner), gfx::Color::white());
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
