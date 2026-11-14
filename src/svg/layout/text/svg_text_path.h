// Arc-length measurement of a textPath's path (SVG 2 §11.8.3 "Position on path", §9.4 path length): the point and
// tangent direction at a distance along the path, exact on the original lines and Bézier curves (Skia's
// SkContourMeasure, which Chrome uses, is what the probes compare against).
#pragma once

#include <vector>

#include "gfx/geometry.h"
#include "gfx/path.h"

namespace web::svg {

class SVGPathMeasure {
 public:
  explicit SVGPathMeasure(const gfx::Path& path);
  double length() const { return length_; }
  // The point at `distance` (clamped to [0, length()]) and the angle of the tangent there in radians; false for a
  // path of zero length. A moveto adds no length: the distance continues on the next subpath (SVG 2 §9.4).
  bool pointAndTangent(double distance, gfx::DoublePoint& point, double& angle) const;
  // The same path traversed backwards (textPath side="right", SVG 2 §11.8.2).
  static gfx::Path reversed(const gfx::Path& path);

 private:
  struct Segment {
    int order = 1;                        // 1 line, 2 quadratic, 3 cubic
    gfx::DoublePoint p[4];
    double start = 0, length = 0;
    std::vector<double> lengths;          // cumulative length at t = k / (lengths.size() - 1)
  };
  gfx::DoublePoint at(const Segment&, double t) const;
  gfx::DoublePoint derivative(const Segment&, double t) const;
  std::vector<Segment> segments_;
  double length_ = 0;
};

}  // namespace web::svg
