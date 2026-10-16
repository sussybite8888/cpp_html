// SVGElement, SVGGraphicsElement, SVGGeometryElement (docs/design/svg.md §2; SVG 2 §5.5, §5.6, §5.7, §9.2).
// Owner after wave 0: svg-dom (attribute reflection and animated wrappers, presentation attributes mapped through
// css::ParserMode::SVGAttribute, getBBox/getCTM through the svg layout once svg-layout-paint provides it).
#pragma once

#include <map>

#include "dom/element.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_point.h"
#include "dom/geometry/dom_rect.h"
#include "gfx/path.h"
#include "svg/dom_types/svg_animated.h"

namespace web::svg {

class SVGSVGElement;

// SVGBoundingBoxOptions dictionary (SVG 2 §5.7.1 getBBox): fill is the default.
struct SVGBoundingBoxOptions {
  bool fill = true, stroke = false, markers = false, clipped = false;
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
  // The hook svg-dom's reflection and the resource invalidation hang on; wave 0 only forwards from attributeChanged.
  virtual void svgAttributeChanged(const dom::QualifiedName&) {}

  // onxxx event handler content attributes (GlobalEventHandlers on SVGElement).
  dom::EventListener* attributeEventHandler(const AtomicString& type) override;
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener);
  void traceJS(JSTracer& tracer) const override;

  // Nearest ancestor <svg> (null for the outermost svg element) and the nearest ancestor element that establishes
  // a viewport (the same <svg> element in wave 0; SVG 2 §5.5).
  SVGSVGElement* ownerSVGElement() const;
  SVGElement* viewportElement() const;
  // The element's own `transform` attribute as a matrix (identity for non-graphics elements and invalid lists).
  virtual gfx::AffineTransform localTransform() const { return {}; }
  // IDL `className`: SVGAnimatedString reflecting `class`.
  RefPtr<SVGAnimatedString> svgClassName() const;

  // Attribute helpers shared by the element classes. Lengths resolve absolute units only (see SVGLength::value).
  RefPtr<SVGAnimatedLength> animatedLength(const char* attribute) const;
  RefPtr<SVGAnimatedNumber> animatedNumber(const char* attribute, double fallback = 0) const;
  RefPtr<SVGAnimatedString> animatedString(const char* attribute) const;
  double lengthValue(const char* attribute, double fallback = 0) const;

 protected:
  // Geometry attributes (x, y, width, height, cx, cy, r, rx, ry, d) are CSS properties on the elements that use
  // them (SVG 2 §9) and plain attributes elsewhere (filter regions, mask and pattern boxes): only the former
  // override this to return true.
  virtual bool hasGeometryPresentationAttributes() const { return false; }

 private:
  std::map<AtomicString, RefPtr<dom::EventListener>> handlers_;
};

class SVGGraphicsElement : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  // IDL `transform`: parsed from the attribute when read (a snapshot until svg-dom adds the live list).
  RefPtr<SVGAnimatedTransformList> transform() const;
  // SVG 2 §8.5: an invalid transform list is an empty list.
  gfx::AffineTransform localTransform() const override;
  // Object bounding box in the element's user space (SVG 2 §5.7.2); empty for non-rendered containers in wave 0.
  virtual gfx::DoubleRect objectBoundingBox() const { return {}; }
  RefPtr<dom::DOMRect> getBBox(const SVGBoundingBoxOptions& options = {});
  // Transform from this element's user space to the nearest viewport's (ancestors' `transform` attributes
  // multiplied; viewBox and CSS layout offsets arrive with svg-layout-paint).
  RefPtr<dom::DOMMatrix> getCTM();
  RefPtr<dom::DOMMatrix> getScreenCTM();
};

class SVGGeometryElement : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  // The shape's outline in user space (SVG 2 §9: rect, circle, ellipse, line, polyline, polygon, path).
  virtual gfx::Path toPath() const = 0;
  gfx::DoubleRect objectBoundingBox() const override;
  RefPtr<SVGAnimatedNumber> pathLength() const { return animatedNumber("pathLength"); }
  bool isPointInFill(const dom::DOMPointInit& point) const;
  bool isPointInStroke(const dom::DOMPointInit& point) const;  // needs the computed stroke: svg-layout-paint
  double getTotalLength() const;
  RefPtr<SVGPoint> getPointAtLength(double distance) const;  // clamped to [0, total length]

 protected:
  bool hasGeometryPresentationAttributes() const override { return true; }
};

}  // namespace web::svg
