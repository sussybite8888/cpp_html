// gfx::Path: construction, arcs, SVG path data, bounds, flattening, hit testing and the exact-area-coverage
// rasteriser that ExtCanvas fills with (the rasteriser is at the end of the file).
#include "gfx/path.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

#include "canvas.h"

namespace web::gfx {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kTau = 6.283185307179586f;
constexpr float kKappa = 0.5522847498f;  // 4/3*(sqrt(2)-1): cubic control distance for a quarter ellipse

bool finite(Point p) { return std::isfinite(p.x) && std::isfinite(p.y); }
float dist(Point a, Point b) { return std::hypot(b.x - a.x, b.y - a.y); }
}  // namespace

// --- construction ---------------------------------------------------------------------------------------------

void Path::moveTo(Point p) {
  if (!finite(p)) return;
  boundsValid_ = false;
  // Consecutive movetos collapse: only the last one starts a subpath.
  if (!elements_.empty() && elements_.back().verb == Verb::Move) {
    elements_.back().points[0] = p;
  } else {
    elements_.push_back({Verb::Move, {p, {}, {}}});
  }
  current_ = start_ = p;
  hasCurrent_ = true;
}

void Path::resumeAfterClose() {
  if (!elements_.empty() && elements_.back().verb == Verb::Close) moveTo(start_);
}

void Path::lineTo(Point p) {
  if (!finite(p)) return;
  if (!hasCurrent_) {
    moveTo(p);
    return;
  }
  resumeAfterClose();
  boundsValid_ = false;
  elements_.push_back({Verb::Line, {p, {}, {}}});
  current_ = p;
}

void Path::quadTo(Point c, Point end) {
  if (!finite(c) || !finite(end)) return;
  if (!hasCurrent_) moveTo(c);
  resumeAfterClose();
  boundsValid_ = false;
  elements_.push_back({Verb::Quad, {c, end, {}}});
  current_ = end;
}

void Path::cubicTo(Point c1, Point c2, Point end) {
  if (!finite(c1) || !finite(c2) || !finite(end)) return;
  if (!hasCurrent_) moveTo(c1);
  resumeAfterClose();
  boundsValid_ = false;
  elements_.push_back({Verb::Cubic, {c1, c2, end}});
  current_ = end;
}

void Path::close() {
  if (!hasCurrent_ || elements_.empty() || elements_.back().verb == Verb::Close) return;
  boundsValid_ = false;
  elements_.push_back({Verb::Close, {}});
  current_ = start_;
}

namespace {
// Appends an elliptical arc (centre parameterisation) as cubics, at most a quarter turn each; angles in radians.
void appendArc(Path& path, Point center, Size radii, float rotation, float a0, float sweep, bool lineToStart) {
  int segments = std::max(1, static_cast<int>(std::ceil(std::fabs(sweep) / (kPi / 2) - 1e-5f)));
  float step = sweep / segments;
  float cr = std::cos(rotation), sr = std::sin(rotation);
  auto at = [&](float t) {
    float x = radii.width * std::cos(t), y = radii.height * std::sin(t);
    return Point(center.x + x * cr - y * sr, center.y + x * sr + y * cr);
  };
  auto deriv = [&](float t) {
    float x = -radii.width * std::sin(t), y = radii.height * std::cos(t);
    return Point(x * cr - y * sr, x * sr + y * cr);
  };
  Point p0 = at(a0);
  if (lineToStart) path.lineTo(p0);
  else if (!path.hasCurrentPoint()) path.moveTo(p0);
  float t = a0;
  for (int i = 0; i < segments; ++i) {
    float t1 = t + step;
    float k = 4.0f / 3.0f * std::tan((t1 - t) / 4);
    Point d0 = deriv(t), d1 = deriv(t1);
    Point p1 = at(t1);
    path.cubicTo(Point(p0.x + k * d0.x, p0.y + k * d0.y), Point(p1.x - k * d1.x, p1.y - k * d1.y), p1);
    p0 = p1;
    t = t1;
  }
}
}  // namespace

void Path::arc(Point center, float radius, float a0, float a1, bool anticlockwise) {
  ellipse(center, Size(radius, radius), 0, a0, a1, anticlockwise);
}

void Path::ellipse(Point center, Size radii, float rotation, float a0, float a1, bool anticlockwise) {
  // HTML §4.12.5.1.9 ellipse(): sweeps beyond a full turn clamp to one turn; the direction decides the sign.
  if (!finite(center) || !std::isfinite(radii.width) || !std::isfinite(radii.height) || !std::isfinite(a0) ||
      !std::isfinite(a1) || !std::isfinite(rotation))
    return;
  radii = Size(std::fabs(radii.width), std::fabs(radii.height));
  float sweep = a1 - a0;
  if (!anticlockwise) {
    if (sweep >= kTau) sweep = kTau;
    else {
      sweep = std::fmod(sweep, kTau);
      if (sweep < 0) sweep += kTau;
    }
  } else {
    if (sweep <= -kTau) sweep = -kTau;
    else {
      sweep = std::fmod(sweep, kTau);
      if (sweep > 0) sweep -= kTau;
    }
  }
  if (radii.width == 0 || radii.height == 0) {
    lineTo(Point(center.x + radii.width * std::cos(a0), center.y + radii.height * std::sin(a0)));
    return;
  }
  appendArc(*this, center, radii, rotation, a0, sweep, hasCurrent_);
}

