// SVGPainter (svg_painter.h). Spec references are to SVG 2 unless noted.
#include "svg/paint/svg_painter.h"

#include <algorithm>
#include <cmath>

#include "css/values/css_value.h"
#include "css/values/image_value.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "layout/layout_object.h"
#include "paint/effects/effects.h"
#include "paint/property_trees.h"
#include "style/types/backgrounds.h"
#include "style/types/shapes.h"
#include "style/types/svg.h"
#include "svg/dom_types/svg_length_context.h"
#include "svg/elements/svg_elements.h"
#include "svg/layout/svg_geometry.h"
#include "svg/layout/svg_image_loader.h"
#include "svg/layout/svg_text_hooks.h"
#include "svg/paint/svg_paint_server.h"
#include "svg/parsing/svg_parsing.h"

namespace web::svg {
namespace {

constexpr double kPi = 3.14159265358979323846;

gfx::Rect toRect(const gfx::DoubleRect& r) {
  return gfx::Rect(static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.width), static_cast<float>(r.height));
}
gfx::DoubleRect toDouble(const gfx::Rect& r) { return {r.x, r.y, r.width, r.height}; }

bool usable(const gfx::AffineTransform& m) {
  return std::isfinite(m.a) && std::isfinite(m.b) && std::isfinite(m.c) && std::isfinite(m.d) && std::isfinite(m.e) &&
         std::isfinite(m.f) && m.isInvertible();
}

gfx::BlendMode blendOf(style::EBlendMode m) {
  using S = style::EBlendMode;
  using G = gfx::BlendMode;
  switch (m) {
    case S::Normal: return G::Normal;
    case S::Multiply: return G::Multiply;
    case S::Screen: return G::Screen;
    case S::Overlay: return G::Overlay;
    case S::Darken: return G::Darken;
    case S::Lighten: return G::Lighten;
    case S::ColorDodge: return G::ColorDodge;
    case S::ColorBurn: return G::ColorBurn;
    case S::HardLight: return G::HardLight;
    case S::SoftLight: return G::SoftLight;
    case S::Difference: return G::Difference;
    case S::Exclusion: return G::Exclusion;
    case S::Hue: return G::Hue;
    case S::Saturation: return G::Saturation;
    case S::Color: return G::Color;
    case S::Luminosity: return G::Luminosity;
    case S::PlusLighter: return G::PlusLighter;
    case S::PlusDarker: return G::Normal;
  }
  return G::Normal;
}

bool isContainer(SVGRenderKind k) {
  return k == SVGRenderKind::Group || k == SVGRenderKind::Use || k == SVGRenderKind::Switch || k == SVGRenderKind::NestedSVG ||
         k == SVGRenderKind::OuterSVG;
}

// The <mask> a mask-image layer names (CSS Masking 1 §6.1: url(#id) of this document).
const SVGElement* maskElementOf(const SVGElement& e, const style::ComputedStyle& s) {
  for (const style::MaskImageList::Item& item : s.maskImage().images) {
    if (!item.value || !item.value->is<css::CSSImageValue>()) continue;
    const url::URL& target = item.value->to<css::CSSImageValue>().url().resolved();
    const std::optional<std::string>& fragment = target.fragment();
    if (!fragment || fragment->empty()) continue;
    dom::Element* m = nullptr;
    if (target.serialize(true) == e.document().url().serialize(true)) m = resolveFragmentId(e, AtomicString(String::fromUtf8(*fragment)));
    if (m && isSVGElementNamed(*m, "mask")) return static_cast<const SVGElement*>(m);
  }
  return nullptr;
}

// --- markers (§11.6) -------------------------------------------------------------------------------------------------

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

// The bridge svg-text paints through.
class TextContext final : public SVGTextPaintContext {
 public:
  TextContext(SVGPainter& painter, const SVGPaintState& state, paint::DisplayListBuilder& builder)
      : painter_(painter), state_(state), builder_(builder) {}
  paint::DisplayListBuilder& builder() override { return builder_; }
  const gfx::AffineTransform& userToTarget() const override { return state_.ctm; }
  void withUserSpace(const gfx::AffineTransform& local, const std::function<void()>& draw) override {
    painter_.withState(state_, state_.ctm * local, draw);
  }
  void paintOutline(const SVGElement& styleSource, const style::ComputedStyle& style, const gfx::Path& outline,
                    const gfx::DoubleRect& objectBox, const gfx::AffineTransform& local) override {
    SVGPaintState s = state_;
    s.ctm = state_.ctm * local;
    painter_.paintOutline(styleSource, style, outline, objectBox, s, false);
  }

