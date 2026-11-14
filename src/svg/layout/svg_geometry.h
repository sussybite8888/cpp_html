// SVG geometry on the computed style (docs/design/svg.md §3): which elements render, the shapes of SVG 2 §9, the
// transforms and viewports of SVG 2 §5.2, §5.6 and §8, bounding boxes (SVG 2 §5.7.2 / §8.10 "bounding boxes") and
// stroke geometry (SVG 2 §13.4). Everything is computed from the DOM and the elements' computed styles on demand: the
// painter, hit testing, the geometry provider and the SVGLayoutBridge share these functions, so what is drawn, hit and
// reported always agrees. Lengths are in user units; a style's zoomed CSS px are divided by its effective zoom.
#pragma once

#include <optional>
#include <vector>

#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "gfx/path.h"
#include "style/computed_style.h"
#include "svg/dom_types/svg_values.h"

namespace web::dom {
class Element;
}

namespace web::svg {

class LayoutSVGRoot;
class SVGElement;

// What an SVG element is to rendering (SVG 2 §5.1 "rendered elements", §5.3 "never-rendered elements").
enum class SVGRenderKind : uint8_t {
  NotRendered,   // resources, defs, symbol, metadata, animation, unknown and non-SVG elements
  OuterSVG,      // the outermost svg (LayoutSVGRoot)
  NestedSVG,     // an inner svg, including a symbol instance in a use tree
  Group,         // g, a
  Switch,        // switch: only selectedChild() renders (SVG 2 §5.8)
  Use,           // use: the instance tree in its user-agent shadow root
  Shape,         // rect circle ellipse line polyline polygon path
  Image,         // image
  Text,          // text (svg-text lays it out)
  TextContent,   // tspan, textPath and a inside text: part of their text element
  ForeignObject  // foreignObject
};
SVGRenderKind renderKindOf(const dom::Element&);
bool isSVGElementNamed(const dom::Element&, const char* localName);
// The element's computed style when it renders at all: a style exists, display is not none and conditional
// processing passes (SVG 2 §5.9). Visibility is not checked (hidden containers still hold visible children).
const style::ComputedStyle* renderedStyle(const dom::Element&);
// Whether markers apply (SVG 2 §11.6: path, line, polyline, polygon).
bool takesMarkers(const dom::Element&);

// The flat-tree parent of an SVG element, stepping out of a use instance's shadow root to the use element.
dom::Element* svgParentElement(const dom::Element&);
// The outermost svg element above (or at) `e`, and its layout object when it has one.
dom::Element* outermostSVGOf(const dom::Element& e);
LayoutSVGRoot* rootLayoutOf(const dom::Element& e);

// --- lengths ------------------------------------------------------------------------------------------------------

// The size percentages of `e`'s geometry refer to: the nearest viewport (SVG 2 §8.1): its viewBox size when it has
// one, else its used width and height. An outermost svg without layout uses its usedSize().
gfx::DoubleSize viewportSizeFor(const dom::Element& e);
// The viewport an svg element establishes for its children (viewBox size or used size).
gfx::DoubleSize viewportEstablishedBy(const dom::Element& svg);
// SVG 2 §8.1 / §4.5: a computed length in user units; percentages of `mode`'s viewport dimension (Other: the
// normalized diagonal sqrt((w^2 + h^2) / 2)).
double resolveLength(const style::Length&, SVGLengthMode mode, const gfx::DoubleSize& viewport, const style::ComputedStyle&);
// An attribute length (x1, refX, markerWidth ...) in user units, `fallback` when absent or invalid.
double attributeLength(const SVGElement&, const char* attribute, SVGLengthMode mode, double fallback,
                       const gfx::DoubleSize* viewport = nullptr);
double attributeNumber(const dom::Element&, const char* attribute, double fallback);
std::optional<gfx::DoubleRect> viewBoxOf(const dom::Element&);
SVGPreserveAspectRatioValue preserveAspectRatioOf(const dom::Element&);

// --- shapes and transforms ------------------------------------------------------------------------------------------

// SVG 2 §9.2-§9.7: the outline of a basic shape or path in its user space; nullopt when the element is not a shape
// or its geometry disables rendering (negative or zero width/height/radius, `d: none`).
std::optional<gfx::Path> shapePath(const SVGElement&, const style::ComputedStyle&);
// The element's own transform (SVG 2 §8.5 / CSS Transforms 1: the CSS transform properties when set, else the
// `transform` attribute; transform-origin and transform-box apply to both), for a use element followed by its
// translate(x y) (SVG 2 §5.6).
gfx::AffineTransform elementTransform(const SVGElement&, const style::ComputedStyle&);
// The transform of a nested svg's viewport: translate(x y) then the viewBox-to-viewport transform (SVG 2 §8.2).
// `viewport` receives the viewport rect in the parent's user space.
gfx::AffineTransform nestedViewportTransform(const SVGElement& svg, const style::ComputedStyle&, gfx::DoubleRect* viewport);
// What maps the element's children's user space into the parent's user space: elementTransform() and, for a nested
// svg, its viewport transform.
gfx::AffineTransform childrenTransform(const SVGElement&, const style::ComputedStyle&);
// The rect a nested svg (or image / foreignObject) clips to in its own user space before its viewport transform
// (overflow other than visible; SVG 2 §8.2, CSS Overflow 3), or nullopt.
std::optional<gfx::Rect> overflowClipOf(const SVGElement&, const style::ComputedStyle&);
// SVG 2 §8.3 "equivalent transform of an image/viewBox": dest rect `d` (in user space) for content of `size`.
gfx::AffineTransform fitTransform(const gfx::DoubleRect& viewBox, const SVGPreserveAspectRatioValue&, const gfx::DoubleRect& viewport);

// <image> (SVG 2 §12.3): the viewport rect from x/y/width/height (auto: the image's natural size).
gfx::DoubleRect imageViewport(const SVGElement& image, const style::ComputedStyle&, const gfx::DoubleSize& natural);
// <foreignObject> (SVG 2 §12.4): its viewport rect.
gfx::DoubleRect foreignObjectViewport(const SVGElement&, const style::ComputedStyle&);

// --- strokes ----------------------------------------------------------------------------------------------------------

// The stroke of SVG 2 §13.4 for `path` (stroke-dasharray scaled by pathLength, miter limit clamped to >= 1 as
// Chrome does); width 0 when the stroke has no width.
gfx::StrokeStyle strokeStyleFor(const SVGElement&, const style::ComputedStyle&, const gfx::Path* path);
// Total length of a path's flattened outline (for pathLength and dash scaling).
double pathTotalLength(const gfx::Path&);

// --- markers (SVG 2 §11.6) --------------------------------------------------------------------------------------------

// One marker instance on a shape: the marker element, its viewport (markerWidth x markerHeight after orient, markerUnits
// and refX/refY) in the shape's user space, the content (viewBox) transform inside that viewport and the viewport clip.
struct SVGMarkerPlacement {
  const SVGElement* marker = nullptr;
  gfx::AffineTransform viewportToUser;
  gfx::AffineTransform contentTransform;
  std::optional<gfx::Rect> clip;   // in viewport space; none when the marker's overflow is visible
};
// marker-start / marker-mid / marker-end at the path's vertices (§11.6.2), at most 100000 of them.
std::vector<SVGMarkerPlacement> markerPlacements(const SVGElement& shape, const style::ComputedStyle&, const gfx::Path& path);

// --- bounding boxes (SVG 2 §8.10) -----------------------------------------------------------------------------------

struct SVGBoxOptions {
  bool fill = true, stroke = false, markers = false, clipped = false;
};
// The bounding box of a rendered element in its own user space (before its own transform), or nullopt when it
// contributes nothing (a container without rendered children, a shape that does not render).
std::optional<gfx::DoubleRect> boundingBoxOf(const SVGElement&, const SVGBoxOptions& = {});
// The object bounding box (fill only): the reference box of objectBoundingBox units.
inline std::optional<gfx::DoubleRect> objectBoundingBoxOf(const SVGElement& e) { return boundingBoxOf(e, {}); }

// The transform from `e`'s user space to the content box space of its outermost svg (the outermost viewBox
// transform included; the CSS position of the svg box excluded). Identity for the outermost svg itself maps its
// children's user space (its viewBox transform).
gfx::AffineTransform userToOutermostContent(const SVGElement& e);
// The outermost svg's children user space to its content box: viewBox transform for the used content size and the
// effective zoom, plus the content box offset inside the border box when `fromBorderBox`.
gfx::AffineTransform outermostViewportTransform(const dom::Element& outerSVG, const style::ComputedStyle&,
                                                 const gfx::DoubleSize& contentSize);

// The content box size of an outermost svg (CSS px, zoomed): its laid-out box, else usedSize().
gfx::DoubleSize outermostContentSize(const dom::Element& outerSVG);

// --- clipping (CSS Masking 1 §5) ---------------------------------------------------------------------------------------

struct SVGClipOutline {
  gfx::Path path;   // in the clipped element's user space; empty clips everything away
  gfx::FillRule rule = gfx::FillRule::NonZero;
};
// The clipping region of a <clipPath> (§5.1: the union of its rendered shape children, visibility visible, with
// clip-rule; clipPathUnits and the clipPath's transform; its own clip-path intersects) for an element whose object
// bounding box is `bbox`. Every returned outline clips (their intersection is the region). nullopt: unusable
// (a reference cycle), which leaves the element unclipped.
std::optional<std::vector<SVGClipOutline>> clipPathOutlines(const SVGElement& clipPath, const gfx::DoubleRect& bbox, int depth = 0);
// The clip-path property of an SVG element (basic shapes with their SVG reference boxes, url(#clipPath)); empty when
// it does not clip (none, or a reference that is not a clipPath).
std::vector<SVGClipOutline> clipOutlinesFor(const SVGElement&, const style::ComputedStyle&, const gfx::DoubleRect& bbox);
std::optional<gfx::DoubleRect> clipPathBounds(const SVGElement&, const style::ComputedStyle&, const gfx::DoubleRect& bbox);

// A reference url(#id) of a style value or attribute, resolved like Blink's SVGURIReference: the fragment of a
// same-document URL, looked up in the referencing element's tree scope and then its document (use instances refer
// to the document's elements).
dom::Element* resolveFragment(const dom::Element& referencing, const String& url);
dom::Element* resolveFragmentId(const dom::Element& referencing, const AtomicString& id);
// Whether a resource element (clipPath, mask, gradient, pattern, marker) can be referenced: Blink requires a layout
// object for it, which a display:none element or a descendant of one lacks (Chrome measured: a display:none g is
// transparent for this, and a marker with display:none of its own stays valid). resolveFragment(Id) return null for
// such a target (an invalid reference: fallback paint, no clip, no marker); hrefTarget does not apply the check
// (a use or a gradient href chain may name an element of a hidden sprite).
bool isRenderedResource(const dom::Element&);
// Computes the missing styles of a resource subtree the style engine skipped (inside a display:none g, or under a marker
// with display:none of its own); resolveFragment(Id) call it for the targets they return.
void ensureResourceStyles(dom::Element&);
dom::Element* hrefTarget(const dom::Element& e);   // href, else xlink:href

// gfx conversions of style values.
gfx::FillRule toFillRule(style::EFillRule);
gfx::Color currentColorOf(const style::ComputedStyle&);

}  // namespace web::svg
