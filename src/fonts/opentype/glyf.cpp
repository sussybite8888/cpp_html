// Owner: fonts-outlines. TrueType glyf outlines (see glyf.h).
#include "fonts/opentype/glyf.h"

#include <algorithm>
#include <cmath>

namespace web::fonts::opentype {

namespace {
constexpr int kMaxDepth = 8;
constexpr int kMaxComponents = 4096;     // total component loads per top-level glyph (stops exponential nesting)
constexpr size_t kMaxPoints = 200000;    // per top-level glyph

// Simple glyph flags (§glyf "Simple Glyph Description").
constexpr uint8_t kOnCurve = 0x01, kXShort = 0x02, kYShort = 0x04, kRepeat = 0x08, kXSame = 0x10, kYSame = 0x20;
// Composite flags (§glyf "Composite Glyph Description").
constexpr uint16_t kArgsAreWords = 0x0001, kArgsAreXY = 0x0002, kHaveScale = 0x0008, kMoreComponents = 0x0020,
                   kHaveXYScale = 0x0040, kHave2x2 = 0x0080, kUseMyMetrics = 0x0200, kScaledOffset = 0x0800,
                   kUnscaledOffset = 0x1000;
}  // namespace

bool GlyfTable::init(ByteSpan glyf, ByteSpan loca, int locaFormat, int numGlyphs) {
  glyf_ = glyf;
  loca_ = loca;
  locaFormat_ = locaFormat;
  numGlyphs_ = numGlyphs;
  return !glyf.empty() && !loca.empty() && numGlyphs > 0;
}

ByteSpan GlyfTable::glyphBytes(GlyphId g) const {
  if (g >= numGlyphs_) return {};
  ByteReader r(loca_);
  size_t a, b;
  if (locaFormat_ == 0) {
    if (static_cast<size_t>(g) * 2 + 4 > loca_.size()) return {};
    a = static_cast<size_t>(r.u16beAt(g * 2)) * 2;
    b = static_cast<size_t>(r.u16beAt(g * 2 + 2)) * 2;
  } else {
    if (static_cast<size_t>(g) * 4 + 8 > loca_.size()) return {};
    a = r.u32beAt(static_cast<size_t>(g) * 4);
    b = r.u32beAt(static_cast<size_t>(g) * 4 + 4);
  }
  if (b <= a || a >= glyf_.size()) return {};
  return glyf_.subspan(a, std::min(b, glyf_.size()) - a);
}

void GlyfTable::setPhantoms(GlyphId g, const GlyfContext& ctx, const GlyphOutline& o, gfx::Point pp[4]) const {
  // Phantom points (TrueType Reference Manual, "Phantom points"): (xMin - lsb, 0), (that + advance, 0), and the
  // vertical pair (top = yMax + tsb, bottom = top - vertical advance).
  float lsb = ctx.hmtx ? static_cast<float>(ctx.hmtx->bearing(g)) : static_cast<float>(o.xMin);
  float adv = ctx.hmtx ? static_cast<float>(ctx.hmtx->advance(g)) : 0.0f;
  float x0 = static_cast<float>(o.xMin) - lsb;
  float top, vadv;
  if (ctx.vmtx && ctx.vmtx->valid()) {
    top = static_cast<float>(o.yMax + ctx.vmtx->bearing(g));
    vadv = static_cast<float>(ctx.vmtx->advance(g));
  } else {
    top = static_cast<float>(ctx.ascent);
    vadv = static_cast<float>(ctx.ascent + ctx.descent);
  }
  pp[0] = gfx::Point(x0, 0);
  pp[1] = gfx::Point(x0 + adv, 0);
  pp[2] = gfx::Point(x0, top);
  pp[3] = gfx::Point(x0, top - vadv);
}

bool GlyfTable::load(GlyphId g, const GlyfContext& ctx, GlyphOutline& out) const {
  out = GlyphOutline();
  int budget = kMaxComponents;
  if (!loadRec(g, ctx, out, 0, budget)) return false;
  float shift = out.leftShift;  // see glyf.h
  if (shift != 0)
    for (gfx::Point& p : out.points) p.x -= shift;
  return true;
}

bool GlyfTable::loadRec(GlyphId g, const GlyfContext& ctx, GlyphOutline& out, int depth, int& budget) const {
  if (depth > kMaxDepth || --budget < 0) return false;
  ByteSpan data = glyphBytes(g);
  if (data.size() < 10) {  // blank glyph: no outline, but phantom points (and their gvar deltas) still exist
    out.hasBounds = false;
    setPhantoms(g, ctx, out, out.phantom);
    if (ctx.variator) {
      std::vector<gfx::Point> pts(out.phantom, out.phantom + 4), d;
      ctx.variator->pointDeltas(g, pts, {}, d);
      for (size_t i = 0; i < 4 && i < d.size(); ++i) out.phantom[i] += d[i];
      
    }
    return true;
  }
  int16_t contours = ByteReader(data).i16beAt(0);
  out.xMin = ByteReader(data).i16beAt(2);
  out.yMin = ByteReader(data).i16beAt(4);
  out.xMax = ByteReader(data).i16beAt(6);
  out.yMax = ByteReader(data).i16beAt(8);
  out.hasBounds = true;
  return contours >= 0 ? loadSimple(g, data, ctx, out) : loadComposite(g, data, ctx, out, depth, budget);
}

bool GlyfTable::loadSimple(GlyphId g, ByteSpan data, const GlyfContext& ctx, GlyphOutline& out) const {
  // §Simple Glyph Description: endPtsOfContours[], instructionLength, instructions[], flags[], xCoordinates[],
  // yCoordinates[] (delta-encoded, short vectors with a sign flag).
  ByteReader r(data, 0);
  int contours = r.i16be();
  r.skip(8);
  std::vector<uint16_t> ends(static_cast<size_t>(contours));
  for (int i = 0; i < contours; ++i) {
    ends[i] = r.u16be();
    if (i > 0 && ends[i] < ends[i - 1]) return false;
  }
  if (r.failed()) return false;
  size_t n = contours ? static_cast<size_t>(ends.back()) + 1 : 0;
  r.skip(r.u16be());  // instructions
  if (r.failed() || n > kMaxPoints) return false;
  std::vector<uint8_t> flags(n);
  for (size_t i = 0; i < n;) {
    uint8_t f = r.u8();
    if (r.failed()) return false;
    flags[i++] = f;
    if (f & kRepeat) {
      size_t rep = r.u8();
      while (rep-- > 0 && i < n) flags[i++] = f;
    }
  }
  std::vector<gfx::Point> pts(n + 4);
  int v = 0;
  for (size_t i = 0; i < n; ++i) {
    uint8_t f = flags[i];
    if (f & kXShort) {
      int d = r.u8();
      v += (f & kXSame) ? d : -d;
    } else if (!(f & kXSame)) {
      v += r.i16be();
    }
    pts[i].x = static_cast<float>(v);
  }
  v = 0;
  for (size_t i = 0; i < n; ++i) {
    uint8_t f = flags[i];
    if (f & kYShort) {
      int d = r.u8();
      v += (f & kYSame) ? d : -d;
    } else if (!(f & kYSame)) {
      v += r.i16be();
    }
    pts[i].y = static_cast<float>(v);
  }
  if (r.failed()) return false;

  gfx::Point pp[4];
  setPhantoms(g, ctx, out, pp);
  for (int i = 0; i < 4; ++i) pts[n + i] = pp[i];
  if (ctx.variator) {
    std::vector<gfx::Point> deltas;
    ctx.variator->pointDeltas(g, pts, ends, deltas);
    for (size_t i = 0; i < pts.size() && i < deltas.size(); ++i) pts[i] += deltas[i];
  }
  out.leftShift = pts[n].x;  // pp1 after deltas
  const size_t base = out.points.size();
  if (base + n > kMaxPoints) return false;
  for (size_t i = 0; i < n; ++i) {
    out.points.push_back(pts[i]);
    out.onCurve.push_back(flags[i] & kOnCurve);
  }
  for (uint16_t e : ends) out.ends.push_back(static_cast<uint16_t>(std::min<size_t>(base + e, 0xFFFF)));
  for (int i = 0; i < 4; ++i) out.phantom[i] = pts[n + i];
  return true;
}

bool GlyfTable::loadComposite(GlyphId g, ByteSpan data, const GlyfContext& ctx, GlyphOutline& out, int depth, int& budget) const {
  struct Component {
    uint16_t flags;
    GlyphId glyph;
    int arg1, arg2;
    float xx = 1, yx = 0, xy = 0, yy = 1;
  };
  std::vector<Component> comps;
  ByteReader r(data, 10);
  for (;;) {
    Component c;
    c.flags = r.u16be();
    c.glyph = r.u16be();
    bool words = c.flags & kArgsAreWords, xy = c.flags & kArgsAreXY;
    if (xy) {  // signed offsets
      c.arg1 = words ? r.i16be() : static_cast<int8_t>(r.u8());
      c.arg2 = words ? r.i16be() : static_cast<int8_t>(r.u8());
    } else {  // unsigned point numbers
      c.arg1 = words ? r.u16be() : r.u8();
      c.arg2 = words ? r.u16be() : r.u8();
    }
    if (c.flags & kHaveScale) {
      c.xx = c.yy = static_cast<float>(r.f2dot14());
    } else if (c.flags & kHaveXYScale) {
      c.xx = static_cast<float>(r.f2dot14());
      c.yy = static_cast<float>(r.f2dot14());
    } else if (c.flags & kHave2x2) {
      c.xx = static_cast<float>(r.f2dot14());
      c.yx = static_cast<float>(r.f2dot14());
      c.xy = static_cast<float>(r.f2dot14());
      c.yy = static_cast<float>(r.f2dot14());
    }
    if (r.failed()) return false;
    comps.push_back(c);
    if (!(c.flags & kMoreComponents) || comps.size() >= 1024) break;
  }

  gfx::Point pp[4];
  setPhantoms(g, ctx, out, pp);
  std::vector<gfx::Point> offsetDeltas(comps.size() + 4);
  if (ctx.variator) {  // component offsets are the "points" of a composite glyph, followed by the phantoms
    std::vector<gfx::Point> pts(comps.size() + 4);
    for (size_t i = 0; i < comps.size(); ++i)
      if (comps[i].flags & kArgsAreXY) pts[i] = gfx::Point(static_cast<float>(comps[i].arg1), static_cast<float>(comps[i].arg2));
    for (int i = 0; i < 4; ++i) pts[comps.size() + i] = pp[i];
    ctx.variator->pointDeltas(g, pts, {}, offsetDeltas);
    offsetDeltas.resize(pts.size());
  }
  const GlyphOutline header = out;  // this composite's own bbox/hasBounds survive the child loads
  gfx::Point metrics[4];            // phantoms: this glyph's own, replaced by a USE_MY_METRICS component's
  for (int i = 0; i < 4; ++i) metrics[i] = pp[i] + offsetDeltas[comps.size() + i];
  const size_t outStart = out.points.size();
  for (size_t ci = 0; ci < comps.size(); ++ci) {
    const Component& c = comps[ci];
    GlyphOutline child;
    if (!loadRec(c.glyph, ctx, child, depth + 1, budget)) return false;
    if (c.flags & kUseMyMetrics)
      for (int i = 0; i < 4; ++i) metrics[i] = child.phantom[i];
    for (gfx::Point& p : child.points) p = gfx::Point(c.xx * p.x + c.xy * p.y, c.yx * p.x + c.yy * p.y);
    float dx, dy;
    if (c.flags & kArgsAreXY) {
      dx = static_cast<float>(c.arg1) + offsetDeltas[ci].x;
      dy = static_cast<float>(c.arg2) + offsetDeltas[ci].y;
      if ((c.flags & kScaledOffset) && !(c.flags & kUnscaledOffset)) {
        float sx = c.xx * dx + c.xy * dy, sy = c.yx * dx + c.yy * dy;
        dx = sx;
        dy = sy;
      }
    } else {  // point matching: align child point arg2 with already-placed parent point arg1
      size_t parentIndex = outStart + static_cast<size_t>(c.arg1);
      if (static_cast<size_t>(c.arg1) >= out.points.size() - outStart || static_cast<size_t>(c.arg2) >= child.points.size()) {
        dx = dy = 0;  // invalid match: FreeType leaves the component unmoved
      } else {
        dx = out.points[parentIndex].x - child.points[static_cast<size_t>(c.arg2)].x;
        dy = out.points[parentIndex].y - child.points[static_cast<size_t>(c.arg2)].y;
      }
    }
    const size_t base = out.points.size();
    if (base + child.points.size() > kMaxPoints) return false;
    for (const gfx::Point& p : child.points) out.points.push_back(gfx::Point(p.x + dx, p.y + dy));
    out.onCurve.insert(out.onCurve.end(), child.onCurve.begin(), child.onCurve.end());
    for (uint16_t e : child.ends) out.ends.push_back(static_cast<uint16_t>(std::min<size_t>(base + e, 0xFFFF)));
  }
  out.xMin = header.xMin;
  out.yMin = header.yMin;
  out.xMax = header.xMax;
  out.yMax = header.yMax;
  out.hasBounds = true;
  for (int i = 0; i < 4; ++i) out.phantom[i] = metrics[i];
  return true;
}

void GlyfTable::toPath(const GlyphOutline& o, gfx::Path& path) {
  // Quadratic contour decomposition (FreeType FT_Outline_Decompose): two consecutive off-curve points imply an
  // on-curve midpoint; a contour starting off-curve begins at its last point if that is on-curve, else at the
  // midpoint of first and last.
  size_t first = 0;
  for (uint16_t endIdx : o.ends) {
    size_t end = endIdx;
    if (end < first || end >= o.points.size()) break;
    size_t n = end - first + 1;
    const gfx::Point* p = &o.points[first];
    const uint8_t* on = &o.onCurve[first];
    first = end + 1;
    if (n < 2) continue;  // a lone point draws nothing
    gfx::Point start;
    size_t begin = 0, count = n;
    if (on[0]) {
      start = p[0];
      begin = 1;
    } else if (on[n - 1]) {
      start = p[n - 1];
      count = n - 1;
    } else {
      start = gfx::Point((p[0].x + p[n - 1].x) / 2, (p[0].y + p[n - 1].y) / 2);
    }
    path.moveTo(start);
    gfx::Point ctrl;
    bool haveCtrl = false;
    for (size_t i = begin; i < count; ++i) {
      if (on[i]) {
        if (haveCtrl) path.quadTo(ctrl, p[i]);
        else path.lineTo(p[i]);
        haveCtrl = false;
      } else {
        if (haveCtrl) path.quadTo(ctrl, gfx::Point((ctrl.x + p[i].x) / 2, (ctrl.y + p[i].y) / 2));
        ctrl = p[i];
        haveCtrl = true;
      }
    }
    if (haveCtrl) path.quadTo(ctrl, start);
    path.close();
  }
}

}  // namespace web::fonts::opentype
