// Owner: gfx-effects-layers. Blur, CSS filter functions, box shadows and path shadows.
//
// Specifications:
//   Filter Effects Module Level 1: section 8.1 (filter functions and their feColorMatrix / feComponentTransfer
//   equivalents), section 9 (feGaussianBlur box-blur approximation, edge modes), drop-shadow().
//   CSS Backgrounds and Borders 3 section 7 (box-shadow: shadow shape, spread, inset, the clip that keeps an outer
//   shadow out of the border box); CSS Text Decoration 3 (text-shadow).
//   Blur sigma per feature (docs/design/paint.md section 4, corrected by Chrome's pixels): box-shadow and text-shadow
//   radius r give sigma r / 2, `filter: blur(L)` gives sigma L, and drop-shadow()'s blur length is also the standard
//   deviation (Filter Effects 1), not r / 2 as the paint.md table says. Callers pass sigmas (Shadow::blurSigma,
//   FilterOp::amount).
//
// Everything here uses only cpp_canvas' public API (virtual canvases, fill, getImageData, putImageData, drawCanvas), so
// the native and emscripten backends render the same pixels. Shared helpers for layers.cpp live in `effects_detail`.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <list>
#include <unordered_map>

#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {
namespace effects_detail {

namespace {

constexpr float kMaxSigma = 256;                // bounds the work area (Skia clamps mask-blur sigma at 135); device px
constexpr int64_t kMaxMaskPixels = 1 << 26;     // 256 MB of RGBA; larger work areas are refused, never allocated
constexpr int64_t kMaxCachedPixels = 1 << 20;   // masks up to this many pixels are cached

float sanitizeSigma(float s) { return std::isfinite(s) ? std::clamp(s, 0.f, kMaxSigma) : 0.f; }

int64_t area(const IntRect& r) { return r.isEmpty() ? 0 : static_cast<int64_t>(r.width) * r.height; }

// --- blur ------------------------------------------------------------------------------------------------------------

// Source index for sample k of an n-sample line under the given edge mode; -1 means transparent black.
int mapIndex(int64_t k, int n, EdgeMode edge) {
  if (k >= 0 && k < n) return static_cast<int>(k);
  switch (edge) {
    case EdgeMode::None: return -1;
    case EdgeMode::Duplicate: return k < 0 ? 0 : n - 1;
    case EdgeMode::Mirror: {  // reflect about the pixel edge: a b c | c b a (Skia SkTileMode::kMirror)
      int64_t m = k % (2 * static_cast<int64_t>(n));
      if (m < 0) m += 2 * static_cast<int64_t>(n);
      return static_cast<int>(m < n ? m : 2 * n - 1 - m);
    }
    case EdgeMode::Wrap: {
      int64_t m = k % n;
      return static_cast<int>(m < 0 ? m + n : m);
    }
  }
  return -1;
}

// Copies `line` (n samples of C floats) into `out` with padL samples before and padR after, extended per `edge`.
void fillPadded(const float* line, int n, int C, int padL, int padR, EdgeMode edge, std::vector<float>& out) {
  out.assign(static_cast<size_t>(n + padL + padR) * C, 0.f);
  std::memcpy(&out[static_cast<size_t>(padL) * C], line, sizeof(float) * n * C);
  for (int j = 0; j < padL; ++j) {
    int src = mapIndex(static_cast<int64_t>(j) - padL, n, edge);
    if (src >= 0) std::memcpy(&out[static_cast<size_t>(j) * C], line + static_cast<size_t>(src) * C, sizeof(float) * C);
  }
  for (int j = 0; j < padR; ++j) {
    int src = mapIndex(static_cast<int64_t>(n) + j, n, edge);
    if (src >= 0) std::memcpy(&out[static_cast<size_t>(padL + n + j) * C], line + static_cast<size_t>(src) * C, sizeof(float) * C);
  }
}

// One box blur of window [i - left, i + right] over a line (Filter Effects 1 section 9, feGaussianBlur).
void boxPass(float* line, int n, int C, int left, int right, EdgeMode edge, std::vector<float>& padded) {
  fillPadded(line, n, C, left, right, edge, padded);
  const int d = left + right + 1;
  double sum[4] = {0, 0, 0, 0};
  for (int t = 0; t < d; ++t)
    for (int c = 0; c < C; ++c) sum[c] += padded[static_cast<size_t>(t) * C + c];
  const double inv = 1.0 / d;
  for (int i = 0; i < n; ++i) {
    for (int c = 0; c < C; ++c) line[static_cast<size_t>(i) * C + c] = static_cast<float>(sum[c] * inv);
    if (i + 1 < n)
      for (int c = 0; c < C; ++c)
        sum[c] += static_cast<double>(padded[static_cast<size_t>(i + d) * C + c]) - padded[static_cast<size_t>(i) * C + c];
  }
}

// True separable Gaussian, kernel truncated at 3 sigma (used below sigma 2 where the box approximation is poor).
void gaussianPass(float* line, int n, int C, float sigma, EdgeMode edge, std::vector<float>& padded) {
  const int r = std::max(1, static_cast<int>(std::ceil(3 * sigma)));
  std::vector<float> w(2 * r + 1);
  float total = 0;
  for (int k = -r; k <= r; ++k) {
    w[k + r] = std::exp(-0.5f * k * k / (sigma * sigma));
    total += w[k + r];
  }
  for (float& v : w) v /= total;
  fillPadded(line, n, C, r, r, edge, padded);
  for (int i = 0; i < n; ++i) {
    float acc[4] = {0, 0, 0, 0};
    for (int k = 0; k <= 2 * r; ++k)
      for (int c = 0; c < C; ++c) acc[c] += w[k] * padded[static_cast<size_t>(i + k) * C + c];
    for (int c = 0; c < C; ++c) line[static_cast<size_t>(i) * C + c] = acc[c];
  }
}

// Blur flavours. Skia (hence Chrome) blurs images (`filter: blur()`, drop-shadow(), backdrop-filter) with the three-box
// approximation at every sigma (measured: sigma 1 gives the kernel [1 3 4 3 1] / 12), but blurs shadow masks below
// sigma 2 with a true Gaussian kernel (SkMaskBlurFilter), so `Flavor::Mask` keeps the Gaussian there.
enum class Flavor { Image, Mask };

void blurLine(float* line, int n, int C, float sigma, EdgeMode edge, Flavor flavor, std::vector<float>& padded) {
  // d = floor(s * 3 * sqrt(2 pi) / 4 + 0.5); odd d: three centred boxes; even d: two offset boxes of size d and a
  // centred box of size d + 1 (Filter Effects 1 section 9).
  int d = static_cast<int>(std::floor(sigma * 3.f * std::sqrt(2.f * 3.14159265358979f) / 4.f + 0.5f));
  if (d <= 1 || (flavor == Flavor::Mask && sigma < 2)) {  // a one pixel box is the identity: use the Gaussian instead
    gaussianPass(line, n, C, sigma, edge, padded);
    return;
  }
  if (d % 2 == 1) {
    for (int p = 0; p < 3; ++p) boxPass(line, n, C, d / 2, d / 2, edge, padded);
  } else {
    boxPass(line, n, C, d / 2, d / 2 - 1, edge, padded);
    boxPass(line, n, C, d / 2 - 1, d / 2, edge, padded);
    boxPass(line, n, C, d / 2, d / 2, edge, padded);
  }
}

// Blurs an interleaved w*h image of C channels in place (premultiplied for colour).
void blurImage(std::vector<float>& px, int w, int h, int C, float sx, float sy, EdgeMode edge, Flavor flavor) {
  if (w <= 0 || h <= 0) return;
  std::vector<float> padded;
  if (sx >= 0.05f) {
    for (int y = 0; y < h; ++y) blurLine(&px[static_cast<size_t>(y) * w * C], w, C, sx, edge, flavor, padded);
  }
  if (sy >= 0.05f) {
    std::vector<float> col(static_cast<size_t>(h) * C);
    for (int x = 0; x < w; ++x) {
      for (int y = 0; y < h; ++y) std::memcpy(&col[static_cast<size_t>(y) * C], &px[(static_cast<size_t>(y) * w + x) * C], sizeof(float) * C);
      blurLine(col.data(), h, C, sy, edge, flavor, padded);
      for (int y = 0; y < h; ++y) std::memcpy(&px[(static_cast<size_t>(y) * w + x) * C], &col[static_cast<size_t>(y) * C], sizeof(float) * C);
    }
  }
}

std::vector<float> toPremultipliedFloat(const Bitmap& b) {
  std::vector<float> out(static_cast<size_t>(b.width()) * b.height() * 4);
  const uint8_t* s = b.data();
  for (size_t i = 0; i < out.size(); i += 4) {
    float a = s[i + 3] / 255.f;
    out[i] = s[i] / 255.f * a;
    out[i + 1] = s[i + 1] / 255.f * a;
    out[i + 2] = s[i + 2] / 255.f * a;
    out[i + 3] = a;
  }
  return out;
}

void fromPremultipliedFloat(const std::vector<float>& px, Bitmap& b) {
  uint8_t* d = b.data();
  for (size_t i = 0; i + 4 <= px.size(); i += 4) {
    float a = std::clamp(px[i + 3], 0.f, 1.f);
    int a8 = static_cast<int>(a * 255.f + 0.5f);
    if (a8 == 0) {
      d[i] = d[i + 1] = d[i + 2] = d[i + 3] = 0;
      continue;
    }
    for (int c = 0; c < 3; ++c) d[i + c] = static_cast<uint8_t>(std::clamp(px[i + c] / a * 255.f + 0.5f, 0.f, 255.f));
    d[i + 3] = static_cast<uint8_t>(a8);
  }
}

void blurBitmap(Bitmap& bitmap, float sx, float sy, EdgeMode edge) {
  sx = sanitizeSigma(sx);
  sy = sanitizeSigma(sy);
  if (bitmap.isEmpty() || (sx < 0.05f && sy < 0.05f)) return;
  if (area(IntRect(0, 0, bitmap.width(), bitmap.height())) > kMaxMaskPixels) return;
  std::vector<float> px = toPremultipliedFloat(bitmap);
  blurImage(px, bitmap.width(), bitmap.height(), 4, sx, sy, edge, Flavor::Image);
  fromPremultipliedFloat(px, bitmap);
}

// --- coverage masks ---------------------------------------------------------------------------------------------------

// Coverage (0..1) of `devicePath` over `region` (device px), anti-aliased by cpp_canvas' rasteriser.
std::vector<float> rasterizeCoverage(const Path& devicePath, FillRule rule, const IntRect& region) {
  std::vector<float> plane(static_cast<size_t>(std::max<int64_t>(0, area(region))), 0.f);
  if (plane.empty() || area(region) > kMaxMaskPixels || devicePath.isEmpty()) return plane;
  ::Canvas canvas = ::Canvas::createVirtual(region.width, region.height);
  canvas.setFillStyle(::Color{255, 255, 255, 255});
  canvas.setTransform(1, 0, 0, 1, -static_cast<float>(region.x), -static_cast<float>(region.y));
  ::Path2D p = devicePath.toPath2D();
  canvas.fill(p, rule == FillRule::EvenOdd ? "evenodd" : "nonzero");
  std::vector<uint8_t> px = canvas.getImageData(0, 0, region.width, region.height);
  for (size_t i = 0; i < plane.size() && i * 4 + 3 < px.size(); ++i) plane[i] = px[i * 4 + 3] / 255.f;
  return plane;
}

// Exact area coverage of an axis-aligned rectangle (device px) over `region`.
std::vector<float> rectCoverage(const Rect& r, const IntRect& region) {
  std::vector<float> plane(static_cast<size_t>(std::max<int64_t>(0, area(region))), 0.f);
  if (plane.empty() || area(region) > kMaxMaskPixels) return plane;
  std::vector<float> cx(region.width), cy(region.height);
  for (int x = 0; x < region.width; ++x)
    cx[x] = std::clamp(std::min(r.right(), region.x + x + 1.f) - std::max(r.x, static_cast<float>(region.x + x)), 0.f, 1.f);
  for (int y = 0; y < region.height; ++y)
    cy[y] = std::clamp(std::min(r.bottom(), region.y + y + 1.f) - std::max(r.y, static_cast<float>(region.y + y)), 0.f, 1.f);
  for (int y = 0; y < region.height; ++y)
    for (int x = 0; x < region.width; ++x) plane[static_cast<size_t>(y) * region.width + x] = cx[x] * cy[y];
  return plane;
}

// Skia's analytic rectangle blur (SkBlurMask::BlurRect): the exact rectangle convolved with the cubic B-spline that Skia
// uses for the Gaussian (three unit boxes, support +-3 sigma). `d` is the distance of a pixel centre inside an edge.
// Skia's profile table is 255 for the pixels at least half its length (ceil(6 sigma) / 2) deep, which makes the first
// pixel inside a sigma-0.5 edge fully opaque.
float rectEdgeResponse(float d, float sigma, int center) {
  if (d >= static_cast<float>(center) - 0.5f) return 1.f;
  const float x = d / (2 * sigma);
  if (x > 1.5f) return 1.f;
  if (x < -1.5f) return 0.f;
  const float x2 = x * x, x3 = x2 * x;
  float g;  // integral of the cubic from x to infinity
  if (x > 0.5f) g = 0.5625f - (x3 / 6.f - 0.75f * x2 + 1.125f * x);
  else if (x > -0.5f) g = 0.5f - (0.75f * x - x3 / 3.f);
  else g = 0.4375f + (-x3 / 6.f - 0.75f * x2 - 1.125f * x);
  return 1.f - g;
}

// Skia evaluates the profile table only when the rectangle is at least as wide as the table (ceil(6 sigma)) on every
// blurred axis; narrower rectangles take a different branch that Chrome's pixels show to behave like the three-box blur
// (measured at sigma 30 on a 100 px square), so they go through the generic mask blur instead.
bool analyticRectApplies(const Rect& r, float sx, float sy) {
  return (sx < 0.05f || r.width >= std::ceil(6 * sx)) && (sy < 0.05f || r.height >= std::ceil(6 * sy));
}

std::vector<float> axisProfile(float lo, float hi, int origin, int n, float sigma) {
  std::vector<float> out(n);
  const int center = static_cast<int>(std::ceil(6 * sigma)) >> 1;
  for (int i = 0; i < n; ++i) {
    const float c = origin + i + 0.5f;
    out[i] = std::clamp(rectEdgeResponse(c - lo, sigma, center) + rectEdgeResponse(hi - c, sigma, center) - 1.f, 0.f, 1.f);
  }
  return out;
}

std::vector<float> blurredRect(const Rect& r, const IntRect& region, float sx, float sy) {
  std::vector<float> plane(static_cast<size_t>(std::max<int64_t>(0, area(region))));
  if (plane.empty() || area(region) > kMaxMaskPixels) return plane;
  std::vector<float> px = sx >= 0.05f ? axisProfile(r.x, r.right(), region.x, region.width, sx) : std::vector<float>();
  std::vector<float> py = sy >= 0.05f ? axisProfile(r.y, r.bottom(), region.y, region.height, sy) : std::vector<float>();
  if (px.empty() || py.empty()) {  // one axis unblurred: exact coverage on that axis
    std::vector<float> ex = rectCoverage(Rect(r.x, 0, r.width, 1), IntRect(region.x, 0, region.width, 1));
    std::vector<float> ey = rectCoverage(Rect(0, r.y, 1, r.height), IntRect(0, region.y, 1, region.height));
    if (px.empty()) px = ex;
    if (py.empty()) py = ey;
  }
  for (int y = 0; y < region.height; ++y)
    for (int x = 0; x < region.width; ++x) plane[static_cast<size_t>(y) * region.width + x] = px[x] * py[y];
  return plane;
}

// One shadow mask to render: the fill of `path` (or an exact rect), optionally inverted, then blurred.
struct MaskJob {
  Path path;                      // device space
  FillRule rule = FillRule::NonZero;
  std::optional<Rect> rect;       // exact fast path for axis-aligned rectangles
  bool invert = false;            // inset shadows blur the area outside the hole
  float sx = 0, sy = 0;
  EdgeMode edge = EdgeMode::None;
  IntRect region;
};

struct CacheEntry {
  size_t hash;
  std::vector<int32_t> key;
  int width, height;
  std::vector<uint8_t> alpha;
};
using MaskCache = std::list<CacheEntry>;

MaskCache& maskCache() {
  static thread_local MaskCache cache;
  return cache;
}

std::vector<int32_t> maskKey(const MaskJob& job) {
  std::vector<int32_t> key;
  auto q = [&](float v) { key.push_back(static_cast<int32_t>(std::lround(std::clamp(v, -1e6f, 1e6f) * 16.f))); };
  key.push_back(static_cast<int32_t>(job.rule));
  key.push_back(job.invert);
  key.push_back(static_cast<int32_t>(job.edge));
  key.push_back(job.region.width);
  key.push_back(job.region.height);
  q(job.sx);
  q(job.sy);
  const float ox = static_cast<float>(job.region.x), oy = static_cast<float>(job.region.y);
  if (job.rect) {
    key.push_back(-1);
    q(job.rect->x - ox);
    q(job.rect->y - oy);
    q(job.rect->width);
    q(job.rect->height);
    return key;
  }
  for (const Path::Element& e : job.path.elements()) {
    key.push_back(static_cast<int32_t>(e.verb));
    int n = e.verb == Path::Verb::Cubic ? 3 : e.verb == Path::Verb::Quad ? 2 : e.verb == Path::Verb::Close ? 0 : 1;
    for (int i = 0; i < n; ++i) {
      q(e.points[i].x - ox);
      q(e.points[i].y - oy);
    }
  }
  return key;
}

// Renders (or fetches from the cache) the blurred alpha plane of a job: region.width * region.height bytes.
std::shared_ptr<const std::vector<uint8_t>> renderMask(const MaskJob& job) {
  const bool cacheable = area(job.region) <= kMaxCachedPixels;
  std::vector<int32_t> key;
  size_t hash = 0;
  if (cacheable) {
    key = maskKey(job);
    for (int32_t v : key) hash = hash * 1000003u ^ static_cast<size_t>(static_cast<uint32_t>(v));
    MaskCache& cache = maskCache();
    for (auto it = cache.begin(); it != cache.end(); ++it) {
      if (it->hash == hash && it->key == key) {
        cache.splice(cache.begin(), cache, it);  // most recently used first
        return std::make_shared<const std::vector<uint8_t>>(it->alpha);
      }
    }
  }
  std::vector<float> plane;
  if (job.rect && !job.invert && (job.sx >= 0.05f || job.sy >= 0.05f) && analyticRectApplies(*job.rect, job.sx, job.sy)) {
    plane = blurredRect(*job.rect, job.region, job.sx, job.sy);
  } else {
    plane = job.rect ? rectCoverage(*job.rect, job.region) : rasterizeCoverage(job.path, job.rule, job.region);
    if (job.invert)
      for (float& v : plane) v = 1.f - v;
    blurImage(plane, job.region.width, job.region.height, 1, job.sx, job.sy, job.edge, Flavor::Mask);
  }
  auto alpha = std::make_shared<std::vector<uint8_t>>(plane.size());
  for (size_t i = 0; i < plane.size(); ++i) (*alpha)[i] = static_cast<uint8_t>(std::clamp(plane[i], 0.f, 1.f) * 255.f + 0.5f);
  if (cacheable) {
    MaskCache& cache = maskCache();
    cache.push_front(CacheEntry{hash, std::move(key), job.region.width, job.region.height, *alpha});
    int64_t total = 0;
    for (const CacheEntry& e : cache) total += static_cast<int64_t>(e.alpha.size());
    while (cache.size() > 32 || (total > (8 << 20) && cache.size() > 1)) {
      total -= static_cast<int64_t>(cache.back().alpha.size());
      cache.pop_back();
    }
  }
  return alpha;
}

// Composites `bitmap` at device position (x, y) source-over through the target's clip with the given alpha.
void blitBitmap(::Canvas& target, const Bitmap& bitmap, int x, int y, float alpha) {
  if (bitmap.isEmpty() || alpha <= 0) return;
  ::Canvas src = ::Canvas::createVirtual(bitmap.width(), bitmap.height());
  src.putImageData(bitmap.bytes(), bitmap.width(), bitmap.height(), 0, 0);
  target.save();
  target.resetTransform();
  target.setGlobalAlpha(alpha);
  target.drawCanvas(src, static_cast<float>(x), static_cast<float>(y));
  target.restore();
}

// Tints the alpha plane `alpha` (region `plane`) with `color`, cropped to `visible` (inside `plane`).
RefPtr<Bitmap> tintPlane(const std::vector<uint8_t>& alpha, const IntRect& plane, const IntRect& visible, Color color) {
  auto out = makeRef<Bitmap>(visible.width, visible.height);
  const uint8_t r = color.r8(), g = color.g8(), b = color.b8();
  const float ca = std::clamp(color.a, 0.f, 1.f);
  for (int y = 0; y < visible.height; ++y) {
    const uint8_t* s = &alpha[static_cast<size_t>(visible.y - plane.y + y) * plane.width + (visible.x - plane.x)];
    uint8_t* d = out->row(y);
    for (int x = 0; x < visible.width; ++x, d += 4) {
      int a = static_cast<int>(s[x] * ca + 0.5f);
      if (a == 0) continue;
      d[0] = r;
      d[1] = g;
      d[2] = b;
      d[3] = static_cast<uint8_t>(a);
    }
  }
  return out;
}

IntRect safeEnclosing(const Rect& r) {
  auto c = [](float v) { return std::isfinite(v) ? std::clamp(v, -1e8f, 1e8f) : 0.f; };
  return enclosingIntRect(Rect::fromEdges(c(r.x), c(r.y), c(r.right()), c(r.bottom())));
}

// --- CSS filter functions --------------------------------------------------------------------------------------------

// out = clamp(M * rgb + o) on straight colour; the per-channel functions (brightness, contrast, invert) are diagonal M.
struct ColorXform {
  float m[9];
  float o[3] = {0, 0, 0};
  float alpha = 1;
};

ColorXform diagonal(float s, float o) { return ColorXform{{s, 0, 0, 0, s, 0, 0, 0, s}, {o, o, o}, 1}; }

// Filter Effects 1 section 8.1 / feColorMatrix shorthand matrices.
bool xformFor(const FilterOp& op, ColorXform& x) {
  float a = std::isfinite(op.amount) ? op.amount : 0.f;
  const float unit = std::clamp(a, 0.f, 1.f);
  const float pos = std::max(a, 0.f);
  switch (op.kind) {
    case FilterOp::Kind::Brightness: x = diagonal(pos, 0); return true;
    case FilterOp::Kind::Contrast: x = diagonal(pos, 0.5f - 0.5f * pos); return true;
    case FilterOp::Kind::Invert: x = diagonal(1 - 2 * unit, unit); return true;
    case FilterOp::Kind::Opacity: x = diagonal(1, 0); x.alpha = unit; return true;
    case FilterOp::Kind::Grayscale: {
      const float s = 1 - unit;
      x = ColorXform{{0.2126f + 0.7874f * s, 0.7152f - 0.7152f * s, 0.0722f - 0.0722f * s,
                      0.2126f - 0.2126f * s, 0.7152f + 0.2848f * s, 0.0722f - 0.0722f * s,
                      0.2126f - 0.2126f * s, 0.7152f - 0.7152f * s, 0.0722f + 0.9278f * s}};
      return true;
    }
    case FilterOp::Kind::Sepia: {
      const float s = 1 - unit;
      x = ColorXform{{0.393f + 0.607f * s, 0.769f - 0.769f * s, 0.189f - 0.189f * s,
                      0.349f - 0.349f * s, 0.686f + 0.314f * s, 0.168f - 0.168f * s,
                      0.272f - 0.272f * s, 0.534f - 0.534f * s, 0.131f + 0.869f * s}};
      return true;
    }
    case FilterOp::Kind::Saturate: {
      const float s = pos;
      x = ColorXform{{0.213f + 0.787f * s, 0.715f - 0.715f * s, 0.072f - 0.072f * s,
                      0.213f - 0.213f * s, 0.715f + 0.285f * s, 0.072f - 0.072f * s,
                      0.213f - 0.213f * s, 0.715f - 0.715f * s, 0.072f + 0.928f * s}};
      return true;
    }
    case FilterOp::Kind::HueRotate: {
      const float c = std::cos(a), s = std::sin(a);
      x = ColorXform{{0.213f + c * 0.787f - s * 0.213f, 0.715f - c * 0.715f - s * 0.715f, 0.072f - c * 0.072f + s * 0.928f,
                      0.213f - c * 0.213f + s * 0.143f, 0.715f + c * 0.285f + s * 0.140f, 0.072f - c * 0.072f - s * 0.283f,
                      0.213f - c * 0.213f - s * 0.787f, 0.715f - c * 0.715f + s * 0.715f, 0.072f + c * 0.928f + s * 0.072f}};
      return true;
    }
    default: return false;
  }
}

void applyXform(Bitmap& bitmap, const ColorXform& x) {
  const size_t n = static_cast<size_t>(bitmap.width()) * bitmap.height();
  uint8_t* p = bitmap.data();
  for (size_t i = 0; i < n; ++i, p += 4) {
    if (p[3] == 0) continue;  // colour of a transparent pixel is irrelevant and no function creates alpha
    const float r = p[0] / 255.f, g = p[1] / 255.f, b = p[2] / 255.f;
    float out[3];
    for (int c = 0; c < 3; ++c) out[c] = x.m[c * 3] * r + x.m[c * 3 + 1] * g + x.m[c * 3 + 2] * b + x.o[c];
    for (int c = 0; c < 3; ++c) p[c] = static_cast<uint8_t>(std::clamp(out[c], 0.f, 1.f) * 255.f + 0.5f);
    if (x.alpha != 1) p[3] = static_cast<uint8_t>(p[3] * x.alpha + 0.5f);
  }
}

// Bilinear shift of a single-channel plane by (dx, dy); pixels from outside are transparent.
std::vector<float> shiftPlane(const std::vector<float>& src, int w, int h, float dx, float dy) {
  std::vector<float> out(src.size(), 0.f);
  const int ix = static_cast<int>(std::floor(dx)), iy = static_cast<int>(std::floor(dy));
  const float fx = dx - ix, fy = dy - iy;
  auto at = [&](int x, int y) { return x < 0 || y < 0 || x >= w || y >= h ? 0.f : src[static_cast<size_t>(y) * w + x]; };
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const int sx = x - ix, sy = y - iy;  // sample at (sx - fx, sy - fy)
      out[static_cast<size_t>(y) * w + x] = (1 - fx) * (1 - fy) * at(sx, sy) + fx * (1 - fy) * at(sx - 1, sy) +
                                            (1 - fx) * fy * at(sx, sy - 1) + fx * fy * at(sx - 1, sy - 1);
    }
  return out;
}

// drop-shadow(): the blurred, offset alpha of the input tinted with the colour, drawn under the input (Filter Effects 1
// section 8.1, feDropShadow). `op.amount` is the standard deviation.
void applyDropShadow(Bitmap& bitmap, const FilterOp& op) {
  const int w = bitmap.width(), h = bitmap.height();
  std::vector<float> alpha(static_cast<size_t>(w) * h);
  const uint8_t* s = bitmap.data();
  for (size_t i = 0; i < alpha.size(); ++i) alpha[i] = s[i * 4 + 3] / 255.f;
  float sigma = sanitizeSigma(op.amount);
  blurImage(alpha, w, h, 1, sigma, sigma, EdgeMode::None, Flavor::Image);
  float dx = std::isfinite(op.offset.x) ? std::clamp(op.offset.x, -1e6f, 1e6f) : 0.f;
  float dy = std::isfinite(op.offset.y) ? std::clamp(op.offset.y, -1e6f, 1e6f) : 0.f;
  if (dx != 0 || dy != 0) alpha = shiftPlane(alpha, w, h, dx, dy);
  const float ca = std::clamp(op.color.a, 0.f, 1.f);
  const float cr = std::clamp(op.color.r, 0.f, 1.f), cg = std::clamp(op.color.g, 0.f, 1.f), cb = std::clamp(op.color.b, 0.f, 1.f);
  uint8_t* d = bitmap.data();
  for (size_t i = 0; i < alpha.size(); ++i, d += 4) {
    const float sa = alpha[i] * ca;  // shadow alpha
    if (sa <= 0) continue;
    const float ia = d[3] / 255.f;
    const float oa = ia + sa * (1 - ia);
    const float shadowP[3] = {cr * sa, cg * sa, cb * sa};
    for (int c = 0; c < 3; ++c) {
      float p = d[c] / 255.f * ia + shadowP[c] * (1 - ia);
      d[c] = static_cast<uint8_t>(std::clamp(oa > 0 ? p / oa : 0.f, 0.f, 1.f) * 255.f + 0.5f);
    }
    d[3] = static_cast<uint8_t>(std::clamp(oa, 0.f, 1.f) * 255.f + 0.5f);
  }
}

}  // namespace

