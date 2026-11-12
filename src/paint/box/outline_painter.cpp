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

// The ring between the union of the rects grown by offset + width and the union grown by offset, as the cells of the grid the
// rect edges make: a right-angle region needs no boolean operations on paths.
void paintOutlineAroundRects(PaintContext& ctx, const style::ComputedStyle& s, const std::vector<gfx::Rect>& rects, gfx::Color currentColor) {
  if (s.outlineStyle() == style::EOutlineStyle::None || rects.empty()) return;
  gfx::Color color = s.outlineColor().resolve(currentColor);
  float width = s.outlineWidth(), offset = std::isfinite(s.outlineOffset()) ? s.outlineOffset() : 0;
  if (color.isTransparent() || !(width > 0) || !std::isfinite(width)) return;
  struct Box {
    float l, t, r, b;
  };
  auto grown = [&](float by) {
    std::vector<Box> out;
    for (const gfx::Rect& r : rects) {
      Box b{r.x - by, r.y - by, r.right() + by, r.bottom() + by};
      if (b.r > b.l && b.b > b.t) out.push_back(b);
    }
    return out;
  };
  const std::vector<Box> outer = grown(offset + width), inner = grown(offset);
  std::vector<float> xs, ys;
  for (const auto* set : {&outer, &inner})
    for (const Box& b : *set) {
      xs.push_back(b.l);
      xs.push_back(b.r);
      ys.push_back(b.t);
      ys.push_back(b.b);
    }
  for (auto* v : {&xs, &ys}) {
    std::sort(v->begin(), v->end());
    v->erase(std::unique(v->begin(), v->end()), v->end());
  }
  auto covered = [](const std::vector<Box>& set, float cx, float cy) {
    for (const Box& b : set)
      if (cx > b.l && cx < b.r && cy > b.t && cy < b.b) return true;
    return false;
  };
  gfx::Path path;
  for (size_t j = 0; j + 1 < ys.size(); ++j) {
    const float cy = (ys[j] + ys[j + 1]) / 2;
    float runStart = 0;
    bool inRun = false;
    for (size_t i = 0; i + 1 <= xs.size(); ++i) {
      const bool ring = i + 1 < xs.size() && covered(outer, (xs[i] + xs[i + 1]) / 2, cy) && !covered(inner, (xs[i] + xs[i + 1]) / 2, cy);
      if (ring && !inRun) {
        inRun = true;
        runStart = xs[i];
      } else if (!ring && inRun) {
        inRun = false;
        path.addRect(gfx::Rect(runStart, ys[j], xs[i] - runStart, ys[j + 1] - ys[j]));
      }
    }
  }
  if (path.isEmpty()) return;
  ctx.builder().fillPath(std::move(path), gfx::FillRule::NonZero, gfx::Paint::solid(color));
}

}  // namespace web::paint::box
