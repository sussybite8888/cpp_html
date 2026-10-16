// The concrete SVG element classes of docs/design/svg.md §2 (SVG 2 §5-§15). Each is a declaration with its wrapper
// key; svg-dom adds the per-element IDL members (href, animated geometry attributes, ...), svg-layout-paint the
// layout objects and painters, svg-text the text methods, svg-filters the fe* behaviour and svg-smil the animation
// elements. SVGSVGElement lives in svg_svg_element.h.
#pragma once

#include "svg/elements/svg_element.h"

namespace web::svg {

// --- structure (§5) ---------------------------------------------------------------------------------------------
class SVGGElement final : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };
class SVGDefsElement final : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };
class SVGSwitchElement final : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };
class SVGAElement final : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };
class SVGSymbolElement final : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };
// <use>: the shadow tree instance (cloned from the referenced element, re-cloned on change, with cycle detection) is
// svg-dom's.
class SVGUseElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;

 protected:
  bool hasGeometryPresentationAttributes() const override { return true; }
};
class SVGImageElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;

 protected:
  bool hasGeometryPresentationAttributes() const override { return true; }
};
class SVGForeignObjectElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;

 protected:
  bool hasGeometryPresentationAttributes() const override { return true; }
};

// --- shapes (§9): toPath() builds the outline from the geometry attributes in user units ---------------------------
class SVGRectElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  gfx::Path toPath() const override;  // §9.2 with the rx/ry auto and clamping rules
};
class SVGCircleElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  gfx::Path toPath() const override;
};
class SVGEllipseElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  gfx::Path toPath() const override;
};
class SVGLineElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  gfx::Path toPath() const override;
};
class SVGPolylineElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  gfx::Path toPath() const override;  // `points`
};
class SVGPolygonElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  gfx::Path toPath() const override;  // `points`, closed
};
class SVGPathElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  gfx::Path toPath() const override;  // `d` (CSS property in SVG 2), rendered up to the first error
};

// --- text (§11): layout and the text methods belong to svg-text ----------------------------------------------------
class SVGTextContentElement : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };
class SVGTextPositioningElement : public SVGTextContentElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGTextContentElement::SVGTextContentElement; };
class SVGTextElement final : public SVGTextPositioningElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGTextPositioningElement::SVGTextPositioningElement; };
class SVGTSpanElement final : public SVGTextPositioningElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGTextPositioningElement::SVGTextPositioningElement; };
class SVGTextPathElement final : public SVGTextContentElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGTextContentElement::SVGTextContentElement; };

// --- paint servers, clipping, masking, markers (§13-§15) --------------------------------------------------------
class SVGClipPathElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGMaskElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGPatternElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGMarkerElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGGradientElement : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGLinearGradientElement final : public SVGGradientElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGradientElement::SVGGradientElement; };
class SVGRadialGradientElement final : public SVGGradientElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGradientElement::SVGGradientElement; };
class SVGStopElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGViewElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };

// --- filters (Filter Effects 1): the primitive base carries x/y/width/height/result (SVGFilterPrimitiveStandardAttributes) ---
class SVGFilterElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGFilterPrimitiveElement : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGFEBlendElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEColorMatrixElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEComponentTransferElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFECompositeElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEConvolveMatrixElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEDiffuseLightingElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEDisplacementMapElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEDropShadowElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEFloodElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEGaussianBlurElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEImageElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEMergeElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEMorphologyElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFEOffsetElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFESpecularLightingElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFETileElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
class SVGFETurbulenceElement final : public SVGFilterPrimitiveElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement; };
// Children of filter primitives (no primitive attributes of their own).
class SVGFEMergeNodeElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGFEDistantLightElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGFEPointLightElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGFESpotLightElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGComponentTransferFunctionElement : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGFEFuncRElement final : public SVGComponentTransferFunctionElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGComponentTransferFunctionElement::SVGComponentTransferFunctionElement; };
class SVGFEFuncGElement final : public SVGComponentTransferFunctionElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGComponentTransferFunctionElement::SVGComponentTransferFunctionElement; };
class SVGFEFuncBElement final : public SVGComponentTransferFunctionElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGComponentTransferFunctionElement::SVGComponentTransferFunctionElement; };
class SVGFEFuncAElement final : public SVGComponentTransferFunctionElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGComponentTransferFunctionElement::SVGComponentTransferFunctionElement; };

// --- document and metadata elements -------------------------------------------------------------------------------
class SVGStyleElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGScriptElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGTitleElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGDescElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGMetadataElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };

// --- SMIL animation elements (svg.md §6; behaviour is svg-smil's) ----------------------------------------------
class SVGAnimationElement : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGAnimateElement final : public SVGAnimationElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGAnimationElement::SVGAnimationElement; };
class SVGSetElement final : public SVGAnimationElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGAnimationElement::SVGAnimationElement; };
class SVGAnimateTransformElement final : public SVGAnimationElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGAnimationElement::SVGAnimationElement; };
class SVGAnimateMotionElement final : public SVGAnimationElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGAnimationElement::SVGAnimationElement; };
class SVGMPathElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };

}  // namespace web::svg
