// SVGSVGElement members that need parsing, value construction or geometry (SVG 2 §5.2, §8).
#include "svg/elements/svg_svg_element.h"

#include <algorithm>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "svg/dom_types/svg_length_context.h"
#include "svg/elements/svg_bridges.h"
#include "svg/elements/svg_elements.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {

RefPtr<SVGMatrix> SVGSVGElement::createSVGMatrix() const { return SVGMatrix::fromData(dom::MatrixData()); }

RefPtr<SVGTransform> SVGSVGElement::createSVGTransformFromMatrix(const dom::DOMMatrix2DInit& init, ExceptionState& es) const {
  RefPtr<SVGTransform> t = SVGTransform::create();
  t->setMatrix(init, es);
  return t;
}

dom::Element* SVGSVGElement::getElementById(const String& id) const {
  AtomicString wanted(id);
  if (wanted.isEmpty()) return nullptr;
  for (dom::Element* e = dom::ElementTraversal::firstWithin(*this); e; e = dom::ElementTraversal::next(*e, this))
    if (e->idAttribute() == wanted) return e;
  return nullptr;
}

bool SVGSVGElement::isOutermost() const {
  const dom::Element* parent = parentElement();
  return !parent || !parent->isSVGElement() || parent->hasLocalName("foreignObject");
}

// SVG 2 §8.1 "the used size of an svg element": width and height default to 100%. An outermost svg without CSS layout
// takes the viewBox size for an absent dimension, else the 300x150 replaced-element default (CSS Images 3 §5.1).
gfx::DoubleSize SVGSVGElement::usedSize() const {
  if (SVGLayoutBridge* bridge = svgLayoutBridge())
    if (auto size = bridge->viewportSize(*this)) return *size;
  gfx::DoubleRect box;
  bool hasViewBox = parseViewBox(getAttribute(AtomicString("viewBox")).view(), box) && box.width > 0 && box.height > 0;
  gfx::DoubleSize out;
  for (int axis = 0; axis < 2; ++axis) {
    const char* name = axis ? "height" : "width";
    SVGLengthMode mode = axis ? SVGLengthMode::Height : SVGLengthMode::Width;
    double& dim = axis ? out.height : out.width;
    SVGLengthValue v;
    double resolved = 0;
    bool specified = parseLength(getAttribute(AtomicString(name)).view(), v) && SVGLengthContext(this).resolve(v, mode, resolved) && resolved >= 0;
    if (specified) dim = resolved;
    else if (!isOutermost()) dim = axis ? SVGLengthContext(this).viewportSize().height : SVGLengthContext(this).viewportSize().width;
    else dim = hasViewBox ? (axis ? box.height : box.width) : (axis ? 150 : 300);
  }
  return out;
}

// SVG 2 §5.2.1 + §8.3: the transform from the children's user space (inside the viewBox) to this element's parent
// space: translate(x y) for a nested svg, then the viewBox fit.
gfx::AffineTransform SVGSVGElement::viewportTransform() const {
  gfx::AffineTransform t;
  if (!isOutermost()) t = gfx::AffineTransform::translation(lengthValue("x", 0, SVGLengthMode::Width), lengthValue("y", 0, SVGLengthMode::Height));
  gfx::DoubleRect box;
  if (parseViewBox(getAttribute(AtomicString("viewBox")).view(), box)) {
    SVGPreserveAspectRatioValue par;
    if (!parsePreserveAspectRatio(getAttribute(AtomicString("preserveAspectRatio")).view(), par)) par = {};
    gfx::DoubleSize size = usedSize();
    t = t * viewBoxTransform(box, par, size.width, size.height);
  }
  return t;
}

namespace {

// The bounding box of `e` in the user space of `root` (the transforms between them applied), if it has one.
std::optional<gfx::DoubleRect> boxInRoot(SVGGraphicsElement& e, const SVGSVGElement& root) {
  std::optional<gfx::DoubleRect> box = e.objectBoundingBox();
  if (!box) return std::nullopt;
  gfx::AffineTransform m = e.localTransform();
  for (dom::Element* p = e.parentElement(); p && p != &root && p->isSVGElement(); p = p->parentElement())
    m = static_cast<SVGElement*>(p)->localTransform() * m;
  gfx::DoublePoint c[4] = {m.map(gfx::DoublePoint{box->x, box->y}), m.map(gfx::DoublePoint{box->x + box->width, box->y}),
                           m.map(gfx::DoublePoint{box->x, box->y + box->height}), m.map(gfx::DoublePoint{box->x + box->width, box->y + box->height})};
  double l = c[0].x, t = c[0].y, r = c[0].x, b = c[0].y;
  for (auto& q : c) {
    l = std::min(l, q.x);
    t = std::min(t, q.y);
    r = std::max(r, q.x);
    b = std::max(b, q.y);
  }
  return gfx::DoubleRect(l, t, r - l, b - t);
}

bool relates(const gfx::DoubleRect& box, const SVGRect& rect, bool enclosed) {
  double bl = box.x, bt = box.y, br = box.x + box.width, bb = box.y + box.height;
  double rl = rect.x(), rt = rect.y(), rr = rect.x() + rect.width(), rb = rect.y() + rect.height();
  if (enclosed) return bl >= rl && bt >= rt && br <= rr && bb <= rb;
  return bl <= rr && br >= rl && bt <= rb && bb >= rt;
}

bool isHitCandidate(const dom::Element& e) {
  return dynamic_cast<const SVGGeometryElement*>(&e) || dynamic_cast<const SVGImageElement*>(&e) || dynamic_cast<const SVGForeignObjectElement*>(&e);
}

}  // namespace

// SVG 2 §5.2.1 getIntersectionList / getEnclosureList: the graphics elements below `reference` (default this) whose
// bounding box (in this svg's user space) meets / lies inside `rect`, in tree order. Chrome answers from layout hit
// testing; the bounding boxes stand in until a layout bridge exists.
RefPtr<dom::NodeList> SVGSVGElement::hitList(const SVGRect& rect, SVGElement* reference, bool enclosed) {
  std::vector<RefPtr<dom::Node>> hits;
  const dom::Element* top = reference ? reference : this;
  for (dom::Element* e = dom::ElementTraversal::firstWithin(*top); e; e = dom::ElementTraversal::next(*e, top)) {
    if (!isHitCandidate(*e)) continue;
    auto box = boxInRoot(static_cast<SVGGraphicsElement&>(*e), *this);
    if (box && relates(*box, rect, enclosed)) hits.push_back(e);
  }
  return dom::StaticNodeList::create(std::move(hits));
}

RefPtr<dom::NodeList> SVGSVGElement::getIntersectionList(const SVGRect& rect, SVGElement* reference) { return hitList(rect, reference, false); }
RefPtr<dom::NodeList> SVGSVGElement::getEnclosureList(const SVGRect& rect, SVGElement* reference) { return hitList(rect, reference, true); }

bool SVGSVGElement::checkIntersection(SVGElement& element, const SVGRect& rect) {
  auto* g = dynamic_cast<SVGGraphicsElement*>(&element);
  auto box = g ? boxInRoot(*g, *this) : std::nullopt;
  return box && relates(*box, rect, false);
}

bool SVGSVGElement::checkEnclosure(SVGElement& element, const SVGRect& rect) {
  auto* g = dynamic_cast<SVGGraphicsElement*>(&element);
  auto box = g ? boxInRoot(*g, *this) : std::nullopt;
  return box && relates(*box, rect, true);
}

}  // namespace web::svg