 private:
  SVGPainter& painter_;
  const SVGPaintState& state_;
  paint::DisplayListBuilder& builder_;
};

}  // namespace

void addClipOutline(SVGPaintState& state, const gfx::Path& userPath, gfx::FillRule rule, const gfx::AffineTransform& ctm) {
  SVGClip c;
  c.path = userPath.transformed(ctm);
  c.rule = rule;
  if (ctm.preservesAxisAlignment())
    if (std::optional<gfx::Rect> r = c.path.asRect()) c.rect = *r;
  state.clips.push_back(std::move(c));
}

void addClipRect(SVGPaintState& state, const gfx::Rect& userRect, const gfx::AffineTransform& ctm) {
  gfx::Path p;
  p.addRect(userRect);
  addClipOutline(state, p, gfx::FillRule::NonZero, ctm);
}

SVGPainter::SVGPainter(SVGPaintTarget target) : target_(target) {}

void SVGPainter::withState(const SVGPaintState& state, const gfx::AffineTransform& transform, const std::function<void()>& fn) {
  paint::DisplayListBuilder& b = *target_.builder;
  b.save();
  for (const SVGClip& c : state.clips) {
    if (c.rect) b.clipRect(*c.rect);
    else b.clipPath(c.path, c.rule);
  }
  if (!transform.isIdentity()) b.transform(transform);
  fn();
  b.restore();
}

bool SVGPainter::enterResource(const dom::Element& r) {
  if (std::find(resources_.begin(), resources_.end(), &r) != resources_.end() || resources_.size() > 32) return false;
  resources_.push_back(&r);
  return true;
}

void SVGPainter::leaveResource(const dom::Element& r) {
  if (!resources_.empty() && resources_.back() == &r) resources_.pop_back();
}

void SVGPainter::paintChildren(const dom::Element& container, const SVGPaintState& state) {
  if (state.depth > kMaxDepth) return;
  if (isSVGElementNamed(container, "switch")) {
    // §5.8: only the first child that passes conditional processing renders.
    if (const SVGElement* selected = static_cast<const SVGSwitchElement&>(container).selectedChild()) paintElement(*selected, state);
    return;
  }
  for (dom::Element* c = dom::FlatTreeTraversal::firstChildElement(container); c; c = dom::FlatTreeTraversal::nextSiblingElement(*c)) {
    if (painted_ >= kMaxElements) return;
    if (c->isSVGElement()) paintElement(static_cast<const SVGElement&>(*c), state);
  }
}

std::optional<paint::LayerParams> SVGPainter::effectLayer(const SVGElement& e, const style::ComputedStyle& s, const SVGPaintState& st,
                                                          const std::function<gfx::DoubleRect()>& bbox) {
  paint::LayerParams p;
  bool need = false;
  // CSS Color 4 §15 / Compositing 1 §3.1: opacity, mix-blend-mode and isolation make a group.
  if (s.opacity() < 1) {
    p.opacity = std::max(0.0f, s.opacity());
    need = true;
  }
  if (s.mixBlendMode() != style::EBlendMode::Normal) {
    p.blend = blendOf(s.mixBlendMode());
    need = true;
  }
  if (s.isolation() == style::EIsolation::Isolate && isContainer(renderKindOf(e))) {
    p.isolate = true;
    need = true;
  }
  // CSS Masking 1 §7: mask: url(#m) on an SVG element is a <mask> rendered over the element's group.
  if (const SVGElement* mask = maskElementOf(e, s)) {
    paint::DisplayListBuilder mb(target_.trees, {}, target_.plane);
    if (target_.trees) mb.setState(paint::PropertyTreeState{target_.transformNode, 0, 0});
    if (recordMask(*mask, bbox(), st.ctm, mb)) {
      paint::MaskLayerPaint layer;
      layer.list = mb.finish();
      const style::ComputedStyle* ms = mask->computedStyle().get();
      layer.luminance = !ms || ms->maskType() == style::EMaskType::Luminance;
      p.maskLayers.push_back(std::move(layer));
      need = true;
    }
  }
  // Filter Effects 1 §11: the shorthand filter functions in user units, scaled into the target space. url() references
  // are svg-filters' (paint::ForeignPainter::filterFor).
  if (!s.filter().empty()) {
    const layout::LayoutObject* owner = e.layoutObject();
    for (const dom::Element* a = &e; !owner && a; a = svgParentElement(*a)) owner = a->layoutObject();
    if (owner) {
      gfx::FilterChain chain = paint::filterChainFor(s.filter(), *owner);
      if (!chain.empty()) {
        paint::scaleFilterChain(chain, static_cast<float>(st.ctm.xScale()), static_cast<float>(st.ctm.yScale()));
        p.filters = std::move(chain);
        need = true;
      }
    }
  }
  if (!need) return std::nullopt;
  return p;
}

