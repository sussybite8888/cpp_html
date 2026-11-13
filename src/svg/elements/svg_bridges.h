// Seams between svg-dom and the packages that implement the geometry behind the SVG DOM: svg-layout-paint installs
// an SVGLayoutBridge (bounding boxes, the CTM chain through CSS layout, used viewport sizes, stroke hit testing) and
// svg-text an SVGTextBridge (SVGTextContentElement queries). Without a bridge the DOM falls back to what the
// attributes alone determine (docs/design/svg.md §2, §3), so every method answers sensibly on a document that has no
// layout.
#pragma once

#include <optional>

#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "svg/dom_types/svg_values.h"

namespace web::svg {

class SVGElement;
class SVGGraphicsElement;
class SVGGeometryElement;
class SVGSVGElement;
class SVGTextContentElement;
struct SVGBoundingBoxOptions;

class SVGLayoutBridge {
 public:
  virtual ~SVGLayoutBridge() = default;
  // SVG 2 §5.7.2 getBBox(): the bounding box in the element's user space; nullopt: use the attribute fallback.
  virtual std::optional<gfx::DoubleRect> boundingBox(const SVGGraphicsElement&, const SVGBoundingBoxOptions&) { return std::nullopt; }
  // SVG 2 §5.7.3 getScreenCTM(): user space to the border box of the page's viewport (CSS px); nullopt: unknown.
  virtual std::optional<gfx::AffineTransform> screenCTM(const SVGGraphicsElement&) { return std::nullopt; }
  // The used size of a viewport element (an outermost svg's CSS box content size, a nested svg's resolved
  // width/height), the base of percentage lengths.
  virtual std::optional<gfx::DoubleSize> viewportSize(const SVGSVGElement&) { return std::nullopt; }
  // SVG 2 §9.2 isPointInStroke(): the exact stroke geometry (computed stroke properties); nullopt: no stroke known.
  virtual std::optional<bool> isPointInStroke(const SVGGeometryElement&, gfx::DoublePoint) { return std::nullopt; }
  // A connected element's non-presentation attribute (geometry, points, d, viewBox, href, resource attributes, id) or
  // child list changed: what is drawn may differ although no computed style does, so layout and paint must run again.
  virtual void elementChanged(const SVGElement&) {}
};

// SVG 2 §11.5 text content queries; every method returns nullopt when the text has no layout.
class SVGTextBridge {
 public:
  virtual ~SVGTextBridge() = default;
  virtual std::optional<int> numberOfChars(const SVGTextContentElement&) { return std::nullopt; }
  virtual std::optional<double> computedTextLength(const SVGTextContentElement&) { return std::nullopt; }
  virtual std::optional<double> subStringLength(const SVGTextContentElement&, unsigned, unsigned) { return std::nullopt; }
  virtual std::optional<gfx::DoublePoint> startPositionOfChar(const SVGTextContentElement&, unsigned) { return std::nullopt; }
  virtual std::optional<gfx::DoublePoint> endPositionOfChar(const SVGTextContentElement&, unsigned) { return std::nullopt; }
  virtual std::optional<gfx::DoubleRect> extentOfChar(const SVGTextContentElement&, unsigned) { return std::nullopt; }
  virtual std::optional<double> rotationOfChar(const SVGTextContentElement&, unsigned) { return std::nullopt; }
  virtual std::optional<int> charNumAtPosition(const SVGTextContentElement&, gfx::DoublePoint) { return std::nullopt; }
};

// Installers; the bridges are owned by the caller and live for the process. Null restores the fallbacks.
void setSVGLayoutBridge(SVGLayoutBridge* bridge);
void setSVGTextBridge(SVGTextBridge* bridge);
SVGLayoutBridge* svgLayoutBridge();
SVGTextBridge* svgTextBridge();

}  // namespace web::svg
