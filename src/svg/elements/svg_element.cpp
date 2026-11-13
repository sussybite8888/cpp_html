// SVGElement, SVGGraphicsElement and SVGGeometryElement (docs/design/svg.md §2).
#include "svg/elements/svg_element.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "dom/collections.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "svg/dom_types/svg_length_context.h"
#include "svg/elements/svg_bridges.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

SVGLayoutBridge* gLayoutBridge = nullptr;
SVGTextBridge* gTextBridge = nullptr;

// SVG 2 §6.4 presentation attributes that are CSS properties on every element (Chrome's list, SVGElement.cpp).
const std::unordered_set<AtomicString>& commonPresentationAttributes() {
  static const auto* names = new std::unordered_set<AtomicString>{
      "alignment-baseline", "baseline-shift", "buffered-rendering", "clip-path", "clip-rule", "color",
      "color-interpolation", "color-interpolation-filters", "color-rendering", "cursor", "direction", "display",
      "dominant-baseline", "fill", "fill-opacity", "fill-rule", "filter", "flood-color", "flood-opacity",
      "font-family", "font-size", "font-size-adjust", "font-stretch", "font-style", "font-variant", "font-weight",
      "image-rendering", "letter-spacing", "lighting-color", "marker-end", "marker-mid", "marker-start", "mask",
      "mask-type", "opacity", "overflow", "paint-order", "pointer-events", "shape-rendering", "stop-color",
      "stop-opacity", "stroke", "stroke-dasharray", "stroke-dashoffset", "stroke-linecap", "stroke-linejoin",
      "stroke-miterlimit", "stroke-opacity", "stroke-width", "text-anchor", "text-decoration", "text-rendering",
      "transform-origin", "unicode-bidi", "vector-effect", "visibility", "word-spacing", "writing-mode"};
  return *names;
}

// SVG 2 §9 geometry properties and the attribute bit that enables each on an element class.
struct GeometryAttribute {
  const char* name;
  unsigned bit;
};
constexpr GeometryAttribute kGeometryAttributes[] = {
    {"x", kGeomX}, {"y", kGeomY}, {"width", kGeomWidth}, {"height", kGeomHeight}, {"cx", kGeomCX},
    {"cy", kGeomCY}, {"r", kGeomR}, {"rx", kGeomRX}, {"ry", kGeomRY}, {"d", kGeomD}};

unsigned geometryBit(const AtomicString& local) {
  static const auto* bits = [] {
    auto* m = new std::unordered_map<AtomicString, unsigned>();
    for (const auto& g : kGeometryAttributes) (*m)[AtomicString(g.name)] = g.bit;
    return m;
  }();
  auto it = bits->find(local);
  return it == bits->end() ? 0 : it->second;
}

// Properties whose presentation attribute accepts a unitless number as a length (Blink parses SVG attributes in
// SVGAttribute mode, where "12" is "12px").
bool takesUnitlessLength(std::string_view p) {
  static const std::set<std::string_view> names = {"stroke-width", "stroke-dashoffset", "font-size", "letter-spacing", "word-spacing",
                                                   "x", "y", "width", "height", "cx", "cy", "r", "rx", "ry"};
  return names.count(p) > 0;
}

// The CSS text of a presentation attribute (SVG 2 §6.4 "presentation attributes are parsed as the property's value;
// lengths may be unitless"). `d` becomes a path() function (Blink wraps the attribute the same way).
String cssTextForAttribute(std::string_view property, const AtomicString& value) {
  String text = value.string().stripWhitespace();
  if (property == "d") {
    std::string escaped;
    for (char c : text.toUtf8()) {
      if (c == '"' || c == '\\') escaped.push_back('\\');
      escaped.push_back(c == '\n' || c == '\r' || c == '\f' ? ' ' : c);
    }
    return String::fromUtf8("path(\"" + escaped + "\")");
  }
  double n;
  if (takesUnitlessLength(property) && parseNumber(text.view(), n)) return text + "px";
  return text;
}

std::optional<gfx::DoubleRect> unionRects(std::optional<gfx::DoubleRect> a, const gfx::DoubleRect& b) {
  if (!a) return b;
  double l = std::min(a->x, b.x), t = std::min(a->y, b.y), r = std::max(a->x + a->width, b.x + b.width), bt = std::max(a->y + a->height, b.y + b.height);
  return gfx::DoubleRect(l, t, r - l, bt - t);
}

