// The concrete SVG element classes of docs/design/svg.md §2 (SVG 2 §5-§15, Filter Effects 1, CSS Masking 1, SVG
// Animations). Each declares its IDL members through the SVG_* accessor macros below: one line per attribute, each
// returning the live SameObject binding of the element's property table (SVGElement::*Property). The layout objects
// and painters are svg-layout-paint's, the text methods svg-text's (through SVGTextBridge), the fe* primitives
// svg-filters' and the animation elements svg-smil's; svg-dom owns the DOM surface of all of them.
#pragma once

#include "dom/collections.h"
#include "url/url.h"
#include "svg/elements/svg_bridges.h"
#include "svg/elements/svg_element.h"
#include "svg/parsing/svg_parsing.h"

namespace web::css {
class CSSStyleSheet;
}

namespace web::svg {

// clang-format off
#define SVG_LENGTH(name, attr, mode, dflt) RefPtr<SVGAnimatedLength> name() const { return lengthProperty(attr, SVGLengthMode::mode, dflt); }
#define SVG_NUMBER(name, attr, dflt) RefPtr<SVGAnimatedNumber> name() const { return numberProperty(attr, dflt); }
// One component of a number-optional-number attribute (stdDeviation -> stdDeviationX / stdDeviationY).
#define SVG_NUMBER_PAIR(name, attr, component, dflt) RefPtr<SVGAnimatedNumber> name() const { return numberProperty(attr, dflt, component); }
#define SVG_INTEGER(name, attr, dflt) RefPtr<SVGAnimatedInteger> name() const { return integerProperty(attr, dflt); }
#define SVG_INTEGER_PAIR(name, attr, component, dflt) RefPtr<SVGAnimatedInteger> name() const { return integerProperty(attr, dflt, component); }
#define SVG_BOOLEAN(name, attr, dflt) RefPtr<SVGAnimatedBoolean> name() const { return booleanProperty(attr, dflt); }
#define SVG_STRING(name, attr) RefPtr<SVGAnimatedString> name() const { return stringProperty(attr); }
#define SVG_HREF() RefPtr<SVGAnimatedString> href() const { return hrefProperty(); }
#define SVG_ENUM(name, attr, spec) RefPtr<SVGAnimatedEnumeration> name() const { return enumProperty(attr, spec); }
#define SVG_LENGTH_LIST(name, attr, mode) RefPtr<SVGAnimatedLengthList> name() const { return lengthListProperty(attr, SVGLengthMode::mode); }
#define SVG_NUMBER_LIST(name, attr) RefPtr<SVGAnimatedNumberList> name() const { return numberListProperty(attr); }
#define SVG_TRANSFORM_LIST(name, attr) RefPtr<SVGAnimatedTransformList> name() const { return transformListProperty(attr); }
#define SVG_ASPECT_RATIO() /* preserveAspectRatio and viewBox are SVGElement members */
// clang-format on

// --- structure (§5) ---------------------------------------------------------------------------------------------
class SVGGElement final : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };
class SVGDefsElement final : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };

// <switch> (SVG 2 §5.8): renders the first direct child that passes conditional processing; the layout asks
// selectedChild().
class SVGSwitchElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  SVGElement* selectedChild() const;
};

class SVGSymbolElement final : public SVGGraphicsElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGGraphicsElement::SVGGraphicsElement; };

// <a> (SVG 2 §5.7 + HTML hyperlinks): `href` is the SVGURIReference property; clicking follows it.
class SVGAElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  SVG_HREF()
  SVG_STRING(target, "target")
  dom::DOMTokenList* relList();
  String referrerPolicy() const;
  void setReferrerPolicy(const String& v) { setAttribute(dom::QualifiedName::attribute(AtomicString("referrerpolicy")), AtomicString(v)); }
  url::URL parsedHref() const;
  bool isLink() const override { return hasHref(); }
  bool supportsFocus() const override { return hasHref() || SVGGraphicsElement::supportsFocus(); }
  bool hasActivationBehavior() const override { return hasHref(); }
  void activationBehavior(dom::Event&) override;
  void svgAttributeChanged(const dom::QualifiedName&) override;

 private:
  bool hasHref() const;
  RefPtr<dom::DOMTokenList> relList_;
};

