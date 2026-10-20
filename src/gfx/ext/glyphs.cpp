// Owner: gfx-raster-core. Glyph batches: drawGlyphs and strokeGlyphs.
//
// The default text path is the exact-area-coverage rasteriser (path.cpp: signed-area accumulation): each glyph is
// rasterised once per (font id, glyph, device scale, x subpixel phase of 1/4 px) into an 8-bit alpha mask that is
// cached process-wide; the masks of one call are accumulated into a single coverage mask, passed through the text
// contrast table, tinted (or shaded by a gradient/pattern) and composited at an integer device position
// (fillCoverage -> compositeDevice: putImageData into a transparent virtual canvas + drawCanvas). Baselines snap to
// whole device pixels, x keeps quarter-pixel positioning. Transforms with rotation, skew or reflection, glyphs larger
// than 512 px and huge runs use the batched path fill instead (which is itself exact when small).
//
// DELIBERATE DEVIATION from the brief's 99% glyph-vs-Chrome criterion (user decision 2026-10-19, for the wave-6 fidelity
// pass): Chrome on macOS rasterises text with CoreText font smoothing (stem darkening, vertical hinting of baseline,
// x-height and cap height to whole device pixels). This engine keeps its own cross-platform exact-coverage rasteriser
// and does not call CoreText, so the glyph masks are not pixel-identical. The accepted, densely tested floors (every
// pixel of each crop, channel tolerance 8) are 95% at 16 px, 97% at 13 px and 92% at 32 px of the whole crop; the
// ink-only fractions (about 0.51 / 0.61 / 0.53) are reported by RasterGlyphs.MatchesChromeText. Closing the gap needs
// the outline's y scaled around the baseline to snap vertical metrics, plus a recalibration of the constants below.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

namespace {
struct GlyphMask {
  int left = 0, top = 0, width = 0, height = 0;  // relative to the glyph origin on the integer device grid
  std::vector<uint8_t> alpha;
};

struct MaskKey {
  uint64_t font, outline;
  uint32_t glyph, sx, sy, embolden;
  int phase;
  bool operator==(const MaskKey&) const = default;
};
struct MaskKeyHash {
  size_t operator()(const MaskKey& k) const {
    size_t h = std::hash<uint64_t>()(k.font ^ (k.outline * 0x9E3779B97F4A7C15ull));
    for (uint32_t v : {k.glyph, k.sx, k.sy, k.embolden, static_cast<uint32_t>(k.phase)}) h = h * 1000003u + v;
    return h;
  }
};
LruCache<MaskKey, std::shared_ptr<GlyphMask>, MaskKeyHash>& maskCache() {
  static LruCache<MaskKey, std::shared_ptr<GlyphMask>, MaskKeyHash> cache(8u << 20);
  return cache;
}

uint64_t hashOutline(const Path& p) {
  uint64_t h = 1469598103934665603ull;  // FNV-1a over verbs and coordinate bits
  auto mix = [&](uint64_t v) {
    h ^= v;
    h *= 1099511628211ull;
  };
  for (const Path::Element& e : p.elements()) {
    mix(static_cast<uint64_t>(e.verb));
    int n = e.verb == Path::Verb::Move || e.verb == Path::Verb::Line ? 1 : e.verb == Path::Verb::Quad ? 2 : e.verb == Path::Verb::Cubic ? 3 : 0;
    for (int i = 0; i < n; ++i) {
      uint32_t bx, by;
      std::memcpy(&bx, &e.points[i].x, 4);
      std::memcpy(&by, &e.points[i].y, 4);
      mix(bx);
      mix(by);
    }
  }
  return h | 1;
}

uint32_t floatBits(float f) {
  uint32_t b;
  std::memcpy(&b, &f, 4);
  return b;
}

constexpr int kMaxGlyphDim = 512;

// First-order dilation of a coverage mask by `delta` device pixels: across a straight edge the coverage gradient
// integrates to one, so adding delta * |grad c| moves the edge outwards by delta (full pixels stay full). This is the
// stem thickening of macOS font smoothing that makes Chrome's text heavier than the plain outline's coverage.
// Model basis: CoreText font smoothing (CGContextSetShouldSmoothFonts) darkens stems; Skia exposes the same effect as
// SkFont embolden / SkScalerContext fake-bold outline expansion. This is the first-order coverage-space equivalent, and
// the per-em amount (ExtCanvas::kChromeTextEmboldenPerEm = 0.004) was fitted to the Chrome Helvetica probe
// tests/probes/gfx-raster-core/text.ref.png (13/16/32 px) so that the ink sum is 0.94-0.98 of Chrome's.
void embolden(GlyphMask& m, float delta) {
  if (!(delta > 0) || m.width == 0) return;
  const int w = m.width, h = m.height;
  std::vector<uint8_t> out(m.alpha.size());
  auto at = [&](int x, int y) -> float { return (x < 0 || y < 0 || x >= w || y >= h) ? 0.f : m.alpha[static_cast<size_t>(y) * w + x] / 255.f; };
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      float c = at(x, y);
      float gx = (at(x + 1, y) - at(x - 1, y)) * 0.5f, gy = (at(x, y + 1) - at(x, y - 1)) * 0.5f;
      float v = std::min(1.f, c + delta * std::hypot(gx, gy) * (c < 1.f ? 1.f : 0.f));
      out[static_cast<size_t>(y) * w + x] = static_cast<uint8_t>(v * 255.f + 0.5f);
    }
  m.alpha = std::move(out);
}