gfx::DoubleRect mapRect(const gfx::AffineTransform& m, const gfx::DoubleRect& r) {
  gfx::DoublePoint p[4] = {m.map(gfx::DoublePoint{r.x, r.y}), m.map(gfx::DoublePoint{r.x + r.width, r.y}),
                           m.map(gfx::DoublePoint{r.x, r.y + r.height}), m.map(gfx::DoublePoint{r.x + r.width, r.y + r.height})};
  double l = p[0].x, t = p[0].y, rr = p[0].x, b = p[0].y;
  for (auto& q : p) {
    l = std::min(l, q.x);
    t = std::min(t, q.y);
    rr = std::max(rr, q.x);
    b = std::max(b, q.y);
  }
  return gfx::DoubleRect(l, t, rr - l, b - t);
}

// Elements that never render and so contribute nothing to a container's bounding box (SVG 2 §5.7.2).
bool isNeverRendered(const SVGElement& e) {
  if (e.hasLocalName("defs") || e.hasLocalName("symbol") || e.hasLocalName("clipPath")) return true;
  const AtomicString& display = e.getAttribute(dom::QualifiedName::attribute(AtomicString("display")));
  return !display.isNull() && display.string().stripWhitespace() == "none";
}

}  // namespace

void setSVGLayoutBridge(SVGLayoutBridge* bridge) { gLayoutBridge = bridge; }
void setSVGTextBridge(SVGTextBridge* bridge) { gTextBridge = bridge; }
SVGLayoutBridge* svgLayoutBridge() { return gLayoutBridge; }
SVGTextBridge* svgTextBridge() { return gTextBridge; }

SVGElement::SVGElement(dom::Document& document, const dom::QualifiedName& name) : dom::Element(document, name) {}

SVGElement::~SVGElement() {
  for (const RefPtr<SVGAnimatedBase>& p : properties_) p->detach();
}

// --- presentation attributes -------------------------------------------------------------------------------------

bool SVGElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  if (!name.namespaceURI().isNull() && !name.namespaceURI().isEmpty()) return false;
  const AtomicString& local = name.localName();
  if (commonPresentationAttributes().count(local)) return true;
  unsigned bit = geometryBit(local);
  return bit && (geometryAttributeMask() & bit);
}

void SVGElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  for (const dom::Attribute& a : attributes()) {
    if (!isPresentationAttribute(a.name)) continue;
    std::string property = a.name.localName().toUtf8();
    out.add(property.c_str(), cssTextForAttribute(property, a.value));
  }
}

// --- attributes, bindings, rendering invalidation ----------------------------------------------------------------

void SVGElement::attributeChanged(const dom::AttributeModification& mod) {
  dom::Element::attributeChanged(mod);
  if (html::processEventHandlerContentAttribute(*this, mod, [this](const AtomicString& type, RefPtr<dom::EventListener> value) {
        setAttributeEventHandler(type, std::move(value));
      }))
    return;
  const AtomicString& local = mod.name.localName();
  if (mod.name.namespaceURI().isNull() && local == "nonce" && !mod.newValue.isNull()) nonce_ = mod.newValue.string();
  // The SVGAnimated* objects that read this attribute re-read it in place, so baseVal stays live (SVG 2 §4.2).
  for (size_t i = 0; i < properties_.size(); ++i) {
    SVGAnimatedBase& p = *properties_[i];
    if (p.observes(mod.name) && !p.isWriting()) p.resync();
  }
  svgAttributeChanged(mod.name);
  // Everything that is not selector state or an event handler can change what is drawn: the geometry attributes of
  // the elements, resource references, viewBox, points, transform. The style engine does the same for presentation
  // attributes; the rest is picked up here so the next rendering update repaints the SVG.
  if (local != "id" && local != "class" && local != "style") setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  // A style difference relays out; the rest (x1, points, viewBox, offset, href, id ...) may change the picture with
  // none, so the layout bridge invalidates the outermost svg (or, for an unrendered resource, the page).
  if (local != "class" && local != "style" && isConnected())
    if (SVGLayoutBridge* bridge = svgLayoutBridge()) bridge->elementChanged(*this);
  if (!corresponding_ && isConnected()) SVGUseElement::targetChanged(document(), *this);
}

