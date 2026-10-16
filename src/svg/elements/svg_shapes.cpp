// Outlines of the basic shapes (SVG 2 §9.2-§9.8) from their geometry attributes, in user units. svg-layout-paint
// reads the same attributes from the computed style (they are CSS properties in SVG 2) and replaces these.
#include <algorithm>

#include "svg/elements/svg_elements.h"
#include "svg/parsing/svg_parsing.h"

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
  double x = lengthValue("x"), y = lengthValue("y"), w = lengthValue("width"), h = lengthValue("height");
  gfx::Path path;
  if (w <= 0 || h <= 0) return path;
  double rx = lengthValue("rx", -1), ry = lengthValue("ry", -1);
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
  double cx = lengthValue("cx"), cy = lengthValue("cy"), r = lengthValue("r");
  gfx::Path path;
  if (r > 0) path.addEllipse(gfx::Rect(static_cast<float>(cx - r), static_cast<float>(cy - r), static_cast<float>(2 * r), static_cast<float>(2 * r)));
  return path;
}

gfx::Path SVGEllipseElement::toPath() const {
  double cx = lengthValue("cx"), cy = lengthValue("cy"), rx = lengthValue("rx", -1), ry = lengthValue("ry", -1);
  if (rx < 0) rx = ry;
  if (ry < 0) ry = rx;
  gfx::Path path;
  if (rx > 0 && ry > 0)
    path.addEllipse(gfx::Rect(static_cast<float>(cx - rx), static_cast<float>(cy - ry), static_cast<float>(2 * rx), static_cast<float>(2 * ry)));
  return path;
}

gfx::Path SVGLineElement::toPath() const {
  gfx::Path path;
  path.moveTo(gfx::Point(static_cast<float>(lengthValue("x1")), static_cast<float>(lengthValue("y1"))));
  path.lineTo(gfx::Point(static_cast<float>(lengthValue("x2")), static_cast<float>(lengthValue("y2"))));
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
