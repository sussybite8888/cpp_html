// SVG geometry on the computed style (svg_geometry.h). Spec references are to SVG 2 (W3C CR 2018) unless noted;
// where Chrome differs, Chrome wins and the comment says so.
#include "svg/layout/svg_geometry.h"

#include <algorithm>
#include <cmath>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "generated/dom/element_names.h"
#include "style/style_engine.h"
#include "style/types/shapes.h"
#include "style/types/svg.h"
#include "style/types/transforms.h"
#include "svg/dom_types/svg_length_context.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/layout/layout_svg_root.h"
#include "svg/layout/svg_image_loader.h"
#include "svg/layout/svg_text_hooks.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

constexpr int kMaxDepth = 512;   // flat-tree depth the recursive walks follow (deeper content is not rendered)

const AtomicString& svgNS() {
  initWellKnownNames();
  return ns_names::kSVG;
}

bool named(const dom::Element& e, const char* name) { return e.localName() == AtomicString(name); }

double zoomOf(const style::ComputedStyle& s) {
  const double z = s.effectiveZoom();
  return z > 0 && std::isfinite(z) ? z : 1;
}

double dimensionFor(SVGLengthMode mode, const gfx::DoubleSize& v) {
  switch (mode) {
    case SVGLengthMode::Width: return v.width;
    case SVGLengthMode::Height: return v.height;
    case SVGLengthMode::Other: return std::sqrt((v.width * v.width + v.height * v.height) / 2);
  }
  return 0;
}

gfx::DoubleRect unite(const std::optional<gfx::DoubleRect>& a, const gfx::DoubleRect& b) {
  if (!a) return b;
  return a->uniteEvenIfEmpty(b);
}

gfx::DoubleRect mapRect(const gfx::AffineTransform& m, const gfx::DoubleRect& r) {
  const gfx::DoublePoint p[4] = {m.map(gfx::DoublePoint{r.x, r.y}), m.map(gfx::DoublePoint{r.right(), r.y}),
                                 m.map(gfx::DoublePoint{r.x, r.bottom()}), m.map(gfx::DoublePoint{r.right(), r.bottom()})};
  double l = p[0].x, t = p[0].y, rr = p[0].x, b = p[0].y;
  for (const auto& q : p) {
    l = std::min(l, q.x);
    t = std::min(t, q.y);
    rr = std::max(rr, q.x);
    b = std::max(b, q.y);
  }
  return gfx::DoubleRect::fromEdges(l, t, rr, b);
}

gfx::DoubleRect toDouble(const gfx::Rect& r) { return {r.x, r.y, r.width, r.height}; }

bool finite(const gfx::AffineTransform& m) {
  return std::isfinite(m.a) && std::isfinite(m.b) && std::isfinite(m.c) && std::isfinite(m.d) && std::isfinite(m.e) &&
         std::isfinite(m.f);
}

}  // namespace

// --- classification ----------------------------------------------------------------------------------------------

bool isSVGElementNamed(const dom::Element& e, const char* localName) {
  return e.isSVGElement() && e.namespaceURI() == svgNS() && named(e, localName);
}

dom::Element* svgParentElement(const dom::Element& e) { return dom::FlatTreeTraversal::parentElement(e); }

namespace {
bool isOutermostSVG(const dom::Element& e) {
  if (!isSVGElementNamed(e, "svg")) return false;
  const dom::Element* parent = svgParentElement(e);
  return !parent || !parent->isSVGElement() || named(*parent, "foreignObject");
}
}  // namespace

SVGRenderKind renderKindOf(const dom::Element& e) {
  if (!e.isSVGElement() || e.namespaceURI() != svgNS()) return SVGRenderKind::NotRendered;
  const AtomicString& n = e.localName();
  if (n == "svg") return isOutermostSVG(e) ? SVGRenderKind::OuterSVG : SVGRenderKind::NestedSVG;
  if (n == "tspan" || n == "textPath") return SVGRenderKind::TextContent;
  if (n == "a") {
    // An <a> inside text is part of the text (SVG 2 §11.1.1 "text content child elements").
    const dom::Element* p = svgParentElement(e);
    if (p) {
      SVGRenderKind pk = renderKindOf(*p);
      if (pk == SVGRenderKind::Text || pk == SVGRenderKind::TextContent) return SVGRenderKind::TextContent;
    }
    return SVGRenderKind::Group;
  }
  if (n == "g") return SVGRenderKind::Group;
  if (n == "switch") return SVGRenderKind::Switch;
  if (n == "use") return SVGRenderKind::Use;
  if (n == "rect" || n == "circle" || n == "ellipse" || n == "line" || n == "polyline" || n == "polygon" || n == "path")
    return SVGRenderKind::Shape;
  if (n == "image") return SVGRenderKind::Image;
  if (n == "text") return SVGRenderKind::Text;
  if (n == "foreignObject") return SVGRenderKind::ForeignObject;
  return SVGRenderKind::NotRendered;
}

bool takesMarkers(const dom::Element& e) {
  return isSVGElementNamed(e, "path") || isSVGElementNamed(e, "line") || isSVGElementNamed(e, "polyline") ||
         isSVGElementNamed(e, "polygon");
}

const style::ComputedStyle* renderedStyle(const dom::Element& e) {
  const style::ComputedStyle* s = e.computedStyle().get();
  if (!s || s->isDisplayNone()) return nullptr;
  if (e.isSVGElement() && !static_cast<const SVGElement&>(e).passesConditionalProcessing()) return nullptr;
  return s;
}

dom::Element* outermostSVGOf(const dom::Element& e) {
  int guard = 0;
  for (const dom::Element* cur = &e; cur && guard < 4 * kMaxDepth; cur = svgParentElement(*cur), ++guard) {
    if (!cur->isSVGElement()) return nullptr;
    if (isOutermostSVG(*cur)) return const_cast<dom::Element*>(cur);
  }
  return nullptr;
}

LayoutSVGRoot* rootLayoutOf(const dom::Element& e) {
  dom::Element* outer = outermostSVGOf(e);
  return outer ? dynamic_cast<LayoutSVGRoot*>(outer->layoutObject()) : nullptr;
}

// --- lengths -------------------------------------------------------------------------------------------------------

std::optional<gfx::DoubleRect> viewBoxOf(const dom::Element& e) {
  const AtomicString& v = e.getAttribute(AtomicString("viewBox"));
  if (v.isNull()) return std::nullopt;
  gfx::DoubleRect box;
  if (!parseViewBox(v.view(), box)) return std::nullopt;
  if (!std::isfinite(box.x) || !std::isfinite(box.y) || !std::isfinite(box.width) || !std::isfinite(box.height)) return std::nullopt;
  return box;
}

