// LayoutSVGForeignObject: the CSS box of a rendered <foreignObject> (SVG 2 §12.4, docs/design/svg.md §3): a block
// formatting context root sized by the element's x/y/width/height viewport, holding the CSS boxes of its HTML content.
//
// The box is laid out by the outermost svg's layout algorithm in the foreignObject's user space, so its fragments are
// in user units; paint draws them under the element's CTM (svg_painter.cpp), hit testing maps the point through the
// inverse CTM. The SVG transform, the viewport clip, opacity, masks, clip paths and filters belong to the SVG painter:
// the box carries a copy of the element's computed style without them (and without positioning or overflow
// clipping), so that CSS paint layers and property trees do not paint or clip it a second time.
#pragma once

#include <memory>

#include "gfx/geometry.h"
#include "layout/layout_object.h"

namespace web::layout {
class LayoutView;
}

namespace web::svg {

class LayoutSVGRoot;
class SVGElement;

class LayoutSVGForeignObject final : public layout::LayoutBox {
 public:
  LayoutSVGForeignObject(dom::Element& element, std::shared_ptr<const style::ComputedStyle> elementStyle);
  const SVGElement& svgElement() const;
  layout::FormattingContextKind formattingContextKind() const override { return layout::FormattingContextKind::Block; }
  // The element's computed style the box's own style was made from.
  const std::shared_ptr<const style::ComputedStyle>& sourceStyle() const { return source_; }
  // The box's style for an element style (see the file comment).
  static std::shared_ptr<const style::ComputedStyle> boxStyleFor(const style::ComputedStyle& elementStyle);
  // The viewport (user space) of the last layout.
  const gfx::DoubleRect& viewport() const { return viewport_; }

  // The tree builder never descends into a replaced box (the outermost svg), so the HTML content of a foreignObject
  // whose box the svg made itself gets its boxes here: once per DOM version while the box has no children, through
  // the builder's public reconciliation of the box's children. Called by the root's layout algorithm before layout.
  void attachContentIfNeeded(layout::LayoutView& view);
  // Lays the box out at its viewport size and records its place in the root box (translation of the CTM only: the
  // geometry mapper knows no SVG transforms). The root's layout result must already be set.
  void layoutInRoot(const LayoutSVGRoot& root);

 protected:
  void styleDidChange(const style::ComputedStyle* old) override;

 private:
  std::shared_ptr<const style::ComputedStyle> source_;
  const style::ComputedStyle* boxStyle_ = nullptr;   // the box style made from source_
  gfx::DoubleRect viewport_;
  uint64_t attachVersion_ = 0;
  bool restyling_ = false;
};

}  // namespace web::svg
