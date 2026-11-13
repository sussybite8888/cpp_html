// LayoutSVGRoot, the SVG layout objects and the SVG layout object factory (docs/design/svg.md §3).
#include "svg/layout/layout_svg_root.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <vector>

#include "dom/node_traversal.h"
#include "generated/dom/element_names.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_input_node.h"
#include "layout/layout_view.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/layout/layout_svg_foreign_object.h"
#include "svg/layout/svg_geometry.h"
#include "svg/dom_types/svg_length_context.h"
#include "svg/parsing/svg_parsing.h"
#include "svg/registration.h"

namespace web::svg {
namespace {

// The foreignObject boxes below the root (not those of svg roots nested in their HTML content).
std::vector<LayoutSVGForeignObject*> foreignObjectsOf(layout::LayoutObject& root) {
  std::vector<LayoutSVGForeignObject*> out;
  for (layout::LayoutObject* o = root.firstChild(); o;) {
    if (auto* f = dynamic_cast<LayoutSVGForeignObject*>(o)) {
      out.push_back(f);
      o = o->nextInPreOrderAfterChildren(&root);
    } else {
      o = o->nextInPreOrder(&root);
    }
  }
  return out;
}

bool isSVGObject(const layout::LayoutObject* o) {
  return dynamic_cast<const LayoutSVGModelObject*>(o) || dynamic_cast<const LayoutSVGForeignObject*>(o);
}

std::unique_ptr<layout::LayoutObject> makeObject(dom::Element& e) {
  if (renderKindOf(e) == SVGRenderKind::ForeignObject) return std::make_unique<LayoutSVGForeignObject>(e, e.computedStyle());
  return std::make_unique<LayoutSVGModelObject>(e, e.computedStyle());
}

// The replaced sizing of CSS 2.1 §10.3.2 / §10.6.2 sizes the box; the subtree's objects are reconciled first, so an
// element inserted straight into the svg (which the tree builder cannot reach: a replaced box has no box-tree
// children) gets its object. A reconciliation that changes nothing touches no dirty bit.
class SVGRootLayoutAlgorithm final : public layout::ForeignLayoutAlgorithm {
 public:
  RefPtr<const layout::LayoutResult> layout(const layout::BlockNode& node, const layout::ConstraintSpace& space) override {
    auto* root = dynamic_cast<LayoutSVGRoot*>(node.box());
    if (!root) return layout::layoutReplaced(node, space, nullptr);
    syncSVGLayoutTree(*root);
    std::vector<LayoutSVGForeignObject*> foreign = foreignObjectsOf(*root);
    layout::LayoutObject* top = root;
    while (top->parent()) top = top->parent();
    if (top->isView())
      for (LayoutSVGForeignObject* f : foreign) f->attachContentIfNeeded(static_cast<layout::LayoutView&>(*top));
    RefPtr<const layout::LayoutResult> result = layout::layoutReplaced(node, space, nullptr);
    if (!foreign.empty() && result->status() == layout::LayoutResult::Status::Success) {
      // The foreignObject boxes are laid out in user space, which the root's new content box defines: the result goes
      // in early (BlockNode::layout stores it again).
      root->setLayoutResult(result, 0);
      for (LayoutSVGForeignObject* f : foreign) f->layoutInRoot(*root);
    }
    return result;
  }
  layout::MinMaxSizesResult computeMinMaxSizes(const layout::BlockNode& node, const layout::ConstraintSpace& space,
                                               layout::MinMaxSizesType type) override {
    return layout::computeMinMaxSizesReplaced(node, space, type);
  }
};

SVGRootLayoutAlgorithm& rootAlgorithm() {
  static SVGRootLayoutAlgorithm algorithm;
  return algorithm;
}

constexpr int kMaxObjectDepth = 512;
constexpr size_t kMaxObjects = 200000;   // a script-built SVG beyond this keeps its first objects only

// The elements that get objects below `parent` (its flat-tree children; for a switch only the selected child).
std::vector<dom::Element*> wantedChildren(const dom::Element& parent) {
  std::vector<dom::Element*> out;
  if (isSVGElementNamed(parent, "switch")) {
    if (SVGElement* selected = static_cast<const SVGSwitchElement&>(parent).selectedChild())
      if (svgElementWantsLayoutObject(*selected)) out.push_back(selected);
    return out;
  }
  for (dom::Element* c = dom::FlatTreeTraversal::firstChildElement(parent); c; c = dom::FlatTreeTraversal::nextSiblingElement(*c))
    if (svgElementWantsLayoutObject(*c)) out.push_back(c);
  return out;
}

// Reconciles the children of `object` (the object of `element`) with wantedChildren(); recursion depth-first with an
// explicit stack. Objects that are not LayoutSVGModelObjects of wanted children (stale ones, text the tree builder
// attached) are destroyed.
bool reconcile(layout::LayoutObject& rootObject, const dom::Element& rootElement) {
  bool changed = false;
  size_t count = 0;
  struct Item {
    layout::LayoutObject* object;
    const dom::Element* element;
    int depth;
  };
  std::vector<Item> stack{{&rootObject, &rootElement, 0}};
  while (!stack.empty()) {
    Item item = stack.back();
    stack.pop_back();
    // A foreignObject's children are CSS boxes, which the tree builder keeps.
    if (dynamic_cast<LayoutSVGForeignObject*>(item.object)) continue;
    std::vector<dom::Element*> wanted = item.depth < kMaxObjectDepth ? wantedChildren(*item.element) : std::vector<dom::Element*>();
    if (count + wanted.size() > kMaxObjects) wanted.resize(count < kMaxObjects ? kMaxObjects - count : 0);
    count += wanted.size();
    // Already in order?
    bool same = true;
    layout::LayoutObject* c = item.object->firstChild();
    for (dom::Element* e : wanted) {
      if (!c || c->node() != e || !isSVGObject(c) ||
          (renderKindOf(*e) == SVGRenderKind::ForeignObject) != (dynamic_cast<LayoutSVGForeignObject*>(c) != nullptr)) {
        same = false;
        break;
      }
      c = c->nextSibling();
    }
    same = same && !c;
    if (!same) {
      changed = true;
      // Keep the objects of wanted elements (wherever they are), drop everything else, then re-append in order.
      std::unordered_map<const dom::Node*, std::unique_ptr<layout::LayoutObject>> mine;
      while (layout::LayoutObject* child = item.object->firstChild()) {
        std::unique_ptr<layout::LayoutObject> owned = item.object->removeChild(*child);
        if (isSVGObject(owned.get()) && std::find(wanted.begin(), wanted.end(), owned->node()) != wanted.end())
          mine[owned->node()] = std::move(owned);
        // anything else is destroyed here (its node's registration goes with it)
      }
      std::vector<std::unique_ptr<layout::LayoutObject>> kept;
      kept.reserve(wanted.size());
      for (dom::Element* e : wanted) {
        std::unique_ptr<layout::LayoutObject> o;
        if (auto it = mine.find(e); it != mine.end()) {
          o = std::move(it->second);
        } else if (layout::LayoutObject* existing = e->layoutObject(); existing && isSVGObject(existing)) {
          if (layout::LayoutObject* p = existing->parent()) o = p->removeChild(*existing);
        }
        // A foreignObject that stopped (or started) being one changes its kind of object.
        if (o && (renderKindOf(*e) == SVGRenderKind::ForeignObject) != (dynamic_cast<LayoutSVGForeignObject*>(o.get()) != nullptr)) o.reset();
        if (!o) o = makeObject(*e);
        kept.push_back(std::move(o));
      }
      for (auto& o : kept) item.object->insertChild(std::move(o), nullptr);
    }
    for (layout::LayoutObject* child = item.object->firstChild(); child; child = child->nextSibling()) {
      // A changed style object reaches the object here when the tree builder had no change record for it.
      auto* e = static_cast<dom::Element*>(child->node());
      const auto* fo = dynamic_cast<LayoutSVGForeignObject*>(child);
      const std::shared_ptr<const style::ComputedStyle>& current = fo ? fo->sourceStyle() : child->styleRef();
      if (e->computedStyle() && e->computedStyle() != current) child->setStyle(e->computedStyle(), {});
      stack.push_back({child, e, item.depth + 1});
    }
  }
  return changed;
}

}  // namespace

LayoutSVGRoot::LayoutSVGRoot(dom::Element& element, std::shared_ptr<const style::ComputedStyle> style)
    : LayoutReplaced(&element, std::move(style), ReplacedKind::Other) {}

const SVGSVGElement& LayoutSVGRoot::svgElement() const { return static_cast<const SVGSVGElement&>(*node()); }

layout::ForeignLayoutAlgorithm* LayoutSVGRoot::foreignLayoutAlgorithm() const { return &rootAlgorithm(); }

std::optional<gfx::DoubleSize> LayoutSVGRoot::contentSize() const {
  const layout::PhysicalBoxFragment* f = firstFragment();
  if (!f) return std::nullopt;
  const layout::PhysicalRect content = f->contentBoxRect();
  return gfx::DoubleSize(content.width().toDouble(), content.height().toDouble());
}

gfx::DoublePoint LayoutSVGRoot::contentOffset() const {
  const layout::PhysicalBoxFragment* f = firstFragment();
  if (!f) return {};
  const layout::PhysicalRect content = f->contentBoxRect();
  return {content.x().toDouble(), content.y().toDouble()};
}

gfx::IntrinsicSize LayoutSVGRoot::intrinsicSize() const {
  const SVGSVGElement& svg = svgElement();
  auto dimension = [&](const char* attribute) -> std::optional<float> {
    SVGLengthValue v;
    if (!parseLength(svg.getAttribute(AtomicString(attribute)).view(), v) || v.unit == SVGLengthType::Percentage || v.number < 0)
      return std::nullopt;
    double px = 0;
    if (!SVGLengthContext(&svg).resolve(v, SVGLengthMode::Other, px) || !std::isfinite(px)) return std::nullopt;
    // The natural size is in CSS px of the element's zoom.
    const double zoom = style().effectiveZoom() > 0 ? style().effectiveZoom() : 1;
    return static_cast<float>(px * zoom);
  };
  gfx::IntrinsicSize size;
  // An absent attribute is 100% (SVG 2 §5.1.2), which is no natural dimension.
  size.width = dimension("width");
  size.height = dimension("height");
  if (std::optional<gfx::DoubleRect> box = viewBoxOf(svg); box && box->width > 0 && box->height > 0)
    size.aspectRatio = static_cast<float>(box->width / box->height);
  else if (size.width && size.height && *size.height > 0)
    size.aspectRatio = *size.width / *size.height;
  return size;
}

LayoutSVGModelObject::LayoutSVGModelObject(dom::Element& element, std::shared_ptr<const style::ComputedStyle> style)
    : LayoutObject(layout::LayoutObjectKind::Foreign, &element, std::move(style)) {}

bool svgElementWantsLayoutObject(const dom::Element& e) {
  switch (renderKindOf(e)) {
    case SVGRenderKind::NotRendered:
    case SVGRenderKind::OuterSVG:
      return false;
    default:
      return renderedStyle(e) != nullptr;
  }
}

bool syncSVGLayoutTree(LayoutSVGRoot& root) { return reconcile(root, *static_cast<dom::Element*>(root.node())); }

std::unique_ptr<layout::LayoutObject> createSVGLayoutObject(dom::Element& element, const style::ComputedStyle&) {
  const SVGRenderKind kind = renderKindOf(element);
  if (kind == SVGRenderKind::OuterSVG) {
    auto root = std::make_unique<LayoutSVGRoot>(element, element.computedStyle());
    // The tree builder gives a replaced box no children: the subtree's objects are made here, before the root is in
    // the tree (so no container is marked), and kept up to date by the root's layout.
    syncSVGLayoutTree(*root);
    return root;
  }
  // Reached when the tree builder reconciles below one of our objects (an element inserted under a rendered SVG
  // container): the same object syncSVGLayoutTree would make.
  if (!svgElementWantsLayoutObject(element)) return nullptr;
  dom::Element* parent = svgParentElement(element);
  if (!parent || !dynamic_cast<LayoutSVGModelObject*>(parent->layoutObject())) return nullptr;
  if (parent && isSVGElementNamed(*parent, "switch") && static_cast<SVGSwitchElement*>(parent)->selectedChild() != &element) return nullptr;
  return makeObject(element);
}

void registerSVGLayout() {
  initWellKnownNames();
  layout::registerLayoutObjectFactory(ns_names::kSVG, &createSVGLayoutObject);
}

}  // namespace web::svg
