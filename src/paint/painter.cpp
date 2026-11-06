// paintDocument (docs/design/paint.md §3.3): canvas background, then the root layer in Appendix E order.
#include "paint/painter.h"

#include "dom/document.h"
#include "dom/element.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/paint_layer.h"
#include "paint/property_trees.h"
#include "paint/stacking/layer_painter.h"
#include "style/computed_style.h"
#include "style/types/backgrounds.h"

namespace web::paint {

PaintContext::PaintContext(DisplayListBuilder& builder, const PaintOptions& options, const PropertyTrees& trees,
                           const PaintLayerTree& layers, const layout::LayoutView& view)
    : builder_(builder), options_(options), trees_(trees), layers_(layers), view_(view) {
  setState(PropertyTreeState{});
}

void PaintContext::updateLocalCull() {
  localCullValid_ = true;
  if (noCullDepth_ > 0 || !trees_.isAffineToRoot(state_.transform)) {
    localCull_ = infiniteRect();
    return;
  }
  uint64_t key = static_cast<uint64_t>(state_.transform) << 32 | state_.clip;
  auto it = cullCache_.find(key);
  if (it != cullCache_.end()) {
    localCull_ = it->second;
    return;
  }
  localCull_ = trees_.clipRectInTransformSpace(state_.clip, state_.transform);
  if (!options_.cullRect.isEmpty()) {
    std::optional<gfx::Transform> inverse = trees_.transformToAncestor(state_.transform, 0).inverse();
    localCull_ = localCull_.intersection(inverse ? inverse->mapRect(options_.cullRect) : options_.cullRect);
  }
  cullCache_[key] = localCull_;
}

void PaintContext::setState(PropertyTreeState s) {
  bool spaceChanged = s.transform != state_.transform || s.clip != state_.clip || !localCullValid_;
  state_ = s;
  builder_.setState(s);
  if (spaceChanged) updateLocalCull();
}

void PaintContext::beginNoCull() {
  ++noCullDepth_;
  localCullValid_ = false;
  updateLocalCull();
}

void PaintContext::endNoCull() {
  --noCullDepth_;
  localCullValid_ = false;
  updateLocalCull();
}

namespace {

gfx::Color backgroundColorOf(const style::ComputedStyle& s) { return s.visitedDependentColor(css::PropertyId::BackgroundColor); }

bool hasBackgroundImage(const style::ComputedStyle& s) {
  for (const RefPtr<style::StyleImage>& image : s.backgroundImage().items)
    if (image) return true;
  return false;
}

// CSS Backgrounds 3 §2.11.2: the root element's background paints the canvas; in HTML, a root with a transparent
// background and no background image takes the <body> element's instead.
const layout::LayoutObject* canvasBackgroundSource(const layout::LayoutView& view, gfx::Color& color) {
  dom::Element* rootElement = view.document().documentElement();
  const layout::LayoutObject* root = rootElement ? rootElement->layoutObject() : nullptr;
  if (!root) return nullptr;
  color = backgroundColorOf(root->style());
  if (!color.isTransparent() || hasBackgroundImage(root->style())) return root;
  dom::Element* body = view.document().body();
  const layout::LayoutObject* bodyObject = body ? body->layoutObject() : nullptr;
  if (bodyObject && bodyObject->parent() == root) {
    color = backgroundColorOf(bodyObject->style());
    if (!color.isTransparent() || hasBackgroundImage(bodyObject->style())) return bodyObject;
  }
  return root;
}

}  // namespace

RefPtr<const DisplayList> paintDocument(const layout::LayoutView& view, const PaintLayerTree& layers,
                                        const PropertyTrees& trees, const PaintOptions& options) {
  DisplayListBuilder builder(&trees, options.cullRect);
  if (layers.isEmpty()) return builder.finish();
  PaintContext ctx(builder, options, trees, layers, view);
  // CSS Compositing 1 §3.2: the page's root group, when something blends in it (see PaintLayerTree::update).
  const bool isolateRoot = layers.root().needsIsolation();
  if (isolateRoot) {
    LayerParams group;
    group.isolate = true;
    builder.beginLayer(std::move(group));
  }
  gfx::Color background = gfx::Color::transparent();
  ctx.setCanvasBackgroundSource(canvasBackgroundSource(view, background));
  if (!background.isTransparent()) {
    // The canvas is infinite; the viewport (in viewport space, unscrolled) is all of it that can be visible.
    gfx::Rect canvas(0, 0, view.viewportSize().width.toFloat(), view.viewportSize().height.toFloat());
    if (!options.cullRect.isEmpty()) canvas = canvas.unionRect(options.cullRect);
    auto fillCanvas = [&builder, &ctx, canvas, background] {
      ctx.setState(PropertyTreeState{});
      builder.fillRect(canvas, gfx::Paint::solid(background));
    };
    // The root element's effect group, if any, wraps the fill (see paintLayerInGroup).
    const layout::LayoutObject* rootObject = view.document().documentElement() ? view.document().documentElement()->layoutObject() : nullptr;
    const BoxPaintProperties* rootProps = rootObject ? trees.propertiesFor(*rootObject) : nullptr;
    if (rootProps && rootProps->ownEffect && layers.layerOwnedBy(*rootObject)) ctx.setPendingCanvasBackground(fillCanvas);
    else fillCanvas();
  }
  paintLayer(layers.root(), ctx);
  if (isolateRoot) builder.endLayer();
  return builder.finish();
}

RefPtr<const DisplayList> paintDocument(const layout::LayoutView& view, const PaintOptions& options) {
  PaintLayerTree layers;
  layers.update(view);
  PropertyTrees trees;
  PaintPropertyTreeBuilder().update(view, layers, trees);
  return paintDocument(view, layers, trees, options);
}

}  // namespace web::paint