void SVGPainter::paintElement(const SVGElement& e, const SVGPaintState& state) {
  if (state.depth > kMaxDepth || painted_ >= kMaxElements) return;
  const SVGRenderKind kind = renderKindOf(e);
  if (kind == SVGRenderKind::NotRendered || kind == SVGRenderKind::TextContent || kind == SVGRenderKind::OuterSVG) return;
  const style::ComputedStyle* s = renderedStyle(e);
  if (!s) return;
  ++painted_;
  SVGPaintState st = state;
  st.depth = state.depth + 1;
  st.ctm = state.ctm * elementTransform(e, *s);
  if (!usable(st.ctm)) return;   // a singular transform renders nothing (§8.5)
  std::optional<gfx::DoubleRect> box;
  auto bbox = [&]() -> gfx::DoubleRect {
    if (!box) box = objectBoundingBoxOf(e).value_or(gfx::DoubleRect());
    return *box;
  };
  // CSS Masking 1 §5: clip-path clips the element and its descendants; an empty region hides them.
  if (s->clipPath().kind != style::ShapeSource::Kind::None) {
    for (const SVGClipOutline& o : clipOutlinesFor(e, *s, bbox())) {
      if (o.path.isEmpty()) return;
      addClipOutline(st, o.path, o.rule, st.ctm);
    }
  }
  std::optional<paint::LayerParams> layer = effectLayer(e, *s, st, bbox);
  if (layer && layer->opacity <= 0 && layer->blend == gfx::BlendMode::Normal) return;
  if (layer) target_.builder->beginLayer(std::move(*layer));
  switch (kind) {
    case SVGRenderKind::Shape:
      if (std::optional<gfx::Path> path = shapePath(e, *s)) paintOutline(e, *s, *path, toDouble(path->bounds()), st, takesMarkers(e));
      break;
    case SVGRenderKind::Image: paintImage(e, *s, st); break;
    case SVGRenderKind::Text: paintText(e, *s, st); break;
    case SVGRenderKind::NestedSVG: {
      // §5.2.1 / §8.2: the viewport clips (overflow hidden by the UA sheet); a zero size or an empty viewBox disables
      // rendering.
      gfx::DoubleRect vp;
      const gfx::AffineTransform viewport = nestedViewportTransform(e, *s, &vp);
      std::optional<gfx::DoubleRect> viewBox = viewBoxOf(e);
      if (vp.width <= 0 || vp.height <= 0 || (viewBox && (viewBox->width <= 0 || viewBox->height <= 0))) break;
      if (std::optional<gfx::Rect> clip = overflowClipOf(e, *s)) addClipRect(st, *clip, st.ctm);
      st.ctm = st.ctm * viewport;
      paintChildren(e, st);
      break;
    }
    case SVGRenderKind::Use:
      // §13.3: context-fill and context-stroke inside a use instance refer to the use element.
      st.context = &e;
      paintChildren(e, st);
      break;
    case SVGRenderKind::Group:
    case SVGRenderKind::Switch:
      paintChildren(e, st);
      break;
    case SVGRenderKind::ForeignObject:
      // §12.4: the CSS boxes of foreignObject content are not laid out by this engine yet (see the package report).
      break;
    default:
      break;
  }
  if (layer) target_.builder->endLayer();
}

// --- paint resolution (§13.2) ------------------------------------------------------------------------------------------