// <use> (SVG 2 §5.6): the shadow instance tree is a clone of the referenced element, rebuilt when the reference or the
// referenced subtree changes, with cycle and size limits. Defined in svg_use_element.cpp.
class SVGUseElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  SVGUseElement(dom::Document&, const dom::QualifiedName&);
  ~SVGUseElement() override;
  SVG_LENGTH(x, "x", Width, "0")
  SVG_LENGTH(y, "y", Height, "0")
  SVG_LENGTH(width, "width", Width, "0")
  SVG_LENGTH(height, "height", Height, "0")
  SVG_HREF()
  // The element `href` references in this element's tree scope (same-document references only), or null.
  SVGElement* targetElement() const;
  // Rebuilds the instance tree now; a use element whose reference is invalid, cyclic or missing has no instance.
  void updateInstanceTree();
  // Marks the instance stale and queues updateInstanceTree() (coalesced).
  void invalidateInstanceTree();
  bool hasInstanceTree() const;
  void insertedInto(dom::ContainerNode&) override;
  void removedFrom(dom::ContainerNode&) override;
  void svgAttributeChanged(const dom::QualifiedName&) override;
  // transform * translate(x y): the use's x and y offset its instance (SVG 2 §5.6), like Blink's use transform.
  gfx::AffineTransform localTransform() const override;
  std::optional<gfx::DoubleRect> objectBoundingBox() const override;
  // Every use element of `document` whose target may have been affected by `changed` (insertion, id or attribute
  // change, child list change) is invalidated. Cheap when the document has no use element.
  static void targetChanged(dom::Document& document, const dom::Element& changed);

 protected:
  unsigned geometryAttributeMask() const override { return kGeomBox; }

 private:
  struct State;
  void clearRegistrations();
  void addRegistration(const AtomicString& fragment, const dom::Element* target);
  SVGUseElement* outermostUse();
  std::unique_ptr<State> state_;
};

class SVGImageElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  SVG_LENGTH(x, "x", Width, "0")
  SVG_LENGTH(y, "y", Height, "0")
  SVG_LENGTH(width, "width", Width, "0")
  SVG_LENGTH(height, "height", Height, "0")
  SVG_HREF()
  // preserveAspectRatio: SVGElement::preserveAspectRatio().
  String crossOrigin() const;  // null when absent (CORS settings attribute)
  void setCrossOrigin(const String& v);

 protected:
  unsigned geometryAttributeMask() const override { return kGeomBox; }
};

class SVGForeignObjectElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  SVG_LENGTH(x, "x", Width, "0")
  SVG_LENGTH(y, "y", Height, "0")
  SVG_LENGTH(width, "width", Width, "0")
  SVG_LENGTH(height, "height", Height, "0")

 protected:
  unsigned geometryAttributeMask() const override { return kGeomBox; }
};

// --- shapes (§9): toPath() builds the outline from the geometry attributes in user units ---------------------------
class SVGRectElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  SVG_LENGTH(x, "x", Width, "0")
  SVG_LENGTH(y, "y", Height, "0")
  SVG_LENGTH(width, "width", Width, "0")
  SVG_LENGTH(height, "height", Height, "0")
  SVG_LENGTH(rx, "rx", Width, "0")
  SVG_LENGTH(ry, "ry", Height, "0")
  gfx::Path toPath() const override;  // §9.2 with the rx/ry auto and clamping rules

 protected:
  unsigned geometryAttributeMask() const override { return kGeomBox | kGeomRX | kGeomRY; }
};
class SVGCircleElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  SVG_LENGTH(cx, "cx", Width, "0")
  SVG_LENGTH(cy, "cy", Height, "0")
  SVG_LENGTH(r, "r", Other, "0")
  gfx::Path toPath() const override;

 protected:
  unsigned geometryAttributeMask() const override { return kGeomCX | kGeomCY | kGeomR; }
};
class SVGEllipseElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  SVG_LENGTH(cx, "cx", Width, "0")
  SVG_LENGTH(cy, "cy", Height, "0")
  SVG_LENGTH(rx, "rx", Width, "0")
  SVG_LENGTH(ry, "ry", Height, "0")
  gfx::Path toPath() const override;

 protected:
  unsigned geometryAttributeMask() const override { return kGeomCX | kGeomCY | kGeomRX | kGeomRY; }
};
class SVGLineElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  SVG_LENGTH(x1, "x1", Width, "0")
  SVG_LENGTH(y1, "y1", Height, "0")
  SVG_LENGTH(x2, "x2", Width, "0")
  SVG_LENGTH(y2, "y2", Height, "0")
  gfx::Path toPath() const override;
};
class SVGPolylineElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  RefPtr<SVGPointList> points() const { return pointListProperty("points"); }
  RefPtr<SVGPointList> animatedPoints() const { return pointListProperty("points", true); }
  gfx::Path toPath() const override;  // `points`
};
class SVGPolygonElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  RefPtr<SVGPointList> points() const { return pointListProperty("points"); }
  RefPtr<SVGPointList> animatedPoints() const { return pointListProperty("points", true); }
  gfx::Path toPath() const override;  // `points`, closed
};
class SVGPathElement final : public SVGGeometryElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGeometryElement::SVGGeometryElement;
  gfx::Path toPath() const override;  // `d` (CSS property in SVG 2), rendered up to the first error

 protected:
  unsigned geometryAttributeMask() const override { return kGeomD; }
};