void SVGElement::insertedInto(dom::ContainerNode& insertionPoint) {
  dom::Element::insertedInto(insertionPoint);
  if (!corresponding_ && isConnected()) SVGUseElement::targetChanged(document(), *this);
}

void SVGElement::removedFrom(dom::ContainerNode& insertionPoint) {
  dom::Element::removedFrom(insertionPoint);
  if (!corresponding_) SVGUseElement::targetChanged(document(), *this);
}

void SVGElement::childrenChanged(const ChildrenChange& change) {
  dom::Element::childrenChanged(change);
  // A gradient's stops, a clipPath's or marker's content: resources have no layout objects for the tree builder to see.
  if (isConnected())
    if (SVGLayoutBridge* bridge = svgLayoutBridge()) bridge->elementChanged(*this);
  if (!corresponding_ && isConnected()) SVGUseElement::targetChanged(document(), *this);
}

template <class T, class Make>
RefPtr<T> SVGElement::bound(const char* attribute, int component, Make make) const {
  AtomicString name(attribute);
  for (const RefPtr<SVGAnimatedBase>& p : properties_)
    if (p->binds(name, component))
      if (T* t = dynamic_cast<T*>(p.get())) return t;
  RefPtr<T> created = make(name);
  properties_.push_back(created);
  return created;
}

RefPtr<SVGAnimatedLength> SVGElement::lengthProperty(const char* attribute, SVGLengthMode mode, const char* dflt) const {
  return bound<SVGAnimatedLength>(attribute, -1, [&](const AtomicString& a) {
    SVGLengthValue v;
    parseLength(String(dflt).view(), v);
    return SVGAnimatedLength::create(const_cast<SVGElement*>(this), a, mode, v);
  });
}
RefPtr<SVGAnimatedNumber> SVGElement::numberProperty(const char* attribute, double dflt, int component, bool percent) const {
  return bound<SVGAnimatedNumber>(attribute, component, [&](const AtomicString& a) {
    return SVGAnimatedNumber::create(const_cast<SVGElement*>(this), a, component, dflt, percent);
  });
}
RefPtr<SVGAnimatedInteger> SVGElement::integerProperty(const char* attribute, int dflt, int component) const {
  return bound<SVGAnimatedInteger>(attribute, component, [&](const AtomicString& a) {
    return SVGAnimatedInteger::create(const_cast<SVGElement*>(this), a, component, dflt);
  });
}
RefPtr<SVGAnimatedBoolean> SVGElement::booleanProperty(const char* attribute, bool dflt) const {
  return bound<SVGAnimatedBoolean>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedBoolean::create(const_cast<SVGElement*>(this), a, dflt); });
}
RefPtr<SVGAnimatedString> SVGElement::stringProperty(const char* attribute) const {
  return bound<SVGAnimatedString>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedString::create(const_cast<SVGElement*>(this), a, false); });
}
RefPtr<SVGAnimatedString> SVGElement::hrefProperty() const {
  return bound<SVGAnimatedString>("href", -1, [&](const AtomicString& a) { return SVGAnimatedString::create(const_cast<SVGElement*>(this), a, true); });
}
RefPtr<SVGAnimatedEnumeration> SVGElement::enumProperty(const char* attribute, const SVGEnumSpec& spec) const {
  return bound<SVGAnimatedEnumeration>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedEnumeration::create(const_cast<SVGElement*>(this), a, spec); });
}
RefPtr<SVGAnimatedAngle> SVGElement::angleProperty(const char* attribute) const {
  return bound<SVGAnimatedAngle>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedAngle::create(const_cast<SVGElement*>(this), a); });
}
RefPtr<SVGAnimatedRect> SVGElement::rectProperty(const char* attribute) const {
  return bound<SVGAnimatedRect>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedRect::create(const_cast<SVGElement*>(this), a); });
}
RefPtr<SVGAnimatedPreserveAspectRatio> SVGElement::aspectRatioProperty(const char* attribute) const {
  return bound<SVGAnimatedPreserveAspectRatio>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedPreserveAspectRatio::create(const_cast<SVGElement*>(this), a); });
}
RefPtr<SVGAnimatedLengthList> SVGElement::lengthListProperty(const char* attribute, SVGLengthMode mode) const {
  return bound<SVGAnimatedLengthList>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedLengthList::create(const_cast<SVGElement*>(this), a, mode); });
}
RefPtr<SVGAnimatedNumberList> SVGElement::numberListProperty(const char* attribute) const {
  return bound<SVGAnimatedNumberList>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedNumberList::create(const_cast<SVGElement*>(this), a); });
}
RefPtr<SVGAnimatedTransformList> SVGElement::transformListProperty(const char* attribute) const {
  return bound<SVGAnimatedTransformList>(attribute, -1, [&](const AtomicString& a) { return SVGAnimatedTransformList::create(const_cast<SVGElement*>(this), a); });
}
RefPtr<SVGPointList> SVGElement::pointListProperty(const char* attribute, bool animated) const {
  using Binding = SVGListBinding<SVGPointList>;
  RefPtr<Binding> b = bound<Binding>(attribute, 0, [&](const AtomicString& a) {
    RefPtr<Binding> created = Binding::create(const_cast<SVGElement*>(this), a, SVGPointList::create(), SVGPointList::create());
    created->resync();
    return created;
  });
  return animated ? b->animVal() : b->baseVal();
}
RefPtr<SVGStringList> SVGElement::stringListProperty(const char* attribute, bool comma) const {
  using Binding = SVGListBinding<SVGStringList>;
  RefPtr<Binding> b = bound<Binding>(attribute, 0, [&](const AtomicString& a) {
    RefPtr<Binding> created = Binding::create(const_cast<SVGElement*>(this), a, SVGStringList::create(comma), SVGStringList::create(comma));
    created->resync();
    return created;
  });
  return b->baseVal();
}

