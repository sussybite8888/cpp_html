# svg module design

Namespace `web::svg`, library `web_svg`, depends on base, dom, html, css, style, layout, paint, gfx, fonts. Implements
SVG 2 (as shipped by Chrome) for inline `<svg>` in HTML, standalone SVG documents, SVG as an image (`<img src=x.svg>`,
CSS `url(x.svg)`, `<image href>`), SVG paint servers and resources, SVG text, Filter Effects 1 (`<filter>` and the
`url()` filter references from CSS), SVG Animations (SMIL), and the SVG DOM. cpp_canvas's own SVG renderer is not used
(capabilities §6 and §11.11: it lacks gradients, masks, filters, text, CSS integration). Main thread only.

## 1. Files

```
src/svg/
  registration.cpp            registerSVGElements(): dom::registerElementFactory(svgNS) + per-tag classes;
                              layout factory registration; paint/hit-test delegates; SVG image factory
  elements/*.h/.cpp           SVGElement and every element class
  dom_types/*.h/.cpp          SVG DOM value types and animated wrappers
  parsing/*.h/.cpp            path data, transform lists, points, number/length lists, viewBox, preserveAspectRatio
  layout/*.h/.cpp             LayoutSVGRoot and SVG layout objects, bounding boxes, transforms
  layout/text/*.h/.cpp        SVG text layout (per-character positioning, textPath, textLength)
  paint/*.h/.cpp              SVG painters producing paint::DisplayList items, paint servers, markers, clip/mask
  filters/*.h/.cpp            filter graph and every fe* primitive on gfx::Bitmap
  animation/*.h/.cpp          SMIL timing and animation of attributes/properties
  svg_image.h/.cpp            SVGImage: gfx::Image for SVG documents used as images
  ua/svg.css                  SVG UA stylesheet (embedded by gen_ua_stylesheets)
  manifests/*.json
```

## 2. Elements and DOM

```cpp
class SVGElement : public dom::Element {      // SVGElement IDL: className (SVGAnimatedString), dataset, style,
 public:                                      // ownerSVGElement, viewportElement, tabIndex, focus/blur, onxxx handlers
  SVGElement(dom::Document&, const dom::QualifiedName&);
  bool isSVGElement() const override { return true; }
  virtual bool isPresentationAttribute(const dom::QualifiedName&) const override;   // fill, stroke, x, y, width, d, ...
  void collectPresentationalHints(dom::PresentationalHintCollector&) const override;  // presentation attributes -> CSS
  SVGSVGElement* ownerSVGElement() const; SVGElement* viewportElement() const;
  virtual void svgAttributeChanged(const dom::QualifiedName&);   // invalidate geometry/paint/resources
};
class SVGGraphicsElement : public SVGElement {   // transform (SVGAnimatedTransformList), getBBox, getCTM, getScreenCTM
 public: RefPtr<dom::DOMRect> getBBox(const SVGBoundingBoxOptions&); RefPtr<dom::DOMMatrix> getCTM();
         RefPtr<dom::DOMMatrix> getScreenCTM(); };
class SVGGeometryElement : public SVGGraphicsElement {   // pathLength, isPointInFill/Stroke, getTotalLength, getPointAtLength
 public: virtual gfx::Path toPath() const = 0; };
// Concrete: SVGSVGElement (viewBox, preserveAspectRatio, x/y/width/height, currentScale/currentTranslate,
// createSVGNumber/Length/Angle/Point/Matrix/Rect/Transform, pause/unpauseAnimations, getCurrentTime/setCurrentTime,
// getIntersectionList (empty), forceRedraw, suspendRedraw), SVGGElement, SVGDefsElement, SVGSymbolElement,
// SVGUseElement (shadow tree instance cloned from the referenced element, re-cloned on change, cycle detection),
// SVGRectElement, SVGCircleElement, SVGEllipseElement, SVGLineElement, SVGPolylineElement, SVGPolygonElement,
// SVGPathElement, SVGImageElement, SVGTextElement, SVGTSpanElement, SVGTextPathElement, SVGAElement, SVGSwitchElement,
// SVGForeignObjectElement, SVGClipPathElement, SVGMaskElement, SVGPatternElement, SVGMarkerElement,
// SVGLinearGradientElement, SVGRadialGradientElement, SVGStopElement, SVGFilterElement and all SVGFE*Element,
// SVGStyleElement, SVGScriptElement, SVGTitleElement, SVGDescElement, SVGMetadataElement, SVGViewElement,
// SVGAnimateElement, SVGSetElement, SVGAnimateTransformElement, SVGAnimateMotionElement, SVGMPathElement.
```

