// gfx::Path: vector geometry for borders, clip-path, SVG, glyph outlines and
// canvas. Stores only moveTo/lineTo/quadTo/cubicTo/close so that it can be
// transformed exactly; arcs and rounded rects are converted to cubics on
// insertion. toPath2D() emits the cpp_canvas retained path for filling,
// stroking and clipping.
#pragma once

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
  };

  Path() = default;
  bool isEmpty() const { return elements_.empty(); }
  const std::vector<Element>& elements() const { return elements_; }
  void clear() { elements_.clear(); }

  void moveTo(Point p);
  void lineTo(Point p);
  void quadTo(Point control, Point end);
  void cubicTo(Point c1, Point c2, Point end);
  void close();
  // SVG elliptical arc (A command) converted to cubics.
  void arcTo(Size radii, float xAxisRotationDegrees, bool largeArc, bool sweep, Point end);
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
  Rect bounds() const;  // tight bounds of the flattened geometry (control points for curves: conservative)
  bool contains(Point p, FillRule rule = FillRule::NonZero) const;
  // Flattens curves to polylines with the given tolerance (device px).
  std::vector<std::vector<Point>> flatten(float tolerance = 0.25f) const;
  // Approximate stroke outline bounds.
  Rect strokeBounds(const StrokeStyle& style) const;

  // Parses an SVG path data string; returns false on error (geometry up to
  // the error is kept, matching SVG error handling).
  bool parseSvgPathData(std::string_view d);
  std::string toSvgPathData() const;

  // cpp_canvas interop.
  ::Path2D toPath2D() const;
  void appendToPath2D(::Path2D& out) const;

  bool operator==(const Path&) const = default;

 private:
  std::vector<Element> elements_;
  Point current_, start_;
  bool hasCurrent_ = false;
};

}  // namespace web::gfx