SVGPainter::Resolved SVGPainter::resolvePaint(const style::SVGPaint& paint, const style::ComputedStyle& s, const SVGElement& e,
                                              const SVGPaintState& state, bool fill, int contextDepth) {
  Resolved r;
  using T = style::SVGPaint::Type;
  switch (paint.type()) {
    case T::None: return r;
    case T::Color:
      r.kind = Resolved::Kind::Color;
      r.color = paint.color().resolve(currentColorOf(s));
      return r;
    case T::ContextFill:
    case T::ContextStroke: {
      // §13.3: the context element's paint; outside a context element (or nested too deep) it is none.
      if (!state.context || contextDepth > 4) return r;
      const style::ComputedStyle* cs = state.context->computedStyle().get();
      if (!cs) return r;
      SVGPaintState outer = state;
      outer.context = nullptr;
      const bool wantFill = paint.type() == T::ContextFill;
      Resolved c = resolvePaint(wantFill ? cs->fill() : cs->stroke(), *cs, *state.context, outer, wantFill, contextDepth + 1);
      return c;
    }
    case T::URI:
    case T::URIWithNone:
    case T::URIWithColor: {
      dom::Element* target = resolveFragment(e, paint.url());
      const bool server = target && (isSVGElementNamed(*target, "linearGradient") || isSVGElementNamed(*target, "radialGradient") ||
                                     isSVGElementNamed(*target, "pattern"));
      if (server) {
        r.kind = Resolved::Kind::Server;
        r.server = static_cast<const SVGElement*>(target);
        r.paintSource = &e;
        return r;
      }
      // §13.2: an invalid reference uses the fallback color when one is given, else nothing.
      if (paint.type() == T::URIWithColor) {
        r.kind = Resolved::Kind::Color;
        r.color = paint.color().resolve(currentColorOf(s));
      }
      (void)fill;
      return r;
    }
  }
  return r;
}

void SVGPainter::drawWithServer(const SVGElement& referencing, const SVGElement& server, const gfx::DoubleRect& bbox, const gfx::Path& path, gfx::FillRule rule,
                                const std::optional<gfx::StrokeStyle>& stroke, float opacity, const SVGPaintState& state,
                                const gfx::AffineTransform& serverToCurrent, const gfx::AffineTransform& drawTransform) {
  const gfx::DoubleSize viewport = viewportSizeFor(referencing);
  std::optional<SVGServer> made;
  std::optional<gfx::Color> solid;
  if (isSVGElementNamed(server, "pattern")) {
    std::optional<SVGPatternGeometry> geometry = resolvePattern(server, bbox, viewport);
    if (!geometry || !enterResource(server)) return;
    // §14.3: the tile content is recorded in tile space, clipped to the tile.
    paint::DisplayListBuilder tile;
    SVGPainter content(SVGPaintTarget{&tile, nullptr, 0, 0, target_.animationTime});
    content.resources_ = resources_;
    SVGPaintState ts;
    ts.ctm = geometry->contentTransform;
    ts.depth = state.depth + 1;
    addClipRect(ts, gfx::Rect(0, 0, geometry->tileRect.width, geometry->tileRect.height), gfx::AffineTransform());
    content.paintChildren(*geometry->contentElement, ts);
    leaveResource(server);
    made = SVGPatternServer{tile.finish(), geometry->tileRect, geometry->patternToUser};
  } else {
    SVGGradientResult g = buildGradient(server, bbox, viewport);
    if (g.server) made = std::move(*g.server);
    else solid = g.solid;
  }
  if (solid) {
    const gfx::Color c = solid->multipliedAlpha(opacity);
    withState(state, drawTransform, [&] {
      if (stroke) target_.builder->strokePath(path, *stroke, gfx::Paint::solid(c));
      else target_.builder->fillPath(path, rule, gfx::Paint::solid(c));
    });
    return;
  }
  if (!made) return;
  RefPtr<SVGPaintServerImage> image = SVGPaintServerImage::create(std::move(*made), path, rule, stroke, serverToCurrent);
  paint::DrawImageItem item;
  item.dest = image->bounds();
  item.src = item.dest;
  item.opacity = opacity;
  item.image = std::move(image);
  withState(state, drawTransform, [&] { target_.builder->drawImage(std::move(item)); });
}

