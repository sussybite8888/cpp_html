#include "canvas2d/canvas_gradient.h"

#include <algorithm>
#include <cmath>

#include "canvas2d/canvas_state.h"

namespace web::canvas2d {
namespace {
gfx::Gradient base(gfx::Gradient::Kind kind) {
  gfx::Gradient g;
  g.kind = kind;
  g.space = gfx::ColorSpace::Srgb;
  g.premultiplied = false;
  return g;
}
gfx::Point pt(double x, double y) { return gfx::Point(static_cast<float>(x), static_cast<float>(y)); }
}  // namespace

RefPtr<CanvasGradient> CanvasGradient::createLinear(double x0, double y0, double x1, double y1) {
  RefPtr<CanvasGradient> g = adoptRef(new CanvasGradient());
  g->gradient_ = base(gfx::Gradient::Kind::Linear);
  g->gradient_.start = pt(x0, y0);
  g->gradient_.end = pt(x1, y1);
  return g;
}

RefPtr<CanvasGradient> CanvasGradient::createRadial(double x0, double y0, double r0, double x1, double y1, double r1) {
  RefPtr<CanvasGradient> g = adoptRef(new CanvasGradient());
  g->gradient_ = base(gfx::Gradient::Kind::Radial);
  g->gradient_.start = g->gradient_.focal = pt(x0, y0);
  g->gradient_.focalRadius = static_cast<float>(r0);
  g->gradient_.end = pt(x1, y1);
  g->gradient_.radii = gfx::Size(static_cast<float>(r1), static_cast<float>(r1));
  return g;
}

RefPtr<CanvasGradient> CanvasGradient::createConic(double startAngle, double x, double y) {
  RefPtr<CanvasGradient> g = adoptRef(new CanvasGradient());
  g->gradient_ = base(gfx::Gradient::Kind::Conic);
  g->gradient_.start = pt(x, y);
  g->gradient_.startAngle = static_cast<float>(startAngle);
  return g;
}

void CanvasGradient::addColorStop(double offset, const String& color, ExceptionState& es) {
  if (!std::isfinite(offset) || offset < 0 || offset > 1)
    return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The provided value (" + String::number(offset) + ") is outside the range (0.0, 1.0).");
  std::optional<gfx::Color> c = parseCanvasColor(color, gfx::Color::black());
  if (!c) return es.throwDOMException(DOMExceptionCode::SyntaxError, "The value provided ('" + color + "') could not be parsed as a color.");
  auto& stops = gradient_.stops;
  auto after = std::upper_bound(stops.begin(), stops.end(), static_cast<float>(offset), [](float o, const gfx::ColorStop& s) { return o < s.offset; });
  stops.insert(after, gfx::ColorStop{static_cast<float>(offset), *c});
}

gfx::Gradient CanvasGradient::toGradient() const {
  gfx::Gradient g = gradient_;
  if (g.stops.empty()) g.stops.push_back({0, gfx::Color::transparent()});  // no stops paints transparent black
  return g;
}

}  // namespace web::canvas2d
