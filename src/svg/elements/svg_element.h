// SVGElement, SVGGraphicsElement, SVGGeometryElement (docs/design/svg.md §2; SVG 2 §5.5, §5.6, §5.7, §9.2).
//
// SVGElement implements the IDL members of the SVGElement interface, GlobalEventHandlers and HTMLOrSVGElement on top
// of dom::Element, the live attribute bindings of the SVGAnimated* wrappers (a per-element property table, see
// dom_types/svg_animated.h), presentation attributes mapped to CSS declarations, and the hooks the concrete element
// classes override. getBBox/getCTM and friends consult the SVGLayoutBridge (elements/svg_bridges.h) and fall back to
// what the attributes determine.
#pragma once

#include <optional>
#include <vector>

#include "dom/element.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"
#include "dom/geometry/dom_rect.h"
#include "gfx/path.h"
#include "html/elements/html_element.h"
#include "html/event_handlers.h"
#include "svg/dom_types/svg_animated.h"
#include "svg/elements/svg_enums.h"

namespace web::svg {

class SVGSVGElement;

// SVGBoundingBoxOptions dictionary (SVG 2 §5.7.1 getBBox): fill is the default.
struct SVGBoundingBoxOptions {
  bool fill = true, stroke = false, markers = false, clipped = false;
};

// The geometry properties of SVG 2 §9 that a presentation attribute sets, per element (`x` on rect, `d` on path, ...).
enum SVGGeometryAttribute : unsigned {
  kGeomX = 1, kGeomY = 2, kGeomWidth = 4, kGeomHeight = 8, kGeomCX = 16, kGeomCY = 32, kGeomR = 64, kGeomRX = 128,
  kGeomRY = 256, kGeomD = 512,
  kGeomBox = kGeomX | kGeomY | kGeomWidth | kGeomHeight,
};

class SVGElement : public dom::Element {
  DEFINE_WRAPPERTYPEINFO();

 public:
  SVGElement(dom::Document&, const dom::QualifiedName&);
  ~SVGElement() override;
  bool isSVGElement() const override { return true; }
  // Presentation attributes (SVG 2 §6.4: fill, stroke, x, y, width, d, ...) become author-origin-less hints.
  bool isPresentationAttribute(const dom::QualifiedName&) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector&) const override;
  void attributeChanged(const dom::AttributeModification&) override;
  void insertedInto(dom::ContainerNode&) override;
  void removedFrom(dom::ContainerNode&) override;
  void childrenChanged(const ChildrenChange&) override;
  // Concrete elements override this to react to their attributes (resources, layout, animation); the base class has
  // already resynchronised the SVGAnimated* bindings and invalidated rendering.
  virtual void svgAttributeChanged(const dom::QualifiedName&) {}

  // GlobalEventHandlers (the HTML §8.1.8.2 list plus Pointer Events, Touch Events, CSS animations/transitions and the
  // Selection API, as html::HTMLElement has them). Stored in an html::EventHandlerMap, which activates one listener.
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  virtual void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
  HTML_GLOBAL_EVENT_HANDLERS(HTML_DECLARE_EVENT_HANDLER_ACCESSOR)
  HTML_EXTRA_GLOBAL_EVENT_HANDLERS(HTML_DECLARE_EVENT_HANDLER_ACCESSOR)
  void traceJS(JSTracer& tracer) const override;

  // HTMLOrSVGElement (HTML §3.2.8): dataset, nonce, autofocus (reflected), tabIndex, focus(), blur().
  dom::DOMStringMap* dataset();
  String nonce() const;
  void setNonce(const String& v) { nonce_ = v; }
  void setTabIndex(int v);
  void focus(const html::FocusOptions& options = {});
  void blur();

  // Nearest ancestor <svg> (null for the outermost svg element and for elements outside any svg) and the nearest
  // ancestor that establishes a viewport (SVG 2 §5.5).
  SVGSVGElement* ownerSVGElement() const;
  SVGElement* viewportElement() const;
  // The element a use-instance clone was made from (null for ordinary elements); style and layout may resolve
  // author rules and resources through it (SVG 2 §5.6 "the shadow tree's elements correspond to the originals").
  SVGElement* correspondingElement() const { return corresponding_.get(); }
  void setCorrespondingElement(RefPtr<SVGElement> original) { corresponding_ = std::move(original); }
  // The element's own `transform` attribute as a matrix (identity for non-graphics elements and invalid lists).
  virtual gfx::AffineTransform localTransform() const { return {}; }
  // IDL `className`: SVGAnimatedString reflecting `class`.
  RefPtr<SVGAnimatedString> svgClassName() const { return stringProperty("class"); }