// --- text (§11): layout and the text methods belong to svg-text, reached through SVGTextBridge ---------------------
class SVGTextContentElement : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  SVG_LENGTH(textLength, "textLength", Width, "0")
  SVG_ENUM(lengthAdjust, "lengthAdjust", kLengthAdjust)
  // SVG 2 §11.5: the DOM methods. Without a text layout the answers follow the DOM text (characters counted in
  // UTF-16 code units, lengths and positions 0) and invalid indices throw IndexSizeError as Chrome does.
  int getNumberOfChars();
  double getComputedTextLength();
  double getSubStringLength(unsigned charnum, unsigned nchars, ExceptionState&);
  RefPtr<SVGPoint> getStartPositionOfChar(unsigned charnum, ExceptionState&);
  RefPtr<SVGPoint> getEndPositionOfChar(unsigned charnum, ExceptionState&);
  RefPtr<SVGRect> getExtentOfChar(unsigned charnum, ExceptionState&);
  double getRotationOfChar(unsigned charnum, ExceptionState&);
  int getCharNumAtPosition(const dom::DOMPointInit& point);
  void selectSubString(unsigned charnum, unsigned nchars, ExceptionState&);
};
class SVGTextPositioningElement : public SVGTextContentElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGTextContentElement::SVGTextContentElement;
  SVG_LENGTH_LIST(x, "x", Width)
  SVG_LENGTH_LIST(y, "y", Height)
  SVG_LENGTH_LIST(dx, "dx", Width)
  SVG_LENGTH_LIST(dy, "dy", Height)
  SVG_NUMBER_LIST(rotate, "rotate")
};
class SVGTextElement final : public SVGTextPositioningElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGTextPositioningElement::SVGTextPositioningElement; };
class SVGTSpanElement final : public SVGTextPositioningElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGTextPositioningElement::SVGTextPositioningElement; };
class SVGTextPathElement final : public SVGTextContentElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGTextContentElement::SVGTextContentElement;
  SVG_LENGTH(startOffset, "startOffset", Other, "0")
  SVG_ENUM(method, "method", kTextPathMethod)
  SVG_ENUM(spacing, "spacing", kTextPathSpacing)
  SVG_ENUM(side, "side", kTextPathSide)
  SVG_HREF()
};

