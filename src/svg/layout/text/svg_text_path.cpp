// SVGPathMeasure (svg_text_path.h).
#include "svg/layout/text/svg_text_path.h"

#include <algorithm>
#include <cmath>

namespace web::svg {
namespace {

gfx::DoublePoint dp(gfx::Point p) { return {p.x, p.y}; }

double dist(gfx::DoublePoint a, gfx::DoublePoint b) { return std::hypot(b.x - a.x, b.y - a.y); }

// Hostile paths stay bounded: at most this many curve samples in total.
constexpr size_t kMaxSamples = 1 << 20;

}  // namespace

gfx::DoublePoint SVGPathMeasure::at(const Segment& s, double t) const {
  const double u = 1 - t;
  switch (s.order) {
    case 2:
      return {u * u * s.p[0].x + 2 * u * t * s.p[1].x + t * t * s.p[2].x, u * u * s.p[0].y + 2 * u * t * s.p[1].y + t * t * s.p[2].y};
    case 3:
      return {u * u * u * s.p[0].x + 3 * u * u * t * s.p[1].x + 3 * u * t * t * s.p[2].x + t * t * t * s.p[3].x,
              u * u * u * s.p[0].y + 3 * u * u * t * s.p[1].y + 3 * u * t * t * s.p[2].y + t * t * t * s.p[3].y};
    default:
      return {s.p[0].x + (s.p[1].x - s.p[0].x) * t, s.p[0].y + (s.p[1].y - s.p[0].y) * t};
  }
}

gfx::DoublePoint SVGPathMeasure::derivative(const Segment& s, double t) const {
  const double u = 1 - t;
  switch (s.order) {
    case 2:
      return {2 * u * (s.p[1].x - s.p[0].x) + 2 * t * (s.p[2].x - s.p[1].x), 2 * u * (s.p[1].y - s.p[0].y) + 2 * t * (s.p[2].y - s.p[1].y)};
    case 3:
      return {3 * u * u * (s.p[1].x - s.p[0].x) + 6 * u * t * (s.p[2].x - s.p[1].x) + 3 * t * t * (s.p[3].x - s.p[2].x),
              3 * u * u * (s.p[1].y - s.p[0].y) + 6 * u * t * (s.p[2].y - s.p[1].y) + 3 * t * t * (s.p[3].y - s.p[2].y)};
    default:
      return {s.p[1].x - s.p[0].x, s.p[1].y - s.p[0].y};
  }
}

SVGPathMeasure::SVGPathMeasure(const gfx::Path& path) {
  gfx::DoublePoint current, subpathStart;
  bool open = false;
  size_t samples = 0;
  auto add = [&](Segment s) {
    if (s.order == 1) {
      s.length = dist(s.p[0], s.p[1]);
    } else {
      // The control polygon bounds the curve's length; sample finely enough that the chords follow it (the sample
      // count grows with the polygon, as Skia's tolerance-driven subdivision does).
      double polygon = 0;
      for (int k = 0; k < s.order; ++k) polygon += dist(s.p[k], s.p[k + 1]);
      if (!std::isfinite(polygon)) return;
      const size_t n = std::clamp<size_t>(static_cast<size_t>(std::sqrt(std::max(polygon, 0.0)) * 8), 16, 1024);
      if (samples + n > kMaxSamples) return;
      samples += n;
      s.lengths.resize(n + 1);
      gfx::DoublePoint prev = s.p[0];
      double total = 0;
      for (size_t k = 1; k <= n; ++k) {
        gfx::DoublePoint q = at(s, static_cast<double>(k) / static_cast<double>(n));
        total += dist(prev, q);
        s.lengths[k] = total;
        prev = q;
      }
      s.length = total;
    }
    if (!std::isfinite(s.length)) return;
    s.start = length_;
    length_ += s.length;
    segments_.push_back(std::move(s));
  };
  for (const gfx::Path::Element& e : path.elements()) {
    Segment s;
    switch (e.verb) {
      case gfx::Path::Verb::Move:
        current = subpathStart = dp(e.points[0]);
        open = true;
        continue;
      case gfx::Path::Verb::Line:
        s.order = 1;
        s.p[0] = current;
        s.p[1] = dp(e.points[0]);
        current = s.p[1];
        break;
      case gfx::Path::Verb::Quad:
        s.order = 2;
        s.p[0] = current;
        s.p[1] = dp(e.points[0]);
        s.p[2] = dp(e.points[1]);
        current = s.p[2];
        break;
      case gfx::Path::Verb::Cubic:
        s.order = 3;
        s.p[0] = current;
        s.p[1] = dp(e.points[0]);
        s.p[2] = dp(e.points[1]);
        s.p[3] = dp(e.points[2]);
        current = s.p[3];
        break;
      case gfx::Path::Verb::Close:
        if (!open) continue;
        s.order = 1;
        s.p[0] = current;
        s.p[1] = subpathStart;
        current = subpathStart;
        break;
    }
    add(std::move(s));
  }
  if (!std::isfinite(length_)) {
    segments_.clear();
    length_ = 0;
  }
}

bool SVGPathMeasure::pointAndTangent(double distance, gfx::DoublePoint& point, double& angle) const {
  if (segments_.empty() || !(length_ > 0)) return false;
  distance = std::clamp(std::isfinite(distance) ? distance : 0.0, 0.0, length_);
  // The segment holding the distance; zero-length segments are skipped so the tangent is a real direction.
  auto it = std::upper_bound(segments_.begin(), segments_.end(), distance, [](double d, const Segment& s) { return d < s.start; });
  size_t index = it == segments_.begin() ? 0 : static_cast<size_t>(it - segments_.begin()) - 1;
  while (index + 1 < segments_.size() && (segments_[index].length <= 0 || distance > segments_[index].start + segments_[index].length))
    ++index;
  while (index > 0 && segments_[index].length <= 0) --index;
  const Segment& s = segments_[index];
  const double local = std::clamp(distance - s.start, 0.0, s.length);
  double t = s.length > 0 ? local / s.length : 0;
  if (s.order > 1 && s.length > 0) {
    // Invert the cumulative length table, then interpolate linearly between its samples.
    auto k = std::lower_bound(s.lengths.begin(), s.lengths.end(), local);
    size_t j = std::clamp<size_t>(static_cast<size_t>(k - s.lengths.begin()), 1, s.lengths.size() - 1);
    const double l0 = s.lengths[j - 1], l1 = s.lengths[j];
    const double f = l1 > l0 ? (local - l0) / (l1 - l0) : 0;
    t = (static_cast<double>(j - 1) + f) / static_cast<double>(s.lengths.size() - 1);
  }
  point = at(s, t);
  gfx::DoublePoint d = derivative(s, t);
  if (std::hypot(d.x, d.y) < 1e-12) {
    // A degenerate end (a control point on the end point): the chord's direction.
    gfx::DoublePoint a = at(s, std::max(0.0, t - 1e-3)), b = at(s, std::min(1.0, t + 1e-3));
    d = {b.x - a.x, b.y - a.y};
  }
  angle = std::atan2(d.y, d.x);
  return std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(angle);
}

gfx::Path SVGPathMeasure::reversed(const gfx::Path& path) {
  // Collect the subpaths as segment lists, then emit them last to first with every segment backwards.
  struct Piece {
    gfx::Path::Verb verb;
    gfx::Point a, c1, c2, b;  // from a to b
  };
  std::vector<std::vector<Piece>> subpaths;
  gfx::Point current, start;
  for (const gfx::Path::Element& e : path.elements()) {
    switch (e.verb) {
      case gfx::Path::Verb::Move:
        subpaths.emplace_back();
        current = start = e.points[0];
        continue;
      case gfx::Path::Verb::Line:
        if (subpaths.empty()) subpaths.emplace_back();
        subpaths.back().push_back({e.verb, current, {}, {}, e.points[0]});
        current = e.points[0];
        break;
      case gfx::Path::Verb::Quad:
        if (subpaths.empty()) subpaths.emplace_back();
        subpaths.back().push_back({e.verb, current, e.points[0], {}, e.points[1]});
        current = e.points[1];
        break;
      case gfx::Path::Verb::Cubic:
        if (subpaths.empty()) subpaths.emplace_back();
        subpaths.back().push_back({e.verb, current, e.points[0], e.points[1], e.points[2]});
        current = e.points[2];
        break;
      case gfx::Path::Verb::Close:
        if (subpaths.empty()) continue;
        subpaths.back().push_back({gfx::Path::Verb::Line, current, {}, {}, start});
        current = start;
        break;
    }
  }
  gfx::Path out;
  for (auto sp = subpaths.rbegin(); sp != subpaths.rend(); ++sp) {
    if (sp->empty()) continue;
    out.moveTo(sp->back().b);
    for (auto p = sp->rbegin(); p != sp->rend(); ++p) {
      switch (p->verb) {
        case gfx::Path::Verb::Quad: out.quadTo(p->c1, p->a); break;
        case gfx::Path::Verb::Cubic: out.cubicTo(p->c2, p->c1, p->a); break;
        default: out.lineTo(p->a); break;
      }
    }
  }
  return out;
}

}  // namespace web::svg