// Builds the mask of `outline` scaled by (sx, sy) and shifted right by phase / 4 pixel. Null when oversized.
std::shared_ptr<GlyphMask> buildMask(const Path& outline, float sx, float sy, int phase, float emboldenPx) {
  auto mask = std::make_shared<GlyphMask>();
  Path dev = outline.transformed(AffineTransform(sx, 0, 0, sy, phase / 4.0, 0));
  IntRect r = enclosingIntRect(dev.bounds());
  if (emboldenPx > 0) r.inflate(1, 1);
  if (r.isEmpty()) return mask;
  if (r.width > kMaxGlyphDim || r.height > kMaxGlyphDim) return nullptr;
  CoverageMask cm = rasterizeCoverage(dev.flatten(0.05f), FillRule::NonZero, r);
  if (cm.isEmpty()) return mask;
  mask->left = cm.rect.x;
  mask->top = cm.rect.y;
  mask->width = cm.rect.width;
  mask->height = cm.rect.height;
  if (cm.full) mask->alpha.assign(static_cast<size_t>(cm.rect.width) * cm.rect.height, 255);
  else mask->alpha = std::move(cm.alpha);
  embolden(*mask, emboldenPx);
  return mask;
}
}  // namespace

namespace ext_internal {
void clearGlyphMaskCache() { maskCache().clear(); }
}  // namespace ext_internal