// --- paint servers, clipping, masking, markers (§13-§15) --------------------------------------------------------
// clipPath is declared as a graphics element in C++ (it has `transform`); the IDL parent is SVGElement (CSS Masking 1).
class SVGClipPathElement final : public SVGGraphicsElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGraphicsElement::SVGGraphicsElement;
  SVG_ENUM(clipPathUnits, "clipPathUnits", kUnitsUserSpaceOnUse)
};
class SVGMaskElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_ENUM(maskUnits, "maskUnits", kUnitsObjectBoundingBox)
  SVG_ENUM(maskContentUnits, "maskContentUnits", kUnitsUserSpaceOnUse)
  SVG_LENGTH(x, "x", Width, "-10%")
  SVG_LENGTH(y, "y", Height, "-10%")
  SVG_LENGTH(width, "width", Width, "120%")
  SVG_LENGTH(height, "height", Height, "120%")
};
class SVGPatternElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_ENUM(patternUnits, "patternUnits", kUnitsObjectBoundingBox)
  SVG_ENUM(patternContentUnits, "patternContentUnits", kUnitsUserSpaceOnUse)
  SVG_TRANSFORM_LIST(patternTransform, "patternTransform")
  SVG_LENGTH(x, "x", Width, "0")
  SVG_LENGTH(y, "y", Height, "0")
  SVG_LENGTH(width, "width", Width, "0")
  SVG_LENGTH(height, "height", Height, "0")
  SVG_HREF()
};
class SVGMarkerElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_LENGTH(refX, "refX", Width, "0")
  SVG_LENGTH(refY, "refY", Height, "0")
  SVG_ENUM(markerUnits, "markerUnits", kMarkerUnits)
  SVG_LENGTH(markerWidth, "markerWidth", Width, "3")
  SVG_LENGTH(markerHeight, "markerHeight", Height, "3")
  SVG_ENUM(orientType, "orient", kMarkerOrientType)
  RefPtr<SVGAnimatedAngle> orientAngle() const { return angleProperty("orient"); }
  String orient() const;
  void setOrient(const String& v);
  void setOrientToAuto();
  void setOrientToAngle(const SVGAngle& angle);
};
class SVGGradientElement : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_ENUM(gradientUnits, "gradientUnits", kUnitsObjectBoundingBox)
  SVG_TRANSFORM_LIST(gradientTransform, "gradientTransform")
  SVG_ENUM(spreadMethod, "spreadMethod", kSpreadMethod)
  SVG_HREF()
};
class SVGLinearGradientElement final : public SVGGradientElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGradientElement::SVGGradientElement;
  SVG_LENGTH(x1, "x1", Width, "0%")
  SVG_LENGTH(y1, "y1", Height, "0%")
  SVG_LENGTH(x2, "x2", Width, "100%")
  SVG_LENGTH(y2, "y2", Height, "0%")
};
class SVGRadialGradientElement final : public SVGGradientElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGGradientElement::SVGGradientElement;
  SVG_LENGTH(cx, "cx", Width, "50%")
  SVG_LENGTH(cy, "cy", Height, "50%")
  SVG_LENGTH(r, "r", Other, "50%")
  SVG_LENGTH(fx, "fx", Width, "50%")
  SVG_LENGTH(fy, "fy", Height, "50%")
  SVG_LENGTH(fr, "fr", Other, "0%")
};
class SVGStopElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  RefPtr<SVGAnimatedNumber> offset() const { return numberProperty("offset", 0, -1, true); }
};
class SVGViewElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };

// --- filters (Filter Effects 1): the primitive base carries x/y/width/height/result (SVGFilterPrimitiveStandardAttributes) ---
class SVGFilterElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_ENUM(filterUnits, "filterUnits", kUnitsObjectBoundingBox)
  SVG_ENUM(primitiveUnits, "primitiveUnits", kUnitsUserSpaceOnUse)
  SVG_LENGTH(x, "x", Width, "-10%")
  SVG_LENGTH(y, "y", Height, "-10%")
  SVG_LENGTH(width, "width", Width, "120%")
  SVG_LENGTH(height, "height", Height, "120%")
};
class SVGFilterPrimitiveElement : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_LENGTH(x, "x", Width, "0%")
  SVG_LENGTH(y, "y", Height, "0%")
  SVG_LENGTH(width, "width", Width, "100%")
  SVG_LENGTH(height, "height", Height, "100%")
  SVG_STRING(result, "result")
};
#define SVG_FE_CLASS(Name, ...)                                                                                \
  class Name final : public SVGFilterPrimitiveElement {                                                        \
    DEFINE_WRAPPERTYPEINFO();                                                                                  \
                                                                                                               \
   public:                                                                                                     \
    using SVGFilterPrimitiveElement::SVGFilterPrimitiveElement;                                                \
    __VA_ARGS__                                                                                                \
  }
#define SVG_IN1() SVG_STRING(in1, "in")
#define SVG_IN2() SVG_STRING(in2, "in2")
SVG_FE_CLASS(SVGFEBlendElement, SVG_IN1() SVG_IN2() SVG_ENUM(mode, "mode", kBlendMode));
SVG_FE_CLASS(SVGFEColorMatrixElement, SVG_IN1() SVG_ENUM(type, "type", kColorMatrixType) SVG_NUMBER_LIST(values, "values"));
SVG_FE_CLASS(SVGFEComponentTransferElement, SVG_IN1());
SVG_FE_CLASS(SVGFECompositeElement, SVG_IN1() SVG_IN2() SVG_ENUM(operator_, "operator", kCompositeOperator) SVG_NUMBER(k1, "k1", 0)
             SVG_NUMBER(k2, "k2", 0) SVG_NUMBER(k3, "k3", 0) SVG_NUMBER(k4, "k4", 0));
