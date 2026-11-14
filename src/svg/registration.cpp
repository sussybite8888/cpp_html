// The SVG namespace element factory and the module registration entry points (docs/design/svg.md §1).
#include "svg/registration.h"

#include <unordered_map>

#include "dom/document.h"
#include "generated/dom/element_names.h"
#include "style/style_resolver.h"
#include "svg/elements/svg_element.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"

namespace web::svg {
namespace {

using Maker = RefPtr<dom::Element> (*)(dom::Document&, const dom::QualifiedName&);

template <typename T>
RefPtr<dom::Element> make(dom::Document& document, const dom::QualifiedName& name) {
  return adoptRef(new T(document, name));
}

// Local name -> class (SVG 2 element index, case-sensitive: the HTML parser has already adjusted SVG tag names).
const std::unordered_map<AtomicString, Maker>& makers() {
  static const auto* table = new std::unordered_map<AtomicString, Maker>{
      {"svg", make<SVGSVGElement>}, {"g", make<SVGGElement>}, {"defs", make<SVGDefsElement>},
      {"symbol", make<SVGSymbolElement>}, {"use", make<SVGUseElement>}, {"switch", make<SVGSwitchElement>},
      {"a", make<SVGAElement>}, {"image", make<SVGImageElement>}, {"foreignObject", make<SVGForeignObjectElement>},
      {"rect", make<SVGRectElement>}, {"circle", make<SVGCircleElement>}, {"ellipse", make<SVGEllipseElement>},
      {"line", make<SVGLineElement>}, {"polyline", make<SVGPolylineElement>}, {"polygon", make<SVGPolygonElement>},
      {"path", make<SVGPathElement>}, {"text", make<SVGTextElement>}, {"tspan", make<SVGTSpanElement>},
      {"textPath", make<SVGTextPathElement>}, {"clipPath", make<SVGClipPathElement>}, {"mask", make<SVGMaskElement>},
      {"pattern", make<SVGPatternElement>}, {"marker", make<SVGMarkerElement>},
      {"linearGradient", make<SVGLinearGradientElement>}, {"radialGradient", make<SVGRadialGradientElement>},
      {"stop", make<SVGStopElement>}, {"view", make<SVGViewElement>}, {"filter", make<SVGFilterElement>},
      {"feBlend", make<SVGFEBlendElement>}, {"feColorMatrix", make<SVGFEColorMatrixElement>},
      {"feComponentTransfer", make<SVGFEComponentTransferElement>}, {"feComposite", make<SVGFECompositeElement>},
      {"feConvolveMatrix", make<SVGFEConvolveMatrixElement>}, {"feDiffuseLighting", make<SVGFEDiffuseLightingElement>},
      {"feDisplacementMap", make<SVGFEDisplacementMapElement>}, {"feDropShadow", make<SVGFEDropShadowElement>},
      {"feFlood", make<SVGFEFloodElement>}, {"feGaussianBlur", make<SVGFEGaussianBlurElement>},
      {"feImage", make<SVGFEImageElement>}, {"feMerge", make<SVGFEMergeElement>},
      {"feMergeNode", make<SVGFEMergeNodeElement>}, {"feMorphology", make<SVGFEMorphologyElement>},
      {"feOffset", make<SVGFEOffsetElement>}, {"feSpecularLighting", make<SVGFESpecularLightingElement>},
      {"feTile", make<SVGFETileElement>}, {"feTurbulence", make<SVGFETurbulenceElement>},
      {"feDistantLight", make<SVGFEDistantLightElement>}, {"fePointLight", make<SVGFEPointLightElement>},
      {"feSpotLight", make<SVGFESpotLightElement>}, {"feFuncR", make<SVGFEFuncRElement>},
      {"feFuncG", make<SVGFEFuncGElement>}, {"feFuncB", make<SVGFEFuncBElement>}, {"feFuncA", make<SVGFEFuncAElement>},
      {"style", make<SVGStyleElement>}, {"script", make<SVGScriptElement>}, {"title", make<SVGTitleElement>},
      {"desc", make<SVGDescElement>}, {"metadata", make<SVGMetadataElement>}, {"animate", make<SVGAnimateElement>},
      {"set", make<SVGSetElement>}, {"animateTransform", make<SVGAnimateTransformElement>},
      {"animateMotion", make<SVGAnimateMotionElement>}, {"mpath", make<SVGMPathElement>}};
  return *table;
}

}  // namespace

void registerSVGElements() {
  static bool done = false;
  if (done) return;
  done = true;
  initWellKnownNames();  // ns_names::kSVG must be initialised (idempotent)
  dom::registerElementFactory(ns_names::kSVG, [](dom::Document& document, const dom::QualifiedName& name, bool) -> RefPtr<dom::Element> {
    auto it = makers().find(name.localName());
    return it == makers().end() ? make<SVGElement>(document, name) : it->second(document, name);
  });
  // SVG 2 §5.6: use-instance elements take the author rules of their originals' tree (style_resolver.h).
  style::setCorrespondingElementLookup([](const dom::Element& e) -> const dom::Element* {
    return e.isSVGElement() ? static_cast<const SVGElement&>(e).correspondingElement() : nullptr;
  });
}

void registerSVGModule() {
  registerSVGElements();
  registerSVGLayout();
  registerSVGPaint();
  registerSVGImages();
  registerSVGText();
}

}  // namespace web::svg