double SVGElement::lengthValue(const char* attribute, double fallback, SVGLengthMode mode) const {
  SVGLengthValue v;
  if (!parseLength(getAttribute(dom::QualifiedName::attribute(AtomicString(attribute))).view(), v)) return fallback;
  double out = fallback;
  return SVGLengthContext(this).resolve(v, mode, out) ? out : fallback;
}

// SVG 2 §5.9 conditional processing: systemLanguage matches the user language "en-US" by equality or as a language
// prefix ("en"), requiredExtensions never matches an extension (Chrome supports none).
bool SVGElement::passesConditionalProcessing() const {
  if (hasAttribute(dom::QualifiedName::attribute(AtomicString("requiredExtensions")))) return false;
  const AtomicString& lang = getAttribute(dom::QualifiedName::attribute(AtomicString("systemLanguage")));
  if (lang.isNull()) return true;
  for (const String& tag : splitTokens(lang.view(), true)) {
    if (tag.equalsIgnoringASCIICase(u"en-US") || tag.equalsIgnoringASCIICase(u"en")) return true;
  }
  return false;
}

// --- GlobalEventHandlers, HTMLOrSVGElement -------------------------------------------------------------------------

dom::EventListener* SVGElement::attributeEventHandler(const AtomicString& type) { return handlers_.get(type); }

void SVGElement::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  handlers_.set(this, type, std::move(listener));
}

void SVGElement::traceJS(JSTracer& tracer) const {
  dom::Element::traceJS(tracer);
  handlers_.trace(tracer);  // only slots stored without a target
}

dom::DOMStringMap* SVGElement::dataset() {
  if (!dataset_) dataset_ = makeRef<dom::DOMStringMap>(*this);
  return dataset_.get();
}

String SVGElement::nonce() const { return nonce_.isNull() ? String::emptyString() : nonce_; }

void SVGElement::setTabIndex(int v) { setIntegerAttribute(dom::QualifiedName::attribute(AtomicString("tabindex")), v); }

// HTML §6.6.4 focus(): an SVG element is focusable when it has a tabindex (or is a link) and is rendered.
void SVGElement::focus(const html::FocusOptions& options) {
  if (!isFocusable()) return;
  if (document().host()) document().host()->requestFocusWithOptions(this, options.preventScroll, options.focusVisible);
  else document().setFocusedElement(this);
}

void SVGElement::blur() {
  if (document().focusedElement() != this) return;
  if (document().host()) document().host()->requestFocusChange(nullptr);
  else document().setFocusedElement(nullptr);
}

// --- tree relations -----------------------------------------------------------------------------------------------

SVGSVGElement* SVGElement::ownerSVGElement() const {
  // The ancestor chain stops at a non-SVG element (an <svg> inside foreignObject content starts a new root).
  for (dom::Element* p = parentElement(); p && p->isSVGElement(); p = p->parentElement())
    if (p->hasLocalName("svg")) return static_cast<SVGSVGElement*>(p);
  return nullptr;
}

