// Hit testing entry points (docs/design/paint.md §7): the trees the walk runs over, the document-level CSSOM View functions,
// retargeting of results into the scope the caller asked from, and frame content (AllowChildFrameContent).
#include "paint/hit_test/hit_test.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_set>

#include "dom/document.h"
#include "dom/element.h"
#include "dom/shadow_root.h"
#include "dom/tree_scope.h"
#include "html/frame_owner.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "paint/hit_test/hit_walk.h"
#include "paint/paint_layer.h"
#include "paint/property_trees.h"

namespace web::paint {

namespace {

HitTestTreeSource* gTreeSource = nullptr;

// The trees a walk runs over: the frame's own when it supplies them, otherwise built here (pre-paint, paint.md §3.1-§3.2).
struct FrameTrees {
  std::unique_ptr<PaintLayerTree> ownedLayers;
  std::unique_ptr<PropertyTrees> ownedTrees;
  const PaintLayerTree* layers = nullptr;
  const PropertyTrees* trees = nullptr;
};

FrameTrees treesFor(const layout::LayoutView& view) {
  FrameTrees t;
  if (gTreeSource && gTreeSource->treesFor(view, t.layers, t.trees) && t.layers && t.trees) return t;
  t.ownedLayers = std::make_unique<PaintLayerTree>();
  t.ownedLayers->update(view);
  t.ownedTrees = std::make_unique<PropertyTrees>();
  PaintPropertyTreeBuilder().update(view, *t.ownedLayers, *t.ownedTrees);
  t.layers = t.ownedLayers.get();
  t.trees = t.ownedTrees.get();
  return t;
}

bool walk(const layout::LayoutView& view, gfx::DoublePoint point, const HitTestRequest& request, HitTestResult& result, int depth) {
  FrameTrees t = treesFor(view);
  return HitWalk(*t.layers, *t.trees, point, request, result, depth).run();
}

const layout::LayoutView* viewFor(dom::Document& document) {
  document.updateStyleAndLayoutIfNeeded();
  dom::Element* root = document.documentElement();
  if (!root || !root->layoutObject()) return nullptr;
  const layout::LayoutView& view = root->layoutObject()->view();
  // Never walk a tree whose layout is behind the DOM (a script just mutated it and the document has no host to update it): the
  // layout objects of removed nodes are gone and the fragments of dirty ones are stale. Nothing is hit until layout catches up.
  return view.selfOrDescendantNeedsLayout() ? nullptr : &view;
}

// DOM §4.2.2.1 retargeting against a scope: climb out of shadow trees below it until the node is in the scope's own tree.
dom::Element* elementInScope(dom::TreeScope& scope, dom::Node* node) {
  for (int guard = 0; node && guard < 256; ++guard) {
    if (&node->treeScope() == &scope) break;
    dom::ContainerNode& root = node->treeScope().rootNode();
    if (!root.isShadowRoot()) return nullptr;   // outside the scope
    node = &static_cast<dom::ShadowRoot&>(root).host();
  }
  if (!node || &node->treeScope() != &scope) return nullptr;
  if (node->isElementNode()) return static_cast<dom::Element*>(node);
  return node->parentElement();   // text: the element around it; a shadow root or the document itself: none
}

}  // namespace

void setHitTestTreeSource(HitTestTreeSource* source) { gTreeSource = source; }

bool hitDocumentAt(dom::Document& document, double x, double y, uint32_t flags, HitTestResult& result) {
  const layout::LayoutView* view = viewFor(document);
  // CSSOM View §5: a point outside the viewport hits nothing.
  if (!view || !std::isfinite(x) || !std::isfinite(y) || x < 0 || y < 0 || x >= view->viewportSize().width.toDouble() ||
      y >= view->viewportSize().height.toDouble())
    return false;
  walk(*view, {snapToLayoutUnit(x), snapToLayoutUnit(y)}, HitTestRequest{flags}, result, 0);
  return true;
}

bool hitChildFrame(const layout::LayoutObject& owner, gfx::DoublePoint point, const HitTestRequest& request, HitTestResult& result, int depth) {
  auto* element = dynamic_cast<html::HTMLFrameOwnerElement*>(owner.node());
  html::FrameOwnerHost* host = element ? html::frameOwnerHost(element->document()) : nullptr;
  dom::Document* child = host ? host->contentDocument(*element) : nullptr;   // the host's answer, not the script-visible same-origin one
  const layout::LayoutView* view = child ? viewFor(*child) : nullptr;
  if (!view) return false;
  HitTestResult inner;
  walk(*view, point, request, inner, depth);
  if (!inner.layoutObject) {   // the frame's canvas: its root element
    dom::Element* root = child->documentElement();
    inner.innerNode = inner.innerElement = root;
    inner.layoutObject = root ? root->layoutObject() : nullptr;
    inner.document = child;
    inner.localPoint = {gfx::LayoutUnit(point.x), gfx::LayoutUnit(point.y)};
    if (!inner.layoutObject) return false;
  }
  result = std::move(inner);
  return true;
}

bool hitTest(const layout::LayoutView&, const PaintLayerTree& layers, const PropertyTrees& trees, gfx::LayoutPoint point,
             const HitTestRequest& request, HitTestResult& result) {
  return HitWalk(layers, trees, {snapToLayoutUnit(point.x.toDouble()), snapToLayoutUnit(point.y.toDouble())}, request, result, 0).run();
}

bool hitTest(const layout::LayoutView& view, gfx::LayoutPoint point, const HitTestRequest& request, HitTestResult& result) {
  return walk(view, {snapToLayoutUnit(point.x.toDouble()), snapToLayoutUnit(point.y.toDouble())}, request, result, 0);
}

dom::Element* elementFromPoint(dom::TreeScope& scope, double x, double y) {
  dom::Document& document = scope.scopeDocument();
  HitTestResult result;
  if (!hitDocumentAt(document, x, y, HitTestRequest::ReadOnly | HitTestRequest::Active, result)) return nullptr;
  // Nothing under the point but the canvas: the root element is what is there.
  dom::Node* node = result.innerNode ? result.innerNode : document.documentElement();
  return elementInScope(scope, node);
}

std::vector<dom::Element*> elementsFromPoint(dom::TreeScope& scope, double x, double y) {
  dom::Document& document = scope.scopeDocument();
  HitTestResult result;
  if (!hitDocumentAt(document, x, y, HitTestRequest::ReadOnly | HitTestRequest::Active | HitTestRequest::ListBased, result)) return {};
  std::vector<dom::Element*> out;
  std::unordered_set<const dom::Element*> seen;
  auto add = [&](dom::Node* node) {
    dom::Element* e = elementInScope(scope, node);
    if (e && seen.insert(e).second) out.push_back(e);
  };
  for (dom::Element* e : result.listBased) add(e);
  if (scope.isDocumentScope()) add(document.documentElement());   // the root is always under the point
  return out;
}

dom::Element* elementFromPoint(dom::Document& document, double x, double y) { return elementFromPoint(static_cast<dom::TreeScope&>(document), x, y); }

std::vector<dom::Element*> elementsFromPoint(dom::Document& document, double x, double y) {
  return elementsFromPoint(static_cast<dom::TreeScope&>(document), x, y);
}

}  // namespace web::paint