void Path::arcToTangent(Point p1, Point p2, float radius) {
  if (!finite(p1) || !finite(p2) || !std::isfinite(radius) || radius < 0) return;
  if (!hasCurrent_) {
    moveTo(p1);
    return;
  }
  Point p0 = current_;
  float cross = (p0.x - p1.x) * (p2.y - p1.y) - (p0.y - p1.y) * (p2.x - p1.x);
  if (p0 == p1 || p1 == p2 || radius == 0 || std::fabs(cross) < 1e-9f) {
    lineTo(p1);
    return;
  }
  float l0 = dist(p0, p1), l1 = dist(p2, p1);
  Point v0((p0.x - p1.x) / l0, (p0.y - p1.y) / l0), v1((p2.x - p1.x) / l1, (p2.y - p1.y) / l1);
  float cosA = std::clamp(v0.x * v1.x + v0.y * v1.y, -1.f, 1.f);
  float half = std::acos(cosA) / 2;
  float tangent = radius / std::tan(half);
  Point t0(p1.x + v0.x * tangent, p1.y + v0.y * tangent), t1(p1.x + v1.x * tangent, p1.y + v1.y * tangent);
  Point bis(v0.x + v1.x, v0.y + v1.y);
  float bl = std::hypot(bis.x, bis.y);
  float cd = radius / std::sin(half);
  Point c(p1.x + bis.x / bl * cd, p1.y + bis.y / bl * cd);
  lineTo(t0);
  float a0 = std::atan2(t0.y - c.y, t0.x - c.x), a1 = std::atan2(t1.y - c.y, t1.x - c.x);
  float delta = a1 - a0;
  while (delta > kPi) delta -= kTau;
  while (delta < -kPi) delta += kTau;
  appendArc(*this, c, Size(radius, radius), 0, a0, delta, false);
}

