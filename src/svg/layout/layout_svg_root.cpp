// LayoutSVGRoot and the SVG layout object factory (docs/design/svg.md §3).
#include "svg/layout/layout_svg_root.h"

#include "generated/dom/element_names.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/parsing/svg_parsing.h"
#include "svg/registration.h"

namespace web::svg {

LayoutSVGRoot::LayoutSVGRoot(dom::Element& element, std::shared_ptr<const style::ComputedStyle> style)
    : LayoutReplaced(&element, std::move(style), ReplacedKind::Other) {}

const SVGSVGElement& LayoutSVGRoot::svgElement() const { return static_cast<const SVGSVGElement&>(*node()); }

// SVG 2 §8.1 / CSS Images 3 §5.1: absolute width and height give the natural size; a missing or percentage
// dimension falls back to the viewBox size when present, else to 300x150. With a viewBox the aspect ratio comes
// from it; otherwise from the resolved size.
gfx::IntrinsicSize LayoutSVGRoot::intrinsicSize() const {
  const SVGSVGElement& svg = svgElement();
  gfx::DoubleRect viewBox;
  bool hasViewBox = parseViewBox(svg.getAttribute(AtomicString("viewBox")).view(), viewBox) && viewBox.width > 0 && viewBox.height > 0;
  auto dimension = [&](const char* attribute) {
    SVGLengthValue v;
    if (!parseLength(svg.getAttribute(AtomicString(attribute)).view(), v) || v.unit == SVGLengthType::Percentage || v.number < 0) return -1.0;
    return SVGLength::create(v)->value();
  };
  double w = dimension("width"), h = dimension("height");
  gfx::IntrinsicSize size;
  if (w < 0 && h < 0 && hasViewBox) {
    w = viewBox.width;
    h = viewBox.height;
  } else if (hasViewBox && (w < 0) != (h < 0)) {
    // One dimension given: the other follows the viewBox ratio (CSS Images 3 §5.1 intrinsic ratio).
    double ratio = viewBox.width / viewBox.height;
    if (w < 0) w = h * ratio; else h = w / ratio;
  } else {
    if (w < 0) w = 300;
    if (h < 0) h = 150;
  }
  size.width = static_cast<float>(w);
  size.height = static_cast<float>(h);
  size.aspectRatio = hasViewBox ? static_cast<float>(viewBox.width / viewBox.height) : (h > 0 ? static_cast<float>(w / h) : 0.f);
  return size;
}

std::unique_ptr<layout::LayoutObject> createSVGLayoutObject(dom::Element& element, const style::ComputedStyle&) {
  if (!element.hasLocalName("svg")) return nullptr;
  dom::Element* parent = element.parentElement();
  bool outermost = !parent || !parent->isSVGElement() || parent->hasLocalName("foreignObject");
  if (!outermost) return nullptr;
  return std::make_unique<LayoutSVGRoot>(element, nullptr);  // the tree builder installs the shared style next
}

void registerSVGLayout() {
  initWellKnownNames();
  layout::registerLayoutObjectFactory(ns_names::kSVG, &createSVGLayoutObject);
}

}  // namespace web::svg
