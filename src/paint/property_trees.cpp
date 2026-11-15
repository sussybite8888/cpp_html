// Property trees and their builder (docs/design/paint.md §3.2, Blink's PaintPropertyTreeBuilder).
//
// Construction rules: effects follow layout-tree (DOM) ancestry; transforms, clips and scroll translations follow
// the containing-block chain, so an absolutely positioned box escapes the overflow clip of an ancestor that is not
// its containing block, and a fixed box whose containing block is the viewport escapes every scroll translation.
// Geometry comes only from layout: layout::fragmentOffsetInRoot for untransformed positions, layout::transformForBox for
// transforms, layout::ScrollableArea for scroll offsets, StickyConstraints and AnchorScrollData (layout.md §16).
#include "paint/property_trees.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/box/box_geometry.h"
#include "paint/effects/effects.h"
#include "paint/paint_layer.h"
#include "style/computed_style.h"
#include "style/types/box.h"

namespace web::paint {

PropertyTrees::PropertyTrees() { clear(); }

void PropertyTrees::clear() {
  transforms_.assign(1, TransformNode{});
  toRoot_.assign(1, gfx::Transform());
  rootAffine_.assign(1, 1);
  clips_.assign(1, ClipNode{0, 0, gfx::RoundedRect{infiniteRect(), {}, {}, {}, {}}, std::nullopt});
  effects_.assign(1, EffectNode{});
  scrolls_.assign(1, ScrollNode{});
  properties_.clear();
}

uint32_t PropertyTrees::addTransform(TransformNode n) {
  gfx::Transform toRoot = toRoot_[n.parent < toRoot_.size() ? n.parent : 0] * n.matrix;
  rootAffine_.push_back(rootAffine_[n.parent < rootAffine_.size() ? n.parent : 0] && n.matrix.isAffine());
  toRoot_.push_back(toRoot);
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

// Nodes are added parents first, so one pass in id order recomputes every accumulated matrix.
void PropertyTrees::recomputeToRoot() {
  for (size_t i = 1; i < transforms_.size(); ++i) {
    const uint32_t parent = transforms_[i].parent < i ? transforms_[i].parent : 0;
    toRoot_[i] = toRoot_[parent] * transforms_[i].matrix;
    rootAffine_[i] = rootAffine_[parent] && transforms_[i].matrix.isAffine();
  }
}

int PropertyTrees::updateScrollOffsets() {
  int changed = 0;
  for (TransformNode& t : transforms_) {
    if (t.scrollNode && t.scrollNode < scrolls_.size()) {
      ScrollNode& scroll = scrolls_[t.scrollNode];
      if (!scroll.area || scroll.area->scrollOffset() == scroll.offset) continue;
      scroll.offset = scroll.area->scrollOffset();
      t.matrix = gfx::Transform::translation(-scroll.offset.x, -scroll.offset.y);
      changed |= kScrollMoved;
    } else if (t.anchorScrollBox) {
      // A scroll updates the snapshot (ScrollManager: layout::updateAnchorScrollOffsets); the translation follows it.
      const layout::AnchorScrollData* data = t.anchorScrollBox->anchorScrollData();
      const layout::PhysicalOffset by = data ? data->accumulatedScrollOffset : layout::PhysicalOffset();
      const gfx::Transform m = gfx::Transform::translation(-by.left.toDouble(), -by.top.toDouble());
      if (m.columnMajor() == t.matrix.columnMajor()) continue;
      t.matrix = m;
      changed |= kAnchorMoved;
    } else if (t.sticky) {
      // CSS Position 3 §3.4: the stick offset follows the scroll offset of the sticky box's scroll container.
      const layout::LayoutBox* container = t.sticky->scrollContainer;
      const gfx::Point offset = container && container->scrollableArea() ? container->scrollableArea()->scrollOffset() : gfx::Point();
      const layout::PhysicalOffset stick = t.sticky->computeOffset(offset);
      const gfx::Transform m = gfx::Transform::translation(stick.left.toDouble(), stick.top.toDouble());
      if (m.columnMajor() == t.matrix.columnMajor()) continue;
      t.matrix = m;
      changed |= kScrollMoved;
    }
  }
  if (changed) recomputeToRoot();
  return changed;
}

void PropertyTrees::setViewportScrollTranslation(gfx::Point offset) {
  if (transforms_.size() <= kViewportScrollTranslation) return;
  transforms_[kViewportScrollTranslation].matrix = gfx::Transform::translation(-offset.x, -offset.y);
  recomputeToRoot();
}

gfx::Transform PropertyTrees::transformToAncestor(uint32_t node, uint32_t ancestor) const {
  if (ancestor == 0) return toRoot_[node < toRoot_.size() ? node : 0];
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

// CSS Transforms 2 transform-style: these grouping properties make its used value flat.
bool hasGroupingProperty(const layout::LayoutObject& o) {
  const style::ComputedStyle& s = o.style();
  return s.overflowX() != style::EOverflow::Visible || s.overflowY() != style::EOverflow::Visible || styleHasEffects(s) ||
         s.isolation() == style::EIsolation::Isolate || s.clip().has_value() || style::containFlags(s).paint;
}

// CSS 2.1 §11.1.2 clip: rect(top, right, bottom, left) with auto edges at the border box, against the border box's corner.
gfx::Rect cssClipRect(const style::LengthBox& box, const gfx::Rect& borderBox) {
  auto edge = [](const style::Length& l, float base, float fallback) {
    return l.isAuto() || !l.isSpecified() ? fallback : base + l.resolveFloat(0);
  };
  float left = edge(box.left, borderBox.x, borderBox.x), top = edge(box.top, borderBox.y, borderBox.y);
  float right = edge(box.right, borderBox.x, borderBox.right()), bottom = edge(box.bottom, borderBox.y, borderBox.bottom());
  return gfx::Rect::fromEdges(std::round(left), std::round(top), std::round(right), std::round(bottom));
}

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

    std::vector<Frame> stack;
    pushChildren(view_, Frame{&view_, 0, 0, 0}, stack);
    while (!stack.empty()) {
      Frame f = stack.back();
      stack.pop_back();
      Frame next = f;
      if (f.object->isBox()) {
        next = visitBox(static_cast<const layout::LayoutBox&>(*f.object), f);
      } else if (f.object->isInline()) {
        next.effect = visitInline(static_cast<const layout::LayoutInline&>(*f.object), f);
        next.context = 0;   // CSS Transforms 2: an inline is not a transformable box, so it ends the context
      }
      pushChildren(*f.object, next, stack);
    }
  }

 private:
  // What a child inherits from its parent in layout-tree order.
  struct Frame {
    const layout::LayoutObject* object;
    uint32_t effect;    // effects follow layout-tree ancestry
    uint32_t cssClip;   // clip: rect() applies to every descendant, even one that is not in the containing-block chain
    uint32_t context;   // the 3D rendering context the parent extends
  };

  template <typename Stack>
  static void pushChildren(const layout::LayoutObject& o, const Frame& inherited, Stack& stack) {
    size_t mark = stack.size();
    for (const layout::LayoutObject* c = o.firstChild(); c; c = c->nextSibling()) {
      Frame f = inherited;
      f.object = c;
      stack.push_back(f);
    }
    std::reverse(stack.begin() + static_cast<std::ptrdiff_t>(mark), stack.end());   // pop in tree order
  }

  void setProperties(const layout::LayoutObject& o, const BoxPaintProperties& p) {
    trees_.setProperties(o, p);
    if (PaintLayer* layer = layers_.mutableLayerOwnedBy(o)) layer->setStates(p.local, p.contents);
  }

  bool clipChainContains(uint32_t chain, uint32_t clip) const {
    for (uint32_t c = chain; c != 0; c = trees_.clip(c).parent)
      if (c == clip) return true;
    return false;
  }

  // The state a box inherits: its containing block's contents state (CSS 2.1 §10.1 / Position 3 §2.1). A fixed box
  // whose containing block is the viewport uses the viewport's own state, outside the document scroll.
  PropertyTreeState containingState(const layout::LayoutBox& box, uint32_t cssClip) const {
    const layout::LayoutBox* cb = box.containingBlock();
    PropertyTreeState state;
    if (!cb || cb->isView()) {
      if (!box.isFixedPositioned()) {
        const BoxPaintProperties* p = trees_.propertiesFor(view_);
        if (p) state = p->contents;
      }
    } else {
      const BoxPaintProperties* p = trees_.propertiesFor(*cb);
      if (!p) p = trees_.propertiesFor(view_);
      if (p) state = p->contents;
    }
    // Blink: a fixed descendant outside the clip's containing-block subtree still takes the ancestor's clip: rect().
    if (cssClip && box.isFixedPositioned() && !clipChainContains(state.clip, cssClip)) state.clip = cssClip;
    return state;
  }

  gfx::Point spaceOriginOf(uint32_t transform) const { return trees_.transform(transform).spaceOrigin; }

  // A plain translation in the document: the paint offsets inside it stay the same (sticky, anchor scroll).
  uint32_t addTranslation(uint32_t parent, layout::PhysicalOffset by) {
    TransformNode node;
    node.parent = parent;
    node.matrix = gfx::Transform::translation(by.left.toDouble(), by.top.toDouble());
    node.spaceOrigin = spaceOriginOf(parent);
    return trees_.addTransform(node);
  }

  // CSS Position 3 §3.4: the stick offset from layout's constraints and the scroll offset of its scroll container.
  void addStickyTranslation(const layout::LayoutBox& box, BoxPaintProperties& props) {
    if (!box.isStickyPositioned()) return;
    const layout::PhysicalBoxFragment* f = box.firstFragment();
    const auto* data = f ? dynamic_cast<const layout::StickyData*>(f->extensionData()) : nullptr;
    if (!data) return;
    const layout::LayoutBox* sc = data->constraints.scrollContainer;
    gfx::Point scroll = sc && sc->scrollableArea() ? sc->scrollableArea()->scrollOffset() : gfx::Point();
    layout::PhysicalOffset offset = data->constraints.computeOffset(scroll);
    // A node even at offset 0, so a scroll can move it in place and the compositor can tell sticky content apart.
    props.ownSticky = props.local.transform = addTranslation(props.local.transform, offset);
    TransformNode& node = trees_.mutableTransform(props.ownSticky);
    node.sticky = &data->constraints;
    node.stickyToViewport = sc && sc->isView();
  }

  // CSS Anchor Positioning 1 scroll compensation: an anchored box follows the snapshotted scroll of the scrollers around its anchor.
  void addAnchorScrollTranslation(const layout::LayoutBox& box, BoxPaintProperties& props) {
    const layout::AnchorScrollData* data = box.anchorScrollData();
    if (!data) return;
    // A node even at offset 0, so a scroll can move it in place (updateScrollOffsets).
    props.ownSticky = props.local.transform = addTranslation(props.local.transform, {-data->accumulatedScrollOffset.left, -data->accumulatedScrollOffset.top});
    trees_.mutableTransform(props.ownSticky).anchorScrollBox = &box;
  }

  // CSS Transforms 1 §6 / 2 §6: the box's transform about its transform-origin, in its border-box space. As Blink's
  // PaintOffsetTranslation, the space starts at a whole pixel near the box and keeps the subpixel rest for painting unless
  // the transform is more than a translation (the rest could not be transformed consistently then).
  void addTransformNode(const layout::LayoutBox& box, gfx::Point inRoot, const Frame& frame, BoxPaintProperties& props) {
    const style::ComputedStyle& style = box.style();
    gfx::Transform local = box.isInline() ? gfx::Transform() : layout::transformForBox(box, 0);
    const bool preserve3d = !box.isReplaced() && style.transformStyle() == style::ETransformStyle::Preserve3d && !hasGroupingProperty(box);
    const bool inContext = frame.context != 0;
    props.backfaceHidden = style.backfaceVisibility() == style::EBackfaceVisibility::Hidden;
    const bool needsNode = !local.isIdentity() || (inContext && preserve3d);
    if (inContext && (needsNode || preserve3d || props.backfaceHidden)) props.renderingContext = frame.context;
    if (preserve3d) {
      if (inContext) props.contentsContext = frame.context;
      else {
        props.contentsContext = ++contextCount_;
        props.contextRoot = true;
      }
    }
    if (!needsNode) {
      if (props.renderingContext) props.plane = true;
      return;
    }
    gfx::Point parentOrigin = spaceOriginOf(props.local.transform);
    gfx::Point inParent(inRoot.x - parentOrigin.x, inRoot.y - parentOrigin.y);
    // The whole part goes into the matrix and the rest stays positive: LayoutUnit rounds half away from zero, so a negative
    // rest of Blink's kind (round(18.5) = 19, rest -0.5) would snap a pixel the wrong way.
    gfx::Point whole(std::floor(inParent.x), std::floor(inParent.y));
    gfx::Point rest(inParent.x - whole.x, inParent.y - whole.y);
    if (!local.isIdentityOrTranslation()) {
      whole = gfx::Point(std::floor(inParent.x + 0.5f), std::floor(inParent.y + 0.5f));
      rest = gfx::Point();
    }
    TransformNode node;
    node.parent = props.local.transform;
    node.matrix = gfx::Transform::translation(whole.x, whole.y) * local;
    node.spaceOrigin = gfx::Point(inRoot.x - rest.x, inRoot.y - rest.y);
    node.flattensInheritedTransform = !inContext;
    node.renderingContextId = props.contentsContext ? props.contentsContext : props.renderingContext;
    node.backfaceHidden = props.backfaceHidden;
    props.ownTransform = props.local.transform = trees_.addTransform(node);
    props.plane = props.renderingContext != 0 || !local.isAffine();
  }

  // CSS Overflow 3 §3 and overflow-clip-margin: the clip edge is the padding box, rounded by the inner border radii; `overflow:
  // clip` and paint containment can move it with overflow-clip-margin. An axis left visible is not clipped.
  gfx::RoundedRect overflowClipRect(const layout::LayoutBox& box, const layout::PhysicalBoxFragment& fragment, layout::PhysicalOffset offset) const {
    const style::ComputedStyle& style = box.style();
    box::BoxGeometry g = box::computeBoxGeometry(fragment, offset, style);
    gfx::RoundedRect clip = g.paddingBox;
    const bool clipsX = style.overflowX() != style::EOverflow::Visible, clipsY = style.overflowY() != style::EOverflow::Visible;
    const bool containPaint = !clipsX && !clipsY;
    const bool usesMargin = containPaint || style.overflowX() == style::EOverflow::Clip || style.overflowY() == style::EOverflow::Clip;
    if (usesMargin) {
      const style::OverflowClipMargin& margin = style.overflowClipMargin();
      if (margin.box == style::EVisualBox::BorderBox) clip = g.outer;
      else if (margin.box == style::EVisualBox::ContentBox) clip = g.contentBox;
      if (margin.length > 0) clip = box::outsetRoundedRect(clip, margin.length);
    }
    if (!containPaint && (!clipsX || !clipsY)) {
      gfx::Rect inf = infiniteRect();
      gfx::Rect r = clip.rect;
      if (!clipsX) { r.x = inf.x; r.width = inf.width; }
      if (!clipsY) { r.y = inf.y; r.height = inf.height; }
      return gfx::RoundedRect{r, {}, {}, {}, {}};
    }
    return clip;
  }

  Frame visitBox(const layout::LayoutBox& box, const Frame& frame) {
    BoxPaintProperties props;
    PropertyTreeState base = containingState(box, frame.cssClip);
    props.local = PropertyTreeState{base.transform, base.clip, frame.effect};
    gfx::Point inRoot = toPoint(layout::fragmentOffsetInRoot(box, 0));
    const style::ComputedStyle& style = box.style();

    addStickyTranslation(box, props);
    addAnchorScrollTranslation(box, props);
    addTransformNode(box, inRoot, frame, props);
    gfx::Point origin = spaceOriginOf(props.local.transform);
    props.paintOffset = toOffset(gfx::Point(inRoot.x - origin.x, inRoot.y - origin.y));

    // CSS 2.1 §11.1.2: clip applies to absolutely positioned boxes (position absolute or fixed) and clips the box itself.
    Frame next = frame;
    const layout::PhysicalBoxFragment* fragment = box.firstFragment();
    if (fragment && style.clip() && style.hasOutOfFlowPosition()) {
      gfx::Rect borderBox = box::snappedRect(props.paintOffset, fragment->size());
      ClipNode clip{props.local.clip, props.local.transform, gfx::RoundedRect{cssClipRect(*style.clip(), borderBox), {}, {}, {}, {}}, std::nullopt};
      props.ownCssClip = props.local.clip = trees_.addClip(clip);
      next.cssClip = props.ownCssClip;
    }

    // Effects follow layout-tree ancestry (paint.md §3.2).
    const PaintLayer* layer = layers_.layerOwnedBy(box);
    bool isolate = layer && layer->needsIsolation();
    if (std::optional<EffectNode> e = effectNodeFor(box, frame.effect, props.local.transform, props.local.clip, isolate, props.paintOffset))
      props.ownEffect = props.local.effect = trees_.addEffect(*e);

    props.contents = props.local;
    if (fragment && boxHasOverflowClip(box)) {
      ClipNode clip{props.contents.clip, props.contents.transform, overflowClipRect(box, *fragment, props.paintOffset), std::nullopt};
      props.ownClip = props.contents.clip = trees_.addClip(clip);
      if (boxIsScrollContainer(box) && box.scrollableArea()) {
        const layout::ScrollableArea* area = box.scrollableArea();
        gfx::Point offset = area->scrollOffset();
        uint32_t parentScroll = trees_.transform(props.contents.transform).scrollNode;
        const gfx::Rect& r = clip.clipRect.rect;
        ScrollNode scroll{parentScroll, area, offset, r, {}};
        layout::PhysicalRect overflow = area->scrollableOverflowRect();
        scroll.contentsRect = gfx::Rect(r.x + overflow.x().toFloat(), r.y + overflow.y().toFloat(),
                                        overflow.width().toFloat(), overflow.height().toFloat());
        props.ownScroll = trees_.addScroll(scroll);
        TransformNode translation;
        translation.parent = props.contents.transform;
        translation.matrix = gfx::Transform::translation(-offset.x, -offset.y);
        translation.scrollNode = props.ownScroll;
        translation.spaceOrigin = spaceOriginOf(props.contents.transform);
        props.contents.transform = trees_.addTransform(translation);
      }
    }
    setProperties(box, props);
    next.effect = props.local.effect;
    next.context = props.contentsContext;
    return next;
  }

  // Only a layered inline needs nodes: its effect. Its geometry stays that of the block whose line boxes hold it.
  uint32_t visitInline(const layout::LayoutInline& object, const Frame& frame) {
    const PaintLayer* layer = layers_.layerOwnedBy(object);
    if (!layer) return frame.effect;
    const layout::LayoutBox* parent = object.parentBox();
    const BoxPaintProperties* parentProps = parent ? trees_.propertiesFor(*parent) : nullptr;
    BoxPaintProperties props;
    PropertyTreeState base = parentProps ? parentProps->contents : PropertyTreeState{};
    props.local = PropertyTreeState{base.transform, base.clip, frame.effect};
    props.paintOffset = parentProps ? parentProps->paintOffset : layout::PhysicalOffset{};
    if (std::optional<EffectNode> e = effectNodeFor(object, frame.effect, props.local.transform, props.local.clip, layer->needsIsolation(), props.paintOffset))
      props.ownEffect = props.local.effect = trees_.addEffect(*e);
    props.contents = props.local;
    setProperties(object, props);
    return props.local.effect;
  }

  const layout::LayoutView& view_;
  PaintLayerTree& layers_;
  PropertyTrees& trees_;
  uint32_t contextCount_ = 0;
};

}  // namespace

void PaintPropertyTreeBuilder::update(const layout::LayoutView& view, PaintLayerTree& layers, PropertyTrees& trees) {
  trees.clear();
  Builder(view, layers, trees).run();
}

}  // namespace web::paint
