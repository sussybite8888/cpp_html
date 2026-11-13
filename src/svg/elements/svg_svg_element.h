// SVGSVGElement (SVG 2 §5.2): the root and nested viewports. svg-dom owns the DOM surface (live x/y/width/height,
// viewBox, preserveAspectRatio, the createSVG* factories, getElementById, the legacy no-op methods); svg-smil the
// document timeline behaviour and svg-layout-paint the layout of the viewport.
#pragma once

#include <vector>

#include "dom/collections.h"
#include "svg/animation/smil_timeline.h"
#include "svg/elements/svg_element.h"

namespace web::svg {

class SVGSVGElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  RefPtr<SVGAnimatedLength> x() const { return lengthProperty("x", SVGLengthMode::Width, "0"); }
  RefPtr<SVGAnimatedLength> y() const { return lengthProperty("y", SVGLengthMode::Height, "0"); }
  // width and height default to 100% (SVG 2 §8.1).
  RefPtr<SVGAnimatedLength> width() const { return lengthProperty("width", SVGLengthMode::Width, "100%"); }
  RefPtr<SVGAnimatedLength> height() const { return lengthProperty("height", SVGLengthMode::Height, "100%"); }
  // viewBox() / preserveAspectRatio() are the SVGFitToViewBox members of SVGElement.
  double currentScale() const { return currentScale_; }
  void setCurrentScale(double s) { currentScale_ = s; }
  RefPtr<SVGPoint> currentTranslate() const { return currentTranslate_; }

  // Factories (SVG 2 §5.2.1): fresh zero/identity values.
  RefPtr<SVGNumber> createSVGNumber() const { return SVGNumber::create(); }
  RefPtr<SVGLength> createSVGLength() const { return SVGLength::create(); }
  RefPtr<SVGAngle> createSVGAngle() const { return SVGAngle::create(); }
  RefPtr<SVGPoint> createSVGPoint() const { return SVGPoint::create(); }
  RefPtr<SVGMatrix> createSVGMatrix() const;
  RefPtr<SVGRect> createSVGRect() const { return SVGRect::create(); }
  RefPtr<SVGTransform> createSVGTransform() const { return SVGTransform::create(); }
  RefPtr<SVGTransform> createSVGTransformFromMatrix(const dom::DOMMatrix2DInit&, ExceptionState&) const;
  // The element with this id inside this svg (SVG 2 §5.2.1), first in tree order.
  dom::Element* getElementById(const String& id) const;

  // SMIL document timeline (svg.md §6); --freeze-animations calls pauseAnimations() and setCurrentTime(0).
  void pauseAnimations() { timeline_.pause(); }
  void unpauseAnimations() { timeline_.unpause(); }
  bool animationsPaused() const { return timeline_.paused(); }
  double getCurrentTime() const { return timeline_.currentTime(); }
  void setCurrentTime(double seconds) { timeline_.setCurrentTime(seconds); }
  SMILTimeline& timeline() { return timeline_; }

  // Hit-test queries: SVG 2 §5.2.1 specifies them, Chrome implements them through layout hit testing. The element
  // set is computed from the elements' bounding boxes (getBBox mapped to this svg's user space).
  RefPtr<dom::NodeList> getIntersectionList(const SVGRect&, SVGElement* referenceElement);
  RefPtr<dom::NodeList> getEnclosureList(const SVGRect&, SVGElement* referenceElement);
  bool checkIntersection(SVGElement&, const SVGRect&);
  bool checkEnclosure(SVGElement&, const SVGRect&);
  void deselectAll() {}
  // Deprecated no-ops kept for compatibility (SVG 2 §5.2.1).
  unsigned suspendRedraw(unsigned) { return 1; }
  void unsuspendRedraw(unsigned) {}
  void unsuspendRedrawAll() {}
  void forceRedraw() {}

  // WindowEventHandlers (HTML §8.1.8.2): the svg element carries the handlers of the window events as content
  // attributes; they are stored like the global ones.
  HTML_WINDOW_EVENT_HANDLERS(HTML_DECLARE_EVENT_HANDLER_ACCESSOR)

  // The size an outermost svg gets from its width/height/viewBox attributes when CSS gives it no size (SVG 2 §8.1
  // and CSS Images 3 §5.1: 300x150 without them), and the viewBox-to-viewport transform for a given viewport.
  gfx::DoubleSize usedSize() const;
  // translate(x y) for a nested svg, then the viewBox transform for usedSize() (SVG 2 §5.2.1, §8.3): what maps the
  // children's user space to this element's parent user space (an outermost svg: to its content box).
  gfx::AffineTransform viewportTransform() const;
  bool isOutermost() const;

 protected:
  unsigned geometryAttributeMask() const override { return kGeomBox; }

 private:
  RefPtr<dom::NodeList> hitList(const SVGRect&, SVGElement* reference, bool enclosed);
  SMILTimeline timeline_;
  double currentScale_ = 1;
  RefPtr<SVGPoint> currentTranslate_ = SVGPoint::create();
};

}  // namespace web::svg