SVGElement* SVGElement::viewportElement() const { return ownerSVGElement(); }

// --- SVGGraphicsElement --------------------------------------------------------------------------------------------

gfx::AffineTransform SVGGraphicsElement::localTransform() const {
  return SVGTransformList::parse(getAttribute(dom::QualifiedName::attribute(AtomicString("transform"))).string())->totalMatrix();
}

// SVG 2 §5.7.2: the object bounding box of a container is the union of its rendered children's boxes, each mapped
// into the container's user space through the child's own transform.
std::optional<gfx::DoubleRect> SVGGraphicsElement::objectBoundingBox() const {
  std::optional<gfx::DoubleRect> acc;
  for (dom::Element* c = firstElementChild(); c; c = c->nextElementSibling()) {
    auto* g = dynamic_cast<SVGGraphicsElement*>(c);
    if (!g || isNeverRendered(*g)) continue;
    std::optional<gfx::DoubleRect> box = g->objectBoundingBox();
    if (box) acc = unionRects(acc, mapRect(g->localTransform(), *box));
  }
  return acc;
}

RefPtr<dom::DOMRect> SVGGraphicsElement::getBBox(const SVGBoundingBoxOptions& options) {
  if (SVGLayoutBridge* bridge = svgLayoutBridge())
    if (auto r = bridge->boundingBox(*this, options)) return dom::DOMRect::create(r->x, r->y, r->width, r->height);
  gfx::DoubleRect r = objectBoundingBox().value_or(gfx::DoubleRect());
  return dom::DOMRect::create(r.x, r.y, r.width, r.height);
}

namespace {

dom::MatrixData toMatrixData(const gfx::AffineTransform& ctm) {
  dom::MatrixData d;
  d.m[0] = ctm.a;
  d.m[1] = ctm.b;
  d.m[4] = ctm.c;
  d.m[5] = ctm.d;
  d.m[12] = ctm.e;
  d.m[13] = ctm.f;
  return d;
}

// Blink's ComputeCTM: the product of the local coordinate space transforms from this element up to (and including)
// the nearest viewport element, or up to the top of the SVG tree for the screen scope. A viewport element
// contributes its viewport transform (nested: translate(x y) and the viewBox mapping), any other element its
// `transform`. Parents are followed across use shadow boundaries.
const dom::Element* parentOrHost(const dom::Element& e) {
  dom::ContainerNode* p = e.parentNode();
  if (!p) return nullptr;
  if (p->isShadowRoot()) return p->shadowHost();
  return p->isElementNode() ? static_cast<dom::Element*>(p) : nullptr;
}

gfx::AffineTransform computeCTM(const SVGGraphicsElement& self, bool toScreen) {
  gfx::AffineTransform ctm;
  const dom::Element* stop = nullptr;
  if (!toScreen) stop = self.viewportElement();
  for (const dom::Element* e = &self; e && e->isSVGElement(); e = parentOrHost(*e)) {
    const auto& svgEl = static_cast<const SVGElement&>(*e);
    if (const auto* viewport = dynamic_cast<const SVGSVGElement*>(e)) ctm = viewport->viewportTransform() * ctm;
    else if (const auto* use = dynamic_cast<const SVGUseElement*>(e)) ctm = use->SVGGraphicsElement::localTransform() * ctm;   // Blink: x/y stay out
    else ctm = svgEl.localTransform() * ctm;
    if (e == stop) break;
  }
  return ctm;
}

}  // namespace

RefPtr<dom::DOMMatrix> SVGGraphicsElement::getCTM() {
  return dom::DOMMatrix::fromData(toMatrixData(computeCTM(*this, false)));
}

RefPtr<dom::DOMMatrix> SVGGraphicsElement::getScreenCTM() {
  if (SVGLayoutBridge* bridge = svgLayoutBridge())
    if (auto m = bridge->screenCTM(*this)) return dom::DOMMatrix::fromData(toMatrixData(*m));
  return dom::DOMMatrix::fromData(toMatrixData(computeCTM(*this, true)));
}

// --- SVGGeometryElement ------------------------------------------------------------------------------------------

std::optional<gfx::DoubleRect> SVGGeometryElement::objectBoundingBox() const {
  gfx::Path path = toPath();
  if (path.isEmpty()) return std::nullopt;
  gfx::Rect b = path.bounds();
  return gfx::DoubleRect(b.x, b.y, b.width, b.height);
}

