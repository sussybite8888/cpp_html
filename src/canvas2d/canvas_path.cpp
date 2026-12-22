// CanvasPath algorithms (HTML §4.12.5.1.8). Every method ignores non-finite arguments, as the spec requires.
#include "canvas2d/canvas_path.h"

#include <algorithm>
#include <cmath>

namespace web::canvas2d {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTau = 2 * kPi;

template <typename... Ds>
bool allFinite(Ds... values) {
  return (std::isfinite(values) && ...);
}
gfx::Point pt(double x, double y) { return gfx::Point(static_cast<float>(x), static_cast<float>(y)); }

// The angles gfx::Path::ellipse gets (float). The sweep has to be decided in double, as Blink does (CanonicalizeAngle,
// AdjustEndAngle): in float, 2*pi is not a multiple of gfx's turn and an anticlockwise full circle would sweep nothing.
// HTML §4.12.5.1.8: a difference of a whole turn or more in the drawing direction is the full circumference; so is any
// other non-zero multiple of a turn (Chrome: arc(.., 0, 2*PI, true) is a circle); equal angles are empty.
struct Angles {
  float start, end;
};
Angles anglesFor(double start, double end, bool anticlockwise) {
  double from = std::fmod(start, kTau);
  if (from < 0) from += kTau;
  if (from >= kTau) from -= kTau;
  const double to = end + (from - start);
  double sweep = to - from;
  if (!anticlockwise) {
    if (sweep >= kTau) sweep = kTau;
    else if (sweep < 0) sweep = kTau - std::fmod(-sweep, kTau);
  } else {
    if (sweep <= -kTau) sweep = -kTau;
    else if (sweep > 0) sweep = std::fmod(sweep, kTau) - kTau;
  }
  const float a0 = static_cast<float>(from);
  // gfx clamps anything beyond a turn to exactly one turn.
  if (std::fabs(sweep) >= kTau) return {a0, a0 + (sweep < 0 ? -7.0f : 7.0f)};
  return {a0, a0 + static_cast<float>(sweep)};
}

}  // namespace

void CanvasPath::closePath() {
  if (!path_.isEmpty()) path_.close();
}

void CanvasPath::moveTo(double x, double y) {
  if (!frozen_ && allFinite(x, y)) path_.moveTo(pt(x, y));
}

void CanvasPath::lineTo(double x, double y) {
  if (frozen_ || !allFinite(x, y)) return;
  // "Ensure there is a subpath": without one, lineTo is a moveTo.
  path_.hasCurrentPoint() ? path_.lineTo(pt(x, y)) : path_.moveTo(pt(x, y));
}

void CanvasPath::quadraticCurveTo(double cpx, double cpy, double x, double y) {
  if (frozen_ || !allFinite(cpx, cpy, x, y)) return;
  if (!path_.hasCurrentPoint()) path_.moveTo(pt(cpx, cpy));
  path_.quadTo(pt(cpx, cpy), pt(x, y));
}

void CanvasPath::bezierCurveTo(double c1x, double c1y, double c2x, double c2y, double x, double y) {
  if (frozen_ || !allFinite(c1x, c1y, c2x, c2y, x, y)) return;
  if (!path_.hasCurrentPoint()) path_.moveTo(pt(c1x, c1y));
  path_.cubicTo(pt(c1x, c1y), pt(c2x, c2y), pt(x, y));
}

