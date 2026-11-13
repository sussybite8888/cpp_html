// LayoutSVGRoot: the CSS-participating box of an outermost <svg> element, and the layout objects of the SVG elements
// inside it (docs/design/svg.md §3).
//
// The root is a replaced box (CSS 2.1 §10.3.2, CSS Images 3 §5: natural size from width/height, ratio from the
// viewBox) laid out through FormattingContextKind::Foreign: the ForeignLayoutAlgorithm runs the replaced sizing and
// keeps the SVG subtree's layout objects in step with the DOM. SVG internals produce no CSS fragments: every rendered
// SVG element below the root has a LayoutSVGModelObject (LayoutObjectKind::Foreign, a child of its nearest rendered
// ancestor's object), which registers it so CSSOM View and the layout JSON reach the geometry provider. Geometry itself
// (svg_geometry.h) is computed from the computed style on demand, so it is never stale.
#pragma once

#include <memory>
#include <optional>

#include "gfx/image.h"
#include "layout/foreign_layout.h"
#include "layout/layout_object.h"

namespace web::svg {

class SVGSVGElement;

class LayoutSVGRoot final : public layout::LayoutReplaced {
 public:
  LayoutSVGRoot(dom::Element& element, std::shared_ptr<const style::ComputedStyle> style);
  const SVGSVGElement& svgElement() const;
  // CSS Images 3 §4 / SVG 2 §8.1 (Blink's SVGSVGElement::IntrinsicWidth): absolute width and height attributes are
  // the natural size, a percentage or missing one gives none; the ratio comes from the viewBox, else from both
  // natural dimensions. Without any, the replaced default 300x150 applies.
  gfx::IntrinsicSize intrinsicSize() const override;
  bool hasIntrinsicContent() const override { return true; }
  layout::FormattingContextKind formattingContextKind() const override { return layout::FormattingContextKind::Foreign; }
  layout::ForeignLayoutAlgorithm* foreignLayoutAlgorithm() const override;
  // The content box size (CSS px) of the last layout; nullopt before the first.
  std::optional<gfx::DoubleSize> contentSize() const;
  // The content box offset inside the border box.
  gfx::DoublePoint contentOffset() const;
};

// The layout object of a rendered SVG element inside an outermost svg: no fragments, a node registration for CSSOM
// View, the layout JSON and hit-test results.
class LayoutSVGModelObject final : public layout::LayoutObject {
 public:
  LayoutSVGModelObject(dom::Element& element, std::shared_ptr<const style::ComputedStyle> style);
};

// The layout::ForeignLayoutFactory of the SVG namespace: LayoutSVGRoot (with its subtree's objects) for an outermost
// svg, a LayoutSVGModelObject for a rendered element under one, nothing for elements that do not render (resources,
// defs, symbol, display: none, failed conditional processing, unselected switch children).
std::unique_ptr<layout::LayoutObject> createSVGLayoutObject(dom::Element& element, const style::ComputedStyle& style);

// Whether a rendered SVG element below an outermost svg gets a layout object, given that its parent element has one.
bool svgElementWantsLayoutObject(const dom::Element& element);
// Brings the LayoutSVGModelObjects below `root` in line with the flat tree (creating, moving and destroying objects);
// returns whether anything changed. Never called while an ancestor's layout is in progress except by the root's own
// layout algorithm, which runs it before sizing the box.
bool syncSVGLayoutTree(LayoutSVGRoot& root);

}  // namespace web::svg