void SVGPainter::paintShapeLayer(const SVGElement& e, const style::ComputedStyle& s, const gfx::Path& path, const gfx::DoubleRect& bbox,
                                 const SVGPaintState& state, bool fill) {
  const style::SVGPaint& paint = fill ? s.fill() : s.stroke();
  if (paint.isNone()) return;
  const float opacity = std::clamp(fill ? s.fillOpacity() : s.strokeOpacity(), 0.0f, 1.0f);
  if (opacity <= 0) return;
  std::optional<gfx::StrokeStyle> stroke;
  if (!fill) {
    stroke = strokeStyleFor(e, s, &path);
    if (!(stroke->width > 0)) return;
  }
  Resolved r = resolvePaint(paint, s, e, state, fill);
  if (r.kind == Resolved::Kind::None) return;
  // §13.4 vector-effect: non-scaling-stroke strokes the outline in the target space, so the width ignores the CTM.
  const bool nonScaling = !fill && s.vectorEffect() == style::EVectorEffect::NonScalingStroke;
  const gfx::Path& drawn = path;
  gfx::Path transformed;
  gfx::AffineTransform drawTransform = state.ctm, serverToCurrent;
  if (nonScaling) {
    transformed = path.transformed(state.ctm);
    drawTransform = gfx::AffineTransform();
    serverToCurrent = state.ctm;
  }
  const gfx::Path& use = nonScaling ? transformed : drawn;
  const gfx::FillRule rule = toFillRule(s.fillRule());
  if (r.kind == Resolved::Kind::Color) {
    const gfx::Color c = r.color.multipliedAlpha(opacity);
    if (c.isTransparent()) return;
    withState(state, drawTransform, [&] {
      if (stroke) target_.builder->strokePath(use, *stroke, gfx::Paint::solid(c));
      else target_.builder->fillPath(use, rule, gfx::Paint::solid(c));
    });
    return;
  }
  drawWithServer(r.paintSource ? *r.paintSource : e, *r.server, bbox, use, rule, stroke, opacity, state, serverToCurrent, drawTransform);
}

void SVGPainter::paintOutline(const SVGElement& e, const style::ComputedStyle& s, const gfx::Path& path, const gfx::DoubleRect& bbox,
                              const SVGPaintState& state, bool markers) {
  // §13.1 visibility: a hidden shape paints nothing (its markers inherit the hiding).
  if (s.visibility() != style::EVisibility::Visible) return;
  // §13.5 paint-order.
  for (style::PaintLayer layer : s.paintOrder().layers()) {
    switch (layer) {
      case style::PaintLayer::Fill: paintShapeLayer(e, s, path, bbox, state, true); break;
      case style::PaintLayer::Stroke: paintShapeLayer(e, s, path, bbox, state, false); break;
      case style::PaintLayer::Markers:
        if (markers) paintMarkers(e, s, path, bbox, state);
        break;
    }
  }
}

// --- markers (§11.6) ------------------------------------------------------------------------------------------------

