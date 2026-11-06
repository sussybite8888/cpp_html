// PaintLayer tree (docs/design/paint.md §3.1), built in pre-paint from the box tree. A layer exists for the root,
// every stacking context, positioned boxes and inlines, scroll containers and overflow-clipping boxes, and boxes with
// effects. A layer's parent is the nearest ancestor layer in layout-tree (flat-tree) order, not the containing block, so
// an effect on a DOM ancestor applies to an out-of-flow descendant whose containing block is further up.
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include <memory>
#include <unordered_map>
#include <vector>

#include "paint/display_list.h"

namespace web::layout {
class LayoutBoxModelObject;
class LayoutObject;
class LayoutView;
}  // namespace web::layout

namespace web::paint {

class PaintLayer {
 public:
  explicit PaintLayer(const layout::LayoutBoxModelObject& object, PaintLayer* parent);

  const layout::LayoutBoxModelObject& layoutObject() const { return object_; }
  PaintLayer* parent() const { return parent_; }
  const std::vector<PaintLayer*>& children() const { return children_; }   // layout-tree order
  bool isStackingContext() const { return isStackingContext_; }
  bool isStacked() const { return isStackingContext_ || isPositioned_ || hasHiddenBackface_; }   // participates in z-order
  int zIndex() const { return zIndex_; }
  // Only on stacking contexts, stable by tree order (CSS 2.1 Appendix E steps 3, 8, 9).
  const std::vector<PaintLayer*>& negativeZOrderList() const { return negZOrder_; }
  const std::vector<PaintLayer*>& positiveZOrderList() const { return posZOrder_; }   // z >= 1
  const std::vector<PaintLayer*>& normalFlowAndZeroList() const { return normalFlowAndZero_; }   // z 0 / auto
  // Stacked layers paint themselves through z-order lists; other layers (scroll containers and overflow clips that
  // are neither positioned nor stacking contexts) paint in their parent's normal-flow walk.
  bool isSelfPaintingLayer() const { return isStacked(); }
  bool hasEffects() const { return hasEffects_; }
  bool isScrollContainer() const { return isScrollContainer_; }
  // CSS Position 4: a top-layer element or its ::backdrop, painted after everything else in the view's layer.
  bool isInTopLayer() const { return isInTopLayer_; }
  bool isInline() const { return isInline_; }   // a LayoutInline: painted from its line boxes (LayoutInline::fragmentRefs)
  // CSS Compositing 1 §3.2: a stacking context with a blending descendant is the isolated group that descendant blends in.
  // Filter Effects 2 §3: a will-change Backdrop Root with a backdrop-filter inside is the group that stops the backdrop.
  bool needsIsolation() const { return needsIsolation_; }
  PropertyTreeState localState() const { return localState_; }       // after this layer's own transform/effect
  PropertyTreeState contentsState() const { return contentsState_; } // plus its overflow clip and scroll translation

  // Set by PaintLayerTree::update / PaintPropertyTreeBuilder / the z-order collector (stacking/).
  void setStates(PropertyTreeState local, PropertyTreeState contents) { localState_ = local; contentsState_ = contents; }
  void setZOrderLists(std::vector<PaintLayer*> neg, std::vector<PaintLayer*> zeroAndAuto, std::vector<PaintLayer*> pos);

 private:
  friend class PaintLayerTree;
  const layout::LayoutBoxModelObject& object_;
  PaintLayer* parent_;
  std::vector<PaintLayer*> children_;
  std::vector<PaintLayer*> negZOrder_, posZOrder_, normalFlowAndZero_;
  PropertyTreeState localState_, contentsState_;
  int zIndex_ = 0;
  bool isStackingContext_ = false, isPositioned_ = false, hasEffects_ = false, isScrollContainer_ = false;
  bool isInTopLayer_ = false, isInline_ = false, needsIsolation_ = false, hasHiddenBackface_ = false;
};

class PaintLayerTree {
 public:
  PaintLayerTree();
  ~PaintLayerTree();
  PaintLayerTree(const PaintLayerTree&) = delete;
  PaintLayerTree& operator=(const PaintLayerTree&) = delete;

  void update(const layout::LayoutView&);    // pre-paint; rebuilt every frame in v1
  const PaintLayer& root() const;            // the LayoutView's layer (valid after update)
  bool isEmpty() const { return layers_.empty(); }
  const PaintLayer* layerFor(const layout::LayoutObject&) const;    // nearest enclosing layer
  const PaintLayer* layerOwnedBy(const layout::LayoutObject&) const;   // the object's own layer, if any
  PaintLayer* mutableLayerOwnedBy(const layout::LayoutObject&);
  const std::vector<std::unique_ptr<PaintLayer>>& layers() const { return layers_; }   // tree pre-order
  const std::vector<PaintLayer*>& topLayerList() const { return topLayer_; }   // tree order: each ::backdrop, then its element
  bool hasInlineLayers() const { return hasInlineLayers_; }

 private:
  std::vector<std::unique_ptr<PaintLayer>> layers_;
  std::vector<PaintLayer*> topLayer_;
  bool hasInlineLayers_ = false;
  std::unordered_map<const layout::LayoutObject*, PaintLayer*> byObject_;
};

// Layer criteria shared with the property-tree builder (paint.md §3.1, ARCHITECTURE.md §10 triggers).
bool boxNeedsPaintLayer(const layout::LayoutObject&);
bool boxIsStackingContext(const layout::LayoutObject&);
bool boxHasOverflowClip(const layout::LayoutObject&);
bool boxIsScrollContainer(const layout::LayoutObject&);
// The self-painting LayoutInline that `object`'s fragments in its line boxes belong to: its nearest inline ancestor with a
// layer. Null when none, or when `layers` has no inline layers at all.
const layout::LayoutObject* selfPaintingInlineFor(const layout::LayoutObject&, const PaintLayerTree& layers);

}  // namespace web::paint
