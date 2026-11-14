// SVG foreign painter, geometry provider and layout bridge (svg_foreign_painter.h), registered by registerSVGPaint().
#include "svg/paint/svg_foreign_painter.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "generated/dom/element_names.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_view.h"
#include "paint/hit_test/hit_test.h"
#include "paint/paint_context.h"
#include "style/types/svg.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/layout/layout_svg_foreign_object.h"
#include "svg/layout/layout_svg_root.h"
#include "svg/layout/svg_geometry.h"
#include "svg/layout/svg_image_loader.h"
#include "svg/layout/svg_text_hooks.h"
#include "svg/paint/svg_painter.h"
#include "svg/registration.h"

namespace web::svg {
namespace {

SVGTextLayoutHooks* gTextHooks = nullptr;

gfx::Rect toRect(const gfx::DoubleRect& r) {
  return gfx::Rect(static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.width), static_cast<float>(r.height));
}

const LayoutSVGRoot* asRoot(const layout::LayoutObject& o) { return dynamic_cast<const LayoutSVGRoot*>(&o); }

// The outermost svg's children user space -> the root box's local (border box) space.
std::optional<gfx::AffineTransform> rootUserToBox(const LayoutSVGRoot& root) {
  std::optional<gfx::DoubleSize> content = root.contentSize();
  if (!content) return std::nullopt;
  const gfx::DoublePoint offset = root.contentOffset();
  return gfx::AffineTransform::translation(offset.x, offset.y) *
         outermostViewportTransform(*static_cast<dom::Element*>(root.node()), root.style(), *content);
}

// An element's user space -> its root box's local space (the CTM below the CSS box).
std::optional<gfx::AffineTransform> userToBox(const SVGElement& e, const LayoutSVGRoot& root) {
  std::optional<gfx::DoubleSize> content = root.contentSize();
  if (!content) return std::nullopt;
  const gfx::DoublePoint offset = root.contentOffset();
  return gfx::AffineTransform::translation(offset.x, offset.y) * userToOutermostContent(e);
}

gfx::DoubleQuad mapQuad(const gfx::AffineTransform& m, const gfx::DoubleRect& r) {
  return {m.map(gfx::DoublePoint{r.x, r.y}), m.map(gfx::DoublePoint{r.right(), r.y}), m.map(gfx::DoublePoint{r.right(), r.bottom()}),
          m.map(gfx::DoublePoint{r.x, r.bottom()})};
}

// --- hit testing (SVG 2 §16.6 pointer-events) ---------------------------------------------------------------------------

bool hitShape(const SVGElement& e, const style::ComputedStyle& s, const gfx::Path& path, gfx::DoublePoint p) {
  using PE = style::EPointerEvents;
  const PE pe = s.pointerEvents();
  if (pe == PE::None) return false;
  const gfx::Point point(static_cast<float>(p.x), static_cast<float>(p.y));
  if (pe == PE::BoundingBox) return path.bounds().contains(point);
  const bool visible = s.visibility() == style::EVisibility::Visible;
  const bool needsVisible = pe == PE::Auto || pe == PE::Visiblepainted || pe == PE::Visiblefill || pe == PE::Visiblestroke || pe == PE::Visible;
  if (needsVisible && !visible) return false;
  const bool painted = pe == PE::Auto || pe == PE::Visiblepainted || pe == PE::Painted;
  const bool fill = painted ? !s.fill().isNone() : (pe == PE::Visiblefill || pe == PE::Fill || pe == PE::Visible || pe == PE::All);
  const bool stroke = painted ? !s.stroke().isNone() : (pe == PE::Visiblestroke || pe == PE::Stroke || pe == PE::Visible || pe == PE::All);
  if (fill && path.contains(point, toFillRule(s.fillRule()))) return true;
  if (stroke) {
    gfx::StrokeStyle st = strokeStyleFor(e, s, &path);
    if (st.width > 0 && path.containsStroke(point, st)) return true;
  }
  return false;
}

bool hitBox(const style::ComputedStyle& s, const gfx::DoubleRect& r, gfx::DoublePoint p) {
  using PE = style::EPointerEvents;
  const PE pe = s.pointerEvents();
  if (pe == PE::None) return false;
  const bool needsVisible = pe == PE::Auto || pe == PE::Visiblepainted || pe == PE::Visiblefill || pe == PE::Visiblestroke || pe == PE::Visible;
  if (needsVisible && s.visibility() != style::EVisibility::Visible) return false;
  return p.x >= r.x && p.x < r.right() && p.y >= r.y && p.y < r.bottom();
}

// The element of the topmost CSS box or text of a foreignObject's content at `p` (in the space of `f`, at `offset`):
// boxes and line content back to front, deepest first. Visibility and pointer-events: none are honoured.
const dom::Element* elementOf(const layout::LayoutObject* o) {
  const dom::Node* n = o ? o->node() : nullptr;
  if (!n || o->isPseudoElement()) return nullptr;
  if (n->isElementNode()) return static_cast<const dom::Element*>(n);
  return dom::FlatTreeTraversal::parentElement(*n);
}

bool hittable(const layout::LayoutObject* o) {
  return o && o->style().pointerEvents() != style::EPointerEvents::None && o->style().visibility() == style::EVisibility::Visible;
}

bool inside(layout::PhysicalOffset at, layout::PhysicalSize size, gfx::DoublePoint p) {
  return p.x >= at.left.toDouble() && p.y >= at.top.toDouble() && p.x < (at.left + size.width).toDouble() &&
         p.y < (at.top + size.height).toDouble();
}

const dom::Element* hitForeignContent(const layout::PhysicalBoxFragment& f, layout::PhysicalOffset offset, gfx::DoublePoint p, int depth) {
  if (depth > 256) return nullptr;
  const auto& children = f.children();
  for (size_t i = children.size(); i-- > 0;) {
    const layout::PhysicalFragmentLink& link = children[i];
    const layout::PhysicalOffset at = offset + link.offset;
    const layout::PhysicalFragment& c = *link.fragment;
    if (c.isLineBox()) {
      const auto& items = static_cast<const layout::PhysicalLineBoxFragment&>(c).children();
      for (size_t j = items.size(); j-- > 0;) {
        const layout::PhysicalOffset itemAt = at + items[j].offset;
        const layout::PhysicalFragment& item = *items[j].fragment;
        if (item.isBox()) {
          if (const dom::Element* hit = hitForeignContent(static_cast<const layout::PhysicalBoxFragment&>(item), itemAt, p, depth + 1)) return hit;
        }
        if (hittable(item.layoutObject()) && inside(itemAt, item.size(), p))
          if (const dom::Element* e = elementOf(item.layoutObject())) return e;
      }
    } else if (c.isBox()) {
      if (const dom::Element* hit = hitForeignContent(static_cast<const layout::PhysicalBoxFragment&>(c), at, p, depth + 1)) return hit;
      if (hittable(c.layoutObject()) && inside(at, c.size(), p))
        if (const dom::Element* e = elementOf(c.layoutObject())) return e;
    }
  }
  return nullptr;
}

const dom::Element* hitElement(const SVGElement& e, const gfx::AffineTransform& parent, gfx::DoublePoint p, int depth);

const dom::Element* hitChildren(const dom::Element& container, const gfx::AffineTransform& ctm, gfx::DoublePoint p, int depth) {
  if (isSVGElementNamed(container, "switch")) {
    const SVGElement* selected = static_cast<const SVGSwitchElement&>(container).selectedChild();
    return selected ? hitElement(*selected, ctm, p, depth + 1) : nullptr;
  }
  std::vector<dom::Element*> children;
  for (dom::Element* c = dom::FlatTreeTraversal::firstChildElement(container); c; c = dom::FlatTreeTraversal::nextSiblingElement(*c))
    if (c->isSVGElement()) children.push_back(c);
  for (size_t i = children.size(); i-- > 0;)   // the last painted is on top
    if (const dom::Element* hit = hitElement(static_cast<const SVGElement&>(*children[i]), ctm, p, depth + 1)) return hit;
  return nullptr;
}

const dom::Element* hitElement(const SVGElement& e, const gfx::AffineTransform& parent, gfx::DoublePoint p, int depth) {
  if (depth > SVGPainter::kMaxDepth) return nullptr;
  const SVGRenderKind kind = renderKindOf(e);
  if (kind == SVGRenderKind::NotRendered || kind == SVGRenderKind::TextContent || kind == SVGRenderKind::OuterSVG) return nullptr;
  const style::ComputedStyle* s = renderedStyle(e);
  if (!s) return nullptr;
  const gfx::AffineTransform ctm = parent * elementTransform(e, *s);
  std::optional<gfx::AffineTransform> inverse = ctm.inverse();
  if (!inverse) return nullptr;
  const gfx::DoublePoint user = inverse->map(p);
  // CSS Masking 1 §5: what clip-path clips away is not hit.
  if (s->clipPath().kind != style::ShapeSource::Kind::None) {
    const gfx::DoubleRect bbox = objectBoundingBoxOf(e).value_or(gfx::DoubleRect());
    for (const SVGClipOutline& o : clipOutlinesFor(e, *s, bbox))
      if (!o.path.contains(gfx::Point(static_cast<float>(user.x), static_cast<float>(user.y)), o.rule)) return nullptr;
  }
  switch (kind) {
    case SVGRenderKind::Shape:
      if (std::optional<gfx::Path> path = shapePath(e, *s); path && hitShape(e, *s, *path, user)) return &e;
      return nullptr;
    case SVGRenderKind::Image: {
      if (!svgImageFor(e)) return nullptr;
      const gfx::DoubleRect vp = imageViewport(e, *s, svgImageNaturalSize(e).value_or(gfx::DoubleSize()));
      return hitBox(*s, vp, user) ? &e : nullptr;
    }
    case SVGRenderKind::ForeignObject: {
      // §12.4: the CSS boxes inside, in the box's space (origin at the viewport's corner); the rest of the viewport is
      // the foreignObject's own block.
      const gfx::DoubleRect vp = foreignObjectViewport(e, *s);
      if (!hitBox(*s, vp, user)) return nullptr;
      if (auto* box = dynamic_cast<const LayoutSVGForeignObject*>(e.layoutObject()); box && box->firstFragment())
        if (const dom::Element* hit = hitForeignContent(*box->firstFragment(), {}, {user.x - vp.x, user.y - vp.y}, 0)) return hit;
      return &e;
    }
    case SVGRenderKind::Text:
      if (SVGTextLayoutHooks* hooks = svgTextLayoutHooks()) return hooks->hitTest(e, user);
      return nullptr;
    case SVGRenderKind::NestedSVG: {
      gfx::DoubleRect vp;
      const gfx::AffineTransform viewport = nestedViewportTransform(e, *s, &vp);
      if (overflowClipOf(e, *s) && !(user.x >= vp.x && user.x < vp.right() && user.y >= vp.y && user.y < vp.bottom())) return nullptr;
      return hitChildren(e, ctm * viewport, p, depth);
    }
    case SVGRenderKind::Group:
    case SVGRenderKind::Use:
    case SVGRenderKind::Switch:
      return hitChildren(e, ctm, p, depth);
    default:
      return nullptr;
  }
}

// The element a hit inside a use instance reports to the document (CSS Scoping 1 retargeting through the closed
// user-agent shadow root: the use element).
dom::Element* retargeted(const dom::Element& e) {
  const dom::Element* cur = &e;
  for (int guard = 0; guard < 64; ++guard) {
    dom::ShadowRoot* root = cur->containingShadowRoot();
    if (!root || !root->isUserAgent()) break;
    cur = &root->host();
  }
  return const_cast<dom::Element*>(cur);
}

}  // namespace