// arcTo: tangent-circle construction of §4.12.5.1.8 steps 5-9.
void CanvasPath::arcTo(double x1, double y1, double x2, double y2, double radius, ExceptionState& es) {
  if (!allFinite(x1, y1, x2, y2, radius)) return;
  if (radius < 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The radius provided (" + String::number(radius) + ") is negative.");
  if (frozen_) return;
  if (!path_.hasCurrentPoint()) path_.moveTo(pt(x1, y1));
  double x0 = path_.currentPoint().x, y0 = path_.currentPoint().y;
  double cross = (x1 - x0) * (y2 - y1) - (y1 - y0) * (x2 - x1);
  bool degenerate = (x0 == x1 && y0 == y1) || (x1 == x2 && y1 == y2) || radius == 0 || cross == 0;
  if (degenerate) return path_.lineTo(pt(x1, y1));
  double v0x = x0 - x1, v0y = y0 - y1, v2x = x2 - x1, v2y = y2 - y1;
  double l0 = std::hypot(v0x, v0y), l2 = std::hypot(v2x, v2y);
  v0x /= l0; v0y /= l0; v2x /= l2; v2y /= l2;
  double angle = std::acos(std::clamp(v0x * v2x + v0y * v2y, -1.0, 1.0));  // between the two tangent directions
  double tangent = radius / std::tan(angle / 2);
  double bx = v0x + v2x, by = v0y + v2y, bl = std::hypot(bx, by);
  double cx = x1 + bx / bl * radius / std::sin(angle / 2), cy = y1 + by / bl * radius / std::sin(angle / 2);
  double t0x = x1 + v0x * tangent, t0y = y1 + v0y * tangent, t2x = x1 + v2x * tangent, t2y = y1 + v2y * tangent;
  path_.lineTo(pt(t0x, t0y));
  path_.arc(pt(cx, cy), static_cast<float>(radius), static_cast<float>(std::atan2(t0y - cy, t0x - cx)),
            static_cast<float>(std::atan2(t2y - cy, t2x - cx)), /*anticlockwise=*/cross < 0);
}

void CanvasPath::rect(double x, double y, double w, double h) {
  if (frozen_ || !allFinite(x, y, w, h)) return;
  path_.moveTo(pt(x, y));
  path_.lineTo(pt(x + w, y));
  path_.lineTo(pt(x + w, y + h));
  path_.lineTo(pt(x, y + h));
  path_.close();
  path_.moveTo(pt(x, y));  // a new subpath starts at (x, y)
}

void CanvasPath::arc(double x, double y, double radius, double start, double end, bool anticlockwise, ExceptionState& es) {
  if (!allFinite(x, y, radius, start, end)) return;
  if (radius < 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The radius provided (" + String::number(radius) + ") is negative.");
  if (frozen_) return;
  const Angles a = anglesFor(start, end, anticlockwise);
  path_.arc(pt(x, y), static_cast<float>(radius), a.start, a.end, anticlockwise);
}

void CanvasPath::ellipse(double x, double y, double rx, double ry, double rotation, double start, double end, bool anticlockwise,
                         ExceptionState& es) {
  if (!allFinite(x, y, rx, ry, rotation, start, end)) return;
  if (rx < 0 || ry < 0) return es.throwDOMException(DOMExceptionCode::IndexSizeError, "The major or minor radius provided is negative.");
  if (frozen_) return;
  const Angles a = anglesFor(start, end, anticlockwise);
  path_.ellipse(pt(x, y), gfx::Size(static_cast<float>(rx), static_cast<float>(ry)), static_cast<float>(rotation), a.start, a.end,
                anticlockwise);
}

// roundRect: radii normalisation and corner scaling of §4.12.5.1.8 steps 3-14.
void CanvasPath::roundRect(double x, double y, double w, double h, const RoundRectRadii& radii, ExceptionState& es) {
  if (!allFinite(x, y, w, h)) return;
  if (radii.empty() || radii.size() > 4) return es.throwRangeError("roundRect takes between one and four radii.");
  struct Corner { double x, y; };
  std::vector<Corner> given;
  for (const RoundRectRadius& r : radii) {
    Corner c = std::holds_alternative<double>(r) ? Corner{std::get<double>(r), std::get<double>(r)}
                                                 : Corner{std::get<dom::DOMPointInit>(r).x, std::get<dom::DOMPointInit>(r).y};
    if (!allFinite(c.x, c.y)) return;
    if (c.x < 0 || c.y < 0) return es.throwRangeError("Radii cannot be negative.");
    given.push_back(c);
  }
  if (frozen_) return;
  // Order: top-left, top-right, bottom-right, bottom-left.
  Corner tl = given[0], tr = given[given.size() > 1 ? 1 : 0], br = given[given.size() > 2 ? 2 : 0], bl = given[given.size() > 3 ? 3 : given.size() == 2 ? 1 : 0];
  if (given.size() == 3) tr = bl = given[1];
  // A negative size mirrors the rectangle (and with it the corner order).
  if (w < 0) { x += w; w = -w; std::swap(tl, tr); std::swap(bl, br); }
  if (h < 0) { y += h; h = -h; std::swap(tl, bl); std::swap(tr, br); }
  double scale = 1;
  auto fit = [&](double length, double sum) { if (sum > length) scale = std::min(scale, length / sum); };
  fit(w, tl.x + tr.x); fit(w, bl.x + br.x); fit(h, tl.y + bl.y); fit(h, tr.y + br.y);
  for (Corner* c : {&tl, &tr, &br, &bl}) { c->x *= scale; c->y *= scale; }
  auto corner = [&](double cx, double cy, Corner r, double a0, double a1, double px, double py) {
    if (r.x > 0 && r.y > 0)
      path_.ellipse(pt(cx, cy), gfx::Size(static_cast<float>(r.x), static_cast<float>(r.y)), 0, static_cast<float>(a0), static_cast<float>(a1), false);
    else
      path_.lineTo(pt(px, py));
  };
  path_.moveTo(pt(x + tl.x, y));
  path_.lineTo(pt(x + w - tr.x, y));
  corner(x + w - tr.x, y + tr.y, tr, -kPi / 2, 0, x + w, y);
  path_.lineTo(pt(x + w, y + h - br.y));
  corner(x + w - br.x, y + h - br.y, br, 0, kPi / 2, x + w, y + h);
  path_.lineTo(pt(x + bl.x, y + h));
  corner(x + bl.x, y + h - bl.y, bl, kPi / 2, kPi, x, y + h);
  path_.lineTo(pt(x, y + tl.y));
  corner(x + tl.x, y + tl.y, tl, kPi, 3 * kPi / 2, x, y);
  path_.close();
  path_.moveTo(pt(x, y));
}

}  // namespace web::canvas2d
