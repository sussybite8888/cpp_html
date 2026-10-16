#include "gfx/path.h"

#include <cmath>

#include "canvas.h"

namespace web::gfx {

void Path::moveTo(Point p) {
  elements_.push_back({Verb::Move, {p, {}, {}}});
  current_ = start_ = p;
  hasCurrent_ = true;
}

void Path::lineTo(Point p) {
  if (!hasCurrent_) moveTo(p);
  elements_.push_back({Verb::Line, {p, {}, {}}});
  current_ = p;
}

void Path::quadTo(Point c, Point end) {
  if (!hasCurrent_) moveTo(c);
  elements_.push_back({Verb::Quad, {c, end, {}}});
  current_ = end;
}

void Path::cubicTo(Point c1, Point c2, Point end) {
  if (!hasCurrent_) moveTo(c1);
  elements_.push_back({Verb::Cubic, {c1, c2, end}});
  current_ = end;
}

void Path::close() {
  if (!hasCurrent_) return;
  elements_.push_back({Verb::Close, {}});
  current_ = start_;
}

namespace {
constexpr float kKappa = 0.5522847498f;  // 4/3*(sqrt(2)-1)

// Appends an elliptical arc (center parameterization) as cubics; angles in radians.
void appendArc(Path& path, Point center, Size radii, float rotation, float a0, float sweep, bool lineToStart) {
  int segments = std::max(1, static_cast<int>(std::ceil(std::fabs(sweep) / (3.14159265f / 2) - 1e-5f)));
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
  constexpr float kTau = 6.283185307f;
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
  appendArc(*this, center, radii, rotation, a0, sweep, hasCurrent_);
}

void Path::arcTo(Size radii, float xAxisRotationDegrees, bool largeArc, bool sweep, Point end) {
  // SVG implementation notes F.6.5: endpoint to center parameterization.
  if (!hasCurrent_) {
    moveTo(end);
    return;
  }
  Point p0 = current_;
  if (p0 == end) return;
  float rx = std::fabs(radii.width), ry = std::fabs(radii.height);
  if (rx == 0 || ry == 0) {
    lineTo(end);
    return;
  }
  float phi = xAxisRotationDegrees * 3.14159265f / 180;
  float cp = std::cos(phi), sp = std::sin(phi);
  float dx2 = (p0.x - end.x) / 2, dy2 = (p0.y - end.y) / 2;
  float x1 = cp * dx2 + sp * dy2, y1 = -sp * dx2 + cp * dy2;
  float lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
  if (lambda > 1) {
    float s = std::sqrt(lambda);
    rx *= s;
    ry *= s;
  }
  float num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
  float den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
  float coef = (largeArc != sweep ? 1.f : -1.f) * std::sqrt(std::max(0.f, num / den));
  float cx1 = coef * rx * y1 / ry, cy1 = -coef * ry * x1 / rx;
  float cx = cp * cx1 - sp * cy1 + (p0.x + end.x) / 2, cy = sp * cx1 + cp * cy1 + (p0.y + end.y) / 2;
  auto angle = [](float ux, float uy, float vx, float vy) {
    float dot = ux * vx + uy * vy, len = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
    float a = std::acos(std::max(-1.f, std::min(1.f, dot / len)));
    return (ux * vy - uy * vx < 0) ? -a : a;
  };
  float theta1 = angle(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry);
  float dtheta = angle((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
  constexpr float kTau = 6.283185307f;
  if (!sweep && dtheta > 0) dtheta -= kTau;
  else if (sweep && dtheta < 0) dtheta += kTau;
  appendArc(*this, Point(cx, cy), Size(rx, ry), phi, theta1, dtheta, false);
  current_ = end;
}

void Path::addRect(const Rect& r) {
  moveTo(Point(r.x, r.y));
  lineTo(Point(r.right(), r.y));
  lineTo(Point(r.right(), r.bottom()));
  lineTo(Point(r.x, r.bottom()));
  close();
}

void Path::addRoundedRect(const RoundedRect& rr) {
  if (!rr.isRounded()) {
    addRect(rr.rect);
    return;
  }
  const Rect& r = rr.rect;
  auto corner = [&](Point p, Size rad, Point c1dir, Point c2dir, Point end) {
    // Quarter ellipse from p to end with control points along the tangents.
    cubicTo(Point(p.x + c1dir.x * rad.width * kKappa, p.y + c1dir.y * rad.height * kKappa),
            Point(end.x + c2dir.x * rad.width * kKappa, end.y + c2dir.y * rad.height * kKappa), end);
  };
  moveTo(Point(r.x + rr.topLeft.width, r.y));
  lineTo(Point(r.right() - rr.topRight.width, r.y));
  corner(current_, rr.topRight, Point(1, 0), Point(0, -1), Point(r.right(), r.y + rr.topRight.height));
  lineTo(Point(r.right(), r.bottom() - rr.bottomRight.height));
  corner(current_, rr.bottomRight, Point(0, 1), Point(1, 0), Point(r.right() - rr.bottomRight.width, r.bottom()));
  lineTo(Point(r.x + rr.bottomLeft.width, r.bottom()));
  corner(current_, rr.bottomLeft, Point(-1, 0), Point(0, 1), Point(r.x, r.bottom() - rr.bottomLeft.height));
  lineTo(Point(r.x, r.y + rr.topLeft.height));
  corner(current_, rr.topLeft, Point(0, -1), Point(-1, 0), Point(r.x + rr.topLeft.width, r.y));
  close();
}

void Path::addEllipse(const Rect& b) {
  Point c = b.center();
  Size rad(b.width / 2, b.height / 2);
  moveTo(Point(c.x + rad.width, c.y));
  appendArc(*this, c, rad, 0, 0, 6.283185307f, false);
  close();
}

void Path::addPath(const Path& other, const AffineTransform& t) {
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

Rect Path::bounds() const {
  bool any = false;
  float l = 0, tp = 0, r = 0, b = 0;
  auto add = [&](Point p) {
    if (!any) {
      l = r = p.x;
      tp = b = p.y;
      any = true;
    } else {
      l = std::min(l, p.x);
      r = std::max(r, p.x);
      tp = std::min(tp, p.y);
      b = std::max(b, p.y);
    }
  };
  for (const Element& e : elements_) {
    int n = e.verb == Verb::Move || e.verb == Verb::Line ? 1 : e.verb == Verb::Quad ? 2 : e.verb == Verb::Cubic ? 3 : 0;
    for (int i = 0; i < n; ++i) add(e.points[i]);
  }
  return any ? Rect::fromEdges(l, tp, r, b) : Rect();
}

std::vector<std::vector<Point>> Path::flatten(float tolerance) const {
  std::vector<std::vector<Point>> out;
  std::vector<Point>* cur = nullptr;
  Point last;
  auto start = [&](Point p) {
    out.emplace_back();
    cur = &out.back();
    cur->push_back(p);
    last = p;
  };
  for (const Element& e : elements_) {
    switch (e.verb) {
      case Verb::Move: start(e.points[0]); break;
      case Verb::Line:
        if (!cur) start(last);
        cur->push_back(e.points[0]);
        last = e.points[0];
        break;
      case Verb::Quad:
      case Verb::Cubic: {
        if (!cur) start(last);
        Point p0 = last, p1 = e.points[0], p2 = e.points[1], p3 = e.points[2];
        if (e.verb == Verb::Quad) {
          // Elevate quad to cubic.
          Point q1 = e.points[0], q2 = e.points[1];
          p1 = Point(p0.x + 2.f / 3 * (q1.x - p0.x), p0.y + 2.f / 3 * (q1.y - p0.y));
          p2 = Point(q2.x + 2.f / 3 * (q1.x - q2.x), q2.y + 2.f / 3 * (q1.y - q2.y));
          p3 = q2;
        }
        float dd = std::hypot(p1.x - p0.x, p1.y - p0.y) + std::hypot(p2.x - p1.x, p2.y - p1.y) + std::hypot(p3.x - p2.x, p3.y - p2.y);
        int n = std::max(1, std::min(256, static_cast<int>(std::ceil(std::sqrt(dd / tolerance * 0.5f)))));
        for (int i = 1; i <= n; ++i) {
          float t = static_cast<float>(i) / n, u = 1 - t;
          float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
          cur->push_back(Point(a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y));
        }
        last = p3;
        break;
      }
      case Verb::Close:
        if (cur && !cur->empty()) {
          cur->push_back(cur->front());
          last = cur->front();
        }
        cur = nullptr;
        break;
    }
  }
  return out;
}

bool Path::contains(Point p, FillRule rule) const {
  int winding = 0, crossings = 0;
  for (const auto& poly : flatten(0.5f)) {
    size_t n = poly.size();
    for (size_t i = 0; i + 1 < n; ++i) {
      Point a = poly[i], b = poly[i + 1];
      if ((a.y > p.y) == (b.y > p.y)) continue;
      float x = a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y);
      if (p.x < x) {
        ++crossings;
        winding += b.y > a.y ? 1 : -1;
      }
    }
    // Implicitly close open contours.
    if (n > 1 && poly.front() != poly.back()) {
      Point a = poly.back(), b = poly.front();
      if ((a.y > p.y) != (b.y > p.y)) {
        float x = a.x + (p.y - a.y) * (b.x - a.x) / (b.y - a.y);
        if (p.x < x) {
          ++crossings;
          winding += b.y > a.y ? 1 : -1;
        }
      }
    }
  }
  return rule == FillRule::EvenOdd ? (crossings & 1) != 0 : winding != 0;
}

Rect Path::strokeBounds(const StrokeStyle& style) const {
  float pad = style.width / 2 * (style.join == LineJoin::Miter ? style.miterLimit : 1.f);
  return bounds().inflated(pad, pad);
}

// SVG path data parsing is part of the svg package; the stub rejects input.
bool Path::parseSvgPathData(std::string_view) { return false; }
std::string Path::toSvgPathData() const { return std::string(); }

void Path::appendToPath2D(::Path2D& out) const {
  for (const Element& e : elements_) {
    switch (e.verb) {
      case Verb::Move: out.moveTo(e.points[0].x, e.points[0].y); break;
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

}  // namespace web::gfx
