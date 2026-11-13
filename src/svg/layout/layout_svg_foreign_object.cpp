// LayoutSVGForeignObject (layout_svg_foreign_object.h).
#include "svg/layout/layout_svg_foreign_object.h"

#include <algorithm>
#include <cmath>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/character_data.h"
#include "layout/constraint_space.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_input_node.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "svg/elements/svg_elements.h"
#include "svg/layout/layout_svg_root.h"
#include "svg/layout/svg_geometry.h"

namespace web::svg {

LayoutSVGForeignObject::LayoutSVGForeignObject(dom::Element& element, std::shared_ptr<const style::ComputedStyle> elementStyle)
    : LayoutBox(&element, elementStyle ? boxStyleFor(*elementStyle) : nullptr), source_(std::move(elementStyle)) {
  boxStyle_ = styleRef().get();
}

const SVGElement& LayoutSVGForeignObject::svgElement() const { return static_cast<const SVGElement&>(*node()); }

std::shared_ptr<const style::ComputedStyle> LayoutSVGForeignObject::boxStyleFor(const style::ComputedStyle& s) {
  style::ComputedStyleBuilder b(s);
  // A block formatting context root (Blink's LayoutSVGForeignObject is a LayoutSVGBlock) at the viewport's size, which
  // the constraint space fixes; whatever CSS would position, transform, clip or composite is the SVG painter's.
  b.setDisplay(style::EDisplay::FlowRoot);
  b.setPosition(style::EPosition::Static);
  b.setFloating(style::EFloat::None);
  b.setOverflowX(style::EOverflow::Visible);
  b.setOverflowY(style::EOverflow::Visible);
  b.setZIndex(std::nullopt);
  b.setOpacity(1);
  b.setTransform({});
  b.setTranslate(std::nullopt);
  b.setRotate(std::nullopt);
  b.setScale(std::nullopt);
  b.setFilter({});
  b.setBackdropFilter({});
  b.setClipPath({});
  b.setMaskImage({});
  b.setMixBlendMode(style::EBlendMode::Normal);
  b.setIsolation(style::EIsolation::Auto);
  b.setWillChange({});
  b.setWidth(style::Length());
  b.setHeight(style::Length());
  b.setMinWidth(style::Length::fixed(0));
  b.setMinHeight(style::Length::fixed(0));
  b.setMaxWidth(style::Length::keyword(style::Length::Type::None));
  b.setMaxHeight(style::Length::keyword(style::Length::Type::None));
  b.setMarginTop(style::Length::fixed(0));
  b.setMarginRight(style::Length::fixed(0));
  b.setMarginBottom(style::Length::fixed(0));
  b.setMarginLeft(style::Length::fixed(0));
  b.setBoxSizing(style::EBoxSizing::BorderBox);
  return b.build();
}

void LayoutSVGForeignObject::styleDidChange(const style::ComputedStyle* old) {
  // The tree builder gives the box the element's own style on a style change: keep it as the source and use the box
  // style made from it.
  if (!restyling_ && styleRef() && styleRef().get() != boxStyle_) {
    restyling_ = true;
    source_ = styleRef();
    std::shared_ptr<const style::ComputedStyle> box = boxStyleFor(*source_);
    boxStyle_ = box.get();
    style::StyleDifference diff;
    diff.layout = diff.paint = true;
    setStyle(std::move(box), diff);
    restyling_ = false;
    return;
  }
  LayoutBox::styleDidChange(old);
}

void LayoutSVGForeignObject::attachContentIfNeeded(layout::LayoutView& view) {
  if (firstChild()) return;
  auto& element = static_cast<dom::Element&>(*node());
  dom::Document& document = element.document();
  if (attachVersion_ == document.domTreeVersion()) return;
  attachVersion_ = document.domTreeVersion();
  dom::Node* first = dom::FlatTreeTraversal::firstChild(element);
  if (!first) return;
  // Either call reconciles this box's children (layoutParentFor of a child is this box), attaching what is missing.
  dom::Text* text = nullptr;
  for (dom::Node* c = first; c && !text; c = dom::FlatTreeTraversal::nextSibling(*c))
    if (c->isTextNode()) text = static_cast<dom::Text*>(c);
  if (text) {
    view.treeBuilder().textChanged(*text);
    return;
  }
  dom::Element* child = dom::FlatTreeTraversal::firstChildElement(element);
  if (!child) return;
  style::StyleRecalcChange change;
  change.element = child;
  change.reattach = true;
  view.treeBuilder().update(document, {change});
}

void LayoutSVGForeignObject::layoutInRoot(const LayoutSVGRoot& root) {
  const SVGElement& e = svgElement();
  const style::ComputedStyle* s = e.computedStyle().get();
  viewport_ = s ? foreignObjectViewport(e, *s) : gfx::DoubleRect();
  auto clampSize = [](double v) { return std::isfinite(v) ? std::clamp(v, 0.0, 1e6) : 0.0; };
  const gfx::LayoutUnit w(clampSize(viewport_.width)), h(clampSize(viewport_.height));
  // Sizes in the svg's (horizontal) writing mode; the builder converts them for a vertical box.
  layout::ConstraintSpaceBuilder b(gfx::WritingMode::HorizontalTb, style().writingDirection(), true);
  b.setAvailableSize({w, h});
  b.setPercentageResolutionSize({w, h});
  b.setIsFixedInlineSize(true);
  b.setIsFixedBlockSize(true);
  layout::BlockNode(this).layout(b.toConstraintSpace());
  // CSSOM View and the layout JSON locate the box through its offset in the root box: the viewport origin through
  // the CTM (its scale and rotation are not representable there).
  const gfx::DoublePoint co = root.contentOffset();
  const gfx::DoublePoint at = (gfx::AffineTransform::translation(co.x, co.y) * userToOutermostContent(e)).map(gfx::DoublePoint{viewport_.x, viewport_.y});
  const double x = std::isfinite(at.x) ? std::clamp(at.x, -1e7, 1e7) : 0, y = std::isfinite(at.y) ? std::clamp(at.y, -1e7, 1e7) : 0;
  setOffsetInContainerFragment(0, layout::PhysicalOffset{gfx::LayoutUnit(x), gfx::LayoutUnit(y)}, 0, &root);
}

}  // namespace web::svg