SVGPreserveAspectRatioValue preserveAspectRatioOf(const dom::Element& e) {
  SVGPreserveAspectRatioValue v;
  const AtomicString& a = e.getAttribute(AtomicString("preserveAspectRatio"));
  if (!a.isNull() && !parsePreserveAspectRatio(a.view(), v)) v = {};
  return v;
}

double resolveLength(const style::Length& l, SVGLengthMode mode, const gfx::DoubleSize& viewport, const style::ComputedStyle& s) {
  if (!l.isSpecified()) return 0;
  const double zoom = zoomOf(s);
  const double base = dimensionFor(mode, viewport);
  // Computed lengths are zoomed CSS px; percentages resolve against the (unzoomed) viewport (SVG 2 §8.1).
  const double v = l.resolveFloat(static_cast<float>(base * zoom)) / zoom;
  return std::isfinite(v) ? v : 0;
}

gfx::DoubleSize viewportEstablishedBy(const dom::Element& svg) {
  if (std::optional<gfx::DoubleRect> box = viewBoxOf(svg); box && box->width > 0 && box->height > 0) return {box->width, box->height};
  if (isOutermostSVG(svg)) {
    const gfx::DoubleSize content = outermostContentSize(svg);
    const double zoom = svg.computedStyle() ? zoomOf(*svg.computedStyle()) : 1;
    return {content.width / zoom, content.height / zoom};
  }
  const style::ComputedStyle* style = svg.computedStyle().get();
  const gfx::DoubleSize parent = viewportSizeFor(svg);
  if (!style) return parent;
  // SVG 2 §5.1.2: width and height `auto` are 100%.
  const style::Length w = style->width().isAuto() ? style::Length::percent(100) : style->width();
  const style::Length h = style->height().isAuto() ? style::Length::percent(100) : style->height();
  return {std::max(0.0, resolveLength(w, SVGLengthMode::Width, parent, *style)),
          std::max(0.0, resolveLength(h, SVGLengthMode::Height, parent, *style))};
}

gfx::DoubleSize viewportSizeFor(const dom::Element& e) {
  int guard = 0;
  for (const dom::Element* p = svgParentElement(e); p && guard < 4 * kMaxDepth; p = svgParentElement(*p), ++guard) {
    if (!p->isSVGElement()) break;
    if (named(*p, "svg")) return viewportEstablishedBy(*p);
    if (named(*p, "foreignObject")) break;
  }
  // An outermost svg's own percentages: its CSS box sizes it; report the established viewport.
  if (isOutermostSVG(e)) return viewportEstablishedBy(e);
  return {0, 0};
}

double attributeLength(const SVGElement& e, const char* attribute, SVGLengthMode mode, double fallback, const gfx::DoubleSize* viewport) {
  const AtomicString& a = e.getAttribute(AtomicString(attribute));
  if (a.isNull()) return fallback;
  SVGLengthValue v;
  if (!parseLength(a.view(), v)) return fallback;
  double out = fallback;
  if (v.unit == SVGLengthType::Percentage) {
    const gfx::DoubleSize vp = viewport ? *viewport : viewportSizeFor(e);
    out = v.number / 100 * dimensionFor(mode, vp);
  } else if (!SVGLengthContext(&e).resolve(v, mode, out)) {
    return fallback;
  }
  return std::isfinite(out) ? out : fallback;
}

double attributeNumber(const dom::Element& e, const char* attribute, double fallback) {
  const AtomicString& a = e.getAttribute(AtomicString(attribute));
  double v = 0;
  if (a.isNull() || !parseNumber(a.view(), v) || !std::isfinite(v)) return fallback;
  return v;
}

// --- shapes -------------------------------------------------------------------------------------------------------

std::optional<gfx::Path> shapePath(const SVGElement& e, const style::ComputedStyle& s) {
  if (renderKindOf(e) != SVGRenderKind::Shape) return std::nullopt;
  const AtomicString& n = e.localName();
  gfx::Path path;
  if (n == "path") {
    // §9.3: `d` is a property; `none` (or no geometry) renders nothing. A d attribute with an error does not map to the
    // property, yet §9.5.4 renders its path up to the error (as Chrome does, getBBox included).
    if (s.d().isNone()) {
      const AtomicString& d = e.getAttribute(AtomicString("d"));
      if (d.isNull() || parsePathData(d.view(), path) || path.isEmpty()) return std::nullopt;
    } else {
      path = s.d().toPath();
    }
  } else if (n == "rect") {
    // §9.2: width/height auto compute to 0; zero or negative disables rendering. rx/ry auto take the other value,
    // then clamp to half the width/height.
    const gfx::DoubleSize vp = viewportSizeFor(e);
    const double x = resolveLength(s.x(), SVGLengthMode::Width, vp, s), y = resolveLength(s.y(), SVGLengthMode::Height, vp, s);
    const double w = resolveLength(s.width(), SVGLengthMode::Width, vp, s), h = resolveLength(s.height(), SVGLengthMode::Height, vp, s);
    if (!(w > 0) || !(h > 0)) return std::nullopt;
    const bool rxAuto = s.rx().isAuto(), ryAuto = s.ry().isAuto();
    double rx = rxAuto ? 0 : resolveLength(s.rx(), SVGLengthMode::Width, vp, s);
    double ry = ryAuto ? 0 : resolveLength(s.ry(), SVGLengthMode::Height, vp, s);
    if (rxAuto && !ryAuto) rx = ry;
    if (ryAuto && !rxAuto) ry = rx;
    rx = std::clamp(rx, 0.0, w / 2);
    ry = std::clamp(ry, 0.0, h / 2);
    const gfx::Rect r(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h));
    if (rx > 0 && ry > 0) {
      gfx::RoundedRect rr;
      rr.rect = r;
      const gfx::Size radius(static_cast<float>(rx), static_cast<float>(ry));
      rr.topLeft = rr.topRight = rr.bottomRight = rr.bottomLeft = radius;
      path.addRoundedRect(rr);
    } else {
      path.addRect(r);
    }
  } else if (n == "circle" || n == "ellipse") {
    // §9.3 / §9.4: r (or rx/ry, auto taking the other) must be positive.
    const gfx::DoubleSize vp = viewportSizeFor(e);
    const double cx = resolveLength(s.cx(), SVGLengthMode::Width, vp, s), cy = resolveLength(s.cy(), SVGLengthMode::Height, vp, s);
    double rx = 0, ry = 0;
    if (n == "circle") {
      rx = ry = resolveLength(s.r(), SVGLengthMode::Other, vp, s);
    } else {
      const bool rxAuto = s.rx().isAuto(), ryAuto = s.ry().isAuto();
      rx = rxAuto ? 0 : resolveLength(s.rx(), SVGLengthMode::Width, vp, s);
      ry = ryAuto ? 0 : resolveLength(s.ry(), SVGLengthMode::Height, vp, s);
      if (rxAuto && !ryAuto) rx = ry;
      if (ryAuto && !rxAuto) ry = rx;
    }
    if (!(rx > 0) || !(ry > 0)) return std::nullopt;
    path.addEllipse(gfx::Rect(static_cast<float>(cx - rx), static_cast<float>(cy - ry), static_cast<float>(2 * rx), static_cast<float>(2 * ry)));
  } else if (n == "line") {
    // §9.5: x1 y1 x2 y2 are attributes (not properties in Chrome).
    const gfx::DoubleSize vp = viewportSizeFor(e);
    auto len = [&](const char* a, SVGLengthMode m) { return static_cast<float>(attributeLength(e, a, m, 0, &vp)); };
    path.moveTo({len("x1", SVGLengthMode::Width), len("y1", SVGLengthMode::Height)});
    path.lineTo({len("x2", SVGLengthMode::Width), len("y2", SVGLengthMode::Height)});
  } else if (n == "polyline" || n == "polygon") {
    // §9.6 / §9.7: the points up to an error; a polygon closes.
    std::vector<gfx::DoublePoint> points;
    parsePoints(e.getAttribute(AtomicString("points")).view(), points);
    if (points.empty()) return std::nullopt;
    path.moveTo(gfx::Point(static_cast<float>(points[0].x), static_cast<float>(points[0].y)));
    for (size_t i = 1; i < points.size(); ++i) path.lineTo(gfx::Point(static_cast<float>(points[i].x), static_cast<float>(points[i].y)));
    if (n == "polygon") path.close();
  }
  if (path.isEmpty() || !path.isFinite()) return std::nullopt;
  return path;
}

