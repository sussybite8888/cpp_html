#include "paint/box/shadow_painter.h"

#include <algorithm>
#include <cmath>

namespace web::paint::box {

namespace {

gfx::Shadow toShadow(const style::ShadowData& d, gfx::Color currentColor) {
  gfx::Shadow s;
  s.color = d.color.resolve(currentColor);
  s.offset = gfx::Point(std::isfinite(d.x) ? d.x : 0, std::isfinite(d.y) ? d.y : 0);
  s.blurSigma = std::isfinite(d.blur) && d.blur > 0 ? d.blur / 2 : 0;   // BlurRadiusToStdDev
  s.spread = std::isfinite(d.spread) ? d.spread : 0;
  s.inset = d.inset;
  return s;
}

void paintShadows(PaintContext& ctx, const style::ComputedStyle& s, const BoxGeometry& g, gfx::Color currentColor, bool inset) {
  const style::ShadowList& list = s.boxShadow();
  const gfx::RoundedRect& box = inset ? g.paddingBox : g.outer;
  if (box.rect.isEmpty()) return;
  for (size_t i = list.size(); i-- > 0;) {
    if (list[i].inset != inset) continue;
    gfx::Shadow shadow = toShadow(list[i], currentColor);
    if (shadow.color.isTransparent()) continue;
    DrawBoxShadowItem item;
    item.box = box;
    item.shadow = shadow;
    item.inset = inset;
    ctx.builder().drawBoxShadow(std::move(item));
  }
}

}  // namespace

void paintOuterShadows(PaintContext& ctx, const style::ComputedStyle& s, const BoxGeometry& g, gfx::Color currentColor) {
  paintShadows(ctx, s, g, currentColor, false);
}

void paintInsetShadows(PaintContext& ctx, const style::ComputedStyle& s, const BoxGeometry& g, gfx::Color currentColor) {
  paintShadows(ctx, s, g, currentColor, true);
}

gfx::BoxEdges boxShadowOutsets(const style::ComputedStyle& s) {
  gfx::BoxEdges out;
  for (const style::ShadowData& d : s.boxShadow()) {
    if (d.inset) continue;
    float blur = std::isfinite(d.blur) ? std::max(0.0f, d.blur) : 0;
    float spread = std::isfinite(d.spread) ? d.spread : 0;
    float reach = std::max(0.0f, blur * 1.5f + spread);   // sigma = blur / 2 and a Gaussian reaches 3 sigma past the edge
    float x = std::isfinite(d.x) ? d.x : 0, y = std::isfinite(d.y) ? d.y : 0;
    out.left = std::max(out.left, reach - x);
    out.right = std::max(out.right, reach + x);
    out.top = std::max(out.top, reach - y);
    out.bottom = std::max(out.bottom, reach + y);
  }
  return out;
}

}  // namespace web::paint::box
