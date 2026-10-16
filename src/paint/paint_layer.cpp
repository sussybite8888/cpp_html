// PaintLayer tree construction (docs/design/paint.md §3.1; Blink's LayoutBoxModelObject::LayerTypeRequired).
#include "paint/paint_layer.h"

#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/effects/effects.h"
#include "paint/stacking/z_order.h"
#include "style/computed_style.h"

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

}  // namespace

bool boxHasOverflowClip(const layout::LayoutObject& o) {
  if (!o.isBox() || o.isView()) return false;
  return o.style().overflowX() != style::EOverflow::Visible || o.style().overflowY() != style::EOverflow::Visible;
}

// CSS Overflow 3 §3: hidden, scroll and auto make a scroll container; clip does not.
bool boxIsScrollContainer(const layout::LayoutObject& o) {
  if (!o.isBox() || o.isView()) return false;
  auto scrolls = [](style::EOverflow v) { return v != style::EOverflow::Visible && v != style::EOverflow::Clip; };
  return scrolls(o.style().overflowX()) || scrolls(o.style().overflowY());
}

bool boxIsStackingContext(const layout::LayoutObject& o) {
  if (o.isView()) return true;
  if (!o.isBox()) return false;
  return o.style().establishesStackingContext() || isZIndexedFlexOrGridItem(o) || styleHasEffects(o.style());
}

// Wave 0 creates layers for boxes only; positioned LayoutInlines paint in their line boxes (paint-core adds
// inline layers with InlineBox fragment painting).
bool boxNeedsPaintLayer(const layout::LayoutObject& o) {
  if (o.isView()) return true;
  if (!o.isBox()) return false;
  return boxIsStackingContext(o) || isPositioned(o) || boxHasOverflowClip(o);
}

PaintLayer::PaintLayer(const layout::LayoutBoxModelObject& object, PaintLayer* parent) : object_(object), parent_(parent) {
  const style::ComputedStyle& s = object.style();
  isStackingContext_ = boxIsStackingContext(object);
  isPositioned_ = isPositioned(object) && !object.isView();
  hasEffects_ = styleHasEffects(s);
  isScrollContainer_ = boxIsScrollContainer(object);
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
  // Pre-order walk of the layout tree; each frame carries the nearest enclosing layer of its object.
  struct Frame { const layout::LayoutObject* object; PaintLayer* enclosing; };
  std::vector<Frame> stack{{&view, nullptr}};
  while (!stack.empty()) {
    Frame f = stack.back();
    stack.pop_back();
    PaintLayer* enclosing = f.enclosing;
    if (boxNeedsPaintLayer(*f.object)) {
      auto layer = std::make_unique<PaintLayer>(static_cast<const layout::LayoutBoxModelObject&>(*f.object), enclosing);
      if (enclosing) enclosing->children_.push_back(layer.get());
      enclosing = layer.get();
      byObject_[f.object] = layer.get();
      layers_.push_back(std::move(layer));
    }
    // Push children in reverse so they pop in tree order.
    std::vector<const layout::LayoutObject*> children;
    for (const layout::LayoutObject* c = f.object->firstChild(); c; c = c->nextSibling()) children.push_back(c);
    for (auto it = children.rbegin(); it != children.rend(); ++it) stack.push_back({*it, enclosing});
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
