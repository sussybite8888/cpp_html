// LayoutSVGRoot: the CSS-participating box of an outermost <svg> element (docs/design/svg.md §3).
// Owner after wave 0: svg-layout-paint (SVG subtree layout objects, ForeignLayoutAlgorithm, viewBox transform).
#pragma once

#include <memory>

#include "gfx/image.h"
#include "layout/foreign_layout.h"
#include "layout/layout_object.h"

namespace web::svg {

class SVGSVGElement;

// A replaced box whose natural size comes from the svg element's width/height attributes (CSS Images 3 §5.1 and
// SVG 2 §8.1: 300x150 when unspecified, aspect ratio from the viewBox). Wave 0 keeps the Replaced formatting
// context (the stub replaced algorithm sizes it from intrinsicSize()); svg-layout-paint switches it to
// FormattingContextKind::Foreign together with a ForeignLayoutAlgorithm that lays out the SVG subtree.
class LayoutSVGRoot final : public layout::LayoutReplaced {
 public:
  LayoutSVGRoot(dom::Element& element, std::shared_ptr<const style::ComputedStyle> style);
  const SVGSVGElement& svgElement() const;
  gfx::IntrinsicSize intrinsicSize() const override;
  bool hasIntrinsicContent() const override { return true; }
};

// The layout::ForeignLayoutFactory of the SVG namespace: LayoutSVGRoot for an outermost <svg> (parent is not an SVG
// element, or is foreignObject), no box for other SVG elements (they produce no CSS fragments; svg-layout-paint
// gives them LayoutSVG* objects).
std::unique_ptr<layout::LayoutObject> createSVGLayoutObject(dom::Element& element, const style::ComputedStyle& style);

}  // namespace web::svg