void setSVGTextLayoutHooks(SVGTextLayoutHooks* hooks) { gTextHooks = hooks; }
SVGTextLayoutHooks* svgTextLayoutHooks() { return gTextHooks; }

const SVGElement* SVGTextLayoutHooks::textElementOf(const SVGElement& e) {
  const dom::Element* cur = &e;
  for (int guard = 0; cur && guard < 512; cur = svgParentElement(*cur), ++guard)
    if (isSVGElementNamed(*cur, "text")) return static_cast<const SVGElement*>(cur);
  return nullptr;
}

// --- SVGForeignPainter ----------------------------------------------------------------------------------------------------

void SVGForeignPainter::paint(const layout::LayoutObject& object, layout::PhysicalOffset offset, paint::PaintPhase phase,
                              paint::PaintContext& ctx) {
  if (phase != paint::PaintPhase::Foreground) return;
  const LayoutSVGRoot* root = asRoot(object);
  if (!root) return;
  std::optional<gfx::DoubleSize> content = root->contentSize();
  if (!content || content->width <= 0 || content->height <= 0) return;
  const auto& svg = *static_cast<const dom::Element*>(root->node());
  // A zero-sized viewBox disables rendering of the element (SVG 2 §8.2).
  if (std::optional<gfx::DoubleRect> box = viewBoxOf(svg); box && (box->width <= 0 || box->height <= 0)) return;
  const gfx::DoublePoint co = root->contentOffset();
  const gfx::AffineTransform box = gfx::AffineTransform::translation(offset.left.toDouble() + co.x, offset.top.toDouble() + co.y);
  SVGPaintState state;
  state.ctm = box * outermostViewportTransform(svg, root->style(), *content);
  // The outermost svg clips at its content box unless overflow is visible (Blink's LayoutSVGRoot overflow clip rect).
  const style::ComputedStyle& s = root->style();
  if (s.overflowX() != style::EOverflow::Visible || s.overflowY() != style::EOverflow::Visible)
    addClipRect(state, gfx::Rect(0, 0, static_cast<float>(content->width), static_cast<float>(content->height)), box);
  SVGPaintTarget target{&ctx.builder(), &ctx.trees(), ctx.builder().plane(), ctx.state().transform, ctx.options().animationTime, &ctx};
  SVGPainter painter(target);
  painter.paintChildren(svg, state);
  // Only dirty bits change here (no cached result is dropped), so the paint in progress is unaffected.
  if (painter.missingLayoutObjects()) const_cast<LayoutSVGRoot*>(root)->setNeedsLayout();
}

