// SVGSVGElement (SVG 2 §5.2): the root and nested viewports. Owner after wave 0: svg-dom (viewBox/preserveAspectRatio
// reflection, createSVG* factories already real) with svg-smil for the timeline and svg-layout-paint for redraw.
#pragma once

#include <vector>

#include "svg/animation/smil_timeline.h"
#include "svg/elements/svg_element.h"

namespace web::svg {

class SVGSVGElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  RefPtr<SVGAnimatedLength> x() const { return animatedLength("x"); }
  RefPtr<SVGAnimatedLength> y() const { return animatedLength("y"); }
  RefPtr<SVGAnimatedLength> width() const { return animatedLength("width"); }
  RefPtr<SVGAnimatedLength> height() const { return animatedLength("height"); }
  RefPtr<SVGAnimatedRect> viewBox() const;  // a 0x0 rect when the attribute is absent or invalid
  RefPtr<SVGAnimatedPreserveAspectRatio> preserveAspectRatio() const;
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

  // SMIL document timeline (svg.md §6); --freeze-animations calls pauseAnimations() and setCurrentTime(0).
  void pauseAnimations() { timeline_.pause(); }
  void unpauseAnimations() { timeline_.unpause(); }
  bool animationsPaused() const { return timeline_.paused(); }
  double getCurrentTime() const { return timeline_.currentTime(); }
  void setCurrentTime(double seconds) { timeline_.setCurrentTime(seconds); }
  SMILTimeline& timeline() { return timeline_; }

  // Hit-test queries and redraw hints: Chrome returns an empty list and treats the redraw calls as no-ops.
  std::vector<RefPtr<dom::Element>> getIntersectionList(const dom::DOMRectInit&, const dom::Element*) const { return {}; }
  std::vector<RefPtr<dom::Element>> getEnclosureList(const dom::DOMRectInit&, const dom::Element*) const { return {}; }
  bool checkIntersection(const dom::Element&, const dom::DOMRectInit&) const { return false; }
  bool checkEnclosure(const dom::Element&, const dom::DOMRectInit&) const { return false; }
  void deselectAll() {}
  unsigned suspendRedraw(unsigned) { return 1; }
  void unsuspendRedraw(unsigned) {}
  void unsuspendRedrawAll() {}
  void forceRedraw() {}

 protected:
  bool hasGeometryPresentationAttributes() const override { return true; }

 private:
  SMILTimeline timeline_;
  double currentScale_ = 1;
  RefPtr<SVGPoint> currentTranslate_ = SVGPoint::create();
};

}  // namespace web::svg
