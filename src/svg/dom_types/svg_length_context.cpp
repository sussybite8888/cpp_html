// SVGLengthContext (SVG 2 §4.5, §8.1): em/ex/% resolution against an element's font and nearest viewport.
#include "svg/dom_types/svg_length_context.h"

#include <cmath>

#include "dom/document.h"
#include "style/computed_style.h"
#include "svg/elements/svg_bridges.h"
#include "svg/elements/svg_element.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {

double pixelsPerAbsoluteUnit(SVGLengthType t) {
  switch (t) {
    case SVGLengthType::Number: case SVGLengthType::Px: return 1;
    case SVGLengthType::Cm: return 96 / 2.54;
    case SVGLengthType::Mm: return 96 / 25.4;
    case SVGLengthType::In: return 96;
    case SVGLengthType::Pt: return 96.0 / 72;
    case SVGLengthType::Pc: return 16;
    default: return 0;
  }
}

const char* svgLengthSuffix(SVGLengthType t) {
  static const char* kNames[] = {"", "", "%", "em", "ex", "px", "cm", "mm", "in", "pt", "pc"};
  return kNames[static_cast<size_t>(t)];
}

double SVGLengthContext::fontSize() const {
  if (element_ && element_->computedStyle()) return element_->computedStyle()->computedFontSize();
  return 16;  // the initial `font-size: medium` when the element has no computed style (Blink falls back the same way)
}

// Blink derives the x-height from the primary font's metrics; without a font query here the ratio of the common UI
// faces (about half an em) stands in. Recorded deviation: svg-layout-paint may refine it through its layout bridge.
double SVGLengthContext::exSize() const { return fontSize() / 2; }

namespace {

// The size a viewport element establishes for its children, in user units: the layout bridge's used size, else the
// viewBox, else absolute width/height attributes. Depth-limited so a chain of percentage sizes cannot recurse.
std::optional<gfx::DoubleSize> usedViewportSize(const SVGSVGElement& svg, int depth) {
  if (SVGLayoutBridge* bridge = svgLayoutBridge())
    if (auto size = bridge->viewportSize(svg)) return size;
  gfx::DoubleRect box;
  if (parseViewBox(svg.getAttribute(AtomicString("viewBox")).view(), box) && box.width > 0 && box.height > 0) return gfx::DoubleSize(box.width, box.height);
  if (depth > 8) return std::nullopt;
  gfx::DoubleSize size;
  bool ok = true;
  for (int axis = 0; axis < 2; ++axis) {
    SVGLengthValue v;
    double& out = axis ? size.height : size.width;
    if (!parseLength(svg.getAttribute(AtomicString(axis ? "height" : "width")).view(), v)) {
      ok = false;
      break;
    }
    if (double k = pixelsPerAbsoluteUnit(v.unit)) out = v.number * k;
    else {
      ok = false;
      break;
    }
  }
  if (ok) return size;
  return std::nullopt;
}

}  // namespace

gfx::DoubleSize SVGLengthContext::viewportSize() const {
  if (!element_) return {};
  // The nearest viewport element: an ancestor <svg> (for an <svg> itself its own container, so one level up).
  if (const SVGSVGElement* viewport = element_->ownerSVGElement()) {
    if (auto size = usedViewportSize(*viewport, 0)) return *size;
  }
  if (const auto* self = dynamic_cast<const SVGSVGElement*>(element_)) {
    if (SVGLayoutBridge* bridge = svgLayoutBridge())
      if (auto size = bridge->viewportSize(*self)) return *size;
  }
  if (dom::DocumentHost* host = element_->document().host()) {
    gfx::IntSize s = host->viewportSize();
    return gfx::DoubleSize(s.width, s.height);
  }
  return {};
}

bool SVGLengthContext::resolve(const SVGLengthValue& length, SVGLengthMode mode, double& out) const {
  if (double k = pixelsPerAbsoluteUnit(length.unit)) {
    out = length.number * k;
    return true;
  }
  if (!element_) return false;
  switch (length.unit) {
    case SVGLengthType::Ems: out = length.number * fontSize(); return true;
    case SVGLengthType::Exs: out = length.number * exSize(); return true;
    case SVGLengthType::Percentage: {
      gfx::DoubleSize vp = viewportSize();
      // SVG 2 §8.1: x-like against the width, y-like against the height, the rest against the normalised diagonal.
      double base = mode == SVGLengthMode::Width ? vp.width : mode == SVGLengthMode::Height ? vp.height : std::sqrt((vp.width * vp.width + vp.height * vp.height) / 2);
      out = length.number / 100 * base;
      return true;
    }
    default: return false;
  }
}

bool SVGLengthContext::convert(double userUnits, SVGLengthType unit, SVGLengthMode mode, double& number) const {
  if (double k = pixelsPerAbsoluteUnit(unit)) {
    number = userUnits / k;
    return true;
  }
  if (!element_) return false;
  double unitSize = 0;
  if (unit == SVGLengthType::Ems) unitSize = fontSize();
  else if (unit == SVGLengthType::Exs) unitSize = exSize();
  else if (unit == SVGLengthType::Percentage) {
    resolve({100, SVGLengthType::Percentage}, mode, unitSize);  // user units of 100%
    unitSize /= 100;
  }
  if (unitSize == 0) return false;
  number = userUnits / unitSize;
  return true;
}

}  // namespace web::svg