// --- transforms ---------------------------------------------------------------------------------------------------

gfx::AffineTransform fitTransform(const gfx::DoubleRect& viewBox, const SVGPreserveAspectRatioValue& par, const gfx::DoubleRect& viewport) {
  return gfx::AffineTransform::translation(viewport.x, viewport.y) * viewBoxTransform(viewBox, par, viewport.width, viewport.height);
}

gfx::AffineTransform elementTransform(const SVGElement& e, const style::ComputedStyle& s) {
  const SVGRenderKind kind = renderKindOf(e);
  if (kind == SVGRenderKind::OuterSVG || kind == SVGRenderKind::NotRendered) return {};
  const bool css = !s.transform().empty() || s.translate() || s.rotate() || s.scale();
  // CSS Transforms 1 §6.1 transform-box: SVG elements default to view-box, the nearest viewport at the user-space
  // origin; fill-box and content-box use the object bounding box, stroke-box and border-box the stroke box.
  gfx::DoubleRect reference;
  // An attribute transform about the user-space origin (the UA default) needs no reference box.
  const style::TransformOrigin zeroOrigin{style::Length::fixed(0), style::Length::fixed(0), 0};
  const bool needsReference = css || !(s.transformOrigin() == zeroOrigin);
  switch (s.transformBox()) {
    case style::ETransformBox::FillBox:
    case style::ETransformBox::ContentBox:
      if (needsReference) reference = objectBoundingBoxOf(e).value_or(gfx::DoubleRect());
      break;
    case style::ETransformBox::StrokeBox:
    case style::ETransformBox::BorderBox:
      if (needsReference) reference = boundingBoxOf(e, {true, true, false, false}).value_or(gfx::DoubleRect());
      break;
    case style::ETransformBox::ViewBox: {
      // Only percentages need the size (an attribute transform about the initial origin needs nothing).
      const bool percentages = s.transformOrigin().x.hasPercent() || s.transformOrigin().y.hasPercent() || s.transform().hasPercent() ||
                               (s.translate() && s.translate()->hasPercent());
      if (needsReference && percentages) {
        const gfx::DoubleSize vp = viewportSizeFor(e);
        reference = {0, 0, vp.width, vp.height};
      }
      break;
    }
  }
  // The UA sheet's `transform-origin: 0 0` (svg.css) makes the user-space origin the default; an author origin applies
  // to the `transform` attribute too, which Blink maps to the transform property.
  const style::TransformOrigin& origin = s.transformOrigin();
  const double zoom = zoomOf(s);
  gfx::AffineTransform m;
  if (css) {
    gfx::Transform t = style::computeTransform(s.transform(), s.translate(), s.rotate(), s.scale(), origin,
                                               reference.width * zoom, reference.height * zoom);
    if (!t.isAffine()) t.flattenTo2d();
    m = t.toAffine();
    if (zoom != 1) m = gfx::AffineTransform::scaling(1 / zoom, 1 / zoom) * m * gfx::AffineTransform::scaling(zoom, zoom);
    if (kind == SVGRenderKind::Use) {
      const gfx::DoubleSize vp = viewportSizeFor(e);
      m = m * gfx::AffineTransform::translation(resolveLength(s.x(), SVGLengthMode::Width, vp, s),
                                                resolveLength(s.y(), SVGLengthMode::Height, vp, s));
    }
  } else {
    m = e.localTransform();   // the `transform` attribute; a use element's includes translate(x y)
    const double ox = origin.x.resolveFloat(static_cast<float>(reference.width * zoom)) / zoom;
    const double oy = origin.y.resolveFloat(static_cast<float>(reference.height * zoom)) / zoom;
    if (ox != 0 || oy != 0) m = gfx::AffineTransform::translation(ox, oy) * m * gfx::AffineTransform::translation(-ox, -oy);
  }
  if (reference.x != 0 || reference.y != 0)
    m = gfx::AffineTransform::translation(reference.x, reference.y) * m * gfx::AffineTransform::translation(-reference.x, -reference.y);
  return finite(m) ? m : gfx::AffineTransform();
}

gfx::AffineTransform nestedViewportTransform(const SVGElement& svg, const style::ComputedStyle& s, gfx::DoubleRect* viewport) {
  // SVG 2 §5.2.1 / §8.2: x, y, width, height (auto = 100%) place the viewport in the parent's user space; the viewBox
  // then maps onto it with preserveAspectRatio.
  const gfx::DoubleSize parent = viewportSizeFor(svg);
  const double x = resolveLength(s.x(), SVGLengthMode::Width, parent, s), y = resolveLength(s.y(), SVGLengthMode::Height, parent, s);
  const gfx::DoubleSize size = viewportEstablishedBy(svg);
  gfx::DoubleRect vp{x, y, size.width, size.height};
  if (viewBoxOf(svg)) {
    // viewportEstablishedBy() answered the viewBox size; the viewport itself is the used width/height.
    const style::Length w = s.width().isAuto() ? style::Length::percent(100) : s.width();
    const style::Length h = s.height().isAuto() ? style::Length::percent(100) : s.height();
    vp.width = std::max(0.0, resolveLength(w, SVGLengthMode::Width, parent, s));
    vp.height = std::max(0.0, resolveLength(h, SVGLengthMode::Height, parent, s));
  }
  if (viewport) *viewport = vp;
  gfx::AffineTransform m = gfx::AffineTransform::translation(vp.x, vp.y);
  if (std::optional<gfx::DoubleRect> box = viewBoxOf(svg); box && box->width > 0 && box->height > 0)
    m = fitTransform(*box, preserveAspectRatioOf(svg), vp);
  return finite(m) ? m : gfx::AffineTransform::translation(0, 0);
}