SVG_FE_CLASS(SVGFEConvolveMatrixElement, SVG_IN1() SVG_INTEGER_PAIR(orderX, "order", 0, 3) SVG_INTEGER_PAIR(orderY, "order", 1, 3)
             SVG_NUMBER_LIST(kernelMatrix, "kernelMatrix") SVG_NUMBER(divisor, "divisor", 0) SVG_NUMBER(bias, "bias", 0)
             SVG_INTEGER(targetX, "targetX", 0) SVG_INTEGER(targetY, "targetY", 0) SVG_ENUM(edgeMode, "edgeMode", kEdgeModeConvolve)
             SVG_NUMBER_PAIR(kernelUnitLengthX, "kernelUnitLength", 0, 0) SVG_NUMBER_PAIR(kernelUnitLengthY, "kernelUnitLength", 1, 0)
             SVG_BOOLEAN(preserveAlpha, "preserveAlpha", false));
SVG_FE_CLASS(SVGFEDiffuseLightingElement, SVG_IN1() SVG_NUMBER(surfaceScale, "surfaceScale", 1) SVG_NUMBER(diffuseConstant, "diffuseConstant", 1)
             SVG_NUMBER_PAIR(kernelUnitLengthX, "kernelUnitLength", 0, 0) SVG_NUMBER_PAIR(kernelUnitLengthY, "kernelUnitLength", 1, 0));
SVG_FE_CLASS(SVGFEDisplacementMapElement, SVG_IN1() SVG_IN2() SVG_NUMBER(scale, "scale", 0)
             SVG_ENUM(xChannelSelector, "xChannelSelector", kChannelSelector) SVG_ENUM(yChannelSelector, "yChannelSelector", kChannelSelector));
SVG_FE_CLASS(SVGFEDropShadowElement, SVG_IN1() SVG_NUMBER(dx, "dx", 2) SVG_NUMBER(dy, "dy", 2)
             SVG_NUMBER_PAIR(stdDeviationX, "stdDeviation", 0, 2) SVG_NUMBER_PAIR(stdDeviationY, "stdDeviation", 1, 2)
             void setStdDeviation(double x, double y) { setAttribute(dom::QualifiedName::attribute(AtomicString("stdDeviation")), AtomicString(serializeNumberList({x, y}))); });
SVG_FE_CLASS(SVGFEFloodElement, );
SVG_FE_CLASS(SVGFEGaussianBlurElement, SVG_IN1() SVG_NUMBER_PAIR(stdDeviationX, "stdDeviation", 0, 0) SVG_NUMBER_PAIR(stdDeviationY, "stdDeviation", 1, 0)
             SVG_ENUM(edgeMode, "edgeMode", kEdgeModeBlur)
             void setStdDeviation(double x, double y) { setAttribute(dom::QualifiedName::attribute(AtomicString("stdDeviation")), AtomicString(serializeNumberList({x, y}))); });
SVG_FE_CLASS(SVGFEImageElement, SVG_HREF() SVG_STRING(crossOrigin, "crossorigin"));
SVG_FE_CLASS(SVGFEMergeElement, );
SVG_FE_CLASS(SVGFEMorphologyElement, SVG_IN1() SVG_ENUM(operator_, "operator", kMorphologyOperator)
             SVG_NUMBER_PAIR(radiusX, "radius", 0, 0) SVG_NUMBER_PAIR(radiusY, "radius", 1, 0));
SVG_FE_CLASS(SVGFEOffsetElement, SVG_IN1() SVG_NUMBER(dx, "dx", 0) SVG_NUMBER(dy, "dy", 0));
SVG_FE_CLASS(SVGFESpecularLightingElement, SVG_IN1() SVG_NUMBER(surfaceScale, "surfaceScale", 1) SVG_NUMBER(specularConstant, "specularConstant", 1)
             SVG_NUMBER(specularExponent, "specularExponent", 1) SVG_NUMBER_PAIR(kernelUnitLengthX, "kernelUnitLength", 0, 0)
             SVG_NUMBER_PAIR(kernelUnitLengthY, "kernelUnitLength", 1, 0));
SVG_FE_CLASS(SVGFETileElement, SVG_IN1());
SVG_FE_CLASS(SVGFETurbulenceElement, SVG_NUMBER_PAIR(baseFrequencyX, "baseFrequency", 0, 0) SVG_NUMBER_PAIR(baseFrequencyY, "baseFrequency", 1, 0)
             SVG_INTEGER(numOctaves, "numOctaves", 1) SVG_NUMBER(seed, "seed", 0) SVG_ENUM(stitchTiles, "stitchTiles", kStitchType)
             SVG_ENUM(type, "type", kTurbulenceType));
