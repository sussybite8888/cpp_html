// Outlines of the basic shapes (SVG 2 §9.2-§9.8) from their geometry attributes, in user units. svg-layout-paint
// reads the same attributes from the computed style (they are CSS properties in SVG 2) and replaces these.
#include <algorithm>

#include "svg/elements/svg_elements.h"
#include "svg/parsing/svg_parsing.h"

#define W SVGLengthMode::Width
#define H SVGLengthMode::Height
#define O SVGLengthMode::Other

namespace web::svg {
namespace {

gfx::Path pointsPath(const SVGElement& e, bool close) {
  std::vector<gfx::DoublePoint> points;
  parsePoints(e.getAttribute(AtomicString("points")).view(), points);  // §9.8: render the points before an error
  gfx::Path path;
  for (size_t i = 0; i < points.size(); ++i) {
    gfx::Point p(static_cast<float>(points[i].x), static_cast<float>(points[i].y));
    i ? path.lineTo(p) : path.moveTo(p);
  }
  if (close && points.size() > 1) path.close();
  return path;
}

}  // namespace

// §9.2: a negative or zero width/height disables rendering; rx/ry default to each other ("auto") and clamp to half
// the box.
gfx::Path SVGRectElement::toPath() const {
  double x = lengthValue("x", 0, W), y = lengthValue("y", 0, H), w = lengthValue("width", 0, W), h = lengthValue("height", 0, H);
  gfx::Path path;
  if (w <= 0 || h <= 0) return path;
  double rx = lengthValue("rx", -1, W), ry = lengthValue("ry", -1, H);
  if (rx < 0) rx = ry;
  if (ry < 0) ry = rx;
  rx = std::clamp(rx, 0.0, w / 2);
  ry = std::clamp(ry, 0.0, h / 2);
  gfx::RoundedRect rr;
  rr.rect = gfx::Rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h));
  rr.topLeft = rr.topRight = rr.bottomRight = rr.bottomLeft = gfx::Size(static_cast<float>(rx), static_cast<float>(ry));
  path.addRoundedRect(rr);
  return path;
}

gfx::Path SVGCircleElement::toPath() const {
  double cx = lengthValue("cx", 0, W), cy = lengthValue("cy", 0, H), r = lengthValue("r", 0, O);
  gfx::Path path;
  if (r > 0) path.addEllipse(gfx::Rect(static_cast<float>(cx - r), static_cast<float>(cy - r), static_cast<float>(2 * r), static_cast<float>(2 * r)));
  return path;
}

gfx::Path SVGEllipseElement::toPath() const {
  double cx = lengthValue("cx", 0, W), cy = lengthValue("cy", 0, H), rx = lengthValue("rx", -1, W), ry = lengthValue("ry", -1, H);
  if (rx < 0) rx = ry;
  if (ry < 0) ry = rx;
  gfx::Path path;
  if (rx > 0 && ry > 0)
    path.addEllipse(gfx::Rect(static_cast<float>(cx - rx), static_cast<float>(cy - ry), static_cast<float>(2 * rx), static_cast<float>(2 * ry)));
  return path;
}

gfx::Path SVGLineElement::toPath() const {
  gfx::Path path;
  path.moveTo(gfx::Point(static_cast<float>(lengthValue("x1", 0, W)), static_cast<float>(lengthValue("y1", 0, H))));
  path.lineTo(gfx::Point(static_cast<float>(lengthValue("x2", 0, W)), static_cast<float>(lengthValue("y2", 0, H))));
  return path;
}

gfx::Path SVGPolylineElement::toPath() const { return pointsPath(*this, false); }
gfx::Path SVGPolygonElement::toPath() const { return pointsPath(*this, true); }

gfx::Path SVGPathElement::toPath() const {
  gfx::Path path;
  parsePathData(getAttribute(AtomicString("d")).view(), path);
  return path;
}

}  // namespace web::svg
