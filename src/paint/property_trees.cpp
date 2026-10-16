// Property trees and their builder (docs/design/paint.md §3.2, Blink's PaintPropertyTreeBuilder).
//
// Construction rules: effects follow layout-tree (DOM) ancestry; transforms, clips and scroll translations follow
// the containing-block chain, so an absolutely positioned box escapes the overflow clip of an ancestor that is not
// its containing block, and a fixed box whose containing block is the viewport escapes every scroll translation.
// Geometry comes only from the layout geometry mapper: layout::fragmentOffsetInRoot for untransformed positions,
// layout::transformForBox for transforms and layout::ScrollableArea for scroll offsets (layout.md §16).
#include "paint/property_trees.h"

#include <algorithm>
#include <vector>

#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/effects/effects.h"
#include "paint/paint_layer.h"
#include "style/computed_style.h"

namespace web::paint {

PropertyTrees::PropertyTrees() { clear(); }

void PropertyTrees::clear() {
  transforms_.assign(1, TransformNode{});
  clips_.assign(1, ClipNode{0, 0, gfx::RoundedRect{infiniteRect(), {}, {}, {}, {}}, std::nullopt});
  effects_.assign(1, EffectNode{});
  scrolls_.assign(1, ScrollNode{});
  properties_.clear();
}

uint32_t PropertyTrees::addTransform(TransformNode n) {
  transforms_.push_back(std::move(n));
  return static_cast<uint32_t>(transforms_.size() - 1);
}
uint32_t PropertyTrees::addClip(ClipNode n) {
  clips_.push_back(std::move(n));
  return static_cast<uint32_t>(clips_.size() - 1);
}
uint32_t PropertyTrees::addEffect(EffectNode n) {
  effects_.push_back(std::move(n));
  return static_cast<uint32_t>(effects_.size() - 1);
}
uint32_t PropertyTrees::addScroll(ScrollNode n) {
  scrolls_.push_back(std::move(n));
  return static_cast<uint32_t>(scrolls_.size() - 1);
}

void PropertyTrees::setProperties(const layout::LayoutObject& o, const BoxPaintProperties& p) { properties_[&o] = p; }

const BoxPaintProperties* PropertyTrees::propertiesFor(const layout::LayoutObject& o) const {
  auto it = properties_.find(&o);
  return it == properties_.end() ? nullptr : &it->second;
}

gfx::Transform PropertyTrees::transformToAncestor(uint32_t node, uint32_t ancestor) const {
  gfx::Transform result;
  for (uint32_t n = node; n != ancestor && n != 0 && n < transforms_.size(); n = transforms_[n].parent)
    result = transforms_[n].matrix * result;
  return result;
}

gfx::Rect PropertyTrees::clipRectInTransformSpace(uint32_t clip, uint32_t transform) const {
  gfx::Rect doc = infiniteRect();
  bool clipped = false;
  for (uint32_t c = clip; c != 0 && c < clips_.size(); c = clips_[c].parent) {
    const ClipNode& node = clips_[c];
    gfx::Rect r = node.clipPath ? node.clipPath->bounds() : node.clipRect.rect;
    doc = doc.intersection(transformToAncestor(node.transform, 0).mapRect(r));
    clipped = true;
  }
  if (!clipped || transform == 0) return doc;
  std::optional<gfx::Transform> inverse = transformToAncestor(transform, 0).inverse();
  return inverse ? inverse->mapRect(doc) : doc;
}

namespace {

gfx::Point toPoint(layout::PhysicalOffset o) { return {o.left.toFloat(), o.top.toFloat()}; }

layout::PhysicalOffset toOffset(gfx::Point p) { return {layout::LayoutUnit(p.x), layout::LayoutUnit(p.y)}; }

class Builder {
 public:
  Builder(const layout::LayoutView& view, PaintLayerTree& layers, PropertyTrees& trees)
      : view_(view), layers_(layers), trees_(trees) {}

  void run() {
    // The viewport: transform 0 is viewport space; document content paints under its scroll translation.
    const layout::ScrollableArea* viewportArea = view_.scrollableArea();
    gfx::Point scroll = viewportArea ? viewportArea->scrollOffset() : gfx::Point();
    gfx::Size viewport(view_.viewportSize().width.toFloat(), view_.viewportSize().height.toFloat());
    uint32_t scrollId = trees_.addScroll(ScrollNode{0, viewportArea, scroll, gfx::Rect({}, viewport), {}});
    TransformNode translation;
    translation.matrix = gfx::Transform::translation(-scroll.x, -scroll.y);
    translation.scrollNode = scrollId;
    uint32_t t = trees_.addTransform(translation);
    BoxPaintProperties root;
    root.contents = PropertyTreeState{t, 0, 0};
    root.ownScroll = scrollId;
    setProperties(view_, root);

    struct Frame { const layout::LayoutObject* object; uint32_t effect; };
    std::vector<Frame> stack;
    pushChildren(view_, 0, stack);
    while (!stack.empty()) {
      Frame f = stack.back();
      stack.pop_back();
      uint32_t effect = f.effect;
      if (f.object->isBox()) effect = visitBox(static_cast<const layout::LayoutBox&>(*f.object), effect);
      pushChildren(*f.object, effect, stack);
    }
  }