  // --- live attribute bindings (the SameObject SVGAnimated* of the IDL attributes) -------------------------------
  RefPtr<SVGAnimatedLength> lengthProperty(const char* attribute, SVGLengthMode mode, const char* defaultValue = "0") const;
  RefPtr<SVGAnimatedNumber> numberProperty(const char* attribute, double dflt = 0, int component = -1, bool percent = false) const;
  RefPtr<SVGAnimatedInteger> integerProperty(const char* attribute, int dflt, int component = -1) const;
  RefPtr<SVGAnimatedBoolean> booleanProperty(const char* attribute, bool dflt = false) const;
  RefPtr<SVGAnimatedString> stringProperty(const char* attribute) const;
  RefPtr<SVGAnimatedString> hrefProperty() const;  // SVGURIReference.href: `href`, else xlink:href
  RefPtr<SVGAnimatedEnumeration> enumProperty(const char* attribute, const SVGEnumSpec& spec) const;
  RefPtr<SVGAnimatedAngle> angleProperty(const char* attribute) const;
  RefPtr<SVGAnimatedRect> rectProperty(const char* attribute) const;
  RefPtr<SVGAnimatedPreserveAspectRatio> aspectRatioProperty(const char* attribute) const;
  RefPtr<SVGAnimatedLengthList> lengthListProperty(const char* attribute, SVGLengthMode mode) const;
  RefPtr<SVGAnimatedNumberList> numberListProperty(const char* attribute) const;
  RefPtr<SVGAnimatedTransformList> transformListProperty(const char* attribute) const;
  RefPtr<SVGPointList> pointListProperty(const char* attribute, bool animated = false) const;
  RefPtr<SVGStringList> stringListProperty(const char* attribute, bool commaSeparated) const;

  // Plain-attribute reads used by geometry, with absolute units resolved (em, ex and % through the length context).
  double lengthValue(const char* attribute, double fallback = 0, SVGLengthMode mode = SVGLengthMode::Other) const;

  // SVGFitToViewBox (SVG 2 §8.2): only the elements that include the mixin expose these.
  RefPtr<SVGAnimatedRect> viewBox() const { return rectProperty("viewBox"); }
  RefPtr<SVGAnimatedPreserveAspectRatio> preserveAspectRatio() const { return aspectRatioProperty("preserveAspectRatio"); }
  // SVGTests (SVG 2 §5.9) conditional processing attributes.
  RefPtr<SVGStringList> requiredExtensions() const { return stringListProperty("requiredExtensions", false); }
  RefPtr<SVGStringList> systemLanguage() const { return stringListProperty("systemLanguage", true); }
  // SVG 2 §5.9 "conditional processing": do requiredExtensions/systemLanguage allow rendering this element?
  bool passesConditionalProcessing() const;

 protected:
  // Which geometry properties (x, y, width, d, ...) this element class takes from presentation attributes.
  virtual unsigned geometryAttributeMask() const { return 0; }

 private:
  template <class T, class Make>
  RefPtr<T> bound(const char* attribute, int component, Make make) const;
  mutable std::vector<RefPtr<SVGAnimatedBase>> properties_;
  html::EventHandlerMap handlers_;
  RefPtr<dom::DOMStringMap> dataset_;
  String nonce_;
  RefPtr<SVGElement> corresponding_;
};

class SVGGraphicsElement : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  // IDL `transform`: the live list reflecting the attribute.
  RefPtr<SVGAnimatedTransformList> transform() const { return transformListProperty("transform"); }
  // SVG 2 §8.5: an invalid transform list is an empty list.
  gfx::AffineTransform localTransform() const override;
  // Object bounding box in the element's user space (SVG 2 §5.7.2) from the attributes (nullopt: nothing to bound).
  // A container is the union of its rendered children mapped through their transforms.
  virtual std::optional<gfx::DoubleRect> objectBoundingBox() const;
  RefPtr<dom::DOMRect> getBBox(const SVGBoundingBoxOptions& options = {});
  // SVG 2 §5.7.3: user space to the nearest viewport's coordinate system (including the viewBox transform), and to the
  // screen (the layout bridge adds the CSS position of the outermost svg).
  RefPtr<dom::DOMMatrix> getCTM();
  RefPtr<dom::DOMMatrix> getScreenCTM();
};

class SVGGeometryElement : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  // The shape's outline in user space (SVG 2 §9: rect, circle, ellipse, line, polyline, polygon, path).
  virtual gfx::Path toPath() const = 0;
  std::optional<gfx::DoubleRect> objectBoundingBox() const override;
  RefPtr<SVGAnimatedNumber> pathLength() const { return numberProperty("pathLength"); }
  bool isPointInFill(const dom::DOMPointInit& point) const;
  bool isPointInStroke(const dom::DOMPointInit& point) const;
  double getTotalLength() const;
  RefPtr<SVGPoint> getPointAtLength(double distance) const;  // clamped to [0, total length]
};

// The transform that maps a viewBox onto a viewport of `width` x `height` (SVG 2 §8.3 "viewBox to viewport"
// transformation with preserveAspectRatio).
gfx::AffineTransform viewBoxTransform(const gfx::DoubleRect& viewBox, const SVGPreserveAspectRatioValue& par, double width, double height);

}  // namespace web::svg