DOM types (`dom_types/`): `SVGLength` (unit types, `valueInSpecifiedUnits`, `convertToSpecifiedUnits`, resolution
against the viewport and font), `SVGLengthList`, `SVGNumber`, `SVGNumberList`, `SVGAngle`, `SVGPointList`,
`SVGStringList`, `SVGTransform` and `SVGTransformList` (consolidate), `SVGPreserveAspectRatio`, `SVGAnimatedX` for
every type (baseVal reflects the attribute, animVal reflects SMIL), `SVGRect`/`SVGPoint`/`SVGMatrix` as aliases of
the dom geometry types. Geometry properties (`x`, `y`, `width`, `height`, `cx`, `cy`, `r`, `rx`, `ry`, `d`) are CSS
properties in SVG 2; presentation attributes map to them with `css::ParserMode::SVGAttribute`.

## 3. Layout

`LayoutSVGRoot` (a `layout::LayoutReplaced` subclass with `ReplacedKind::Other` and `FormattingContextKind::Foreign`)
participates in CSS layout: intrinsic size from `width`/`height`/`viewBox` (default 300x150 when unspecified,
aspect ratio from the viewBox), then lays out its SVG subtree in user space: `LayoutSVGContainer` (g, a, switch with
`systemLanguage`/`requiredExtensions` evaluation, use instances, nested svg viewports), `LayoutSVGShape` (geometry
from computed geometry properties, object/stroke/decorated bounding boxes, non-scaling stroke), `LayoutSVGImage`,
`LayoutSVGText` (`layout/text/`: SVG 2 text layout algorithm on top of fonts shaping: per-character `x`/`y`/`dx`/`dy`/
`rotate`, `text-anchor`, `dominant-baseline`, `alignment-baseline`, `baseline-shift`, `textLength`/`lengthAdjust`,
`textPath` with `startOffset`/`side`/`method`, bidi, `white-space` handling, vertical text), `LayoutSVGForeignObject`
(a CSS block formatting context root sized by its geometry), and resource containers (`LayoutSVGResourceClipper`,
`Masker`, `Pattern`, `LinearGradient`, `RadialGradient`, `Marker`, `Filter`) with resource invalidation when
referencing elements change. SVG internals produce no CSS fragments except the root and foreignObject boxes; their
geometry is exposed through `getBBox`/`getCTM`, to paint/hit testing (`paint::ForeignPainter`), and to CSSOM View and
the layout JSON through `layout::ForeignGeometryProvider` (layout.md §13), registered by `registerSVGModule()`:
`absoluteQuads(object)` returns the **stroke-free object bounding box mapped through the CTM** (Chrome's
`getBoundingClientRect` for SVG elements; svg-layout-paint), and `textQuads(object, textNode, start, end)` returns the
per-character-run rects of SVG `<text>` content (svg-text), so every `svg:*` node has a real `box` and every SVG text
node real `text` fragments in the layout JSON.

## 4. Paint