void Path::arcTo(Size radii, float xAxisRotationDegrees, bool largeArc, bool sweep, Point end) {
  // SVG 2 Appendix B.2.4 (implementation notes F.6.5): endpoint to centre parameterisation, with the radius
  // corrections of F.6.6.
  if (!finite(end) || !std::isfinite(radii.width) || !std::isfinite(radii.height) || !std::isfinite(xAxisRotationDegrees))
    return;
  if (!hasCurrent_) {
    moveTo(end);
    return;
  }
  Point p0 = current_;
  if (p0 == end) return;
  double rx = std::fabs(static_cast<double>(radii.width)), ry = std::fabs(static_cast<double>(radii.height));
  if (rx == 0 || ry == 0) {
    lineTo(end);
    return;
  }
  // The centre computation runs in double: float squares of tiny radii (1e-20) underflow to zero and would drop the
  // segment, and huge radii overflow.
  const double phi = static_cast<double>(xAxisRotationDegrees) * M_PI / 180;
  const double cp = std::cos(phi), sp = std::sin(phi);
  const double dx2 = (static_cast<double>(p0.x) - end.x) / 2, dy2 = (static_cast<double>(p0.y) - end.y) / 2;
  const double x1 = cp * dx2 + sp * dy2, y1 = -sp * dx2 + cp * dy2;
  const double lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
  if (lambda > 1) {
    double s = std::sqrt(lambda);
    rx *= s;
    ry *= s;
  }
  const double num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
  const double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
  const double coef = (largeArc != sweep ? 1.0 : -1.0) * std::sqrt(std::max(0.0, num / den));
  const double cx1 = coef * rx * y1 / ry, cy1 = -coef * ry * x1 / rx;
  const double cx = cp * cx1 - sp * cy1 + (static_cast<double>(p0.x) + end.x) / 2;
  const double cy = sp * cx1 + cp * cy1 + (static_cast<double>(p0.y) + end.y) / 2;
  auto angle = [](double ux, double uy, double vx, double vy) {
    double dot = ux * vx + uy * vy, len = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
    double a = std::acos(std::max(-1.0, std::min(1.0, dot / len)));
    return (ux * vy - uy * vx < 0) ? -a : a;
  };
  const double theta1 = angle(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry);
  double dtheta = angle((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
  if (!sweep && dtheta > 0) dtheta -= 2 * M_PI;
  else if (sweep && dtheta < 0) dtheta += 2 * M_PI;
  const float frx = static_cast<float>(rx), fry = static_cast<float>(ry);
  const float fcx = static_cast<float>(cx), fcy = static_cast<float>(cy);
  if (!std::isfinite(theta1) || !std::isfinite(dtheta) || !std::isfinite(frx) || !std::isfinite(fry) ||
      !std::isfinite(fcx) || !std::isfinite(fcy) || frx <= 0 || fry <= 0) {
    lineTo(end);  // degenerate after correction: a straight segment still reaches the endpoint
    return;
  }
  resumeAfterClose();
  const size_t before = elements_.size();
  appendArc(*this, Point(fcx, fcy), Size(frx, fry), static_cast<float>(phi), static_cast<float>(theta1),
            static_cast<float>(dtheta), false);
  if (elements_.size() == before) {
    lineTo(end);
    return;
  }
  if (elements_.back().verb == Verb::Cubic) elements_.back().points[2] = end;  // land exactly on the endpoint
  boundsValid_ = false;
  current_ = end;
}

void Path::addRect(const Rect& r) {
  moveTo(Point(r.x, r.y));
  lineTo(Point(r.right(), r.y));
  lineTo(Point(r.right(), r.bottom()));
  lineTo(Point(r.x, r.bottom()));
  close();
}

namespace {
// One rounded corner of RoundedRect::toPath. The corner box spans `corner` .. corner + (sx*rx, sy*ry); the curve runs
// from the point on the vertical edge (V) to the one on the horizontal edge (H), or the reverse. `k` is the
// `superellipse(K)` parameter of CSS Borders 4 §corner-shape: the convex curve is |x/rx|^n + |y/ry|^n = 1 with
// n = 2^K, so K = 1 is the ellipse, 0 the bevel line, 2 the squircle and +infinity a square corner; K < 0 mirrors the
// curve of |K| through the centre of the chord V-H (scoop), and -infinity cuts a rectangular notch.
void appendCorner(Path& path, Point corner, float sx, float sy, float rx, float ry, float k, bool vToH) {
  Point v(corner.x, corner.y + sy * ry), h(corner.x + sx * rx, corner.y);
  Point from = vToH ? v : h, to = vToH ? h : v;
  auto lineTo = [&](Point q) {
    if (!(path.hasCurrentPoint() && path.currentPoint() == q)) path.lineTo(q);
  };
  if (rx <= 0 || ry <= 0 || k >= 16) {
    lineTo(from);
    if (rx > 0 && ry > 0) lineTo(corner);  // square corner
    lineTo(to);
    return;
  }
  if (k <= -16) {
    lineTo(from);
    lineTo(Point(corner.x + sx * rx, corner.y + sy * ry));
    lineTo(to);
    return;
  }
  lineTo(from);
  if (std::fabs(k - 1) < 1e-6f) {  // the ellipse: exact cubics
    // Control points run along the edge tangents at both ends, 0.5523 of the radius in.
    Point t_v(corner.x, corner.y + sy * ry * (1 - kKappa)), t_h(corner.x + sx * rx * (1 - kKappa), corner.y);
    if (vToH) path.cubicTo(t_v, t_h, h);
    else path.cubicTo(t_h, t_v, v);
    return;
  }
  if (std::fabs(k) < 1e-4f) {  // bevel
    lineTo(to);
    return;
  }
  const bool scoop = k < 0;
  const float p = std::exp2(1 - std::fabs(k));  // 2 / n
  const int n = std::clamp(static_cast<int>(std::ceil(std::sqrt(std::max(rx, ry)) * 4)), 12, 64);
  for (int i = 1; i <= n; ++i) {
    // Cosine spacing resolves the fast-turning ends of high-K and low-K curves.
    float t = static_cast<float>(vToH ? i : n - i) / n;
    float theta = (kPi / 2) * (0.5f - 0.5f * std::cos(kPi * t));
    float u = std::pow(std::cos(theta), p), w = std::pow(std::sin(theta), p);
    Point pt = scoop ? Point(corner.x + sx * rx * w, corner.y + sy * ry * u)
                     : Point(corner.x + sx * rx * (1 - u), corner.y + sy * ry * (1 - w));
    path.lineTo(pt);
  }
}
}  // namespace

void Path::addRoundedRect(const RoundedRect& rr) {
  if (!rr.isRounded()) {
    addRect(rr.rect);
    return;
  }
  const Rect& r = rr.rect;
  const auto& k = rr.cornerShape;
  // Clockwise from the top edge: top-right, bottom-right, bottom-left, top-left corners.
  moveTo(Point(r.x + rr.topLeft.width, r.y));
  appendCorner(*this, Point(r.right(), r.y), -1, 1, rr.topRight.width, rr.topRight.height, k[1], false);
  appendCorner(*this, Point(r.right(), r.bottom()), -1, -1, rr.bottomRight.width, rr.bottomRight.height, k[2], true);
  appendCorner(*this, Point(r.x, r.bottom()), 1, -1, rr.bottomLeft.width, rr.bottomLeft.height, k[3], false);
  appendCorner(*this, Point(r.x, r.y), 1, 1, rr.topLeft.width, rr.topLeft.height, k[0], true);
  close();
}

void Path::addEllipse(const Rect& b) {
  Point c = b.center();
  Size rad(b.width / 2, b.height / 2);
  moveTo(Point(c.x + rad.width, c.y));
  appendArc(*this, c, rad, 0, 0, kTau, false);
  close();
}

void Path::addPath(const Path& other, const AffineTransform& t) {
  if (!other.elements_.empty()) boundsValid_ = false;
  for (const Element& e : other.elements_) {
    Element m = e;
    for (Point& p : m.points) p = t.map(p);
    elements_.push_back(m);
  }
  if (other.hasCurrent_) {
    current_ = t.map(other.current_);
    start_ = t.map(other.start_);
    hasCurrent_ = true;
  }
}

Path Path::transformed(const AffineTransform& t) const {
  Path out;
  out.addPath(*this, t);
  return out;
}

void Path::transform(const AffineTransform& t) { *this = transformed(t); }

bool Path::isFinite() const {
  for (const Element& e : elements_) {
    int n = e.verb == Verb::Move || e.verb == Verb::Line ? 1 : e.verb == Verb::Quad ? 2 : e.verb == Verb::Cubic ? 3 : 0;
    for (int i = 0; i < n; ++i)
      if (!finite(e.points[i])) return false;
  }
  return true;
}

// --- measurement --------------------------------------------------------------------------------------------

namespace {
struct Bounds {
  bool any = false;
  float l = 0, t = 0, r = 0, b = 0;
  void add(Point p) {
    if (!finite(p)) return;
    if (!any) {
      l = r = p.x;
      t = b = p.y;
      any = true;
    } else {
      l = std::min(l, p.x);
      r = std::max(r, p.x);
      t = std::min(t, p.y);
      b = std::max(b, p.y);
    }
  }
  Rect rect() const { return any ? Rect::fromEdges(l, t, r, b) : Rect(); }
};

// Parameters in (0,1) where one coordinate of a cubic/quadratic Bezier has a zero derivative.
int cubicExtrema(float p0, float p1, float p2, float p3, float out[2]) {
  float a = -p0 + 3 * p1 - 3 * p2 + p3, b = 2 * (p0 - 2 * p1 + p2), c = p1 - p0;
  int n = 0;
  if (std::fabs(a) < 1e-12f) {
    if (std::fabs(b) > 1e-12f) {
      float t = -c / b;
      if (t > 0 && t < 1) out[n++] = t;
    }
    return n;
  }
  float disc = b * b - 4 * a * c;
  if (disc < 0) return 0;
  float sq = std::sqrt(disc);
  for (float t : {(-b + sq) / (2 * a), (-b - sq) / (2 * a)})
    if (t > 0 && t < 1) out[n++] = t;
  return n;
}
Point cubicAt(Point p0, Point p1, Point p2, Point p3, float t) {
  float u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
  return Point(a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y);
}
Point quadAt(Point p0, Point c, Point p1, float t) {
  float u = 1 - t;
  return Point(u * u * p0.x + 2 * u * t * c.x + t * t * p1.x, u * u * p0.y + 2 * u * t * c.y + t * t * p1.y);
}
}  // namespace

Rect Path::bounds() const {
  if (!boundsValid_) {
    boundsCache_ = computeBounds();
    boundsValid_ = true;
  }
  return boundsCache_;
}

Rect Path::computeBounds() const {
  Bounds acc;
  Point cur, start;
  for (const Element& e : elements_) {
    switch (e.verb) {
      case Verb::Move:
        cur = start = e.points[0];
        acc.add(cur);
        break;
      case Verb::Line:
        acc.add(e.points[0]);
        cur = e.points[0];
        break;
      case Verb::Quad: {
        acc.add(e.points[1]);
        Point c = e.points[0], end = e.points[1];
        for (int axis = 0; axis < 2; ++axis) {
          float p0 = axis ? cur.y : cur.x, pc = axis ? c.y : c.x, p1 = axis ? end.y : end.x;
          float denom = p0 - 2 * pc + p1;
          if (std::fabs(denom) < 1e-12f) continue;
          float t = (p0 - pc) / denom;
          if (t > 0 && t < 1) acc.add(quadAt(cur, c, end, t));
        }
        cur = end;
        break;
      }
      case Verb::Cubic: {
        acc.add(e.points[2]);
        float ts[2];
        for (int axis = 0; axis < 2; ++axis) {
          auto g = [&](Point p) { return axis ? p.y : p.x; };
          int n = cubicExtrema(g(cur), g(e.points[0]), g(e.points[1]), g(e.points[2]), ts);
          for (int i = 0; i < n; ++i) acc.add(cubicAt(cur, e.points[0], e.points[1], e.points[2], ts[i]));
        }
        cur = e.points[2];
        break;
      }
      case Verb::Close: cur = start; break;
    }
  }
  return acc.rect();
}

namespace {
// Number of line segments for a curve, from Wang's formula; huge or non-finite estimates (hostile coordinates) cap at 500.
int segmentCount(float estimate) {
  if (!(estimate > 1.f)) return 1;
  return estimate >= 500.f ? 500 : static_cast<int>(std::ceil(estimate));
}
}  // namespace

std::vector<std::vector<Point>> Path::flatten(float tolerance) const {
  std::vector<std::vector<Point>> out;
  std::vector<Point>* cur = nullptr;
  Point last, first;
  tolerance = std::max(tolerance, 1e-4f);
  auto start = [&](Point p) {
    out.emplace_back();
    cur = &out.back();
    cur->push_back(p);
    last = first = p;
  };
  for (const Element& e : elements_) {
    switch (e.verb) {
      case Verb::Move: start(e.points[0]); break;
      case Verb::Line:
        if (!cur) start(last);
        cur->push_back(e.points[0]);
        last = e.points[0];
        break;
      case Verb::Quad: {
        if (!cur) start(last);
        Point p0 = last, c = e.points[0], p1 = e.points[1];
        float m = std::hypot(p0.x - 2 * c.x + p1.x, p0.y - 2 * c.y + p1.y);
        int n = segmentCount(std::sqrt(0.25f * m / tolerance));
        for (int i = 1; i <= n; ++i) cur->push_back(quadAt(p0, c, p1, static_cast<float>(i) / n));
        last = p1;
        break;
      }
      case Verb::Cubic: {
        if (!cur) start(last);
        Point p0 = last, p1 = e.points[0], p2 = e.points[1], p3 = e.points[2];
        float m = std::max(std::hypot(p0.x - 2 * p1.x + p2.x, p0.y - 2 * p1.y + p2.y),
                           std::hypot(p1.x - 2 * p2.x + p3.x, p1.y - 2 * p2.y + p3.y));
        int n = segmentCount(std::sqrt(0.75f * m / tolerance));
        for (int i = 1; i <= n; ++i) cur->push_back(cubicAt(p0, p1, p2, p3, static_cast<float>(i) / n));
        last = p3;
        break;
      }
      case Verb::Close:
        if (cur && !cur->empty()) {
          cur->push_back(first);
          last = first;
        }
        cur = nullptr;
        break;
    }
  }
  return out;
}

bool Path::contains(Point p, FillRule rule) const {
  if (!finite(p)) return false;
  int winding = 0, crossings = 0;
  auto edge = [&](Point a, Point b) {
    if ((a.y > p.y) == (b.y > p.y)) return;
    float x = a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y);
    if (p.x < x) {
      ++crossings;
      winding += b.y > a.y ? 1 : -1;
    }
  };
  for (const auto& poly : flatten(0.1f)) {
    size_t n = poly.size();
    for (size_t i = 0; i + 1 < n; ++i) edge(poly[i], poly[i + 1]);
    if (n > 1 && poly.front() != poly.back()) edge(poly.back(), poly.front());  // implicit close
  }
  return rule == FillRule::EvenOdd ? (crossings & 1) != 0 : winding != 0;
}

namespace {
// Polylines with consecutive duplicate points removed; `closed` when the first point repeats at the end.
struct Polyline {
  std::vector<Point> pts;
  bool closed = false;
};
std::vector<Polyline> strokePolylines(const Path& path) {
  std::vector<Polyline> out;
  for (auto& poly : path.flatten(0.1f)) {
    Polyline pl;
    for (Point p : poly)
      if (pl.pts.empty() || p != pl.pts.back()) pl.pts.push_back(p);
    // flatten() repeats the first point at the end of a closed subpath.
    pl.closed = poly.size() > 2 && poly.front() == poly.back();
    if (pl.closed && pl.pts.size() > 1 && pl.pts.front() == pl.pts.back()) pl.pts.pop_back();
    if (!pl.pts.empty()) out.push_back(std::move(pl));
  }
  return out;
}
}  // namespace

Rect Path::strokeBounds(const StrokeStyle& style) const {
  if (elements_.empty() || !(style.width > 0)) return Rect();
  const float hw = style.width / 2;
  Bounds acc;
  auto box = [&](Point p) {
    acc.add(Point(p.x - hw, p.y - hw));
    acc.add(Point(p.x + hw, p.y + hw));
  };
  for (const Polyline& pl : strokePolylines(*this)) {
    const auto& v = pl.pts;
    size_t n = v.size();
    if (n == 1) {
      if (style.cap != LineCap::Butt) box(v[0]);
      continue;
    }
    auto dir = [&](size_t i, size_t j) {
      float l = dist(v[i], v[j]);
      return Point((v[j].x - v[i].x) / l, (v[j].y - v[i].y) / l);
    };
    size_t segs = pl.closed ? n : n - 1;
    for (size_t i = 0; i < segs; ++i) {
      size_t j = (i + 1) % n;
      Point d = dir(i, j), nrm(-d.y * hw, d.x * hw);
      for (Point p : {v[i], v[j]}) {
        acc.add(Point(p.x + nrm.x, p.y + nrm.y));
        acc.add(Point(p.x - nrm.x, p.y - nrm.y));
      }
    }
    // Joins.
    size_t firstJoin = pl.closed ? 0 : 1, lastJoin = pl.closed ? n : n - 1;
    for (size_t i = firstJoin; i < lastJoin; ++i) {
      size_t prev = (i + n - 1) % n, next = (i + 1) % n;
      Point d0 = dir(prev, i), d1 = dir(i, next);
      if (style.join == LineJoin::Round) {
        box(v[i]);
      } else if (style.join == LineJoin::Miter) {
        float dot = d0.x * d1.x + d0.y * d1.y;
        if (1 + dot > 1e-6f && std::sqrt(2 / (1 + dot)) <= style.miterLimit) {
          // Tip of the miter on either side: centre +- (u0 + u1) * hw / (1 + dot) with u the unit normals.
          Point u0(-d0.y, d0.x), u1(-d1.y, d1.x);
          float k = hw / (1 + dot);
          acc.add(Point(v[i].x + (u0.x + u1.x) * k, v[i].y + (u0.y + u1.y) * k));
          acc.add(Point(v[i].x - (u0.x + u1.x) * k, v[i].y - (u0.y + u1.y) * k));
        }
      }
    }
    // Caps.
    if (!pl.closed) {
      if (style.cap == LineCap::Round) {
        box(v.front());
        box(v.back());
      } else if (style.cap == LineCap::Square) {
        Point d0 = dir(0, 1), d1 = dir(n - 2, n - 1);
        for (auto [p, d] : {std::pair<Point, Point>{v.front(), Point(-d0.x, -d0.y)}, {v.back(), d1}}) {
          Point nrm(-d.y * hw, d.x * hw);
          acc.add(Point(p.x + d.x * hw + nrm.x, p.y + d.y * hw + nrm.y));
          acc.add(Point(p.x + d.x * hw - nrm.x, p.y + d.y * hw - nrm.y));
        }
      }
    }
  }
  return acc.rect();
}

bool Path::containsStroke(Point p, const StrokeStyle& style) const {
  if (!finite(p) || !(style.width > 0)) return false;
  const float hw = style.width / 2;
  for (const Polyline& pl : strokePolylines(*this)) {
    const auto& v = pl.pts;
    size_t n = v.size();
    if (n == 1) {
      if (style.cap == LineCap::Round && dist(p, v[0]) <= hw) return true;
      if (style.cap == LineCap::Square && std::fabs(p.x - v[0].x) <= hw && std::fabs(p.y - v[0].y) <= hw) return true;
      continue;
    }
    size_t segs = pl.closed ? n : n - 1;
    for (size_t i = 0; i < segs; ++i) {
      Point a = v[i], b = v[(i + 1) % n];
      float len = dist(a, b);
      Point d((b.x - a.x) / len, (b.y - a.y) / len);
      float along = (p.x - a.x) * d.x + (p.y - a.y) * d.y;
      float across = std::fabs(-(p.x - a.x) * d.y + (p.y - a.y) * d.x);
      if (across <= hw && along >= 0 && along <= len) return true;
      bool startIsEnd = !pl.closed && i == 0, endIsEnd = !pl.closed && i + 1 == segs;
      // Vertices: joins (tested as round) and caps.
      if (!startIsEnd && dist(p, a) <= hw) return true;
      if (!endIsEnd && dist(p, b) <= hw) return true;
      if (startIsEnd) {
        if (style.cap == LineCap::Round && dist(p, a) <= hw) return true;
        if (style.cap == LineCap::Square && along >= -hw && along <= 0 && across <= hw) return true;
      }
      if (endIsEnd) {
        if (style.cap == LineCap::Round && dist(p, b) <= hw) return true;
        if (style.cap == LineCap::Square && along >= len && along <= len + hw && across <= hw) return true;
      }
    }
  }
  return false;
}

std::optional<Rect> Path::asRect() const {
  size_t n = elements_.size();
  if (n < 4 || elements_[0].verb != Verb::Move) return std::nullopt;
  std::vector<Point> pts{elements_[0].points[0]};
  size_t i = 1;
  for (; i < n && elements_[i].verb == Verb::Line; ++i) pts.push_back(elements_[i].points[0]);
  if (i < n && elements_[i].verb == Verb::Close) ++i;
  if (i != n) return std::nullopt;
  if (pts.size() == 5 && pts[4] == pts[0]) pts.pop_back();
  if (pts.size() != 4) return std::nullopt;
  bool horizFirst = pts[0].y == pts[1].y && pts[1].x == pts[2].x && pts[2].y == pts[3].y && pts[3].x == pts[0].x;
  bool vertFirst = pts[0].x == pts[1].x && pts[1].y == pts[2].y && pts[2].x == pts[3].x && pts[3].y == pts[0].y;
  if (!horizFirst && !vertFirst) return std::nullopt;
  float l = std::min(pts[0].x, pts[2].x), r = std::max(pts[0].x, pts[2].x);
  float t = std::min(pts[0].y, pts[2].y), b = std::max(pts[0].y, pts[2].y);
  if (!(r > l) || !(b > t)) return std::nullopt;
  return Rect::fromEdges(l, t, r, b);
}

// --- SVG path data -----------------------------------------------------------------------------------------

namespace {
struct SvgScanner {
  std::string_view s;
  size_t i = 0;
  bool eof() const { return i >= s.size(); }
  static bool isWs(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
  static bool isDigit(char c) { return c >= '0' && c <= '9'; }
  void skipWs() {
    while (i < s.size() && isWs(s[i])) ++i;
  }
  // comma-wsp: whitespace with at most one comma (SVG 2 §9.3.9).
  void skipSeparator() {
    skipWs();
    if (i < s.size() && s[i] == ',') {
      ++i;
      skipWs();
    }
  }
  // SVG 2 §9.3.9 `number`: sign? (digits [. digits*] | . digits+) ([eE] sign? digits+)?
  bool number(double& out) {
    size_t j = i;
    bool neg = false;
    if (j < s.size() && (s[j] == '+' || s[j] == '-')) neg = s[j++] == '-';
    double v = 0;
    int digits = 0, exp10 = 0;
    auto take = [&](int d, bool frac) {
      if (v < 1e17) {
        v = v * 10 + d;
        if (frac) --exp10;
      } else if (!frac) {
        ++exp10;
      }
    };
    while (j < s.size() && isDigit(s[j])) {
      take(s[j++] - '0', false);
      ++digits;
    }
    if (j < s.size() && s[j] == '.') {
      size_t k = j + 1;
      int frac = 0;
      while (k < s.size() && isDigit(s[k])) {
        take(s[k++] - '0', true);
        ++frac;
      }
      if (digits == 0 && frac == 0) return false;
      digits += frac;
      j = k;
    }
    if (digits == 0) return false;
    if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
      size_t k = j + 1;
      bool eneg = false;
      if (k < s.size() && (s[k] == '+' || s[k] == '-')) eneg = s[k++] == '-';
      if (k < s.size() && isDigit(s[k])) {
        int e = 0;
        while (k < s.size() && isDigit(s[k])) {
          if (e < 10000) e = e * 10 + (s[k] - '0');
          ++k;
        }
        exp10 += eneg ? -e : e;
        j = k;
      }
    }
    exp10 = std::clamp(exp10, -400, 400);
    double value = exp10 < 0 ? v / std::pow(10.0, -exp10) : v * std::pow(10.0, exp10);
    if (!std::isfinite(value)) return false;
    out = neg ? -value : value;
    i = j;
    return true;
  }
  bool flag(bool& out) {
    if (i < s.size() && (s[i] == '0' || s[i] == '1')) {
      out = s[i++] == '1';
      return true;
    }
    return false;
  }
};
}  // namespace

bool Path::parseSvgPathData(std::string_view d) {
  SvgScanner sc{d};
  sc.skipWs();
  char cmd = 0, prev = 0;
  Point cur = hasCurrent_ ? current_ : Point(), start = cur, lastCtrl = cur;
  bool firstCommand = true;
  auto fl = [](double v) { return static_cast<float>(v); };
  while (!sc.eof()) {
    char c = d[sc.i];
    bool explicitCmd = std::isalpha(static_cast<unsigned char>(c)) != 0;
    if (explicitCmd) {
      if (!std::strchr("MmLlHhVvCcSsQqTtAaZz", c)) return false;
      ++sc.i;
      cmd = c;
    } else {
      // Implicit repetition of the previous command; a moveto repeats as a lineto (SVG 2 §9.3.3).
      if (cmd == 0 || cmd == 'Z' || cmd == 'z') return false;
      if (cmd == 'M') cmd = 'L';
      else if (cmd == 'm') cmd = 'l';
    }
    if (firstCommand && cmd != 'M' && cmd != 'm') return false;
    firstCommand = false;
    sc.skipWs();
    const bool rel = cmd >= 'a';
    const char up = static_cast<char>(rel ? cmd - 32 : cmd);
    double a[7];
    int nargs = up == 'M' || up == 'L' || up == 'T' ? 2 : up == 'H' || up == 'V' ? 1 : up == 'C' ? 6 : up == 'S' || up == 'Q' ? 4 : up == 'A' ? 7 : 0;
    if (up == 'Z') {
      close();
      cur = start;
      prev = 'Z';
      sc.skipWs();
      continue;
    }
    for (int k = 0; k < nargs; ++k) {
      if (k > 0) sc.skipSeparator();
      bool ok;
      if (up == 'A' && (k == 3 || k == 4)) {
        bool f;
        ok = sc.flag(f);
        a[k] = f ? 1 : 0;
      } else {
        ok = sc.number(a[k]);
      }
      if (!ok) return false;
    }
    sc.skipWs();
    if (!sc.eof() && d[sc.i] == ',') return false;  // a comma is only valid between numbers
    Point base = rel ? cur : Point(0, 0);
    switch (up) {
      case 'M': {
        Point p(base.x + fl(a[0]), base.y + fl(a[1]));
        moveTo(p);
        cur = start = p;
        break;
      }
      case 'L': {
        Point p(base.x + fl(a[0]), base.y + fl(a[1]));
        lineTo(p);
        cur = p;
        break;
      }
      case 'H': {
        Point p(rel ? cur.x + fl(a[0]) : fl(a[0]), cur.y);
        lineTo(p);
        cur = p;
        break;
      }
      case 'V': {
        Point p(cur.x, rel ? cur.y + fl(a[0]) : fl(a[0]));
        lineTo(p);
        cur = p;
        break;
      }
      case 'C': {
        Point c1(base.x + fl(a[0]), base.y + fl(a[1])), c2(base.x + fl(a[2]), base.y + fl(a[3])), p(base.x + fl(a[4]), base.y + fl(a[5]));
        cubicTo(c1, c2, p);
        lastCtrl = c2;
        cur = p;
        break;
      }
      case 'S': {
        Point c1 = (prev == 'C' || prev == 'S') ? Point(2 * cur.x - lastCtrl.x, 2 * cur.y - lastCtrl.y) : cur;
        Point c2(base.x + fl(a[0]), base.y + fl(a[1])), p(base.x + fl(a[2]), base.y + fl(a[3]));
        cubicTo(c1, c2, p);
        lastCtrl = c2;
        cur = p;
        break;
      }
      case 'Q': {
        Point c1(base.x + fl(a[0]), base.y + fl(a[1])), p(base.x + fl(a[2]), base.y + fl(a[3]));
        quadTo(c1, p);
        lastCtrl = c1;
        cur = p;
        break;
      }
      case 'T': {
        Point c1 = (prev == 'Q' || prev == 'T') ? Point(2 * cur.x - lastCtrl.x, 2 * cur.y - lastCtrl.y) : cur;
        Point p(base.x + fl(a[0]), base.y + fl(a[1]));
        quadTo(c1, p);
        lastCtrl = c1;
        cur = p;
        break;
      }
      case 'A': {
        Point p(base.x + fl(a[5]), base.y + fl(a[6]));
        arcTo(Size(fl(a[0]), fl(a[1])), fl(a[2]), a[3] != 0, a[4] != 0, p);
        cur = p;
        break;
      }
    }
    prev = up;
  }
  return true;
}

std::string Path::toSvgPathData() const {
  std::string out;
  auto num = [&](float v) {
    char buf[40];
    for (int prec = 1; prec <= 9; ++prec) {
      std::snprintf(buf, sizeof buf, "%.*g", prec, static_cast<double>(v));
      if (std::strtof(buf, nullptr) == v) break;
    }
    out += buf;
  };
  auto pt = [&](Point p) {
    out += ' ';
    num(p.x);
    out += ' ';
    num(p.y);
  };
  for (const Element& e : elements_) {
    if (!out.empty()) out += ' ';
    switch (e.verb) {
      case Verb::Move: out += 'M'; pt(e.points[0]); break;
      case Verb::Line: out += 'L'; pt(e.points[0]); break;
      case Verb::Quad: out += 'Q'; pt(e.points[0]); pt(e.points[1]); break;
      case Verb::Cubic: out += 'C'; pt(e.points[0]); pt(e.points[1]); pt(e.points[2]); break;
      case Verb::Close: out += 'Z'; break;
    }
  }
  return out;
}

// --- cpp_canvas interop ------------------------------------------------------------------------------------

void Path::appendToPath2D(::Path2D& out) const {
  bool afterClose = false;
  Point start;
  for (const Element& e : elements_) {
    // cpp_canvas drops a segment that follows closePath() without a moveTo (capabilities §4.5b).
    if (afterClose && e.verb != Verb::Move && e.verb != Verb::Close) out.moveTo(start.x, start.y);
    afterClose = e.verb == Verb::Close;
    switch (e.verb) {
      case Verb::Move:
        start = e.points[0];
        out.moveTo(e.points[0].x, e.points[0].y);
        break;
      case Verb::Line: out.lineTo(e.points[0].x, e.points[0].y); break;
      case Verb::Quad: out.quadraticCurveTo(e.points[0].x, e.points[0].y, e.points[1].x, e.points[1].y); break;
      case Verb::Cubic:
        out.bezierCurveTo(e.points[0].x, e.points[0].y, e.points[1].x, e.points[1].y, e.points[2].x, e.points[2].y);
        break;
      case Verb::Close: out.closePath(); break;
    }
  }
}

::Path2D Path::toPath2D() const {
  ::Path2D p;
  appendToPath2D(p);
  return p;
}

// --- exact-area coverage rasteriser ---------------------------------------------------------------------------

namespace {
// Signed-area accumulation (Raph Levien's font-rs / stb_truetype v2): every edge adds, for each pixel row it
// crosses, the exact area it sweeps to the right of the edge into a buffer; a running sum along the row then gives
// the covered fraction of every pixel. Coordinates are relative to the mask origin.
class Accumulator {
 public:
  Accumulator(int w, int h) : w_(w), h_(h), stride_(w + 2), a_(static_cast<size_t>(w + 2) * h, 0.f) {}

  void line(double x0, double y0, double x1, double y1) {
    if (!(std::isfinite(x0) && std::isfinite(y0) && std::isfinite(x1) && std::isfinite(y1)) || y0 == y1) return;
    dir_ = 1.f;
    if (y0 > y1) {
      std::swap(x0, x1);
      std::swap(y0, y1);
      dir_ = -1.f;
    }
    if (y1 <= 0 || y0 >= h_) return;
    double dxdy = (x1 - x0) / (y1 - y0);
    double xa = x0, ya = y0, xb = x1, yb = y1;
    if (ya < 0) {
      xa = x0 - y0 * dxdy;
      ya = 0;
    }
    if (yb > h_) {
      xb = x0 + (h_ - y0) * dxdy;
      yb = h_;
    }
    clipX(xa, ya, xb, yb);
  }

  void resolve(FillRule rule, CoverageMask& out) const {
    out.alpha.resize(static_cast<size_t>(w_) * h_);
    bool allFull = true;
    for (int y = 0; y < h_; ++y) {
      const float* row = &a_[static_cast<size_t>(y) * stride_];
      uint8_t* dst = &out.alpha[static_cast<size_t>(y) * w_];
      float acc = 0;
      for (int x = 0; x < w_; ++x) {
        acc += row[x];
        float v = std::fabs(acc);
        if (rule == FillRule::EvenOdd) {
          v = std::fmod(v, 2.f);
          if (v > 1) v = 2 - v;
        } else if (v > 1) {
          v = 1;
        }
        uint8_t q = static_cast<uint8_t>(v * 255.f + 0.5f);
        dst[x] = q;
        allFull &= q == 255;
      }
    }
    if (allFull) {
      out.alpha.clear();
      out.full = true;
    }
  }

 private:
  // Splits an edge (ya < yb, y already inside the mask) at x = 0 and x = w: parts left of the mask act as a vertical
  // edge at x = 0 (they still cover everything to their right), parts beyond the right edge cover nothing.
  void clipX(double xa, double ya, double xb, double yb) {
    const double W = w_;
    if (xa <= 0 && xb <= 0) return inside(0, ya, 0, yb);
    if (xa >= W && xb >= W) return inside(W, ya, W, yb);
    if (xa >= 0 && xa <= W && xb >= 0 && xb <= W) return inside(xa, ya, xb, yb);
    double dxdy = (xb - xa) / (yb - ya);
    if (xa < 0 || xb < 0) {
      double yc = std::clamp(ya + (0 - xa) / dxdy, ya, yb);
      if (xa < 0) {
        clipX(0, ya, 0, yc);
        clipX(0, yc, xb, yb);
      } else {
        clipX(xa, ya, 0, yc);
        clipX(0, yc, 0, yb);
      }
      return;
    }
    double yc = std::clamp(ya + (W - xa) / dxdy, ya, yb);
    if (xa > W) {
      clipX(W, ya, W, yc);
      clipX(W, yc, xb, yb);
    } else {
      clipX(xa, ya, W, yc);
      clipX(W, yc, W, yb);
    }
  }

  void inside(double x0, double y0, double x1, double y1) {
    if (y0 >= y1) return;
    double dxdy = (x1 - x0) / (y1 - y0);
    const double W = w_;
    double x = std::clamp(x0, 0.0, W);
    int ystart = std::max(0, static_cast<int>(y0));
    int yend = std::min(h_, static_cast<int>(std::ceil(y1)));
    for (int y = ystart; y < yend; ++y) {
      float* row = &a_[static_cast<size_t>(y) * stride_];
      double dy = std::min<double>(y + 1, y1) - std::max<double>(y, y0);
      // Rounding in the running x must never leave the mask: an edge split at x = 0 or x = w can drift by an ulp.
      double xnext = std::clamp(x + dxdy * dy, 0.0, W);
      float d = static_cast<float>(dy) * dir_;
      double xl = std::min(x, xnext), xr = std::max(x, xnext);
      double xlf = std::floor(xl);
      int xi0 = static_cast<int>(xlf);
      int xi1 = static_cast<int>(std::ceil(xr));
      if (xi1 <= xi0 + 1) {
        float xmf = static_cast<float>(0.5 * (x + xnext) - xlf);
        row[xi0] += d - d * xmf;
        row[xi0 + 1] += d * xmf;
      } else {
        float s = static_cast<float>(1.0 / (xr - xl));
        float x0f = static_cast<float>(xl - xlf);
        float a0 = 0.5f * s * (1 - x0f) * (1 - x0f);
        float x1f = static_cast<float>(xr - std::ceil(xr) + 1);
        float am = 0.5f * s * x1f * x1f;
        row[xi0] += d * a0;
        if (xi1 == xi0 + 2) {
          row[xi0 + 1] += d * (1 - a0 - am);
        } else {
          float a1 = s * (1.5f - x0f);
          row[xi0 + 1] += d * (a1 - a0);
          for (int xi = xi0 + 2; xi < xi1 - 1; ++xi) row[xi] += d * s;
          float a2 = a1 + static_cast<float>(xi1 - xi0 - 3) * s;
          row[xi1 - 1] += d * (1 - a2 - am);
        }
        row[xi1] += d * am;
      }
      x = xnext;
    }
  }

  int w_, h_, stride_;
  float dir_ = 1.f;
  std::vector<float> a_;
};
}  // namespace

CoverageMask rasterizeCoverage(const std::vector<std::vector<Point>>& polygons, FillRule rule, const IntRect& bounds) {
  CoverageMask out;
  if (bounds.isEmpty()) return out;
  double l = std::numeric_limits<double>::infinity(), t = l, r = -l, b = -l;
  for (const auto& poly : polygons)
    for (Point p : poly) {
      if (!finite(p)) continue;
      l = std::min<double>(l, p.x);
      r = std::max<double>(r, p.x);
      t = std::min<double>(t, p.y);
      b = std::max<double>(b, p.y);
    }
  if (!(l <= r) || !(t <= b)) return out;
  int x0 = static_cast<int>(std::clamp(std::floor(l), static_cast<double>(bounds.x), static_cast<double>(bounds.right())));
  int x1 = static_cast<int>(std::clamp(std::ceil(r), static_cast<double>(bounds.x), static_cast<double>(bounds.right())));
  int y0 = static_cast<int>(std::clamp(std::floor(t), static_cast<double>(bounds.y), static_cast<double>(bounds.bottom())));
  int y1 = static_cast<int>(std::clamp(std::ceil(b), static_cast<double>(bounds.y), static_cast<double>(bounds.bottom())));
  if (x1 <= x0 || y1 <= y0) return out;
  int w = x1 - x0, h = y1 - y0;
  if (static_cast<int64_t>(w + 2) * h > (int64_t{1} << 27)) return out;  // 512 MB of accumulators: refuse
  Accumulator acc(w, h);
  for (const auto& poly : polygons) {
    size_t n = poly.size();
    if (n < 2) continue;
    for (size_t i = 0; i < n; ++i) {
      Point p = poly[i], q = poly[(i + 1) % n];
      // In double: float coordinates made relative to different mask origins would round differently.
      acc.line(static_cast<double>(p.x) - x0, static_cast<double>(p.y) - y0, static_cast<double>(q.x) - x0, static_cast<double>(q.y) - y0);
    }
  }
  out.rect = IntRect(x0, y0, w, h);
  acc.resolve(rule, out);
  return out;
}

CoverageMask rasterizePath(const Path& path, const AffineTransform& transform, FillRule rule, const IntRect& bounds) {
  if (path.isEmpty()) return {};
  // The path is flattened and rasterized relative to a whole device pixel at its own top left, so a shape's coverage does not
  // depend on where on the surface it lands: moved by whole device pixels it gives the same mask moved (curve points computed
  // at large coordinates round differently). The interactive window's scroll blit relies on that.
  const Rect local = path.bounds();
  double minX = std::numeric_limits<double>::infinity(), minY = minX;
  for (int corner = 0; corner < 4; ++corner) {
    const double x = (corner & 1) ? static_cast<double>(local.x) + local.width : local.x;
    const double y = (corner & 2) ? static_cast<double>(local.y) + local.height : local.y;
    minX = std::min(minX, transform.a * x + transform.c * y + transform.e);
    minY = std::min(minY, transform.b * x + transform.d * y + transform.f);
  }
  if (!std::isfinite(minX) || !std::isfinite(minY) || std::fabs(minX) > 1e7 || std::fabs(minY) > 1e7)
    return rasterizeCoverage(path.transformed(transform).flatten(0.1f), rule, bounds);
  const int ox = static_cast<int>(std::floor(minX)), oy = static_cast<int>(std::floor(minY));
  CoverageMask mask = rasterizeCoverage(path.transformed(AffineTransform::translation(-ox, -oy) * transform).flatten(0.1f), rule,
                                        IntRect(bounds.x - ox, bounds.y - oy, bounds.width, bounds.height));
  mask.rect.x += ox;
  mask.rect.y += oy;
  return mask;
}

}  // namespace web::gfx