gfx::AffineTransform childrenTransform(const SVGElement& e, const style::ComputedStyle& s) {
  gfx::AffineTransform m = elementTransform(e, s);
  if (renderKindOf(e) == SVGRenderKind::NestedSVG) m = m * nestedViewportTransform(e, s, nullptr);
  return m;
}

std::optional<gfx::Rect> overflowClipOf(const SVGElement& e, const style::ComputedStyle& s) {
  if (s.overflowX() == style::EOverflow::Visible && s.overflowY() == style::EOverflow::Visible) return std::nullopt;
  gfx::DoubleRect vp;
  switch (renderKindOf(e)) {
    case SVGRenderKind::NestedSVG: nestedViewportTransform(e, s, &vp); break;
    case SVGRenderKind::ForeignObject: vp = foreignObjectViewport(e, s); break;
    default: return std::nullopt;
  }
  return gfx::Rect(static_cast<float>(vp.x), static_cast<float>(vp.y), static_cast<float>(vp.width), static_cast<float>(vp.height));
}

gfx::DoubleRect imageViewport(const SVGElement& e, const style::ComputedStyle& s, const gfx::DoubleSize& natural) {
  // SVG 2 §12.3: width/height auto take the image's natural size (one auto keeps the natural aspect ratio).
  const gfx::DoubleSize vp = viewportSizeFor(e);
  gfx::DoubleRect r{resolveLength(s.x(), SVGLengthMode::Width, vp, s), resolveLength(s.y(), SVGLengthMode::Height, vp, s), 0, 0};
  const bool wAuto = s.width().isAuto(), hAuto = s.height().isAuto();
  r.width = wAuto ? natural.width : resolveLength(s.width(), SVGLengthMode::Width, vp, s);
  r.height = hAuto ? natural.height : resolveLength(s.height(), SVGLengthMode::Height, vp, s);
  if (wAuto && !hAuto && natural.height > 0) r.width = r.height * natural.width / natural.height;
  if (hAuto && !wAuto && natural.width > 0) r.height = r.width * natural.height / natural.width;
  r.width = std::max(0.0, r.width);
  r.height = std::max(0.0, r.height);
  return r;
}

gfx::DoubleRect foreignObjectViewport(const SVGElement& e, const style::ComputedStyle& s) {
  const gfx::DoubleSize vp = viewportSizeFor(e);
  // SVG 2 §12.4: width/height auto compute to 0 for foreignObject.
  return {resolveLength(s.x(), SVGLengthMode::Width, vp, s), resolveLength(s.y(), SVGLengthMode::Height, vp, s),
          std::max(0.0, s.width().isAuto() ? 0.0 : resolveLength(s.width(), SVGLengthMode::Width, vp, s)),
          std::max(0.0, s.height().isAuto() ? 0.0 : resolveLength(s.height(), SVGLengthMode::Height, vp, s))};
}

// --- strokes ------------------------------------------------------------------------------------------------------

double pathTotalLength(const gfx::Path& path) {
  double total = 0;
  for (const std::vector<gfx::Point>& poly : path.flatten(0.05f))
    for (size_t i = 1; i < poly.size(); ++i) total += std::hypot(poly[i].x - poly[i - 1].x, poly[i].y - poly[i - 1].y);
  return std::isfinite(total) ? total : 0;
}

gfx::StrokeStyle strokeStyleFor(const SVGElement& e, const style::ComputedStyle& s, const gfx::Path* path) {
  gfx::StrokeStyle stroke;
  const gfx::DoubleSize vp = viewportSizeFor(e);
  stroke.width = static_cast<float>(std::max(0.0, resolveLength(s.strokeWidth(), SVGLengthMode::Other, vp, s)));
  switch (s.strokeLinecap()) {
    case style::ELineCap::Butt: stroke.cap = gfx::LineCap::Butt; break;
    case style::ELineCap::Round: stroke.cap = gfx::LineCap::Round; break;
    case style::ELineCap::Square: stroke.cap = gfx::LineCap::Square; break;
  }
  switch (s.strokeLinejoin()) {
    case style::ELineJoin::Miter: stroke.join = gfx::LineJoin::Miter; break;
    case style::ELineJoin::Round: stroke.join = gfx::LineJoin::Round; break;
    case style::ELineJoin::Bevel: stroke.join = gfx::LineJoin::Bevel; break;
  }
  // §13.4.6: stroke-miterlimit below 1 is an error; Chrome's parser accepts it and the painter clamps.
  stroke.miterLimit = std::max(1.0f, std::isfinite(s.strokeMiterlimit()) ? s.strokeMiterlimit() : 4.0f);
  // §13.4.7 stroke-dasharray: a negative value makes the stroke solid, an all-zero sum too; an odd list repeats.
  const style::StrokeDashArray& dashes = s.strokeDasharray();
  if (!dashes.empty() && dashes.size() <= 1024) {
    std::vector<float> d;
    double sum = 0;
    bool bad = false;
    for (const style::Length& l : dashes) {
      const double v = resolveLength(l, SVGLengthMode::Other, vp, s);
      if (v < 0 || !std::isfinite(v)) bad = true;
      d.push_back(static_cast<float>(v));
      sum += v;
    }
    if (!bad && sum > 0) {
      if (d.size() % 2) {
        const size_t n = d.size();
        for (size_t i = 0; i < n; ++i) d.push_back(d[i]);
      }
      double offset = resolveLength(s.strokeDashoffset(), SVGLengthMode::Other, vp, s);
      // §9.2 pathLength: dash lengths are in units of the author's path length.
      const double authored = renderKindOf(e) == SVGRenderKind::Shape ? attributeNumber(e, "pathLength", 0) : 0;
      if (authored > 0 && path) {
        const double scale = pathTotalLength(*path) / authored;
        if (std::isfinite(scale) && scale > 0) {
          for (float& v : d) v = static_cast<float>(v * scale);
          offset *= scale;
        }
      }
      // A dash pattern far finer than the path is drawn solid (Skia's dash path effect gives up beyond its maximum
      // dash count the same way); this bounds the work on hostile dash arrays.
      double period = 0;
      for (float v : d) period += v;
      const double segments = path && period > 0 ? pathTotalLength(*path) / period * static_cast<double>(d.size()) : 0;
      if (period > 0 && segments < 100000) {
        stroke.dash = std::move(d);
        stroke.dashOffset = static_cast<float>(offset);
      }
    }
  }
  return stroke;
}