// Runs the chain in order. `referenceBox` and `dsf` go to url() reference filters.
void applyFilterChain(Bitmap& bitmap, const FilterChain& chain, const Rect& referenceBox, float dsf) {
  for (const FilterOp& op : chain) {
    if (bitmap.isEmpty()) return;
    ColorXform x;
    if (op.kind == FilterOp::Kind::Blur) {
      float s = op.amount;
      blurBitmap(bitmap, s, s, op.edge);
    } else if (op.kind == FilterOp::Kind::DropShadow) {
      applyDropShadow(bitmap, op);
    } else if (op.kind == FilterOp::Kind::Reference) {
      if (!op.reference) continue;
      RefPtr<Bitmap> result = op.reference->apply(bitmap, referenceBox, dsf);
      if (!result || result->isEmpty()) continue;
      // The chain keeps the layer's size: crop or pad the result at the origin.
      std::memset(bitmap.data(), 0, bitmap.bytes().size());
      int w = std::min(bitmap.width(), result->width()), h = std::min(bitmap.height(), result->height());
      for (int y = 0; y < h; ++y) std::memcpy(bitmap.row(y), result->row(y), static_cast<size_t>(w) * 4);
    } else if (xformFor(op, x)) {
      applyXform(bitmap, x);
    }
  }
}