void SVGPainter::paintMarkers(const SVGElement& e, const style::ComputedStyle& s, const gfx::Path& path, const gfx::DoubleRect&,
                              const SVGPaintState& state) {
  auto markerFor = [&](const std::optional<String>& url) -> const SVGElement* {
    if (!url) return nullptr;
    dom::Element* m = resolveFragment(e, *url);
    return m && isSVGElementNamed(*m, "marker") ? static_cast<const SVGElement*>(m) : nullptr;
  };
  const SVGElement* start = markerFor(s.markerStart());
  const SVGElement* mid = markerFor(s.markerMid());
  const SVGElement* end = markerFor(s.markerEnd());
  if (!start && !mid && !end) return;
  std::vector<MarkerVertex> vertices = markerVertices(path);
  if (vertices.empty()) return;
  const double strokeWidth = strokeStyleFor(e, s, nullptr).width;
  for (size_t index = 0; index < 2 * vertices.size() && index < 200000; ++index) {
    // Every vertex takes one marker (start, mid or end); a lone vertex takes the start and the end one.
    const size_t i = index / 2;
    const bool first = i == 0, last = i + 1 == vertices.size();
    const SVGElement* marker = nullptr;
    if (index % 2 == 0) marker = first ? start : last ? end : mid;
    else if (first && last) marker = end;
    if (!marker) continue;
    const style::ComputedStyle* ms = marker->computedStyle().get();
    if (!enterResource(*marker)) continue;
    // §11.6.2 orient: auto follows the path, auto-start-reverse turns the start marker around, else an angle.
    double angle = 0;
    String orient = marker->getAttribute(AtomicString("orient")).string().stripWhitespace();
    if (orient == "auto" || orient == "auto-start-reverse") {
      angle = bisector(vertices[i]);
      if (orient == "auto-start-reverse" && first) angle += kPi;
    } else if (!orient.isEmpty()) {
      double number = 0;
      SVGAngleType unit;
      if (parseAngle(orient.view(), number, unit)) {
        switch (unit) {
          case SVGAngleType::Rad: angle = number; break;
          case SVGAngleType::Grad: angle = number * kPi / 200; break;
          default: angle = number * kPi / 180; break;
        }
      }
    }
    // §11.6.2 markerWidth/markerHeight (default 3), refX/refY in the content's (viewBox) coordinates, markerUnits.
    const gfx::DoubleSize vp = viewportSizeFor(e);
    const double mw = attributeLength(*marker, "markerWidth", SVGLengthMode::Width, 3, &vp);
    const double mh = attributeLength(*marker, "markerHeight", SVGLengthMode::Height, 3, &vp);
    if (!(mw > 0) || !(mh > 0)) {
      leaveResource(*marker);
      continue;
    }
    const bool userSpace = marker->getAttribute(AtomicString("markerUnits")).string().stripWhitespace() == "userSpaceOnUse";
    gfx::AffineTransform content;
    std::optional<gfx::DoubleRect> viewBox = viewBoxOf(*marker);
    if (viewBox) {
      if (!(viewBox->width > 0) || !(viewBox->height > 0)) {
        leaveResource(*marker);
        continue;
      }
      content = fitTransform(*viewBox, preserveAspectRatioOf(*marker), {0, 0, mw, mh});
    }
    const gfx::DoublePoint ref = content.map(gfx::DoublePoint{attributeLength(*marker, "refX", SVGLengthMode::Width, 0, &vp),
                                                              attributeLength(*marker, "refY", SVGLengthMode::Height, 0, &vp)});
    SVGPaintState ms2 = state;
    ms2.context = &e;
    ms2.depth = state.depth + 1;
    gfx::AffineTransform m = state.ctm * gfx::AffineTransform::translation(vertices[i].point.x, vertices[i].point.y) *
                             gfx::AffineTransform::rotation(angle);
    if (!userSpace) m = m * gfx::AffineTransform::scaling(strokeWidth, strokeWidth);
    m = m * gfx::AffineTransform::translation(-ref.x, -ref.y);
    if (!usable(m)) {
      leaveResource(*marker);
      continue;
    }
    // The marker viewport clips its content (overflow hidden by the UA sheet).
    if (!ms || ms->overflowX() != style::EOverflow::Visible || ms->overflowY() != style::EOverflow::Visible)
      addClipRect(ms2, gfx::Rect(0, 0, static_cast<float>(mw), static_cast<float>(mh)), m);
    ms2.ctm = m * content;
    paintChildren(*marker, ms2);
    leaveResource(*marker);
  }
}

// --- images (§12.3) -------------------------------------------------------------------------------------------------