// --- bounding boxes ------------------------------------------------------------------------------------------------

gfx::FillRule toFillRule(style::EFillRule r) { return r == style::EFillRule::Evenodd ? gfx::FillRule::EvenOdd : gfx::FillRule::NonZero; }

gfx::Color currentColorOf(const style::ComputedStyle& s) { return s.visitedDependentColor(css::PropertyId::Color); }

namespace {

constexpr double kPi = 3.14159265358979323846;

struct MarkerVertex {
  gfx::DoublePoint point;
  double in = 0, out = 0;   // directions (radians) of the segments arriving and leaving
  bool hasIn = false, hasOut = false;
};

double directionOf(gfx::DoublePoint from, gfx::DoublePoint to) { return std::atan2(to.y - from.y, to.x - from.x); }

gfx::DoublePoint dp(gfx::Point p) { return {p.x, p.y}; }

// §11.6.2 "path vertices": every segment end is a vertex; a closepath adds the vertex back at the subpath start, and
// the start of a closed subpath takes the closing segment as its incoming direction.
std::vector<MarkerVertex> markerVertices(const gfx::Path& path) {
  std::vector<MarkerVertex> v;
  gfx::DoublePoint current, start;
  size_t subpathStart = 0;
  bool open = false;
  auto segment = [&](gfx::DoublePoint startDir, gfx::DoublePoint endFrom, gfx::DoublePoint end) {
    // Tangents at the ends (degenerate control points fall back to the next distinct point).
    if (!v.empty()) {
      v.back().out = directionOf(current, startDir);
      v.back().hasOut = true;
    }
    MarkerVertex n;
    n.point = end;
    n.in = directionOf(endFrom, end);
    n.hasIn = true;
    v.push_back(n);
    current = end;
  };
  auto pick = [](gfx::DoublePoint from, std::initializer_list<gfx::DoublePoint> candidates) {
    for (gfx::DoublePoint c : candidates)
      if (c.x != from.x || c.y != from.y) return c;
    return *(candidates.end() - 1);
  };
  for (const gfx::Path::Element& el : path.elements()) {
    switch (el.verb) {
      case gfx::Path::Verb::Move: {
        MarkerVertex n;
        n.point = dp(el.points[0]);
        if (!v.empty() && v.back().hasIn) {   // the direction into a moveto is the previous segment's
          n.in = v.back().in;
          n.hasIn = true;
        }
        v.push_back(n);
        current = start = n.point;
        subpathStart = v.size() - 1;
        open = true;
        break;
      }
      case gfx::Path::Verb::Line: {
        gfx::DoublePoint e = dp(el.points[0]);
        segment(e, current, e);
        break;
      }
      case gfx::Path::Verb::Quad: {
        gfx::DoublePoint c = dp(el.points[0]), e = dp(el.points[1]);
        segment(pick(current, {c, e}), pick(e, {c, current}), e);
        break;
      }
      case gfx::Path::Verb::Cubic: {
        gfx::DoublePoint c1 = dp(el.points[0]), c2 = dp(el.points[1]), e = dp(el.points[2]);
        segment(pick(current, {c1, c2, e}), pick(e, {c2, c1, current}), e);
        break;
      }
      case gfx::Path::Verb::Close: {
        if (!open) break;
        segment(start, current, start);
        // The closing vertex leaves along the subpath's first segment; the first vertex arrives along the closing one.
        if (subpathStart + 1 < v.size()) {
          MarkerVertex& first = v[subpathStart];
          MarkerVertex& last = v.back();
          if (first.hasOut) {
            last.out = first.out;
            last.hasOut = true;
          }
          first.in = last.in;
          first.hasIn = true;
        }
        open = false;
        break;
      }
    }
  }
  return v;
}

// §11.6.2 orient="auto": the bisector of the incoming and outgoing directions.
double bisector(const MarkerVertex& v) {
  if (v.hasIn && v.hasOut) {
    double a = v.in, b = v.out;
    double d = b - a;
    while (d > kPi) d -= 2 * kPi;
    while (d < -kPi) d += 2 * kPi;
    return a + d / 2;
  }
  return v.hasIn ? v.in : v.out;
}


}  // namespace

std::vector<SVGMarkerPlacement> markerPlacements(const SVGElement& e, const style::ComputedStyle& s, const gfx::Path& path) {
  std::vector<SVGMarkerPlacement> out;
  if (!takesMarkers(e)) return out;
  auto markerFor = [&](const std::optional<String>& url) -> const SVGElement* {
    if (!url) return nullptr;
    dom::Element* m = resolveFragment(e, *url);
    return m && isSVGElementNamed(*m, "marker") ? static_cast<const SVGElement*>(m) : nullptr;
  };
  const SVGElement* start = markerFor(s.markerStart());
  const SVGElement* mid = markerFor(s.markerMid());
  const SVGElement* end = markerFor(s.markerEnd());
  if (!start && !mid && !end) return out;
  std::vector<MarkerVertex> vertices = markerVertices(path);
  const double strokeWidth = strokeStyleFor(e, s, nullptr).width;
  const gfx::DoubleSize vp = viewportSizeFor(e);
  for (size_t index = 0; index < 2 * vertices.size() && out.size() < 100000; ++index) {
    // Every vertex takes one marker (start, mid or end); a lone vertex takes the start and the end one.
    const size_t i = index / 2;
    const bool first = i == 0, last = i + 1 == vertices.size();
    const SVGElement* marker = nullptr;
    if (index % 2 == 0) marker = first ? start : last ? end : mid;
    else if (first && last) marker = end;
    if (!marker) continue;
    // §11.6.2 orient: auto follows the path, auto-start-reverse turns the start marker around, else an angle.
    double angle = 0;
    String orient = marker->getAttribute(AtomicString("orient")).string().stripWhitespace();
    if (orient == "auto" || orient == "auto-start-reverse") {
      angle = bisector(vertices[i]);
      if (orient == "auto-start-reverse" && first && index % 2 == 0) angle += kPi;
    } else if (!orient.isEmpty()) {
      double number = 0;
      SVGAngleType unit;
      if (parseAngle(orient.view(), number, unit))
        angle = unit == SVGAngleType::Rad ? number : unit == SVGAngleType::Grad ? number * kPi / 200 : number * kPi / 180;
    }
    // markerWidth/markerHeight (default 3), refX/refY in the content's (viewBox) coordinates, markerUnits.
    const double mw = attributeLength(*marker, "markerWidth", SVGLengthMode::Width, 3, &vp);
    const double mh = attributeLength(*marker, "markerHeight", SVGLengthMode::Height, 3, &vp);
    if (!(mw > 0) || !(mh > 0)) continue;
    SVGMarkerPlacement p;
    p.marker = marker;
    if (std::optional<gfx::DoubleRect> viewBox = viewBoxOf(*marker)) {
      if (!(viewBox->width > 0) || !(viewBox->height > 0)) continue;
      p.contentTransform = fitTransform(*viewBox, preserveAspectRatioOf(*marker), {0, 0, mw, mh});
    }
    const gfx::DoublePoint ref = p.contentTransform.map(gfx::DoublePoint{attributeLength(*marker, "refX", SVGLengthMode::Width, 0, &vp),
                                                                         attributeLength(*marker, "refY", SVGLengthMode::Height, 0, &vp)});
    const bool userSpace = marker->getAttribute(AtomicString("markerUnits")).string().stripWhitespace() == "userSpaceOnUse";
    p.viewportToUser = gfx::AffineTransform::translation(vertices[i].point.x, vertices[i].point.y) * gfx::AffineTransform::rotation(angle);
    if (!userSpace) p.viewportToUser = p.viewportToUser * gfx::AffineTransform::scaling(strokeWidth, strokeWidth);
    p.viewportToUser = p.viewportToUser * gfx::AffineTransform::translation(-ref.x, -ref.y);
    if (!finite(p.viewportToUser)) continue;
    // The marker viewport clips its content (overflow hidden by the UA sheet).
    const style::ComputedStyle* ms = marker->computedStyle().get();
    if (!ms || ms->overflowX() != style::EOverflow::Visible || ms->overflowY() != style::EOverflow::Visible)
      p.clip = gfx::Rect(0, 0, static_cast<float>(mw), static_cast<float>(mh));
    out.push_back(p);
  }
  return out;
}

