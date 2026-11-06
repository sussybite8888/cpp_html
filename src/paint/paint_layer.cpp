// PaintLayer tree construction (docs/design/paint.md §3.1; Blink's LayoutBoxModelObject::LayerTypeRequired).
#include "paint/paint_layer.h"

#include <algorithm>

#include "dom/document.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/effects/effects.h"
#include "paint/stacking/z_order.h"
#include "style/computed_style.h"
#include "style/types/box.h"

namespace web::paint {

namespace {

bool isFlexOrGridContainerDisplay(style::EDisplay d) {
  return d == style::EDisplay::Flex || d == style::EDisplay::InlineFlex || d == style::EDisplay::Grid ||
         d == style::EDisplay::InlineGrid;
}

// CSS Flexbox 1 §4.3 / CSS Grid 2 §9.5: flex and grid items with z-index other than auto stack like positioned
// boxes even when static.
bool isZIndexedFlexOrGridItem(const layout::LayoutObject& o) {
  return !o.isOutOfFlowPositioned() && o.parent() && o.style().zIndex().has_value() &&
         isFlexOrGridContainerDisplay(o.parent()->style().display());
}

bool isPositioned(const layout::LayoutObject& o) { return o.style().position() != style::EPosition::Static; }

// CSS Overflow 3 §3.3: the root element's overflow, or else <body>'s, applies to the viewport and not to the element.
// Containment on either stops the propagation from <body> (CSS Contain 2 §3.2, §3.3).
bool overflowAppliesToViewport(const layout::LayoutObject& o) {
  if (o.isDocumentElement()) return true;
  const dom::Node* node = o.node();
  if (!node || !o.parent() || !o.parent()->isDocumentElement()) return false;
  if (node != o.view().document().body()) return false;
  const style::ComputedStyle& root = o.parent()->style();
  if (root.overflowX() != style::EOverflow::Visible || root.overflowY() != style::EOverflow::Visible) return false;
  const style::ContainFlags rootContain = style::containFlags(root), bodyContain = style::containFlags(o.style());
  return !rootContain.layout && !rootContain.paint && !bodyContain.layout && !bodyContain.paint;
}

// CSS 2.1 §11.1.1 via CSS Overflow 3 §3: overflow applies to block containers, flex and grid containers; table rows and
// groups do not clip, and replaced boxes clip their own content (ReplacedPainter).
bool overflowApplies(const layout::LayoutObject& o) {
  if (!o.isBox() || o.isView() || o.isReplaced()) return false;
  switch (o.style().display()) {
    case style::EDisplay::TableRow: case style::EDisplay::TableRowGroup: case style::EDisplay::TableHeaderGroup:
    case style::EDisplay::TableFooterGroup: case style::EDisplay::TableColumn: case style::EDisplay::TableColumnGroup:
      return false;
    default:
      return true;
  }
}

// A stacking trigger that applies to a box but is not in ComputedStyle::establishesStackingContext (CSS Transforms 2 transform-style).
bool isPreserve3d(const layout::LayoutObject& o) {
  return o.isBox() && o.style().transformStyle() == style::ETransformStyle::Preserve3d;
}

bool inlineNeedsLayer(const layout::LayoutObject& o) { return isPositioned(o) || styleHasEffects(o.style()); }

// Transforms and containment do not apply to non-replaced inlines (CSS Transforms 1 §2, CSS Contain 2 §3): only a z-index on
// a positioned inline and the effects make one a stacking context.
bool inlineIsStackingContext(const layout::LayoutObject& o) {
  const style::ComputedStyle& s = o.style();
  return styleHasEffects(s) || (isPositioned(o) && s.zIndex().has_value()) || s.isolation() == style::EIsolation::Isolate;
}

// Filter Effects 2 §3 Backdrop Root: will-change naming a property that makes one makes one. (The names that also make the box
// a stacking context, ComputedStyle::establishesStackingContext: a box without a layer has no surface to stop a backdrop.)
bool willChangeMakesBackdropRoot(const style::ComputedStyle& s) {
  for (const AtomicString& property : s.willChange().properties)
    for (const char* name : {"opacity", "filter", "backdrop-filter", "mix-blend-mode", "clip-path", "mask", "mask-image", "mask-border"})
      if (property.string() == name) return true;
  return false;
}

}  // namespace

bool boxHasOverflowClip(const layout::LayoutObject& o) {
  if (!overflowApplies(o) || overflowAppliesToViewport(o)) return false;
  if (o.style().overflowX() != style::EOverflow::Visible || o.style().overflowY() != style::EOverflow::Visible) return true;
  return style::containFlags(o.style()).paint;   // CSS Contain 2 §3.3: paint containment clips at the overflow clip edge
}

// CSS Overflow 3 §3: hidden, scroll and auto make a scroll container; clip does not.
bool boxIsScrollContainer(const layout::LayoutObject& o) {
  if (!overflowApplies(o) || overflowAppliesToViewport(o)) return false;
  auto scrolls = [](style::EOverflow v) { return v != style::EOverflow::Visible && v != style::EOverflow::Clip; };
  return scrolls(o.style().overflowX()) || scrolls(o.style().overflowY());
}

bool boxIsStackingContext(const layout::LayoutObject& o) {
  if (o.isView()) return true;
  if (o.isInline()) return inlineIsStackingContext(o);
  if (!o.isBox()) return false;
  return o.style().establishesStackingContext() || isZIndexedFlexOrGridItem(o) || styleHasEffects(o.style()) || isPreserve3d(o);
}

bool boxNeedsPaintLayer(const layout::LayoutObject& o) {
  if (o.isView()) return true;
  if (o.isInline()) return inlineNeedsLayer(o);
  if (!o.isBox()) return false;
  if (boxIsStackingContext(o) || isPositioned(o) || boxHasOverflowClip(o)) return true;
  return o.style().backfaceVisibility() == style::EBackfaceVisibility::Hidden;   // Blink: HasHiddenBackface
}

const layout::LayoutObject* selfPaintingInlineFor(const layout::LayoutObject& object, const PaintLayerTree& layers) {
  if (!layers.hasInlineLayers()) return nullptr;
  for (const layout::LayoutObject* p = object.parent(); p && p->isInline(); p = p->parent()) {
    const PaintLayer* layer = layers.layerOwnedBy(*p);
    if (layer && layer->isSelfPaintingLayer()) return p;
  }
  return nullptr;
}

PaintLayer::PaintLayer(const layout::LayoutBoxModelObject& object, PaintLayer* parent) : object_(object), parent_(parent) {
  const style::ComputedStyle& s = object.style();
  isStackingContext_ = boxIsStackingContext(object);
  isPositioned_ = isPositioned(object) && !object.isView();
  // Blink: a hidden backface makes the layer self-painting, whatever else the box is.
  hasHiddenBackface_ = object.isBox() && !object.isView() && s.backfaceVisibility() == style::EBackfaceVisibility::Hidden;
  hasEffects_ = styleHasEffects(s);
  isScrollContainer_ = boxIsScrollContainer(object);
  isInline_ = object.isInline();
  // CSS 2.1 §9.9.1: z-index applies to positioned boxes (and flex/grid items); otherwise it is 0.
  if (isPositioned_ || isZIndexedFlexOrGridItem(object)) zIndex_ = s.zIndex().value_or(0);
}

void PaintLayer::setZOrderLists(std::vector<PaintLayer*> neg, std::vector<PaintLayer*> zeroAndAuto,
                                std::vector<PaintLayer*> pos) {
  negZOrder_ = std::move(neg);
  normalFlowAndZero_ = std::move(zeroAndAuto);
  posZOrder_ = std::move(pos);
}

PaintLayerTree::PaintLayerTree() = default;
PaintLayerTree::~PaintLayerTree() = default;

void PaintLayerTree::update(const layout::LayoutView& view) {
  layers_.clear();
  byObject_.clear();
  topLayer_.clear();
  hasInlineLayers_ = false;
  // CSS Position 4: the top-layer boxes are children of the view; each ::backdrop box precedes its element.
  const auto& topBoxes = view.topLayerBoxes();
  auto inTopLayer = [&](const layout::LayoutObject& o) {
    if (topBoxes.empty() || o.parent() != &view) return false;
    if (o.isPseudoElement() && o.pseudoKey().id == dom::PseudoId::Backdrop) return true;
    return std::find(topBoxes.begin(), topBoxes.end(), &o) != topBoxes.end();
  };
  // Pre-order walk of the layout tree; each frame carries the nearest enclosing layer of its object.
  struct Frame { const layout::LayoutObject* object; PaintLayer* enclosing; };
  std::vector<Frame> stack{{&view, nullptr}};
  std::vector<const layout::LayoutObject*> children;
  while (!stack.empty()) {
    Frame f = stack.back();
    stack.pop_back();
    PaintLayer* enclosing = f.enclosing;
    const bool top = inTopLayer(*f.object);
    if (top || boxNeedsPaintLayer(*f.object)) {
      auto layer = std::make_unique<PaintLayer>(static_cast<const layout::LayoutBoxModelObject&>(*f.object), enclosing);
      if (top) {   // every top-layer box is a stacking context of its own (CSS Position 4)
        layer->isInTopLayer_ = true;
        layer->isStackingContext_ = true;
        topLayer_.push_back(layer.get());
      }
      hasInlineLayers_ = hasInlineLayers_ || layer->isInline_;
      if (enclosing) enclosing->children_.push_back(layer.get());
      enclosing = layer.get();
      byObject_[f.object] = layer.get();
      layers_.push_back(std::move(layer));
    }
    // CSS Contain 2 §4.1 content-visibility: hidden skips its contents (they have no fragments to paint either).
    if (f.object->isBox() && !f.object->isView() && f.object->style().contentVisibility() == style::EContentVisibility::Hidden) continue;
    // Push children in reverse so they pop in tree order.
    children.clear();
    for (const layout::LayoutObject* c = f.object->firstChild(); c; c = c->nextSibling()) children.push_back(c);
    for (auto it = children.rbegin(); it != children.rend(); ++it) stack.push_back({*it, enclosing});
  }
  // CSS Compositing 1 §3.2: everything that creates a stacking context is an isolated group, which only costs a surface
  // when something inside blends. The root stacking context too: the base background is not in the page's group, so an
  // element blends with the canvas only where the page painted one (Chrome paints no blend against a default white page).
  for (auto& layer : layers_) {
    if (layer->object_.style().mixBlendMode() == style::EBlendMode::Normal) continue;
    // The root element's own blend is against the base background (Blink: ViewPainter's separate backdrop).
    if (layer->object_.isDocumentElement()) continue;
    PaintLayer* context = layer->parent_;
    while (context && !context->isStackingContext_) context = context->parent_;
    if (context) context->needsIsolation_ = true;
  }
  // Filter Effects 2 §3: a backdrop stops at its Backdrop Root, and the surface of its group is what stops it. A box that only
  // says will-change has no group until something inside samples a backdrop.
  for (auto& layer : layers_) {
    if (layer->object_.style().backdropFilter().empty()) continue;
    for (PaintLayer* root = layer->parent_; root && !root->hasEffects_; root = root->parent_) {
      if (willChangeMakesBackdropRoot(root->object_.style())) {
        root->needsIsolation_ = true;
        break;
      }
    }
  }
  for (auto& layer : layers_)
    if (layer->isStackingContext()) rebuildZOrderLists(*layer);
}

const PaintLayer& PaintLayerTree::root() const { return *layers_.front(); }

const PaintLayer* PaintLayerTree::layerOwnedBy(const layout::LayoutObject& o) const {
  auto it = byObject_.find(&o);
  return it == byObject_.end() ? nullptr : it->second;
}

PaintLayer* PaintLayerTree::mutableLayerOwnedBy(const layout::LayoutObject& o) {
  auto it = byObject_.find(&o);
  return it == byObject_.end() ? nullptr : it->second;
}

const PaintLayer* PaintLayerTree::layerFor(const layout::LayoutObject& o) const {
  for (const layout::LayoutObject* p = &o; p; p = p->parent())
    if (const PaintLayer* l = layerOwnedBy(*p)) return l;
  return layers_.empty() ? nullptr : layers_.front().get();
}

}  // namespace web::paint
