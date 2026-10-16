// Gradient evaluation. The color-space-correct interpolation and the radial/
// conic geometry are implemented by the gfx-paint-sources package; this stub
// interpolates stops linearly in sRGB so that solid-ish gradients render.
#include "gfx/gradient.h"

#include <algorithm>
#include <cmath>

namespace web::gfx {

Color interpolateColors(const Color& a, const Color& b, float t, ColorSpace, HueMethod, bool premultiplied) {
  t = std::clamp(t, 0.f, 1.f);
  if (premultiplied) {
    float aa = a.a * (1 - t) + b.a * t;
    if (aa <= 0) return Color::transparent();
    auto ch = [&](float x, float y) { return (x * a.a * (1 - t) + y * b.a * t) / aa; };
    return Color(ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b), aa);
  }
  return Color(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}

bool Gradient::isSolid() const {
  if (stops.empty()) return true;
  for (const ColorStop& s : stops)
    if (s.color != stops.front().color) return false;
  return true;
}

Color Gradient::colorAt(float t) const {
  if (stops.empty()) return Color::transparent();
  if (repeating) {
    float first = stops.front().offset, last = stops.back().offset, span = last - first;
    if (span > 0) t = first + std::fmod(std::fmod(t - first, span) + span, span);
  }
  if (t <= stops.front().offset) return stops.front().color;
  if (t >= stops.back().offset) return stops.back().color;
  for (size_t i = 1; i < stops.size(); ++i) {
    if (t <= stops[i].offset) {
      float span = stops[i].offset - stops[i - 1].offset;
      float local = span > 0 ? (t - stops[i - 1].offset) / span : 1;
      return interpolateColors(stops[i - 1].color, stops[i].color, local, space, hue, premultiplied);
    }
  }
  return stops.back().color;
}

Color Gradient::colorAtDevicePoint(Point p) const {
  auto inv = transform.inverse();
  Point q = inv ? inv->map(p) : p;
  switch (kind) {
    case Kind::Linear: {
      float dx = end.x - start.x, dy = end.y - start.y, len2 = dx * dx + dy * dy;
      float t = len2 > 0 ? ((q.x - start.x) * dx + (q.y - start.y) * dy) / len2 : 0;
      return colorAt(t);
    }
    case Kind::Radial: {
      float rx = radii.width > 0 ? radii.width : 1, ry = radii.height > 0 ? radii.height : 1;
      float t = std::sqrt(((q.x - start.x) / rx) * ((q.x - start.x) / rx) + ((q.y - start.y) / ry) * ((q.y - start.y) / ry));
      return colorAt(t);
    }
    case Kind::Conic: {
      float angle = std::atan2(q.y - start.y, q.x - start.x) + 3.14159265f / 2 - startAngle;
      constexpr float kTau = 6.283185307f;
      angle = std::fmod(std::fmod(angle, kTau) + kTau, kTau);
      return colorAt(angle / kTau);
    }
  }
  return Color::transparent();
}

}  // namespace web::gfx