// How far a chain can spread pixels beyond the input (device px); layers grow their surface by this.
int filterOutset(const FilterChain& chain) {
  float total = 0;
  for (const FilterOp& op : chain) {
    if (op.kind == FilterOp::Kind::Blur) total += 3 * sanitizeSigma(op.amount) + 2;
    if (op.kind == FilterOp::Kind::DropShadow)
      total += 3 * sanitizeSigma(op.amount) + 2 + std::min(1e6f, std::max(std::fabs(op.offset.x), std::fabs(op.offset.y)));
  }
  return static_cast<int>(std::min(total, 1e6f));
}

std::vector<float> pathCoverage(const Path& devicePath, FillRule rule, const IntRect& region) {
  return rasterizeCoverage(devicePath, rule, region);
}

void blitBitmapDevice(::Canvas& target, const Bitmap& bitmap, int x, int y, float alpha) { blitBitmap(target, bitmap, x, y, alpha); }

}  // namespace effects_detail

using namespace effects_detail;

void ExtCanvas::blur(Bitmap& bitmap, float sigma, EdgeMode edge) { blurBitmap(bitmap, sigma, sigma, edge); }

void ExtCanvas::applyFilters(Bitmap& bitmap, const FilterChain& filters) {
  applyFilterChain(bitmap, filters, Rect(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height())), 1.f);
}