void SVGPainter::paintImage(const SVGElement& e, const style::ComputedStyle& s, const SVGPaintState& state) {
  if (s.visibility() != style::EVisibility::Visible) return;
  RefPtr<gfx::Image> image = svgImageFor(e);
  if (!image) return;
  const gfx::DoubleSize natural = svgImageNaturalSize(e).value_or(gfx::DoubleSize(300, 150));
  const gfx::DoubleRect vp = imageViewport(e, s, natural);
  if (vp.width <= 0 || vp.height <= 0 || natural.width <= 0 || natural.height <= 0) return;
  // §12.3 + §8.9: preserveAspectRatio fits the image into the viewport; slice clips to it.
  const SVGPreserveAspectRatioValue par = preserveAspectRatioOf(e);
  const gfx::AffineTransform fit = fitTransform({0, 0, natural.width, natural.height}, par, vp);
  const gfx::DoubleRect dest = {fit.e, fit.f, natural.width * fit.a, natural.height * fit.d};
  SVGPaintState st = state;
  if (par.meetOrSlice == SVGMeetOrSlice::Slice && par.align != SVGAlign::None) addClipRect(st, toRect(vp), st.ctm);
  paint::DrawImageItem item;
  item.image = image;
  item.dest = toRect(dest);
  gfx::IntrinsicSize is = image->intrinsicSize();
  if (image->isBitmap()) item.src = gfx::Rect();   // the whole bitmap (density-aware)
  else item.src = gfx::Rect(0, 0, is.width.value_or(static_cast<float>(natural.width)), is.height.value_or(static_cast<float>(natural.height)));
  switch (style::imageRenderingMode(s)) {
    case style::ImageRenderingMode::Pixelated:
    case style::ImageRenderingMode::CrispEdges: item.sampling = gfx::ImageSampling::Nearest; break;
    default: item.sampling = gfx::ImageSampling::HighQuality; break;
  }
  item.animationTime = target_.animationTime;
  withState(st, st.ctm, [&] { target_.builder->drawImage(std::move(item)); });
}

void SVGPainter::paintText(const SVGElement& e, const style::ComputedStyle&, const SVGPaintState& state) {
  SVGTextLayoutHooks* hooks = svgTextLayoutHooks();
  if (!hooks) return;   // svg-text lays out and paints text
  TextContext context(*this, state, *target_.builder);
  hooks->paint(e, context);
}

// --- masks (CSS Masking 1 §7) ------------------------------------------------------------------------------------------

bool SVGPainter::recordMask(const SVGElement& mask, const gfx::DoubleRect& bbox, const gfx::AffineTransform& ctm,
                            paint::DisplayListBuilder& builder) {
  if (!isSVGElementNamed(mask, "mask") || !enterResource(mask)) return false;
  // §7.2: maskUnits (objectBoundingBox default) place the region x/y/width/height (-10% -10% 120% 120%);
  // maskContentUnits (userSpaceOnUse default) is the content's coordinate system.
  auto units = [&](const char* attribute, bool dflt) {
    String v = mask.getAttribute(AtomicString(attribute)).string().stripWhitespace();
    return v == "objectBoundingBox" ? true : v == "userSpaceOnUse" ? false : dflt;
  };
  const bool bboxUnits = units("maskUnits", true), contentBBox = units("maskContentUnits", false);
  auto region = [&](const char* attribute, const char* dflt, SVGLengthMode mode) {
    SVGLengthValue v;
    if (!parseLength(mask.getAttribute(AtomicString(attribute)).view(), v)) parseLength(String(dflt).view(), v);
    if (bboxUnits) return v.unit == SVGLengthType::Percentage ? v.number / 100 : v.number;
    const gfx::DoubleSize vp = viewportSizeFor(mask);
    if (v.unit == SVGLengthType::Percentage) return v.number / 100 * (mode == SVGLengthMode::Width ? vp.width : vp.height);
    double out = v.number;
    SVGLengthContext(&mask).resolve(v, mode, out);
    return out;
  };
  double x = region("x", "-10%", SVGLengthMode::Width), y = region("y", "-10%", SVGLengthMode::Height);
  double w = region("width", "120%", SVGLengthMode::Width), h = region("height", "120%", SVGLengthMode::Height);
  if (bboxUnits) {
    x = bbox.x + x * bbox.width;
    y = bbox.y + y * bbox.height;
    w *= bbox.width;
    h *= bbox.height;
  }
  SVGPainter content(SVGPaintTarget{&builder, target_.trees, target_.plane, target_.transformNode, target_.animationTime});
  content.resources_ = resources_;
  if (w > 0 && h > 0 && !(contentBBox && (bbox.width <= 0 || bbox.height <= 0))) {
    SVGPaintState ms;
    ms.ctm = ctm;
    addClipRect(ms, gfx::Rect(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h)), ctm);
    if (contentBBox) ms.ctm = ctm * gfx::AffineTransform::translation(bbox.x, bbox.y) * gfx::AffineTransform::scaling(bbox.width, bbox.height);
    content.paintChildren(mask, ms);
  }
  // An empty region (or content) masks everything away: the list stays empty, which is transparent black.
  leaveResource(mask);
  return true;
}

}  // namespace web::svg
