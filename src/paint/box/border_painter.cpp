#include "paint/box/border_painter.h"

#include <algorithm>
#include <cmath>

#include "paint/box/box_geometry.h"

namespace web::paint::box {

namespace {

using css::Keyword;

constexpr float kRoundDotMinWidth = 4;   // thinner dotted borders are drawn as squares
constexpr int kMaxDashes = 4096;   // a side longer than this many dashes is drawn solid (untrusted lengths stay bounded)

int differenceSquared(gfx::Color a, gfx::Color b) {
  int dr = a.r8() - b.r8(), dg = a.g8() - b.g8(), db = a.b8() - b.b8();
  return dr * dr + dg * dg + db * db;
}

bool isDashLike(Keyword s) { return s == Keyword::Dashed || s == Keyword::Dotted; }

gfx::Point outerCorner(const BorderRing& r, int i) {
  const gfx::Rect& o = r.outer.rect;
  switch (i & 3) {
    case 0: return {o.x, o.y};
    case 1: return {o.right(), o.y};
    case 2: return {o.right(), o.bottom()};
    default: return {o.x, o.bottom()};
  }
}

gfx::Point innerCorner(const BorderRing& r, int i) {
  const gfx::Rect& n = r.inner.rect;
  switch (i & 3) {
    case 0: return {n.x, n.y};
    case 1: return {n.right(), n.y};
    case 2: return {n.right(), n.bottom()};
    default: return {n.x, n.bottom()};
  }
}

gfx::Path ringPath(const gfx::RoundedRect& outer, const gfx::RoundedRect& inner) {
  gfx::Path p = outer.toPath();
  if (!inner.rect.isEmpty()) p.addPath(inner.toPath());
  return p;
}

// Fills outer minus inner (even-odd), clipped to `clip` when given.
void fillBand(DisplayListBuilder& b, const gfx::RoundedRect& outer, const gfx::RoundedRect& inner, gfx::Color color,
              const gfx::Path* clip) {
  if (outer.rect.isEmpty() || color.isTransparent()) return;
  gfx::Path band = ringPath(outer, inner);
  if (clip) {
    b.save();
    b.clipPath(*clip, gfx::FillRule::NonZero);
    b.fillPath(std::move(band), gfx::FillRule::EvenOdd, gfx::Paint::solid(color));
    b.restore();
  } else {
    b.fillPath(std::move(band), gfx::FillRule::EvenOdd, gfx::Paint::solid(color));
  }
}

// The shade of a side whose style is inset/outset-like. `base` is the specified color.
gfx::Color shadeFor(Keyword style, Side side, gfx::Color base) {
  switch (style) {
    case Keyword::Inset: return borderStyleColor(true, side, base);
    case Keyword::Outset: return borderStyleColor(false, side, base);
    default: return base;
  }
}

// Two sides can be painted as one run when everything that decides their pixels but position is equal. Inset-like
// styles shade top/left differently from bottom/right, so those classes are part of the key.
bool sameKey(const BorderEdge& a, Side sa, const BorderEdge& b, Side sb) {
  if (a.style != b.style || !(a.color == b.color)) return false;
  switch (a.style) {
    case Keyword::Inset: case Keyword::Outset: case Keyword::Groove: case Keyword::Ridge: {
      auto topLeft = [](Side s) { return s == Side::Top || s == Side::Left; };
      return topLeft(sa) == topLeft(sb);
    }
    default: return true;
  }
}

bool visibleEdge(const BorderEdge& e) { return e.isPresent() && !e.color.isTransparent(); }

gfx::BoxEdges edgeWidths(const BorderRing& r, float (*fn)(float)) {
  auto w = [&](int i) { return r.edges[i].isPresent() ? fn(r.edges[i].width) : 0.0f; };
  return gfx::BoxEdges(w(0), w(1), w(2), w(3));
}

void paintFillRun(DisplayListBuilder& b, const BorderRing& ring, int first, int count) {
  const BorderEdge& e = ring.edges[first];
  Side side = static_cast<Side>(first);
  bool full = count == 4;
  gfx::Path poly;
  if (!full) poly = sideRunPolygon(ring, side, count);
  const gfx::Path* clip = full ? nullptr : &poly;
  bool straight = !ring.outer.isRounded() && !ring.inner.isRounded();

  Keyword style = e.style;
  float minWidth = 1e9f;
  for (int k = 0; k < count; ++k) minWidth = std::min(minWidth, ring.edges[(first + k) & 3].width);
  // Blink: a double border thinner than 3px, and a groove or ridge thinner than 2px, are drawn in simpler styles.
  if (style == Keyword::Double && minWidth < 3) style = Keyword::Solid;
  if ((style == Keyword::Groove || style == Keyword::Ridge) && minWidth < 2) style = style == Keyword::Groove ? Keyword::Inset : Keyword::Outset;

  switch (style) {
    case Keyword::Double: {
      gfx::BoxEdges third = edgeWidths(ring, [](float w) { return std::floor((w + 1) / 3); });
      fillBand(b, ring.outer, ring.outer.inset(third), e.color, clip);
      fillBand(b, outsetRoundedRect(ring.inner, third), ring.inner, e.color, clip);
      return;
    }
    case Keyword::Groove:
    case Keyword::Ridge: {
      gfx::BoxEdges half = edgeWidths(ring, [](float w) { return std::ceil(w / 2); });
      gfx::RoundedRect mid = ring.outer.inset(half);
      bool groove = style == Keyword::Groove;
      fillBand(b, ring.outer, mid, borderStyleColor(groove, side, e.color), clip);
      fillBand(b, mid, ring.inner, borderStyleColor(!groove, side, e.color), clip);
      return;
    }
    default: break;
  }
  gfx::Color color = shadeFor(style, side, e.color);
  if (color.isTransparent()) return;
  if (full) {
    b.fillPath(ringPath(ring.outer, ring.inner), gfx::FillRule::EvenOdd, gfx::Paint::solid(color));
  } else if (straight) {
    b.fillPath(std::move(poly), gfx::FillRule::NonZero, gfx::Paint::solid(color));   // exactly the trapezoids
  } else {
    fillBand(b, ring.outer, ring.inner, color, clip);
  }
}

// --- dashed and dotted -------------------------------------------------------------------------------------------

struct Polyline {
  std::vector<gfx::Point> points;
  std::vector<float> cumulative;   // cumulative[i] = length up to points[i]
  float length = 0;
};

Polyline measure(const gfx::Path& path, bool closed) {
  Polyline out;
  std::vector<std::vector<gfx::Point>> subpaths = path.flatten(0.1f);
  if (subpaths.empty()) return out;
  out.points = std::move(subpaths[0]);
  if (closed && out.points.size() > 1) out.points.push_back(out.points.front());
  out.cumulative.assign(out.points.size(), 0);
  for (size_t i = 1; i < out.points.size(); ++i) {
    float dx = out.points[i].x - out.points[i - 1].x, dy = out.points[i].y - out.points[i - 1].y;
    out.cumulative[i] = out.cumulative[i - 1] + std::hypot(dx, dy);
  }
  out.length = out.cumulative.empty() ? 0 : out.cumulative.back();
  return out;
}

gfx::Point pointAt(const Polyline& p, float distance) {
  if (p.points.empty()) return {};
  auto it = std::upper_bound(p.cumulative.begin(), p.cumulative.end(), distance);
  size_t i = static_cast<size_t>(it - p.cumulative.begin());
  if (i == 0) return p.points.front();
  if (i >= p.points.size()) return p.points.back();
  float span = p.cumulative[i] - p.cumulative[i - 1];
  float t = span > 0 ? (distance - p.cumulative[i - 1]) / span : 0;
  return {p.points[i - 1].x + (p.points[i].x - p.points[i - 1].x) * t, p.points[i - 1].y + (p.points[i].y - p.points[i - 1].y) * t};
}

void addDot(gfx::Path& path, gfx::Point center, float diameter) {
  float r = diameter / 2;
  path.addEllipse(gfx::Rect(center.x - r, center.y - r, diameter, diameter));
}

// One straight side, from outer corner to outer corner. Chrome draws every side over its full outer length, so the corner
// dots and dashes of two sides drawn the same coincide and there is no diagonal cut. When a neighbour is drawn in another
// style or color the two meet on the usual diagonal join instead: the side is then clipped to its polygon (`clip`).
void paintDashedStraightSide(DisplayListBuilder& b, const BorderRing& ring, int s, const gfx::Path* clip) {
  const BorderEdge& e = ring.edges[s];
  const gfx::Rect& o = ring.outer.rect;
  float t = e.width;
  bool horizontal = s == 0 || s == 2;
  gfx::Rect band;
  switch (s) {
    case 0: band = gfx::Rect(o.x, o.y, o.width, t); break;
    case 2: band = gfx::Rect(o.x, o.bottom() - t, o.width, t); break;
    case 3: band = gfx::Rect(o.x, o.y, t, o.height); break;
    default: band = gfx::Rect(o.right() - t, o.y, t, o.height); break;
  }
  float length = horizontal ? band.width : band.height;
  if (!(length > 0)) return;
  DashPlan plan = planDashes(e.style == Keyword::Dotted, t, length, false);
  gfx::Path path;
  if (plan.solid) {
    path.addRect(band);
  } else {
    float step = plan.dash + plan.gap;
    for (int i = 0; i < plan.count; ++i) {
      float start = i * step;
      if (e.style == Keyword::Dotted && t >= kRoundDotMinWidth) {
        float c = start + plan.dash / 2;
        addDot(path, horizontal ? gfx::Point(band.x + c, band.y + t / 2) : gfx::Point(band.x + t / 2, band.y + c), t);
      } else if (e.style == Keyword::Dotted) {
        // Chrome draws dots up to 3px wide as crisp squares on the pixel grid.
        float at = std::round(start);
        path.addRect(horizontal ? gfx::Rect(band.x + at, band.y, t, t) : gfx::Rect(band.x, band.y + at, t, t));
      } else {
        path.addRect(horizontal ? gfx::Rect(band.x + start, band.y, plan.dash, t) : gfx::Rect(band.x, band.y + start, t, plan.dash));
      }
    }
  }
  if (clip) {
    b.save();
    b.clipPath(*clip, gfx::FillRule::NonZero);
    b.fillPath(std::move(path), gfx::FillRule::NonZero, gfx::Paint::solid(e.color));
    b.restore();
  } else {
    b.fillPath(std::move(path), gfx::FillRule::NonZero, gfx::Paint::solid(e.color));
  }
}

// A rounded ring: the closed centerline of the border, dashed or dotted along its length.
void paintDashedRoundedSide(DisplayListBuilder& b, const BorderRing& ring, int s, const gfx::Path* clip) {
  const BorderEdge& e = ring.edges[s];
  float t = e.width;
  gfx::BoxEdges half = edgeWidths(ring, [](float w) { return w / 2; });
  gfx::RoundedRect mid = ring.outer.inset(half);
  gfx::Path center = mid.toPath();
  Polyline line = measure(center, true);
  DashPlan plan = planDashes(e.style == Keyword::Dotted, t, line.length, true);
  if (clip) {
    b.save();
    b.clipPath(*clip, gfx::FillRule::NonZero);
  }
  if (plan.solid) {
    b.fillPath(ringPath(ring.outer, ring.inner), gfx::FillRule::EvenOdd, gfx::Paint::solid(e.color));
  } else if (e.style == Keyword::Dotted) {
    gfx::Path dots;
    float step = line.length / plan.count;
    for (int i = 0; i < plan.count; ++i) addDot(dots, pointAt(line, (i + 0.5f) * step), t);
    b.fillPath(std::move(dots), gfx::FillRule::NonZero, gfx::Paint::solid(e.color));
  } else {
    gfx::StrokeStyle stroke;
    stroke.width = t;
    stroke.dash = {plan.dash, plan.gap};
    b.strokePath(std::move(center), stroke, gfx::Paint::solid(e.color));
  }
  if (clip) b.restore();
}

void paintDashedSides(DisplayListBuilder& b, const BorderRing& ring) {
  bool rounded = ring.outer.isRounded() || ring.inner.isRounded();
  // A whole ring of one dashed/dotted style drawn along a rounded path needs no diagonal clips.
  bool uniform = true;
  for (int i = 1; i < 4; ++i)
    uniform = uniform && ring.edges[i].style == ring.edges[0].style && ring.edges[i].color == ring.edges[0].color &&
              ring.edges[i].width == ring.edges[0].width && ring.edges[i].isPresent();
  uniform = uniform && ring.edges[0].isPresent();
  if (rounded && uniform && isDashLike(ring.edges[0].style)) {
    paintDashedRoundedSide(b, ring, 0, nullptr);
    return;
  }
  for (int s = 0; s < 4; ++s) {
    const BorderEdge& e = ring.edges[s];
    if (!visibleEdge(e) || !isDashLike(e.style)) continue;
    if (rounded) {
      gfx::Path poly = sideRunPolygon(ring, static_cast<Side>(s), 1);
      paintDashedRoundedSide(b, ring, s, &poly);
    } else {
      auto joinsDiagonally = [&](int n) {
        const BorderEdge& o = ring.edges[n & 3];
        return o.isPresent() && !(o.style == e.style && o.color == e.color && o.width == e.width);
      };
      bool diagonal = joinsDiagonally(s + 1) || joinsDiagonally(s + 3);
      gfx::Path poly;
      if (diagonal) poly = sideRunPolygon(ring, static_cast<Side>(s), 1);
      paintDashedStraightSide(b, ring, s, diagonal ? &poly : nullptr);
    }
  }
}

}  // namespace

gfx::Color darkenedBorderColor(gfx::Color c) {
  // Blink Color::Dark().
  if (c.r8() == 255 && c.g8() == 255 && c.b8() == 255) return gfx::Color(0xAB / 255.0f, 0xAB / 255.0f, 0xAB / 255.0f, c.a);
  float v = std::max({c.r, c.g, c.b});
  float multiplier = v > 0 ? std::max(0.0f, (v - 0.33f) / v) : 0.0f;
  return gfx::Color(c.r * multiplier, c.g * multiplier, c.b * multiplier, c.a);
}

gfx::Color lightenedBorderColor(gfx::Color c) {
  // Blink Color::Light().
  float v = std::max({c.r, c.g, c.b});
  if (v <= 0) return gfx::Color(0x54 / 255.0f, 0x54 / 255.0f, 0x54 / 255.0f, c.a);
  float multiplier = std::min(1.0f, v + 0.33f) / v;
  return gfx::Color(c.r * multiplier, c.g * multiplier, c.b * multiplier, c.a);
}

gfx::Color borderStyleColor(bool inset, Side side, gfx::Color color) {
  // Blink CalculateBorderStyleColor as Chrome 156 renders it (verified against a sweep of grays and colors): inset
  // darkens the top and left and lightens the bottom and right, outset the reverse. A color no brighter than #202020
  // cannot be darkened, so its whole pair is shifted up instead: the dark side is color.Light(), the light side
  // color.Light().Light() (black gives #545454 and #a8a8a8).
  bool topLeft = side == Side::Top || side == Side::Left;
  bool darkSide = topLeft == inset;
  bool nearBlack = differenceSquared(color, gfx::Color::black()) <= differenceSquared(gfx::Color::fromRGBA8(0x20, 0x20, 0x20), gfx::Color::black());
  if (nearBlack) {
    gfx::Color base = lightenedBorderColor(color);
    return darkSide ? base : lightenedBorderColor(base);
  }
  return darkSide ? darkenedBorderColor(color) : lightenedBorderColor(color);
}

DashPlan planDashes(bool dotted, float thickness, float length, bool closedPath) {
  DashPlan plan;
  if (!(thickness > 0) || !(length > 0) || !std::isfinite(thickness) || !std::isfinite(length)) {
    plan.solid = true;
    return plan;
  }
  float dash = thickness, gap = thickness;
  if (!dotted) {   // StrokeData::DashLengthRatio / DashGapRatio
    dash *= thickness >= 3 ? 2.0f : 3.0f;
    gap *= thickness >= 3 ? 1.0f : 2.0f;
  }
  if (length <= dash * 2) {   // no space for dashes
    plan.solid = true;
    return plan;
  }
  float twoDashes = 2 * dash + gap + (closedPath ? gap : 0);
  if (length <= twoDashes) {   // exactly two dashes, proportionally sized
    float m = length / twoDashes;
    plan.dash = dash * m;
    plan.gap = gap * m;
    plan.count = 2;
    return plan;
  }
  // SelectBestDashGap: the number of dashes whose gap deviates least from the nominal gap, so the pattern ends flush.
  float available = closedPath ? length : length + gap;
  float minDashes = std::floor(available / (dash + gap));
  float maxDashes = minDashes + 1;
  float minGaps = closedPath ? minDashes : minDashes - 1;
  float maxGaps = closedPath ? maxDashes : maxDashes - 1;
  float best = gap;
  if (minGaps > 0 && maxGaps > 0) {
    float minGap = (length - minDashes * dash) / minGaps;
    float maxGap = (length - maxDashes * dash) / maxGaps;
    best = (maxGap <= 0 || std::fabs(minGap - gap) < std::fabs(maxGap - gap)) ? minGap : maxGap;
  }
  plan.dash = dash;
  plan.gap = best;
  float n = closedPath ? length / (dash + best) : (length + best) / (dash + best);
  plan.count = std::max(1, static_cast<int>(std::lround(n)));
  if (plan.count > kMaxDashes) {
    plan.solid = true;
    plan.count = 0;
  }
  return plan;
}

gfx::Path sideRunPolygon(const BorderRing& ring, Side first, int count) {
  // Blink's ClipBorderSidePolygon: the quad of a side runs from the outer corners along the diagonal join lines to the
  // inner corners. A rounded inner corner puts part of the ring inside the inner rectangle's corner, so the join line
  // is extended until it passes the end of the arc (or, at a corner interior to the run, the polygon takes in the
  // arc's whole bounding square).
  auto radiusAt = [&](int c) {
    switch (c & 3) {
      case 0: return ring.inner.topLeft;
      case 1: return ring.inner.topRight;
      case 2: return ring.inner.bottomRight;
      default: return ring.inner.bottomLeft;
    }
  };
  auto inwardX = [](int c) { return (c & 3) == 0 || (c & 3) == 3 ? 1.0f : -1.0f; };
  auto inwardY = [](int c) { return (c & 3) == 0 || (c & 3) == 1 ? 1.0f : -1.0f; };
  auto innerPoint = [&](int c, bool interior, bool horizontalSide) {
    gfx::Point oc = outerCorner(ring, c), ic = innerCorner(ring, c);
    gfx::Size r = radiusAt(c);
    if (r.isZero()) return ic;
    if (interior) return gfx::Point(ic.x + inwardX(c) * r.width, ic.y + inwardY(c) * r.height);
    gfx::Point dir(ic.x - oc.x, ic.y - oc.y);
    float t = 1;
    if (horizontalSide && std::fabs(dir.x) > 1e-4f) t = (ic.x + inwardX(c) * r.width - oc.x) / dir.x;
    else if (!horizontalSide && std::fabs(dir.y) > 1e-4f) t = (ic.y + inwardY(c) * r.height - oc.y) / dir.y;
    if (!(t >= 1) || !std::isfinite(t)) t = 1;
    return gfx::Point(oc.x + dir.x * t, oc.y + dir.y * t);
  };
  gfx::Path p;
  int s = static_cast<int>(first);
  count = std::clamp(count, 1, 3);
  p.moveTo(outerCorner(ring, s));
  for (int k = 1; k <= count; ++k) p.lineTo(outerCorner(ring, s + k));
  for (int k = count; k >= 0; --k) {
    // Sides 0 and 2 (top, bottom) are horizontal; the side before corner k is s + k - 1, the one after is s + k.
    bool atStart = k == 0, atEnd = k == count;
    int sideIndex = atStart ? s : s + k - 1;
    p.lineTo(innerPoint(s + k, !atStart && !atEnd, (sideIndex & 1) == 0));
  }
  p.close();
  return p;
}

BorderRing straightSideRing(const gfx::Rect& rect, Side side, css::Keyword style, gfx::Color color) {
  BorderRing r;
  r.outer.rect = rect;
  float thickness = 0;
  switch (side) {
    case Side::Left: r.inner.rect = gfx::Rect(rect.right(), rect.y, 0, rect.height); thickness = rect.width; break;
    case Side::Right: r.inner.rect = gfx::Rect(rect.x, rect.y, 0, rect.height); thickness = rect.width; break;
    case Side::Top: r.inner.rect = gfx::Rect(rect.x, rect.bottom(), rect.width, 0); thickness = rect.height; break;
    case Side::Bottom: r.inner.rect = gfx::Rect(rect.x, rect.y, rect.width, 0); thickness = rect.height; break;
  }
  r.edges[static_cast<int>(side)] = BorderEdge{color, style, thickness};
  return r;
}

namespace {

// CSS Borders 4 §5.3: the inner edge of a border with a corner-shape other than round is the outer edge offset inward by
// the border width, which is not the same shape with radii reduced (a bevel's inner edge stays parallel to the outer, a
// scoop's inner curve is the concentric larger circle). A uniform solid border is therefore the outer shape's own
// stroke, twice the width, clipped to the shape.
bool hasShapedCorner(const gfx::RoundedRect& r) {
  const gfx::Size radii[4] = {r.topLeft, r.topRight, r.bottomRight, r.bottomLeft};
  for (int i = 0; i < 4; ++i)
    if (!radii[i].isZero() && r.cornerShape[i] != 1) return true;
  return false;
}

bool paintShapedUniformBorder(DisplayListBuilder& b, const BorderRing& ring) {
  const BorderEdge& e0 = ring.edges[0];
  if (!hasShapedCorner(ring.outer) || e0.style != Keyword::Solid) return false;
  for (const BorderEdge& e : ring.edges)
    if (!e.isPresent() || e.style != Keyword::Solid || !(e.color == e0.color) || e.width != e0.width) return false;
  gfx::Path shape = ring.outer.toPath();
  gfx::StrokeStyle stroke;
  stroke.width = e0.width * 2;
  b.save();
  b.clipPath(shape, gfx::FillRule::NonZero);
  b.strokePath(std::move(shape), stroke, gfx::Paint::solid(e0.color));
  b.restore();
  return true;
}

}  // namespace

void paintBorderRing(DisplayListBuilder& b, const BorderRing& ring) {
  bool any = false;
  for (const BorderEdge& e : ring.edges) any = any || visibleEdge(e);
  if (!any || ring.outer.rect.isEmpty()) return;
  if (paintShapedUniformBorder(b, ring)) return;
  // Everything but dashed and dotted is painted as runs of cyclically adjacent sides that share color and style, so
  // equal neighbours meet without a diagonal seam and a translucent color is not drawn twice at a corner.
  auto fillable = [&](int i) { i &= 3; return visibleEdge(ring.edges[i]) && !isDashLike(ring.edges[i].style); };
  auto same = [&](int i, int j) { return sameKey(ring.edges[i & 3], static_cast<Side>(i & 3), ring.edges[j & 3], static_cast<Side>(j & 3)); };
  bool wholeRing = fillable(0) && fillable(1) && fillable(2) && fillable(3) && same(0, 1) && same(1, 2) && same(2, 3);
  if (wholeRing) {
    paintFillRun(b, ring, 0, 4);
  } else {
    for (int s = 0; s < 4; ++s) {
      if (!fillable(s) || (fillable(s - 1) && same(s - 1, s))) continue;   // not the start of a run
      int count = 1;
      while (count < 3 && fillable(s + count) && same(s + count - 1, s + count)) ++count;
      paintFillRun(b, ring, s, count);
    }
  }
  paintDashedSides(b, ring);
}

}  // namespace web::paint::box
