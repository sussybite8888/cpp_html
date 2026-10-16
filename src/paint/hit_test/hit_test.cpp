// Wave-0 hit testing (w0-paint; paint-hit-test owns this directory): reverse paint order over the PaintLayer tree
// (positive z, z = 0 / positioned, normal-flow content children before parents, negative z, own background), the
// point mapped through inverse transforms, clips along the containing-block chain and scroll translations.
// pointer-events, inert, border radii, clip-path and child frames are added by paint-hit-test.
#include "paint/hit_test/hit_test.h"

#include <algorithm>

#include "dom/document.h"
#include "dom/element.h"
#include "dom/geometry/caret_position.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/inline/inline_item.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/foreign_paint.h"
#include "paint/paint_layer.h"
#include "paint/property_trees.h"
#include "style/computed_style.h"

namespace web::paint {

namespace {

using layout::PhysicalBoxFragment;
using layout::PhysicalOffset;

class HitTester {
 public:
  HitTester(const PaintLayerTree& layers, const PropertyTrees& trees, gfx::DoublePoint point, const HitTestRequest& request,
            HitTestResult& result)
      : layers_(layers), trees_(trees), point_(point), request_(request), result_(result) {}

  // Returns true when the walk should stop (a hit, unless list-based).
  bool hitLayer(const PaintLayer& layer) {
    const layout::LayoutObject& object = layer.layoutObject();
    const PhysicalBoxFragment* fragment =
        object.isBox() ? static_cast<const layout::LayoutBox&>(object).firstFragment() : nullptr;
    const BoxPaintProperties* props = trees_.propertiesFor(object);
    PhysicalOffset offset = props ? props->paintOffset : PhysicalOffset{};
    bool sc = layer.isStackingContext();
    if (sc && (hitList(layer.positiveZOrderList()) || hitList(layer.normalFlowAndZeroList()))) return true;
    if (fragment && hitChildren(*fragment, offset, props ? props->contents : PropertyTreeState{})) return true;
    if (sc && hitList(layer.negativeZOrderList())) return true;
    return fragment && !object.isView() && hitSelf(*fragment, offset, props ? props->local : PropertyTreeState{});
  }

 private:
  bool hitList(const std::vector<PaintLayer*>& list) {
    for (auto it = list.rbegin(); it != list.rend(); ++it)
      if (hitLayer(**it)) return true;
    return false;
  }

  std::optional<gfx::DoublePoint> toLocal(PropertyTreeState state) const {
    gfx::Rect clip = trees_.clipRectInTransformSpace(state.clip, state.transform);
    std::optional<gfx::Transform> inverse = trees_.transformToAncestor(state.transform, 0).inverse();
    if (!inverse) return std::nullopt;   // a singular transform hides the content
    std::optional<gfx::DoublePoint> local = inverse->mapPoint(point_);
    if (!local || !clip.contains(gfx::Point(static_cast<float>(local->x), static_cast<float>(local->y)))) return std::nullopt;
    return local;
  }

  static bool contains(PhysicalOffset offset, layout::PhysicalSize size, gfx::DoublePoint p) {
    double x = offset.left.toDouble(), y = offset.top.toDouble();
    return p.x >= x && p.y >= y && p.x < x + size.width.toDouble() && p.y < y + size.height.toDouble();
  }

  bool record(const layout::LayoutObject& object, PhysicalOffset offset, gfx::DoublePoint local) {
    const layout::LayoutObject* withNode = &object;
    while (withNode && !withNode->node()) withNode = withNode->parent();
    if (!withNode) return false;
    dom::Node* node = withNode->node();
    dom::Element* element = node->isElementNode() ? static_cast<dom::Element*>(node) : node->parentElement();
    if (!element) return false;   // the document itself (LayoutView): the caller falls back to the root element
    if (!result_.layoutObject) {
      result_.innerNode = node;
      result_.innerElement = element;
      result_.layoutObject = &object;
      result_.localPoint = {gfx::LayoutUnit(local.x - offset.left.toDouble()), gfx::LayoutUnit(local.y - offset.top.toDouble())};
    }
    if (!request_.has(HitTestRequest::ListBased)) return true;
    // Children are tested before their parents, so the list is top-most first; ancestors join when their own
    // boxes are hit.
    if (std::find(result_.listBased.begin(), result_.listBased.end(), element) == result_.listBased.end())
      result_.listBased.push_back(element);
    return false;
  }

