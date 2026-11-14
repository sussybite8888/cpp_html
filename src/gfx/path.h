// gfx::Path: vector geometry for borders, clip-path, SVG, glyph outlines and
// canvas. Stores only moveTo/lineTo/quadTo/cubicTo/close so that it can be
// transformed exactly; arcs and rounded rects are converted to cubics on
// insertion. toPath2D() emits the cpp_canvas retained path for filling,
// stroking and clipping.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gfx/geometry.h"
#include "gfx/matrix.h"

class Path2D;  // cpp_canvas

namespace web::gfx {

enum class FillRule : uint8_t { NonZero, EvenOdd };
enum class LineCap : uint8_t { Butt, Round, Square };
enum class LineJoin : uint8_t { Miter, Round, Bevel };

struct StrokeStyle {
  float width = 1;
  LineCap cap = LineCap::Butt;
  LineJoin join = LineJoin::Miter;
  float miterLimit = 10;
  std::vector<float> dash;
  float dashOffset = 0;
};

class Path {
 public:
  enum class Verb : uint8_t { Move, Line, Quad, Cubic, Close };
  struct Element {
    Verb verb;
    Point points[3];  // Line: [0]; Quad: ctrl,[1] end; Cubic: c1,c2,end
    // Equal verbs and the points the verb uses (the unused slots are ignored).
    bool operator==(const Element& o) const {
      if (verb != o.verb) return false;
      int n = verb == Verb::Move || verb == Verb::Line ? 1 : verb == Verb::Quad ? 2 : verb == Verb::Cubic ? 3 : 0;
      for (int i = 0; i < n; ++i)
        if (!(points[i] == o.points[i])) return false;
      return true;
    }
  };

  Path() = default;
  bool isEmpty() const { return elements_.empty(); }
  const std::vector<Element>& elements() const { return elements_; }
  void clear() {
    elements_.clear();
    boundsValid_ = false;
  }

  void moveTo(Point p);
  void lineTo(Point p);
  void quadTo(Point control, Point end);
  void cubicTo(Point c1, Point c2, Point end);
  void close();
  // SVG elliptical arc (A command) converted to cubics.
  void arcTo(Size radii, float xAxisRotationDegrees, bool largeArc, bool sweep, Point end);
  // Canvas 2D arcTo(x1, y1, x2, y2, radius): the arc of `radius` tangent to the lines current->p1 and p1->p2 (HTML
  // §4.12.5.1.8 "arcTo"); a line to p1 when the points are collinear or the radius is zero.
  void arcToTangent(Point p1, Point p2, float radius);
  // Canvas-style arc around a center; angles in radians.
  void arc(Point center, float radius, float startAngle, float endAngle, bool anticlockwise);
  void ellipse(Point center, Size radii, float rotation, float startAngle, float endAngle, bool anticlockwise);
  void addRect(const Rect& r);
  void addRoundedRect(const RoundedRect& r);
  void addEllipse(const Rect& bounds);
  void addPath(const Path& other, const AffineTransform& transform = AffineTransform());
  Point currentPoint() const { return current_; }
  bool hasCurrentPoint() const { return hasCurrent_; }

  Path transformed(const AffineTransform& t) const;
  void transform(const AffineTransform& t);
  // Tight bounds of the geometry (curve extrema, not control points); empty for an empty path. Computed once and kept until
  // the path changes: a glyph outline is measured for every run that draws it, by paint, damage tracking and raster alike.
  Rect bounds() const;
  bool contains(Point p, FillRule rule = FillRule::NonZero) const;
  // Hit test against the stroke outline (Canvas isPointInStroke, SVG pointer-events: stroke): distance to the
  // flattened centre line within half the width, plus cap and join extents (miter joins are tested as round).
  bool containsStroke(Point p, const StrokeStyle& style) const;
  // Flattens curves to polylines with the given tolerance (device px): the number of segments per curve follows
  // Wang's bound for the curve's maximum second difference. A closed subpath ends with its first point again.
  // Non-finite points are dropped.
  std::vector<std::vector<Point>> flatten(float tolerance = 0.25f) const;
  // Bounds of the stroke outline: flattened segment quads plus miter tips (within the miter limit) and cap extents.
  Rect strokeBounds(const StrokeStyle& style) const;
  // The rectangle this path draws when it is a single axis-aligned rectangle (addRect, or four lines and close).
  std::optional<Rect> asRect() const;

  // Parses SVG 2 path data (§9.3, all of M m L l H h V v C c S s Q q T t A a Z z with implicit repeats, compact
  // numbers and arc flags); returns false on error, keeping the geometry up to the error as SVG error handling
  // prescribes (§9.5.4). The path is appended to; a parse starting with anything but a moveto yields nothing.
  bool parseSvgPathData(std::string_view d);
  // Absolute commands M L Q C Z with the shortest decimal form that round-trips a float; reparsing gives an
  // equal path.
  std::string toSvgPathData() const;

  // cpp_canvas interop.
  ::Path2D toPath2D() const;
  void appendToPath2D(::Path2D& out) const;

  bool operator==(const Path& o) const {
    return elements_ == o.elements_ && current_ == o.current_ && start_ == o.start_ && hasCurrent_ == o.hasCurrent_;
  }

  // True when every coordinate is finite (the rasteriser and clips skip paths that are not).
  bool isFinite() const;

 private:
  void resumeAfterClose();  // a segment after Close starts a new subpath at the previous start (HTML §4.12.5.1.2)
  Rect computeBounds() const;
  std::vector<Element> elements_;
  Point current_, start_;
  bool hasCurrent_ = false;
  // bounds() of elements_; every change to elements_ clears boundsValid_. Main thread only, like the rest of paint.
  mutable Rect boundsCache_;
  mutable bool boundsValid_ = false;
};

// Anti-aliased coverage of a filled shape: the exact-area method (signed-area accumulation, as in font-rs and
// stb_truetype v2) gives the exact fraction of every pixel the shape covers, where cpp_canvas's scan converter has
// only five vertical sub-scanlines (docs/cpp_canvas_capabilities.md §4.1).
struct CoverageMask {
  IntRect rect;                // device pixels described by `alpha`
  std::vector<uint8_t> alpha;  // rect.width * rect.height, row-major
  bool full = false;           // every pixel of `rect` is fully covered; `alpha` is empty
  bool isEmpty() const { return rect.isEmpty(); }
  uint8_t at(int x, int y) const {
    if (!rect.contains(IntPoint(x, y))) return 0;
    return full ? 255 : alpha[static_cast<size_t>(y - rect.y) * rect.width + (x - rect.x)];
  }
};

// Rasterises device-space polylines (each implicitly closed) clipped to `bounds`. Non-zero uses |winding| clamped
// to 1, even-odd folds the signed area into a triangle wave; both are exact for simple shapes and for overlaps
// whose edges do not cross inside one pixel. Returns an empty mask when nothing is covered. Inputs of any size or
// with non-finite coordinates are safe.
CoverageMask rasterizeCoverage(const std::vector<std::vector<Point>>& polygons, FillRule rule, const IntRect& bounds);
// Device-space coverage of `path` under `transform` (curves flattened at 0.1 device px).
CoverageMask rasterizePath(const Path& path, const AffineTransform& transform, FillRule rule, const IntRect& bounds);

}  // namespace web::gfx