bool SVGForeignPainter::hitTest(const layout::LayoutObject& object, gfx::LayoutPoint local, const paint::HitTestRequest& request,
                                paint::HitTestResult& result) {
  const LayoutSVGRoot* root = asRoot(object);
  if (!root) return false;
  std::optional<gfx::AffineTransform> m = rootUserToBox(*root);
  std::optional<gfx::DoubleSize> content = root->contentSize();
  if (!m || !content) return false;
  const gfx::DoublePoint p{local.x.toDouble(), local.y.toDouble()};
  const gfx::DoublePoint co = root->contentOffset();
  const style::ComputedStyle& s = root->style();
  const bool clips = s.overflowX() != style::EOverflow::Visible || s.overflowY() != style::EOverflow::Visible;
  if (clips && !(p.x >= co.x && p.y >= co.y && p.x < co.x + content->width && p.y < co.y + content->height)) return false;
  const auto& svg = *static_cast<const dom::Element*>(root->node());
  const dom::Element* hit = hitChildren(svg, *m, p, 0);
  if (!hit) return false;
  auto* element = const_cast<dom::Element*>(hit);
  if (!result.layoutObject) {
    result.innerNode = element;
    result.innerElement = element;
    result.layoutObject = element->layoutObject() ? element->layoutObject() : &object;
    result.document = &element->document();
    result.localPoint = local;
  }
  if (request.has(paint::HitTestRequest::ListBased)) {
    // Top-most first: the element, then its rendered ancestors below the svg root (which the walk adds itself).
    for (const dom::Element* a = hit; a && a != &svg; a = svgParentElement(*a)) {
      dom::Element* listed = retargeted(*a);
      if (listed == &svg) break;
      if (std::find(result.listBased.begin(), result.listBased.end(), listed) == result.listBased.end()) result.listBased.push_back(listed);
    }
    return false;
  }
  return true;
}