  bool hitSelf(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState state) {
    const layout::LayoutObject* o = f.layoutObject();
    if (!o || f.style().visibility() != style::EVisibility::Visible) return false;
    std::optional<gfx::DoublePoint> local = toLocal(state);
    if (!local) return false;
    if (ForeignPainter* foreign = foreignPainterFor(*o)) {
      gfx::LayoutPoint p{gfx::LayoutUnit(local->x - offset.left.toDouble()), gfx::LayoutUnit(local->y - offset.top.toDouble())};
      if (foreign->hitTest(*o, p, request_, result_)) return !request_.has(HitTestRequest::ListBased);
    }
    return contains(offset, f.size(), *local) && record(*o, offset, *local);
  }

  bool hitText(const layout::PhysicalTextFragment& t, PhysicalOffset offset, PropertyTreeState state) {
    if (t.style().visibility() != style::EVisibility::Visible) return false;
    std::optional<gfx::DoublePoint> local = toLocal(state);
    if (!local || !contains(offset, t.size(), *local)) return false;
    bool first = !result_.layoutObject;
    bool stop = record(t.layoutText(), offset, *local);
    if (first && result_.layoutObject && request_.has(HitTestRequest::TextOffsets)) textPosition(t, local->x - offset.left.toDouble());
    return stop;
  }

  // Caret offset from the fragment's shape result, mapped back to DOM offsets through the OffsetMapping.
  void textPosition(const layout::PhysicalTextFragment& t, double x) {
    uint32_t offset = t.startOffset();
    const layout::ShapeResultView& view = t.shape();
    if (!view.isEmpty()) {
      size_t o = view.result->offsetForPosition(static_cast<float>(x) + view.startOffsetX);
      offset = static_cast<uint32_t>(std::clamp<size_t>(o, t.startOffset(), t.endOffset()));
    }
    const layout::OffsetMapping* mapping = t.itemsData() ? t.itemsData()->offsetMapping.get() : nullptr;
    if (mapping) {
      layout::OffsetMapping::DomPosition pos = mapping->domPosition(offset, false);
      if (pos.node) result_.textPosition = std::make_pair(const_cast<dom::Node*>(pos.node), pos.offset);
    } else if (dom::Node* node = t.layoutText().node()) {
      result_.textPosition = std::make_pair(node, offset - t.startOffset());
    }
  }

  bool hitBox(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState inherited) {
    const layout::LayoutObject* o = f.layoutObject();
    if (o) {
      const PaintLayer* l = layers_.layerOwnedBy(*o);
      if (l && l->isSelfPaintingLayer()) return false;   // tested through the z-order lists
    }
    const BoxPaintProperties* props = o && !f.isInlineBox() ? trees_.propertiesFor(*o) : nullptr;
    PropertyTreeState local = props ? props->local : inherited;
    if (hitChildren(f, offset, props ? props->contents : inherited)) return true;
    return hitSelf(f, offset, local);
  }

  bool hitChildren(const PhysicalBoxFragment& f, PhysicalOffset offset, PropertyTreeState state) {
    const auto& children = f.children();
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
      const layout::PhysicalFragment& child = *it->fragment;
      PhysicalOffset childOffset = offset + it->offset;
      if (child.isBox()) {
        if (hitBox(static_cast<const PhysicalBoxFragment&>(child), childOffset, state)) return true;
      } else if (child.isText()) {
        if (hitText(static_cast<const layout::PhysicalTextFragment&>(child), childOffset, state)) return true;
      } else if (child.isLineBox()) {
        const auto& items = static_cast<const layout::PhysicalLineBoxFragment&>(child).children();
        for (auto li = items.rbegin(); li != items.rend(); ++li) {
          PhysicalOffset itemOffset = childOffset + li->offset;
          const layout::PhysicalFragment& item = *li->fragment;
          if (item.isText() && hitText(static_cast<const layout::PhysicalTextFragment&>(item), itemOffset, state)) return true;
          if (item.isBox() && hitBox(static_cast<const PhysicalBoxFragment&>(item), itemOffset, state)) return true;
        }
      }
    }
    return false;
  }

