// SVGElement, SVGGraphicsElement and SVGGeometryElement (docs/design/svg.md §2).
#include "svg/elements/svg_element.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>

#include "dom/document.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

// SVG 2 §6.4 presentation attributes that are CSS properties on every element (Chrome's list, SVGElement.cpp).
const std::set<std::string_view>& commonPresentationAttributes() {
  static const std::set<std::string_view> names = {
      "alignment-baseline", "baseline-shift", "buffered-rendering", "clip-path", "clip-rule", "color",
      "color-interpolation", "color-interpolation-filters", "color-rendering", "cursor", "direction", "display",
      "dominant-baseline", "fill", "fill-opacity", "fill-rule", "filter", "flood-color", "flood-opacity",
      "font-family", "font-size", "font-size-adjust", "font-stretch", "font-style", "font-variant", "font-weight",
      "image-rendering", "letter-spacing", "lighting-color", "marker-end", "marker-mid", "marker-start", "mask",
      "mask-type", "opacity", "overflow", "paint-order", "pointer-events", "shape-rendering", "stop-color",
      "stop-opacity", "stroke", "stroke-dasharray", "stroke-dashoffset", "stroke-linecap", "stroke-linejoin",
      "stroke-miterlimit", "stroke-opacity", "stroke-width", "text-anchor", "text-decoration", "text-overflow",
      "text-rendering", "transform-origin", "unicode-bidi", "vector-effect", "visibility", "word-spacing",
      "writing-mode"};
  return names;
}

// Geometry properties of SVG 2 §9 (CSS properties on svg, rect, circle, ellipse, image, use, foreignObject, path).
const std::set<std::string_view>& geometryPresentationAttributes() {
  static const std::set<std::string_view> names = {"x", "y", "width", "height", "cx", "cy", "r", "rx", "ry", "d"};
  return names;
}

}  // namespace

SVGElement::SVGElement(dom::Document& document, const dom::QualifiedName& name) : dom::Element(document, name) {}
SVGElement::~SVGElement() = default;

bool SVGElement::isPresentationAttribute(const dom::QualifiedName& name) const {
  if (!name.namespaceURI().isNull() && !name.namespaceURI().isEmpty()) return false;
  std::string local = name.localName().toUtf8();
  return commonPresentationAttributes().count(local) || (hasGeometryPresentationAttributes() && geometryPresentationAttributes().count(local));
}

void SVGElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  for (const dom::Attribute& a : attributes()) {
    if (!isPresentationAttribute(a.name)) continue;
    std::string property = a.name.localName().toUtf8();
    out.add(property.c_str(), a.value.string());
  }
}

void SVGElement::attributeChanged(const dom::AttributeModification& mod) {
  dom::Element::attributeChanged(mod);
  svgAttributeChanged(mod.name);
}

dom::EventListener* SVGElement::attributeEventHandler(const AtomicString& type) {
  auto it = handlers_.find(type);
  return it == handlers_.end() ? nullptr : it->second.get();
}

void SVGElement::setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
  if (listener)
    handlers_[type] = std::move(listener);
  else
    handlers_.erase(type);
}

void SVGElement::traceJS(JSTracer& tracer) const {
  dom::Element::traceJS(tracer);
  for (const auto& [type, listener] : handlers_) listener->traceJS(tracer);
}

SVGSVGElement* SVGElement::ownerSVGElement() const {
  // The ancestor chain stops at a non-SVG element (an <svg> inside foreignObject content starts a new root).
  for (dom::Element* p = parentElement(); p && p->isSVGElement(); p = p->parentElement())
    if (p->hasLocalName("svg")) return static_cast<SVGSVGElement*>(p);
  return nullptr;
}

SVGElement* SVGElement::viewportElement() const { return ownerSVGElement(); }

RefPtr<SVGAnimatedString> SVGElement::svgClassName() const { return SVGAnimatedString::create(classAttribute().string()); }

double SVGElement::lengthValue(const char* attribute, double fallback) const {
  SVGLengthValue v;
  if (!parseLength(getAttribute(AtomicString(attribute)).view(), v)) return fallback;
  return SVGLength::create(v)->value();
}

RefPtr<SVGAnimatedLength> SVGElement::animatedLength(const char* attribute) const {
  SVGLengthValue v;
  if (!parseLength(getAttribute(AtomicString(attribute)).view(), v)) v = {};
  return SVGAnimatedLength::create(SVGLength::create(v));
}

RefPtr<SVGAnimatedNumber> SVGElement::animatedNumber(const char* attribute, double fallback) const {
  double v;
  return SVGAnimatedNumber::create(parseNumber(getAttribute(AtomicString(attribute)).view(), v) ? v : fallback);
}

RefPtr<SVGAnimatedString> SVGElement::animatedString(const char* attribute) const {
  return SVGAnimatedString::create(getAttribute(AtomicString(attribute)).string());
}

// --- SVGGraphicsElement ------------------------------------------------------------------------------------------

RefPtr<SVGAnimatedTransformList> SVGGraphicsElement::transform() const {
  return SVGAnimatedTransformList::create(SVGTransformList::parse(getAttribute(AtomicString("transform")).string()));
}

gfx::AffineTransform SVGGraphicsElement::localTransform() const {
  return SVGTransformList::parse(getAttribute(AtomicString("transform")).string())->totalMatrix();
}

RefPtr<dom::DOMRect> SVGGraphicsElement::getBBox(const SVGBoundingBoxOptions&) {
  gfx::DoubleRect r = objectBoundingBox();
  return dom::DOMRect::create(r.x, r.y, r.width, r.height);
}

RefPtr<dom::DOMMatrix> SVGGraphicsElement::getCTM() {
  gfx::AffineTransform ctm;
  for (dom::Element* e = this; e && e->isSVGElement(); e = e->parentElement()) {
    if (e->hasLocalName("svg") && e != this) break;  // the nearest viewport ends the chain
    ctm = static_cast<SVGElement*>(e)->localTransform() * ctm;
  }
  dom::MatrixData d;
  d.m[0] = ctm.a;
  d.m[1] = ctm.b;
  d.m[4] = ctm.c;
  d.m[5] = ctm.d;
  d.m[12] = ctm.e;
  d.m[13] = ctm.f;
  return dom::DOMMatrix::fromData(d);
}

RefPtr<dom::DOMMatrix> SVGGraphicsElement::getScreenCTM() { return getCTM(); }

// --- SVGGeometryElement ------------------------------------------------------------------------------------------

gfx::DoubleRect SVGGeometryElement::objectBoundingBox() const {
  gfx::Path path = toPath();
  if (path.isEmpty()) return {};
  gfx::Rect b = path.bounds();
  return gfx::DoubleRect(b.x, b.y, b.width, b.height);
}

bool SVGGeometryElement::isPointInFill(const dom::DOMPointInit& point) const {
  return toPath().contains(gfx::Point(static_cast<float>(point.x), static_cast<float>(point.y)));
}

bool SVGGeometryElement::isPointInStroke(const dom::DOMPointInit&) const { return false; }

double SVGGeometryElement::getTotalLength() const {
  double total = 0;
  for (const auto& polyline : toPath().flatten())
    for (size_t i = 1; i < polyline.size(); ++i) total += std::hypot(polyline[i].x - polyline[i - 1].x, polyline[i].y - polyline[i - 1].y);
  return total;
}

RefPtr<SVGPoint> SVGGeometryElement::getPointAtLength(double distance) const {
  double remaining = std::max(0.0, distance);
  gfx::Point last;
  for (const auto& polyline : toPath().flatten()) {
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

}  // namespace web::svg