gfx::Rect SVGForeignPainter::inkOverflow(const layout::LayoutObject& object) const {
  const LayoutSVGRoot* root = asRoot(object);
  if (!root) return {};
  const style::ComputedStyle& s = root->style();
  std::optional<gfx::DoubleSize> content = root->contentSize();
  if (!content) return {};
  const gfx::DoublePoint co = root->contentOffset();
  if (s.overflowX() != style::EOverflow::Visible || s.overflowY() != style::EOverflow::Visible)
    return gfx::Rect(static_cast<float>(co.x), static_cast<float>(co.y), static_cast<float>(content->width), static_cast<float>(content->height));
  // Overflow visible: the content's stroke boxes (markers and filters are not bounded here).
  std::optional<gfx::AffineTransform> m = rootUserToBox(*root);
  const auto& svg = static_cast<const SVGElement&>(*root->node());
  std::optional<gfx::DoubleRect> box = boundingBoxOf(svg, {true, true, false, false});
  if (!m || !box) return {};
  return toRect(mapQuad(*m, *box).boundingBox()).inflated(1, 1);
}

std::optional<gfx::Path> SVGForeignPainter::clipPathFor(const layout::LayoutObject& referencing, const AtomicString& fragment,
                                                        const gfx::Rect& referenceBox) {
  const dom::Node* node = referencing.node();
  const dom::Element* from = node && node->isElementNode() ? static_cast<const dom::Element*>(node) : referencing.view().document().documentElement();
  if (!from) return std::nullopt;
  dom::Element* target = resolveFragmentId(*from, fragment);
  if (!target || !isSVGElementNamed(*target, "clipPath")) return std::nullopt;
  // §5.1 for a CSS box: user space has its origin at the reference box, objectBoundingBox units are that box.
  std::optional<std::vector<SVGClipOutline>> outlines =
      clipPathOutlines(static_cast<const SVGElement&>(*target), {0, 0, referenceBox.width, referenceBox.height});
  if (!outlines || outlines->empty()) return std::nullopt;
  // The contract carries one path: the clipPath's own region (a clip-path on the clipPath element is left out).
  gfx::Path out = (*outlines)[0].path.transformed(gfx::AffineTransform::translation(referenceBox.x, referenceBox.y));
  return out;
}