namespace {

// CSS Backgrounds 3 section 7.1 "shadow shape": a spread of s outsets the border box by s; every non-zero corner radius
// r grows by s, and a small radius (r < s) grows by s * (1 + (r/s - 1)^3) so a sharp-ish corner stays rounded (Blink's
// FloatRoundedRect::Radii::OutsetForMarginOrShadow). A negative spread shrinks the radii by |s|, floored at zero.
float adjustedRadius(float r, float s) {
  if (r <= 0) return 0;
  if (s >= 0 && r < s) {
    float ratio = r / s - 1;
    return r + s * (1 + ratio * ratio * ratio);
  }
  return std::max(0.f, r + s);
}

RoundedRect shadowShape(const RoundedRect& box, float spread, Point offset) {
  RoundedRect r = box;
  r.rect.inflate(spread, spread);
  r.rect.move(offset);
  r.topLeft = Size(adjustedRadius(box.topLeft.width, spread), adjustedRadius(box.topLeft.height, spread));
  r.topRight = Size(adjustedRadius(box.topRight.width, spread), adjustedRadius(box.topRight.height, spread));
  r.bottomRight = Size(adjustedRadius(box.bottomRight.width, spread), adjustedRadius(box.bottomRight.height, spread));
  r.bottomLeft = Size(adjustedRadius(box.bottomLeft.width, spread), adjustedRadius(box.bottomLeft.height, spread));
  return r;
}

// True when `p` is exactly one axis-aligned rectangle (Move, up to four Lines, optional Close); Skia routes such paths
// through its analytic rectangle blur, so the shadow of fillRect() and of a rect path look the same.
bool asAxisAlignedRect(const Path& p, Rect& out) {
  const auto& el = p.elements();
  if (el.size() < 4 || el.size() > 6 || el[0].verb != Path::Verb::Move) return false;
  Point pts[5];
  int n = 0;
  for (size_t i = 0; i < el.size(); ++i) {
    if (el[i].verb == Path::Verb::Close) {
      if (i + 1 != el.size()) return false;
    } else if (el[i].verb == (i == 0 ? Path::Verb::Move : Path::Verb::Line)) {
      if (n == 5) return false;
      pts[n++] = el[i].points[0];
    } else {
      return false;
    }
  }
  if (n == 5 && pts[4] == pts[0]) n = 4;
  if (n != 4) return false;
  const bool horizontalFirst = pts[0].y == pts[1].y && pts[1].x == pts[2].x && pts[2].y == pts[3].y && pts[3].x == pts[0].x;
  const bool verticalFirst = pts[0].x == pts[1].x && pts[1].y == pts[2].y && pts[2].x == pts[3].x && pts[3].y == pts[0].y;
  if (!horizontalFirst && !verticalFirst) return false;
  float x0 = std::min(pts[0].x, pts[2].x), x1 = std::max(pts[0].x, pts[2].x);
  float y0 = std::min(pts[0].y, pts[2].y), y1 = std::max(pts[0].y, pts[2].y);
  if (!std::isfinite(x0 + x1 + y0 + y1) || x1 <= x0 || y1 <= y0) return false;
  out = Rect::fromEdges(x0, y0, x1, y1);
  return true;
}

bool finite(const Rect& r) { return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height); }

}  // namespace