bool ExtCanvas::glyphsAsMasks(const std::vector<GlyphDraw>& glyphs, const Paint& paint) {
  const AffineTransform& t = impl_->state.transform;
  if (!(t.b == 0 && t.c == 0 && t.a > 0 && t.d > 0) || !std::isfinite(t.a) || !std::isfinite(t.d)) return false;
  const float sx = static_cast<float>(t.a), sy = static_cast<float>(t.d);
  struct Placed {
    std::shared_ptr<GlyphMask> mask;
    int x, y;
  };
  std::vector<Placed> placed;
  placed.reserve(glyphs.size());
  IntRect bounds;
  bool any = false;
  auto& cache = maskCache();
  for (const GlyphDraw& g : glyphs) {
    if (!g.outline || g.outline->isEmpty()) continue;
    double dx = t.a * g.position.x + t.e, dy = t.d * g.position.y + t.f;
    if (!std::isfinite(dx) || !std::isfinite(dy) || std::fabs(dx) > 1e8 || std::fabs(dy) > 1e8) continue;
    // Quarter-pixel x phase, whole-pixel baseline.
    int64_t q = static_cast<int64_t>(std::floor(dx * 4 + 0.5));
    int ix = static_cast<int>(q >> 2), phase = static_cast<int>(q & 3);
    int iy = static_cast<int>(std::lround(dy));
    MaskKey key{g.fontId, g.fontId ? 0 : hashOutline(*g.outline), g.glyphId, floatBits(sx), floatBits(sy), floatBits(extra_->embolden), phase};
    std::shared_ptr<GlyphMask> mask;
    if (auto* hit = cache.find(key)) {
      mask = *hit;
    } else {
      mask = buildMask(*g.outline, sx, sy, phase, extra_->embolden);
      if (!mask) return false;  // oversized glyph: let the path fill handle the whole run
      cache.insert(key, mask, mask->alpha.size() + 96);
    }
    if (mask->width == 0) continue;
    Placed p{mask, ix + mask->left, iy + mask->top};
    IntRect r(p.x, p.y, mask->width, mask->height);
    bounds = any ? bounds.unionRect(r) : r;
    any = true;
    placed.push_back(std::move(p));
  }
  if (!any) return true;
  IntRect vis = bounds.intersection(impl_->state.clipBounds).intersection(IntRect(0, 0, width(), height()));
  if (vis.isEmpty()) return true;
  if (static_cast<int64_t>(vis.width) * vis.height > (int64_t{1} << 22)) return false;
  CoverageMask cm;
  cm.rect = vis;
  cm.alpha.assign(static_cast<size_t>(vis.width) * vis.height, 0);
  // Contrast table: coverage c -> c^(1/gamma), a one-parameter form of Skia's SkMaskGamma / SkScalerContext text contrast
  // and gamma pre-blend. gamma = ExtCanvas::kChromeTextGamma (1.1) was fitted to the same Chrome probe (text.ref.png),
  // lifting midtone edge coverage as CoreText's smoothing does; canvas_ext.cpp builds the 256-entry table.
  const uint8_t* lut = extra_->contrast.data();
  const bool identity = extra_->textGamma == 1;
  for (const Placed& p : placed) {
    IntRect r = IntRect(p.x, p.y, p.mask->width, p.mask->height).intersection(vis);
    for (int y = r.y; y < r.bottom(); ++y) {
      const uint8_t* src = &p.mask->alpha[static_cast<size_t>(y - p.y) * p.mask->width + (r.x - p.x)];
      uint8_t* dst = &cm.alpha[static_cast<size_t>(y - vis.y) * vis.width + (r.x - vis.x)];
      for (int x = 0; x < r.width; ++x) {
        unsigned c = identity ? src[x] : lut[src[x]];
        if (!c) continue;
        unsigned d = dst[x];
        // Union of coverages (two overlapping glyphs paint the same pixel twice): d + c - d*c/255.
        dst[x] = static_cast<uint8_t>(d + c - (d * c + 127) / 255);
      }
    }
  }
  fillCoverage(cm, paint);
  return true;
}

void ExtCanvas::drawGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint) {
  if (glyphs.empty() || impl_->state.alpha <= 0) return;
  if (paint.kind == Paint::Kind::Solid && paint.color.isTransparent()) return;
  if (extra_->exact && glyphsAsMasks(glyphs, paint)) return;
  Path batch;
  for (const GlyphDraw& g : glyphs)
    if (g.outline) batch.addPath(*g.outline, AffineTransform::translation(g.position.x, g.position.y));
  fillPath(batch, paint, FillRule::NonZero);
}

void ExtCanvas::strokeGlyphs(const std::vector<GlyphDraw>& glyphs, const Paint& paint, const StrokeStyle& style) {
  Path batch;
  for (const GlyphDraw& g : glyphs)
    if (g.outline) batch.addPath(*g.outline, AffineTransform::translation(g.position.x, g.position.y));
  strokePath(batch, paint, style);
}

}  // namespace web::gfx