 private:
  template <typename Stack>
  static void pushChildren(const layout::LayoutObject& o, uint32_t effect, Stack& stack) {
    size_t mark = stack.size();
    for (const layout::LayoutObject* c = o.firstChild(); c; c = c->nextSibling()) stack.push_back({c, effect});
    std::reverse(stack.begin() + static_cast<std::ptrdiff_t>(mark), stack.end());   // pop in tree order
  }

  void setProperties(const layout::LayoutObject& o, const BoxPaintProperties& p) {
    trees_.setProperties(o, p);
    if (PaintLayer* layer = layers_.mutableLayerOwnedBy(o)) layer->setStates(p.local, p.contents);
  }

  // The state a box inherits: its containing block's contents state (CSS 2.1 §10.1 / Position 3 §2.1). A fixed box
  // whose containing block is the viewport uses the viewport's own state, outside the document scroll.
  PropertyTreeState containingState(const layout::LayoutBox& box) const {
    const layout::LayoutBox* cb = box.containingBlock();
    if (!cb || cb->isView()) {
      if (box.isOutOfFlowPositioned() && box.style().position() == style::EPosition::Fixed) return PropertyTreeState{};
      cb = &view_;
    }
    const BoxPaintProperties* p = trees_.propertiesFor(*cb);
    if (!p) p = trees_.propertiesFor(view_);
    return p ? p->contents : PropertyTreeState{};
  }

  uint32_t visitBox(const layout::LayoutBox& box, uint32_t parentEffect) {
    BoxPaintProperties props;
    PropertyTreeState base = containingState(box);
    props.local = PropertyTreeState{base.transform, base.clip, parentEffect};
    gfx::Point inRoot = toPoint(layout::fragmentOffsetInRoot(box, 0));
    const style::ComputedStyle& style = box.style();

    // CSS Transforms 1 §6 / 2 §6: the box's transform about its transform-origin, in its border-box space.
    if (style.establishesStackingContext()) {
      gfx::Transform local = layout::transformForBox(box, 0);
      if (!local.isIdentity()) {
        gfx::Point parentOrigin = trees_.transform(props.local.transform).spaceOrigin;
        TransformNode node;
        node.parent = props.local.transform;
        node.matrix = gfx::Transform::translation(inRoot.x - parentOrigin.x, inRoot.y - parentOrigin.y) * local;
        node.spaceOrigin = inRoot;
        props.ownTransform = props.local.transform = trees_.addTransform(node);
      }
    }
    gfx::Point origin = trees_.transform(props.local.transform).spaceOrigin;
    props.paintOffset = toOffset(gfx::Point(inRoot.x - origin.x, inRoot.y - origin.y));

    // Effects follow layout-tree ancestry (paint.md §3.2).
    if (std::optional<EffectNode> e = effectNodeFor(style, parentEffect, props.local.transform, props.local.clip))
      props.ownEffect = props.local.effect = trees_.addEffect(*e);

    props.contents = props.local;
    const layout::PhysicalBoxFragment* fragment = box.firstFragment();
    if (fragment && boxHasOverflowClip(box)) {
      // CSS Overflow 3 §3: the overflow clip edge is the padding box (overflow-clip-margin and inner border radii
      // are applied by paint-core). An axis left visible is not clipped.
      const layout::PhysicalBoxStrut& b = fragment->borders();
      gfx::Rect r(props.paintOffset.left.toFloat() + b.left.toFloat(), props.paintOffset.top.toFloat() + b.top.toFloat(),
                  (fragment->size().width - b.left - b.right).toFloat(), (fragment->size().height - b.top - b.bottom).toFloat());
      gfx::Rect inf = infiniteRect();
      if (style.overflowX() == style::EOverflow::Visible) { r.x = inf.x; r.width = inf.width; }
      if (style.overflowY() == style::EOverflow::Visible) { r.y = inf.y; r.height = inf.height; }
      ClipNode clip{props.contents.clip, props.contents.transform, gfx::RoundedRect{r, {}, {}, {}, {}}, std::nullopt};
      props.ownClip = props.contents.clip = trees_.addClip(clip);
      if (boxIsScrollContainer(box) && box.scrollableArea()) {
        const layout::ScrollableArea* area = box.scrollableArea();
        gfx::Point offset = area->scrollOffset();
        uint32_t parentScroll = trees_.transform(props.contents.transform).scrollNode;
        ScrollNode scroll{parentScroll, area, offset, r, {}};
        layout::PhysicalRect overflow = area->scrollableOverflowRect();
        scroll.contentsRect = gfx::Rect(r.x + overflow.x().toFloat(), r.y + overflow.y().toFloat(),
                                        overflow.width().toFloat(), overflow.height().toFloat());
        props.ownScroll = trees_.addScroll(scroll);
        TransformNode translation;
        translation.parent = props.contents.transform;
        translation.matrix = gfx::Transform::translation(-offset.x, -offset.y);
        translation.scrollNode = props.ownScroll;
        translation.spaceOrigin = trees_.transform(props.contents.transform).spaceOrigin;
        props.contents.transform = trees_.addTransform(translation);
      }
    }
    setProperties(box, props);
    return props.local.effect;
  }

  const layout::LayoutView& view_;
  PaintLayerTree& layers_;
  PropertyTrees& trees_;
};

}  // namespace

void PaintPropertyTreeBuilder::update(const layout::LayoutView& view, PaintLayerTree& layers, PropertyTrees& trees) {
  trees.clear();
  Builder(view, layers, trees).run();
}

}  // namespace web::paint