// Draws a blurred shape shadow: renders the mask of `job` for the part of the shape that can reach the clip, tints it
// and composites it (through the current clip) at the right device position.
static void paintMask(::Canvas& target, MaskJob job, const IntRect& natural, const IntRect& clip, Color color, float alpha, int pad) {
  IntRect visible = natural.intersection(clip);
  if (visible.isEmpty()) return;
  // Small masks are computed whole so that identical shadows (a list of cards) hit the cache whatever part is visible.
  job.region = area(natural) <= kMaxCachedPixels ? natural : visible.inflated(pad, pad).intersection(natural);
  if (job.region.isEmpty() || area(job.region) > kMaxMaskPixels) return;
  auto alphaPlane = renderMask(job);
  RefPtr<Bitmap> tinted = tintPlane(*alphaPlane, job.region, visible, color);
  blitBitmapDevice(target, *tinted, visible.x, visible.y, alpha);
}

void ExtCanvas::drawBoxShadow(const RoundedRect& box, const Shadow& shadow) {
  if (shadow.color.a <= 0 || !finite(box.rect) || box.rect.width <= 0 || box.rect.height <= 0) return;
  const AffineTransform T = impl_->state.transform;
  if (!T.isInvertible()) return;
  const float sigma = sanitizeSigma(shadow.blurSigma);
  const float spread = std::isfinite(shadow.spread) ? shadow.spread : 0.f;
  const Point offset(std::isfinite(shadow.offset.x) ? shadow.offset.x : 0.f, std::isfinite(shadow.offset.y) ? shadow.offset.y : 0.f);
  MaskJob job;
  job.sx = static_cast<float>(sigma * T.xScale());
  job.sy = static_cast<float>(sigma * T.yScale());
  const int pad = static_cast<int>(std::ceil(3 * std::max(job.sx, job.sy))) + 2;
  const IntRect clip = impl_->state.clipBounds;
  const float alpha = impl_->state.alpha;

  if (!shadow.inset) {
    // Outer shadow: the spread/offset shadow shape blurred, kept out of the border box by an even-odd clip (Backgrounds 3
    // section 7.2: the shadow is only drawn outside the border edge).
    RoundedRect shape = shadowShape(box, spread, offset);
    if (shape.rect.width <= 0 || shape.rect.height <= 0) return;
    shape.constrainRadii();
    Rect devBounds;
    if (!shape.isRounded() && T.preservesAxisAlignment()) {
      devBounds = T.mapRect(shape.rect);
      job.rect = devBounds;
    } else {
      job.path = shape.toPath().transformed(T);
      devBounds = job.path.bounds();
    }
    IntRect natural = safeEnclosing(devBounds).inflated(pad, pad);
    if (natural.intersection(clip).isEmpty()) return;
    auto inv = T.inverse();
    Rect userClip = inv->mapRect(Rect(static_cast<float>(clip.x - 2), static_cast<float>(clip.y - 2),
                                      static_cast<float>(clip.width + 4), static_cast<float>(clip.height + 4)));
    save();
    Path outside;
    outside.addRect(userClip);
    outside.addPath(box.toPath());
    clipPath(outside, FillRule::EvenOdd);
    paintMask(*target_, std::move(job), natural, clip, shadow.color, alpha, pad);
    restore();
    return;
  }

  // Inset shadow (Backgrounds 3 section 7.2): the area outside the hole (the box shrunk by the spread and moved by the
  // offset) is blurred and clipped to the box.
  Path boxDev = box.toPath().transformed(T);
  IntRect boxBounds = safeEnclosing(boxDev.bounds());
  IntRect natural = boxBounds.inflated(pad, pad);
  if (boxBounds.intersection(clip).isEmpty()) return;
  RoundedRect hole = box.inset(BoxEdges(spread));
  hole.rect.move(offset);
  job.invert = true;
  job.edge = EdgeMode::Duplicate;
  if (hole.rect.width > 0 && hole.rect.height > 0) {
    hole.constrainRadii();
    if (!hole.isRounded() && T.preservesAxisAlignment()) job.rect = T.mapRect(hole.rect);
    else job.path = hole.toPath().transformed(T);
  } else {
    job.rect = Rect(0, 0, 0, 0);  // empty hole: everything inside the box is shadow
  }
  save();
  clipPath(box.toPath());
  paintMask(*target_, std::move(job), natural, clip, shadow.color, alpha, pad);
  restore();
}

void ExtCanvas::drawPathShadow(const Path& p, const Shadow& shadow, FillRule rule) {
  if (shadow.color.a <= 0 || p.isEmpty()) return;
  const AffineTransform T = impl_->state.transform;
  if (!T.isInvertible()) return;
  const float sigma = sanitizeSigma(shadow.blurSigma);
  const double dx = std::isfinite(shadow.offset.x) ? shadow.offset.x : 0.0, dy = std::isfinite(shadow.offset.y) ? shadow.offset.y : 0.0;
  MaskJob job;
  job.path = p.transformed(T * AffineTransform::translation(dx, dy));
  job.rule = rule;
  Rect rectShape;
  if (asAxisAlignedRect(job.path, rectShape)) job.rect = rectShape;
  job.sx = static_cast<float>(sigma * T.xScale());
  job.sy = static_cast<float>(sigma * T.yScale());
  const int pad = static_cast<int>(std::ceil(3 * std::max(job.sx, job.sy))) + 2;
  IntRect natural = safeEnclosing(job.path.bounds()).inflated(pad, pad);
  paintMask(*target_, std::move(job), natural, impl_->state.clipBounds, shadow.color, impl_->state.alpha, pad);
}

}  // namespace web::gfx