bool SVGForeignPainter::paintMaskFor(const layout::LayoutObject& referencing, const AtomicString& fragment, const gfx::Rect& referenceBox,
                                     paint::DisplayListBuilder& builder) {
  const dom::Node* node = referencing.node();
  const dom::Element* from = node && node->isElementNode() ? static_cast<const dom::Element*>(node) : referencing.view().document().documentElement();
  if (!from) return false;
  dom::Element* target = resolveFragmentId(*from, fragment);
  if (!target) {
    // A <mask> without a layout object (inside display:none) is an invalid reference; Chrome hides a CSS box that
    // names one, so the layer is painted, empty: it masks everything out.
    dom::Element* hidden = from->treeScope().getElementById(fragment);
    return hidden && isSVGElementNamed(*hidden, "mask");
  }
  if (!isSVGElementNamed(*target, "mask")) return false;
  SVGPainter painter(SVGPaintTarget{&builder, nullptr, 0, 0, 0});
  return painter.recordMask(static_cast<const SVGElement&>(*target), {0, 0, referenceBox.width, referenceBox.height},
                            gfx::AffineTransform::translation(referenceBox.x, referenceBox.y), builder);
}

// --- SVGGeometryProvider ------------------------------------------------------------------------------------------------

std::vector<gfx::DoubleQuad> SVGGeometryProvider::absoluteQuads(const layout::LayoutObject& object) const {
  const dom::Node* node = object.node();
  if (!node || !node->isElementNode() || !static_cast<const dom::Element*>(node)->isSVGElement()) return {};
  const auto& e = static_cast<const SVGElement&>(*node);
  const LayoutSVGRoot* root = rootLayoutOf(e);
  if (!root) return {};
  std::optional<gfx::AffineTransform> m = userToBox(e, *root);
  if (!m) return {};
  // Chrome's getBoundingClientRect of an SVG element: the stroke-free object bounding box through the CTM; an element
  // with nothing to bound reports the empty box at its user-space origin.
  const gfx::DoubleRect box = objectBoundingBoxOf(e).value_or(gfx::DoubleRect());
  if (renderKindOf(e) == SVGRenderKind::NestedSVG)
    if (const style::ComputedStyle* s = e.computedStyle().get()) m = *m * nestedViewportTransform(e, *s, nullptr);
  return {mapQuad(*m, box)};
}