namespace {

std::optional<gfx::DoubleRect> boxOf(const SVGElement& e, const SVGBoxOptions& o, int depth);

// SVG 2 §8.10 "bounding box of a container element": the union of its rendered children's boxes in its user space.
std::optional<gfx::DoubleRect> childrenBox(const dom::Element& container, const SVGBoxOptions& o, int depth,
                                           const gfx::AffineTransform& toContainer) {
  std::optional<gfx::DoubleRect> out;
  auto add = [&](const dom::Element& c) {
    if (!c.isSVGElement()) return;
    const auto& child = static_cast<const SVGElement&>(c);
    const SVGRenderKind k = renderKindOf(child);
    if (k == SVGRenderKind::NotRendered || k == SVGRenderKind::TextContent) return;
    const style::ComputedStyle* s = renderedStyle(child);
    if (!s) return;
    std::optional<gfx::DoubleRect> b = boxOf(child, o, depth + 1);
    if (!b) return;
    out = unite(out, mapRect(toContainer * childrenTransform(child, *s), *b));
  };
  if (isSVGElementNamed(container, "switch")) {
    if (const SVGElement* selected = static_cast<const SVGSwitchElement&>(container).selectedChild()) add(*selected);
    return out;
  }
  for (dom::Element* c = dom::FlatTreeTraversal::firstChildElement(container); c; c = dom::FlatTreeTraversal::nextSiblingElement(*c))
    add(*c);
  return out;
}

std::optional<gfx::DoubleRect> boxOf(const SVGElement& e, const SVGBoxOptions& o, int depth) {
  if (depth > kMaxDepth) return std::nullopt;
  const style::ComputedStyle* s = e.computedStyle().get();
  if (!s) return std::nullopt;
  std::optional<gfx::DoubleRect> box;
  switch (renderKindOf(e)) {
    case SVGRenderKind::Shape: {
      std::optional<gfx::Path> path = shapePath(e, *s);
      if (!path) return std::nullopt;
      if (o.fill) box = toDouble(path->bounds());
      if (o.stroke && !s->stroke().isNone()) {
        gfx::StrokeStyle stroke = strokeStyleFor(e, *s, &*path);
        if (stroke.width > 0) box = unite(box, toDouble(path->strokeBounds(stroke)));
      }
      if (o.markers) {
        // §8.10 "decorated bounding box": each marker's clipped content box through its placement.
        for (const SVGMarkerPlacement& m : markerPlacements(e, *s, *path)) {
          std::optional<gfx::DoubleRect> content = depth < kMaxDepth ? childrenBox(*m.marker, o, depth + 1, m.contentTransform) : std::nullopt;
          if (content && m.clip) content = content->intersection(toDouble(*m.clip));
          if (content) box = unite(box, mapRect(m.viewportToUser, *content));
        }
      }
      if (!box) box = gfx::DoubleRect(path->bounds().x, path->bounds().y, 0, 0);
      break;
    }
    case SVGRenderKind::Image: {
      gfx::DoubleSize natural = svgImageNaturalSize(e).value_or(gfx::DoubleSize());
      box = imageViewport(e, *s, natural);
      break;
    }
    case SVGRenderKind::ForeignObject: box = foreignObjectViewport(e, *s); break;
    case SVGRenderKind::Text:
    case SVGRenderKind::TextContent:
      if (SVGTextLayoutHooks* hooks = svgTextLayoutHooks()) box = hooks->boundingBox(e);
      break;
    // A nested svg's own box is in its children's (viewBox) coordinates, as Blink's viewport container reports it
    // (tests/probes/svg-layout-paint/bbox.js); its parent maps it through the viewport transform.
    case SVGRenderKind::NestedSVG:
    case SVGRenderKind::OuterSVG:
    case SVGRenderKind::Group:
    case SVGRenderKind::Switch:
    case SVGRenderKind::Use: box = childrenBox(e, o, depth, {}); break;
    case SVGRenderKind::NotRendered:
      // getBBox() on a clipPath, symbol or defs still measures its children (Chrome's hidden containers do).
      box = childrenBox(e, o, depth, {});
      break;
  }
  if (box && o.clipped) {
    if (std::optional<gfx::DoubleRect> clip = clipPathBounds(e, *s, box.value_or(gfx::DoubleRect()))) box = box->intersection(*clip);
  }
  return box;
}

}  // namespace

std::optional<gfx::DoubleRect> boundingBoxOf(const SVGElement& e, const SVGBoxOptions& o) { return boxOf(e, o, 0); }

// --- transforms to the outermost svg ----------------------------------------------------------------------------------

gfx::AffineTransform outermostViewportTransform(const dom::Element& outer, const style::ComputedStyle& s, const gfx::DoubleSize& content) {
  // Blink's LayoutSVGRoot::LocalToBorderBoxTransform: scale(zoom) * viewBox fit to the unzoomed content size.
  const double zoom = zoomOf(s);
  gfx::AffineTransform m = gfx::AffineTransform::scaling(zoom, zoom);
  if (std::optional<gfx::DoubleRect> box = viewBoxOf(outer); box && box->width > 0 && box->height > 0)
    m = m * fitTransform(*box, preserveAspectRatioOf(outer), {0, 0, content.width / zoom, content.height / zoom});
  return finite(m) ? m : gfx::AffineTransform();
}