#undef SVG_FE_CLASS
// Children of filter primitives (no primitive attributes of their own).
class SVGFEMergeNodeElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; SVG_IN1() };
class SVGFEDistantLightElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_NUMBER(azimuth, "azimuth", 0)
  SVG_NUMBER(elevation, "elevation", 0)
};
class SVGFEPointLightElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_NUMBER(x, "x", 0)
  SVG_NUMBER(y, "y", 0)
  SVG_NUMBER(z, "z", 0)
};
class SVGFESpotLightElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_NUMBER(x, "x", 0)
  SVG_NUMBER(y, "y", 0)
  SVG_NUMBER(z, "z", 0)
  SVG_NUMBER(pointsAtX, "pointsAtX", 0)
  SVG_NUMBER(pointsAtY, "pointsAtY", 0)
  SVG_NUMBER(pointsAtZ, "pointsAtZ", 0)
  SVG_NUMBER(specularExponent, "specularExponent", 1)
  SVG_NUMBER(limitingConeAngle, "limitingConeAngle", 0)
};
class SVGComponentTransferFunctionElement : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_ENUM(type, "type", kTransferFunctionType)
  SVG_NUMBER_LIST(tableValues, "tableValues")
  SVG_NUMBER(slope, "slope", 1)
  SVG_NUMBER(intercept, "intercept", 0)
  SVG_NUMBER(amplitude, "amplitude", 1)
  SVG_NUMBER(exponent, "exponent", 1)
  SVG_NUMBER(offset, "offset", 0)
};
class SVGFEFuncRElement final : public SVGComponentTransferFunctionElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGComponentTransferFunctionElement::SVGComponentTransferFunctionElement; };
class SVGFEFuncGElement final : public SVGComponentTransferFunctionElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGComponentTransferFunctionElement::SVGComponentTransferFunctionElement; };
class SVGFEFuncBElement final : public SVGComponentTransferFunctionElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGComponentTransferFunctionElement::SVGComponentTransferFunctionElement; };
class SVGFEFuncAElement final : public SVGComponentTransferFunctionElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGComponentTransferFunctionElement::SVGComponentTransferFunctionElement; };

// --- document and metadata elements -------------------------------------------------------------------------------
// <style> (SVG 2 §6.2): the document's style sheet collection builds and owns the sheet of every connected SVG style
// element, so `sheet` is null here and `disabled` is recorded only.
class SVGStyleElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  bool disabled() const { return disabled_; }
  void setDisabled(bool v) { disabled_ = v; }
  css::CSSStyleSheet* sheet() const { return nullptr; }

 private:
  bool disabled_ = false;
};
class SVGScriptElement final : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  SVG_HREF()
  String crossOrigin() const;
  void setCrossOrigin(const String& v);
};
class SVGTitleElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGDescElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };
class SVGMetadataElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; };

// --- SMIL animation elements (svg.md §6; the timing behaviour is svg-smil's) ---------------------------------------
class SVGAnimationElement : public SVGElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using SVGElement::SVGElement;
  // SVG Animations §"targetElement": the `href` target, else the parent element.
  SVGElement* targetElement() const;
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(begin)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(end)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(repeat)
  // Timing queries (SMIL Animation §4): this DOM layer has no timing model of its own, so an element that was never
  // begun answers as Chrome does for one with no begin time; svg-smil replaces the bodies.
  double getStartTime(ExceptionState&);
  double getCurrentTime();
  double getSimpleDuration(ExceptionState&);
  void beginElement() {}
  void beginElementAt(double) {}
  void endElement() {}
  void endElementAt(double) {}
  // SVGTests of SVGAnimationElement.
};
class SVGAnimateElement final : public SVGAnimationElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGAnimationElement::SVGAnimationElement; };
class SVGSetElement final : public SVGAnimationElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGAnimationElement::SVGAnimationElement; };
class SVGAnimateTransformElement final : public SVGAnimationElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGAnimationElement::SVGAnimationElement; };
class SVGAnimateMotionElement final : public SVGAnimationElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGAnimationElement::SVGAnimationElement; };
class SVGMPathElement final : public SVGElement { DEFINE_WRAPPERTYPEINFO(); public: using SVGElement::SVGElement; SVG_HREF() };

}  // namespace web::svg
