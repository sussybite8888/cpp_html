// SVG's implementations of paint::ForeignPainter, layout::ForeignGeometryProvider and SVGLayoutBridge
// (docs/design/svg.md §3-§4): painting and hit testing of an outermost svg's subtree, its ink overflow, the CSS
// clip-path / mask references into SVG resources, CSSOM View quads of SVG elements, and the geometry behind the SVG DOM
// (getBBox, getScreenCTM, used viewport sizes, isPointInStroke).
#pragma once

#include "layout/foreign_layout.h"
#include "paint/foreign_paint.h"
#include "svg/elements/svg_bridges.h"

namespace web::svg {

class SVGForeignPainter final : public paint::ForeignPainter {
 public:
  void paint(const layout::LayoutObject& root, layout::PhysicalOffset, paint::PaintPhase, paint::PaintContext&) override;
  // SVG 2 §16.6 pointer-events over exact fill and stroke geometry, children in reverse paint order; clip-path and
  // viewport clips exclude what they clip away.
  bool hitTest(const layout::LayoutObject& root, gfx::LayoutPoint localPoint, const paint::HitTestRequest&,
               paint::HitTestResult&) override;
  gfx::Rect inkOverflow(const layout::LayoutObject& root) const override;
  // CSS Masking 1 §5.1 / §7: <clipPath> and <mask> referenced from CSS boxes (user space at the reference box's origin,
  // objectBoundingBox units on the reference box).
  std::optional<gfx::Path> clipPathFor(const layout::LayoutObject& referencing, const AtomicString& fragment,
                                       const gfx::Rect& referenceBox) override;
  bool paintMaskFor(const layout::LayoutObject& referencing, const AtomicString& fragment, const gfx::Rect& referenceBox,
                    paint::DisplayListBuilder& builder) override;
};

// absoluteQuads: the stroke-free object bounding box mapped through the CTM into the root box's space, as Chrome's
// getBoundingClientRect; textQuads: svg-text's character rects (through SVGTextLayoutHooks) mapped the same way.
class SVGGeometryProvider final : public layout::ForeignGeometryProvider {
 public:
  std::vector<gfx::DoubleQuad> absoluteQuads(const layout::LayoutObject&) const override;
  std::vector<gfx::DoubleQuad> textQuads(const layout::LayoutObject&, const dom::Text&, uint32_t start, uint32_t end) const override;
};

class SVGLayoutBridgeImpl final : public SVGLayoutBridge {
 public:
  std::optional<gfx::DoubleRect> boundingBox(const SVGGraphicsElement&, const SVGBoundingBoxOptions&) override;
  std::optional<gfx::AffineTransform> screenCTM(const SVGGraphicsElement&) override;
  std::optional<gfx::DoubleSize> viewportSize(const SVGSVGElement&) override;
  std::optional<bool> isPointInStroke(const SVGGeometryElement&, gfx::DoublePoint) override;
  void elementChanged(const SVGElement&) override;
};

}  // namespace web::svg