std::vector<gfx::DoubleQuad> SVGGeometryProvider::textQuads(const layout::LayoutObject& object, const dom::Text& text, uint32_t start,
                                                             uint32_t end) const {
  SVGTextLayoutHooks* hooks = svgTextLayoutHooks();
  const dom::Node* node = object.node();
  if (!hooks || !node || !node->isElementNode() || !static_cast<const dom::Element*>(node)->isSVGElement()) return {};
  const auto& owner = static_cast<const SVGElement&>(*node);
  const SVGElement* textElement = SVGTextLayoutHooks::textElementOf(owner);
  const LayoutSVGRoot* root = rootLayoutOf(owner);
  if (!textElement || !root) return {};
  std::optional<gfx::AffineTransform> m = userToBox(*textElement, *root);
  if (!m) return {};
  std::vector<gfx::DoubleQuad> out;
  for (const gfx::DoubleQuad& q : hooks->textQuads(owner, text, start, end))
    out.push_back({m->map(q.p1), m->map(q.p2), m->map(q.p3), m->map(q.p4)});
  return out;
}

// --- SVGLayoutBridgeImpl -----------------------------------------------------------------------------------------------

namespace {
void updateLayout(const dom::Element& e) {
  dom::Document& doc = e.document();
  if (doc.renderingHost()) doc.updateStyleAndLayoutIfNeeded();
}

// translate(x y) of a <use>: Blink keeps it out of the element's CTM (LayoutSVGTransformableContainer's additional
// translation) and so inside its bounding box; identity for other elements.
gfx::AffineTransform useTranslation(const SVGGraphicsElement& e) {
  if (!dynamic_cast<const SVGUseElement*>(&e)) return {};
  return gfx::AffineTransform::translation(e.lengthValue("x", 0, SVGLengthMode::Width), e.lengthValue("y", 0, SVGLengthMode::Height));
}
}  // namespace

std::optional<gfx::DoubleRect> SVGLayoutBridgeImpl::boundingBox(const SVGGraphicsElement& e, const SVGBoundingBoxOptions& options) {
  // A document without rendering keeps svg-dom's attribute answer; a disconnected element has no layout object, and
  // Blink answers the empty rect for it (tests/probes/svg-layout-paint/bbox.chrome.json "detached").
  if (!e.document().renderingHost()) return std::nullopt;
  if (!e.isConnected()) return gfx::DoubleRect();
  updateLayout(e);
  // Blink: a rendered document's element without a layout object (display: none, failed conditional processing)
  // answers the empty rect.
  if (!renderedStyle(e)) return gfx::DoubleRect();
  SVGBoxOptions o;
  o.fill = options.fill;
  o.stroke = options.stroke;
  o.markers = options.markers;
  o.clipped = options.clipped;
  gfx::DoubleRect box = boundingBoxOf(e, o).value_or(gfx::DoubleRect());
  const gfx::AffineTransform shift = useTranslation(e);
  box.x += shift.e;
  box.y += shift.f;
  return box;
}