gfx::AffineTransform userToOutermostContent(const SVGElement& e) {
  // Collect the chain up to the outermost svg, then compose from the top: ctm(child) = childSpace(parent) * T(child).
  std::vector<const dom::Element*> chain;
  for (const dom::Element* cur = &e; cur && chain.size() < static_cast<size_t>(4 * kMaxDepth); cur = svgParentElement(*cur)) {
    chain.push_back(cur);
    if (isOutermostSVG(*cur) || !cur->isSVGElement()) break;
  }
  gfx::AffineTransform m;
  for (size_t i = chain.size(); i-- > 0;) {
    const dom::Element& cur = *chain[i];
    if (!cur.isSVGElement()) continue;
    const auto& el = static_cast<const SVGElement&>(cur);
    const style::ComputedStyle* s = el.computedStyle().get();
    if (!s) continue;
    if (isOutermostSVG(el)) {
      m = outermostViewportTransform(el, *s, outermostContentSize(el));
      continue;
    }
    m = m * elementTransform(el, *s);
    if (i > 0 && renderKindOf(el) == SVGRenderKind::NestedSVG) m = m * nestedViewportTransform(el, *s, nullptr);
  }
  return m;
}

gfx::DoubleSize outermostContentSize(const dom::Element& outer) {
  if (auto* root = dynamic_cast<LayoutSVGRoot*>(outer.layoutObject()))
    if (std::optional<gfx::DoubleSize> size = root->contentSize()) return *size;
  if (auto* s = dynamic_cast<const SVGSVGElement*>(&outer)) return s->usedSize();
  return {300, 150};
}

// --- clipping (CSS Masking 1 §5) ---------------------------------------------------------------------------------------

std::optional<std::vector<SVGClipOutline>> clipPathOutlines(const SVGElement& clip, const gfx::DoubleRect& bbox, int depth) {
  if (depth > 16 || !isSVGElementNamed(clip, "clipPath")) return std::nullopt;   // §5.1: a reference cycle is an error
  std::vector<SVGClipOutline> out;
  // §5.1 clipPathUnits: objectBoundingBox maps the unit square onto the referencing element's bounding box; Blink
  // composes the clipPath's own transform outside it.
  gfx::AffineTransform m;
  if (const style::ComputedStyle* cs = clip.computedStyle().get()) m = elementTransform(clip, *cs);
  else m = clip.localTransform();
  if (clip.getAttribute(AtomicString("clipPathUnits")).string().stripWhitespace() == "objectBoundingBox") {
    if (bbox.isEmpty()) return std::vector<SVGClipOutline>{SVGClipOutline{}};
    m = m * gfx::AffineTransform::translation(bbox.x, bbox.y) * gfx::AffineTransform::scaling(bbox.width, bbox.height);
  }
  SVGClipOutline region;
  bool first = true, mixed = false;
  auto add = [&](const SVGElement& shape, const style::ComputedStyle& s, const gfx::AffineTransform& t) {
    // §5.1: only visible shapes contribute; their clip-rule decides the inside.
    if (s.visibility() != style::EVisibility::Visible) return;
    std::optional<gfx::Path> p = shapePath(shape, s);
    if (!p) return;
    const gfx::FillRule rule = toFillRule(s.clipRule());
    if (first) region.rule = rule;
    else if (rule != region.rule) mixed = true;
    first = false;
    region.path.addPath(*p, m * t);
  };
  for (dom::Element* c = dom::ElementTraversal::firstChild(clip); c; c = dom::ElementTraversal::nextSibling(*c)) {
    if (!c->isSVGElement()) continue;
    const auto& child = static_cast<const SVGElement&>(*c);
    const style::ComputedStyle* s = renderedStyle(child);
    if (!s) continue;
    const SVGRenderKind k = renderKindOf(child);
    if (k == SVGRenderKind::Shape) {
      add(child, *s, elementTransform(child, *s));
    } else if (k == SVGRenderKind::Text) {
      // CSS Masking 1 §6 clipPath: a text child contributes the union of its glyph outlines (Chrome does the same);
      // visibility and clip-rule are the text element's own, as for shapes.
      if (s->visibility() != style::EVisibility::Visible) continue;
      SVGTextLayoutHooks* hooks = svgTextLayoutHooks();
      std::optional<gfx::Path> p = hooks ? hooks->clipOutline(child) : std::nullopt;
      if (!p) continue;
      const gfx::FillRule rule = toFillRule(s->clipRule());
      if (first) region.rule = rule;
      else if (rule != region.rule) mixed = true;
      first = false;
      region.path.addPath(*p, m * elementTransform(child, *s));
    } else if (k == SVGRenderKind::Use) {
      // §5.1: a use element that references a shape directly contributes that shape.
      for (dom::Element* i = dom::FlatTreeTraversal::firstChildElement(child); i; i = dom::FlatTreeTraversal::nextSiblingElement(*i)) {
        if (!i->isSVGElement() || renderKindOf(*i) != SVGRenderKind::Shape) continue;
        const style::ComputedStyle* is = renderedStyle(*i);
        if (is) add(static_cast<const SVGElement&>(*i), *is, elementTransform(child, *s) * elementTransform(static_cast<const SVGElement&>(*i), *is));
      }
    }
  }
  // Mixed clip rules cannot share one outline; the union under nonzero is exact unless a shape overlaps itself.
  if (mixed) region.rule = gfx::FillRule::NonZero;
  out.push_back(std::move(region));
  // §5.1: clip-path on the clipPath element intersects its region.
  if (const style::ComputedStyle* cs = clip.computedStyle().get()) {
    const style::ShapeSource& own = cs->clipPath();
    if (own.kind == style::ShapeSource::Kind::Reference) {
      dom::Element* target = resolveFragmentId(clip, own.fragment);
      if (target && target != &clip && isSVGElementNamed(*target, "clipPath")) {
        std::optional<std::vector<SVGClipOutline>> nested = clipPathOutlines(static_cast<const SVGElement&>(*target), bbox, depth + 1);
        if (!nested) return std::nullopt;
        for (SVGClipOutline& o : *nested) out.push_back(std::move(o));
      } else if (target == &clip) {
        return std::nullopt;
      }
    }
  }
  return out;
}

