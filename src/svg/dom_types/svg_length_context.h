// SVGLengthContext (SVG 2 §4.5 "lengths", §8.1 percentages): resolves em, ex and percentage lengths of an element
// against its font and its nearest viewport. Blink's SVGLengthContext.
#pragma once

#include "gfx/geometry.h"
#include "svg/dom_types/svg_values.h"

namespace web::svg {

class SVGLengthContext {
 public:
  explicit SVGLengthContext(const SVGElement* element) : element_(element) {}
  // Length in user units; false when the unit needs a context that is not available (no element).
  bool resolve(const SVGLengthValue& length, SVGLengthMode mode, double& userUnits) const;
  // The inverse of resolve(): the number of `unit`s that make up `userUnits`.
  bool convert(double userUnits, SVGLengthType unit, SVGLengthMode mode, double& number) const;
  // The size of the viewport that percentages of the element refer to (SVG 2 §8.1 "the nearest viewport").
  gfx::DoubleSize viewportSize() const;
  double fontSize() const;  // computed font-size in px (16 without computed style)
  double exSize() const;

 private:
  const SVGElement* element_;
};

// Pixels per absolute unit (CSS Values 3 §5.2: 96 px per inch); 0 for em, ex and %.
double pixelsPerAbsoluteUnit(SVGLengthType unit);
const char* svgLengthSuffix(SVGLengthType unit);

}  // namespace web::svg