std::optional<gfx::AffineTransform> SVGLayoutBridgeImpl::screenCTM(const SVGGraphicsElement& e) {
  if (!e.document().renderingHost()) return std::nullopt;
  updateLayout(e);
  const LayoutSVGRoot* root = rootLayoutOf(e);
  if (!root || !root->firstFragment()) return std::nullopt;
  std::optional<gfx::AffineTransform> m = userToBox(e, *root);
  if (!m) return std::nullopt;
  // Blink's LocalCoordinateSpaceTransform of the element itself: a nested svg's viewport transform (x/y and the viewBox
  // mapping) is part of it, a use's x/y is not (tests/probes/svg-layout-paint/ctm.chrome.json).
  if (const auto* svg = dynamic_cast<const SVGSVGElement*>(&e); svg && !svg->isOutermost()) *m = *m * svg->viewportTransform();
  if (const gfx::AffineTransform shift = useTranslation(e); !shift.isIdentity()) *m = *m * gfx::AffineTransform::translation(-shift.e, -shift.f);
  // The root box's local space -> the viewport, through every CSS transform and scroll offset above it: three mapped
  // points of a 1000 px square give the affine part.
  constexpr double kUnit = 1000;
  const layout::PhysicalRect square{{gfx::LayoutUnit(), gfx::LayoutUnit()}, {gfx::LayoutUnit(kUnit), gfx::LayoutUnit(kUnit)}};
  gfx::DoubleQuad q = layout::mapLocalRectToAncestor(*root, square, nullptr, layout::kIncludeScroll | layout::kIncludeSticky);
  gfx::AffineTransform toViewport((q.p2.x - q.p1.x) / kUnit, (q.p2.y - q.p1.y) / kUnit, (q.p4.x - q.p1.x) / kUnit,
                                  (q.p4.y - q.p1.y) / kUnit, q.p1.x, q.p1.y);
  return toViewport * *m;
}

std::optional<gfx::DoubleSize> SVGLayoutBridgeImpl::viewportSize(const SVGSVGElement& svg) {
  // No lifecycle update here: SVGLengthContext asks during painting.
  if (svg.isOutermost()) {
    auto* root = dynamic_cast<const LayoutSVGRoot*>(svg.layoutObject());
    std::optional<gfx::DoubleSize> content = root ? root->contentSize() : std::nullopt;
    if (!content) return std::nullopt;
    const double zoom = root->style().effectiveZoom() > 0 ? root->style().effectiveZoom() : 1;
    return gfx::DoubleSize(content->width / zoom, content->height / zoom);
  }
  const style::ComputedStyle* s = svg.computedStyle().get();
  if (!s) return std::nullopt;
  gfx::DoubleRect vp;
  nestedViewportTransform(svg, *s, &vp);
  return gfx::DoubleSize(vp.width, vp.height);
}

std::optional<bool> SVGLayoutBridgeImpl::isPointInStroke(const SVGGeometryElement& e, gfx::DoublePoint point) {
  if (!e.document().renderingHost() || !e.isConnected()) return std::nullopt;
  updateLayout(e);
  const style::ComputedStyle* s = e.computedStyle().get();
  if (!s) return false;
  std::optional<gfx::Path> path = shapePath(e, *s);
  if (!path) return false;
  gfx::StrokeStyle stroke = strokeStyleFor(e, *s, &*path);
  return stroke.width > 0 && path->containsStroke(gfx::Point(static_cast<float>(point.x), static_cast<float>(point.y)), stroke);
}

void SVGLayoutBridgeImpl::elementChanged(const SVGElement& e) {
  dom::Document& doc = e.document();
  if (!doc.renderingHost()) return;
  // Geometry is computed from the DOM on demand, so a relayout of the outermost svg (and the repaint every layout is
  // followed by) is all that is needed. An element outside any rendered svg (a gradient in a display: none sprite sheet,
  // say) may still be painted by any svg: the page lays out again, which costs little with every box's cache intact.
  if (LayoutSVGRoot* root = rootLayoutOf(e)) {
    root->setNeedsLayout();
  } else if (layout::LayoutObject* view = doc.layoutObject()) {
    if (layout::LayoutObject* first = view->firstChild()) first->setChildNeedsLayout();
    else view->setNeedsLayout();
  } else {
    return;   // never laid out: the first layout picks the change up
  }
  if (dom::DocumentHost* host = doc.host()) host->scheduleRenderingUpdate();
}

void registerSVGPaint() {
  initWellKnownNames();
  static SVGForeignPainter painter;
  static SVGGeometryProvider provider;
  static SVGLayoutBridgeImpl bridge;
  paint::registerForeignPainter(ns_names::kSVG, &painter);
  layout::registerForeignGeometryProvider(ns_names::kSVG, &provider);
  setSVGLayoutBridge(&bridge);
}

}  // namespace web::svg