  const PaintLayerTree& layers_;
  const PropertyTrees& trees_;
  gfx::DoublePoint point_;
  const HitTestRequest& request_;
  HitTestResult& result_;
};

const layout::LayoutView* viewFor(dom::Document& document) {
  document.updateStyleAndLayoutIfNeeded();
  dom::Element* root = document.documentElement();
  return root && root->layoutObject() ? &root->layoutObject()->view() : nullptr;
}

// CSSOM View §5: points outside the viewport hit nothing.
bool inViewport(const layout::LayoutView& view, double x, double y) {
  return x >= 0 && y >= 0 && x < view.viewportSize().width.toDouble() && y < view.viewportSize().height.toDouble();
}

}  // namespace

bool hitTest(const layout::LayoutView&, const PaintLayerTree& layers, const PropertyTrees& trees,
             gfx::LayoutPoint point, const HitTestRequest& request, HitTestResult& result) {
  if (layers.isEmpty()) return false;
  HitTester(layers, trees, gfx::DoublePoint(point.x.toDouble(), point.y.toDouble()), request, result).hitLayer(layers.root());
  return result.layoutObject != nullptr || !result.listBased.empty();
}

bool hitTest(const layout::LayoutView& view, gfx::LayoutPoint point, const HitTestRequest& request, HitTestResult& result) {
  PaintLayerTree layers;
  layers.update(view);
  PropertyTrees trees;
  PaintPropertyTreeBuilder().update(view, layers, trees);
  return hitTest(view, layers, trees, point, request, result);
}

dom::Element* elementFromPoint(dom::Document& document, double x, double y) {
  const layout::LayoutView* view = viewFor(document);
  if (!view || !inViewport(*view, x, y)) return nullptr;
  HitTestResult result;
  hitTest(*view, {gfx::LayoutUnit(x), gfx::LayoutUnit(y)}, HitTestRequest{HitTestRequest::ReadOnly | HitTestRequest::Active}, result);
  return result.innerElement ? result.innerElement : document.documentElement();
}

std::vector<dom::Element*> elementsFromPoint(dom::Document& document, double x, double y) {
  const layout::LayoutView* view = viewFor(document);
  if (!view || !inViewport(*view, x, y)) return {};
  HitTestResult result;
  hitTest(*view, {gfx::LayoutUnit(x), gfx::LayoutUnit(y)},
          HitTestRequest{HitTestRequest::ReadOnly | HitTestRequest::Active | HitTestRequest::ListBased}, result);
  std::vector<dom::Element*> out = std::move(result.listBased);
  dom::Element* root = document.documentElement();
  if (root && std::find(out.begin(), out.end(), root) == out.end()) out.push_back(root);   // the root is always hit
  return out;
}

RefPtr<dom::CaretPosition> caretPositionFromPoint(dom::Document& document, double x, double y) {
  const layout::LayoutView* view = viewFor(document);
  if (!view || !inViewport(*view, x, y)) return nullptr;
  HitTestResult result;
  hitTest(*view, {gfx::LayoutUnit(x), gfx::LayoutUnit(y)},
          HitTestRequest{HitTestRequest::ReadOnly | HitTestRequest::Active | HitTestRequest::TextOffsets}, result);
  if (result.textPosition) return dom::CaretPosition::create(*result.textPosition->first, result.textPosition->second);
  if (result.innerNode) return dom::CaretPosition::create(*result.innerNode, 0);
  return nullptr;
}

}  // namespace web::paint