bool SVGGeometryElement::isPointInFill(const dom::DOMPointInit& point) const {
  return toPath().contains(gfx::Point(static_cast<float>(point.x), static_cast<float>(point.y)));
}

// SVG 2 §9.2 isPointInStroke: exact stroke geometry belongs to layout (computed stroke properties); without a bridge
// the stroke-width/linecap/linejoin attributes stand in.
bool SVGGeometryElement::isPointInStroke(const dom::DOMPointInit& point) const {
  if (SVGLayoutBridge* bridge = svgLayoutBridge())
    if (auto r = bridge->isPointInStroke(*this, gfx::DoublePoint(point.x, point.y))) return *r;
  gfx::StrokeStyle style;
  const AtomicString& width = getAttribute(dom::QualifiedName::attribute(AtomicString("stroke-width")));
  double w = 1;
  if (!width.isNull()) parseNumber(width.view(), w);
  style.width = static_cast<float>(w);
  const AtomicString& cap = getAttribute(dom::QualifiedName::attribute(AtomicString("stroke-linecap")));
  if (cap == "round") style.cap = gfx::LineCap::Round;
  else if (cap == "square") style.cap = gfx::LineCap::Square;
  const AtomicString& join = getAttribute(dom::QualifiedName::attribute(AtomicString("stroke-linejoin")));
  if (join == "round") style.join = gfx::LineJoin::Round;
  else if (join == "bevel") style.join = gfx::LineJoin::Bevel;
  return toPath().containsStroke(gfx::Point(static_cast<float>(point.x), static_cast<float>(point.y)), style);
}

double SVGGeometryElement::getTotalLength() const {
  double total = 0;
  for (const auto& polyline : toPath().flatten(0.01f))
    for (size_t i = 1; i < polyline.size(); ++i) total += std::hypot(polyline[i].x - polyline[i - 1].x, polyline[i].y - polyline[i - 1].y);
  return total;
}

RefPtr<SVGPoint> SVGGeometryElement::getPointAtLength(double distance) const {
  double remaining = std::isnan(distance) ? 0 : std::max(0.0, distance);
  gfx::Point last;
  for (const auto& polyline : toPath().flatten(0.01f)) {
    for (size_t i = 0; i < polyline.size(); ++i) {
      if (i) {
        double seg = std::hypot(polyline[i].x - polyline[i - 1].x, polyline[i].y - polyline[i - 1].y);
        if (seg >= remaining) {
          double t = seg > 0 ? remaining / seg : 0;
          return SVGPoint::create(polyline[i - 1].x + t * (polyline[i].x - polyline[i - 1].x),
                                  polyline[i - 1].y + t * (polyline[i].y - polyline[i - 1].y));
        }
        remaining -= seg;
      }
      last = polyline[i];
    }
  }
  return SVGPoint::create(last.x, last.y);
}

// SVG 2 §8.3 "Computing the equivalent transform of a viewBox": scale and translate that fit `viewBox` into a viewport
// of width x height at the origin.
gfx::AffineTransform viewBoxTransform(const gfx::DoubleRect& viewBox, const SVGPreserveAspectRatioValue& par, double width, double height) {
  if (viewBox.width <= 0 || viewBox.height <= 0 || width <= 0 || height <= 0) return {};
  double sx = width / viewBox.width, sy = height / viewBox.height;
  if (par.align == SVGAlign::None) return gfx::AffineTransform(sx, 0, 0, sy, -viewBox.x * sx, -viewBox.y * sy);
  double s = par.meetOrSlice == SVGMeetOrSlice::Slice ? std::max(sx, sy) : std::min(sx, sy);
  // xMin/xMid/xMax: 0, 1/2, 1 of the free space; the Y alignments likewise.
  static const int kX[] = {0, 0, 0, 1, 2, 0, 1, 2, 0, 1, 2};
  static const int kY[] = {0, 0, 0, 0, 0, 1, 1, 1, 2, 2, 2};
  size_t a = static_cast<size_t>(par.align);
  double tx = (width - viewBox.width * s) * kX[a] / 2, ty = (height - viewBox.height * s) * kY[a] / 2;
  return gfx::AffineTransform(s, 0, 0, s, tx - viewBox.x * s, ty - viewBox.y * s);
}

}  // namespace web::svg