std::vector<SVGClipOutline> clipOutlinesFor(const SVGElement& e, const style::ComputedStyle& s, const gfx::DoubleRect& bbox) {
  const style::ShapeSource& source = s.clipPath();
  switch (source.kind) {
    case style::ShapeSource::Kind::None:
    case style::ShapeSource::Kind::Image:
      return {};
    case style::ShapeSource::Kind::Reference: {
      // §5.1: a reference to anything but a clipPath is as if clip-path were not specified.
      dom::Element* target = resolveFragmentId(e, source.fragment);
      if (!target || !isSVGElementNamed(*target, "clipPath")) return {};
      return clipPathOutlines(static_cast<const SVGElement&>(*target), bbox).value_or(std::vector<SVGClipOutline>());
    }
    case style::ShapeSource::Kind::Shape:
    case style::ShapeSource::Kind::Box: {
      // §5.1 reference boxes of SVG elements without a CSS box: content-box and padding-box are the fill-box,
      // border-box and margin-box (the default) the stroke-box, view-box the nearest viewport.
      gfx::DoubleRect reference = bbox;
      const style::GeometryBox box = source.box.value_or(style::GeometryBox::BorderBox);
      if (box == style::GeometryBox::ViewBox) {
        const gfx::DoubleSize vp = viewportSizeFor(e);
        reference = {0, 0, vp.width, vp.height};
      } else if (box == style::GeometryBox::BorderBox || box == style::GeometryBox::MarginBox || box == style::GeometryBox::StrokeBox) {
        reference = boundingBoxOf(e, {true, true, false, false}).value_or(bbox);
      }
      const gfx::Rect r(static_cast<float>(reference.x), static_cast<float>(reference.y), static_cast<float>(reference.width),
                        static_cast<float>(reference.height));
      SVGClipOutline o;
      if (source.kind == style::ShapeSource::Kind::Shape && source.shape) {
        o.path = source.shape->toPath(r);
        o.rule = source.shape->evenOdd ? gfx::FillRule::EvenOdd : gfx::FillRule::NonZero;
      } else {
        o.path.addRect(r);
      }
      return {std::move(o)};
    }
  }
  return {};
}

std::optional<gfx::DoubleRect> clipPathBounds(const SVGElement& e, const style::ComputedStyle& s, const gfx::DoubleRect& bbox) {
  std::vector<SVGClipOutline> outlines = clipOutlinesFor(e, s, bbox);
  if (outlines.empty()) return std::nullopt;
  std::optional<gfx::DoubleRect> out;
  for (const SVGClipOutline& o : outlines) {
    gfx::DoubleRect r = o.path.isEmpty() ? gfx::DoubleRect() : toDouble(o.path.bounds());
    out = out ? out->intersection(r) : r;
  }
  return out;
}

// --- references -----------------------------------------------------------------------------------------------------

namespace {

dom::Element* lookupFragmentId(const dom::Element& referencing, const AtomicString& id) {
  if (id.isEmpty()) return nullptr;
  if (dom::Element* e = referencing.treeScope().getElementById(id)) return e;
  return referencing.document().getElementById(id);
}

}  // namespace

void ensureResourceStyles(dom::Element& root) {
  // The style engine does not style the descendants of a display:none element, and Blink styles a resource there on
  // demand. A valid reference into such a subtree (a gradient in a display:none g, the children of a marker with
  // display:none of its own) needs its stops, shapes and viewport styled, so the missing styles are computed top-down.
  const style::ComputedStyle* own = root.computedStyle().get();
  if (own && !own->isDisplayNone()) return;
  if (own) {
    dom::Element* first = dom::ElementTraversal::firstChild(root);
    if (!first || first->computedStyle()) return;
  }
  dom::Document& doc = root.document();
  if (!doc.renderingHost()) return;
  style::StyleEngine& engine = style::StyleEngine::from(doc);
  int budget = 100000;
  for (dom::Element* e = &root; e && budget-- > 0; e = dom::ElementTraversal::next(*e, &root))
    if (!e->computedStyle()) e->setComputedStyle(engine.ensureComputedStyle(*e));
}

bool isRenderedResource(const dom::Element& e) {
  // Blink's SVGResource only accepts a target whose ancestor chain is not display:none, with two exceptions measured in
  // Chrome: a display:none <g> is transparent (a gradient or clipPath inside one is still a valid reference, and so is a
  // marker with display:none of its own), while display:none on the svg, defs, switch or an HTML ancestor, or on a
  // gradient, clipPath, mask, pattern or symbol itself, invalidates the target. The style engine skips the descendants of
  // a display:none element, so a null style only says "inside a hidden subtree": the hidden root above decides. An
  // ancestor with a layout object proves the rest of the chain is rendered, which ends the walk after a few steps.
  int guard = 0;
  for (const dom::Element* cur = &e; cur; cur = svgParentElement(*cur)) {
    const style::ComputedStyle* s = cur->computedStyle().get();
    if (s && s->isDisplayNone()) {
      const bool self = cur == &e;
      if (self ? !isSVGElementNamed(*cur, "marker") : !isSVGElementNamed(*cur, "g")) return false;
    } else if (s && cur != &e && cur->layoutObject()) {
      return true;
    }
    if (++guard > 4 * kMaxDepth) return false;
  }
  return true;
}

dom::Element* resolveFragmentId(const dom::Element& referencing, const AtomicString& id) {
  dom::Element* e = lookupFragmentId(referencing, id);
  if (!e || !isRenderedResource(*e)) return nullptr;
  ensureResourceStyles(*e);
  // Blink resolves a reference made inside a use instance to the document's element, so a resource in a hidden sprite
  // stays invalid for the clone of its symbol too (Chrome draws the instance unclipped).
  if (dom::Element* original = referencing.document().getElementById(id); original && original != e && !isRenderedResource(*original))
    return nullptr;
  return e;
}

dom::Element* resolveFragment(const dom::Element& referencing, const String& url) {
  if (url.isEmpty()) return nullptr;
  StringView v = url.view();
  if (v[0] == u'#') return resolveFragmentId(referencing, AtomicString(url.substring(1)));
  // An absolute URL is a local reference when it names the document itself (Blink's SVGURLReferenceResolver).
  const std::string text = url.toUtf8();
  url::URL parsed = url::URL::parse(std::string_view(text), &referencing.document().baseURL());
  if (!parsed.isValid()) return nullptr;
  const std::optional<std::string>& fragment = parsed.fragment();
  if (!fragment || fragment->empty()) return nullptr;
  if (parsed.serialize(true) != referencing.document().url().serialize(true)) return nullptr;
  return resolveFragmentId(referencing, AtomicString(String::fromUtf8(*fragment)));
}

dom::Element* hrefTarget(const dom::Element& e) {
  const AtomicString* href = &e.getAttribute(AtomicString("href"));
  if (href->isNull()) href = &e.getAttributeNS(AtomicString("http://www.w3.org/1999/xlink"), AtomicString("href"));
  if (href->isNull()) return nullptr;
  String s = href->string().stripWhitespace();
  if (s.isEmpty() || s.view()[0] != u'#') return nullptr;
  return lookupFragmentId(e, AtomicString(s.substring(1)));   // a use may name an element of a hidden sprite
}

}  // namespace web::svg