SVG painters emit `paint::DisplayList` items through the delegate registered in `paint/foreign_paint.h`: shapes as
`FillPath`/`StrokePath` with `gfx::Paint` from paint servers (`fill`/`stroke` colors, `url(#gradient)` with
`gradientUnits`/`gradientTransform`/`spreadMethod`/`href` inheritance, `url(#pattern)` rendered to a tile bitmap,
`context-fill`/`context-stroke` for markers), `paint-order`, `fill-rule`, stroke properties (dash arrays, line caps,
joins, miter limit, `vector-effect: non-scaling-stroke`), markers (`marker-start/mid/end`, orient auto/auto-start-
reverse, markerUnits), `clip-path` (`<clipPath>` geometry as a path clip; with `clipPathUnits`), `mask` (`<mask>`
rendered to a luminance or alpha bitmap -> `LayerOptions::mask`), `opacity`/`fill-opacity`/`stroke-opacity` (group
opacity through layers, per-shape alpha for single shapes), `mix-blend-mode`, `isolation`, `filter`, `visibility`,
`display`, `overflow` viewport clipping of `svg`/`symbol`/`marker`/`pattern`, `shape-rendering` (crispEdges snaps
geometry), `image-rendering`, and text via glyph runs. The SVG root implements `paint::ForeignPainter`
(`paint/foreign_paint.h`: `paint`, `hitTest`, `inkOverflow`); hit testing honours `pointer-events` (visiblePainted,
painted, fill, stroke, all, bounding-box, none) and exact fill/stroke geometry.

## 5. Filters

`filters/` builds a primitive graph from `<filter>` (filterUnits, primitiveUnits, x/y/width/height region, `result`/
`in`/`in2` references, `color-interpolation-filters` linearRGB default) and runs it on `gfx::Bitmap`s:
feBlend, feColorMatrix, feComponentTransfer (+feFuncR/G/B/A), feComposite (incl. arithmetic), feConvolveMatrix,
feDiffuseLighting, feSpecularLighting (+feDistantLight/fePointLight/feSpotLight), feDisplacementMap, feDropShadow,
feFlood, feGaussianBlur (separable, edgeMode), feImage, feMerge (+feMergeNode), feMorphology, feOffset, feTile,
feTurbulence (the reference algorithm, bit-exact noise). CSS `filter: url(#id)` resolves through the same engine:
svg implements `gfx::BitmapFilter` (`apply(source, referenceBoxDevice, dsf)`) for a `<filter>` element and paint
places it in the chain as `gfx::FilterOp::Kind::Reference`, so mixed chains such as `blur(2px) url(#f) sepia(1)` run
in order; CSS shorthand filter functions remain in `gfx/ext/effects.cpp`.

## 6. SMIL animation

`animation/` implements the SMIL timing model used by SVG 2: `begin`/`end` lists (offsets, syncbase `id.begin/end`,
events `id.click`, `accessKey` ignored, `indefinite`), `dur`, `repeatCount`, `repeatDur`, `min`/`max`, `restart`,
`fill`; `calcMode` discrete/linear/paced/spline with `keyTimes`/`keySplines`/`keyPoints`; `from`/`to`/`by`/`values`;
`additive`/`accumulate`; `animate` of attributes and CSS properties (animated values override presentation
attributes), `set`, `animateTransform`, `animateMotion` with `path`/`mpath`/`rotate`; document timeline per SVG root
(`SVGSVGElement.getCurrentTime`), ticked from the update-the-rendering animation step; `beginEvent`/`endEvent`/
`repeatEvent`. `--freeze-animations` calls `pauseAnimations()` and `setCurrentTime(0)` on every SVG root, exactly as
the Chrome reference tool does before its dump (ARCHITECTURE.md §8.5).

## 7. SVG as an image

`SVGImage : gfx::Image` (installed as the SVG factory of `loader::ImageResource`) parses the SVG bytes into an isolated
Document (no scripts, no external resources except data: URLs, animations running on its own timeline), with its own
StyleEngine and LayoutView; `intrinsicSize()` from the root's width/height/viewBox; `draw(canvas, dest, src, ...)`
lays out at the concrete object size and rasterizes into a cached bitmap per size; used by `<img>`, CSS images,
`<image>`, canvas `drawImage`.

## As built (w3-followups)

`svg::registerSVGModule()` (`svg/registration.h`) is the entry point, called by `browser::initializeEngine`. `LayoutSVGRoot`
stays `FormattingContextKind::Replaced`. The SVG layout factory returns null for every SVG element except an outermost
`<svg>`.
