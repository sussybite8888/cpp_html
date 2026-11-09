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
// Shadow and clip-path coverage is rasterised here (a port of Skia's analytic-AA edge geometry, see "Skia-compatible
// analytic coverage") rather than by cpp_canvas; compositing uses only cpp_canvas' public API (virtual canvases,
// getImageData, putImageData, drawCanvas), so the native and emscripten backends render the same pixels. Shared helpers
// for layers.cpp live in `effects_detail`.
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

// Bounds the work area; device px. Deviation: Skia's mask blur clamps sigma at 135, this clamps at 256, so blurs between
// the two are slightly softer in Chrome than here.
constexpr float kMaxSigma = 256;
constexpr int64_t kMaxMaskPixels = 1 << 26;     // one float plane (256 MB) of coverage; larger areas are refused, never allocated
constexpr int64_t kMaxBlurPixels = 1 << 24;     // 4-channel float working set of a bitmap blur (256 MB plus one padded line)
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

// Chrome's shadow-mask blur below sigma 2 (SkMaskBlurFilter's small-sigma pass) is neither a sampled nor an integrated
// Gaussian: measured on box-shadows, the one-sided tail sums S_k = w_k + w_(k+1) + ... of its symmetric kernel (levels of
// 255, a 24 px square's falloff k pixels outside its edge) follow this table, one row per 1/32 of sigma from 11/32 up to
// 63/32. A kernel with a new outermost tap appears at sigma 0.59, 1.05 and 1.55; at or below sigma 1/3 nothing is blurred.
// The weights are w_0 = 1 - 2 S_1 and w_k = S_k - S_(k+1), linearly interpolated between rows.
constexpr uint8_t kMaskTail[53][4] = {
    {13, 0, 0, 0}, {16, 0, 0, 0}, {18, 0, 0, 0}, {20, 0, 0, 0}, {23, 0, 0, 0}, {25, 0, 0, 0},
    {28, 0, 0, 0}, {30, 0, 0, 0}, {35, 3, 0, 0}, {38, 3, 0, 0}, {41, 4, 0, 0}, {43, 5, 0, 0},
    {46, 5, 0, 0}, {49, 6, 0, 0}, {51, 7, 0, 0}, {54, 7, 0, 0}, {56, 8, 0, 0}, {59, 9, 0, 0},
    {61, 10, 0, 0}, {63, 11, 0, 0}, {65, 12, 0, 0}, {67, 13, 0, 0}, {69, 14, 0, 0}, {72, 17, 3, 0},
    {74, 19, 3, 0}, {75, 20, 3, 0}, {77, 21, 4, 0}, {79, 22, 4, 0}, {80, 24, 5, 0}, {81, 25, 5, 0},
    {83, 26, 5, 0}, {84, 28, 6, 0}, {85, 29, 6, 0}, {86, 30, 7, 0}, {87, 31, 7, 0}, {88, 33, 8, 0},
    {89, 34, 8, 0}, {90, 35, 9, 0}, {91, 36, 9, 0}, {92, 39, 12, 3}, {93, 40, 13, 3}, {94, 41, 14, 3},
    {95, 43, 15, 4}, {95, 44, 15, 4}, {96, 45, 16, 4}, {96, 46, 17, 4}, {97, 47, 18, 5}, {98, 48, 18, 5},
    {98, 49, 19, 5}, {99, 50, 20, 6}, {99, 51, 21, 6}, {100, 52, 21, 6}, {100, 53, 22, 6},
};

void maskKernel(float sigma, float w[5]) {
  const float t = std::clamp((sigma * 32.f - 11.f), 0.f, 52.f);
  const int i = std::min(51, static_cast<int>(t));
  const float f = t - i;
  float tail[6] = {0, 0, 0, 0, 0, 0};  // tail[k] = S_k / 255 (tail[0] unused, tail[5] = 0)
  for (int k = 1; k <= 4; ++k) tail[k] = ((1.f - f) * kMaskTail[i][k - 1] + f * kMaskTail[i + 1][k - 1]) / 255.f;
  w[0] = 1.f - 2.f * tail[1];
  for (int k = 1; k <= 4; ++k) w[k] = tail[k] - tail[k + 1];
}

// Symmetric 9-tap-at-most convolution with the kernel above (the identity at or below sigma 1/3).
void maskPass(float* line, int n, int C, float sigma, EdgeMode edge, std::vector<float>& padded) {
  if (sigma <= 1.f / 3.f) return;
  float w[5];
  maskKernel(sigma, w);
  int r = 4;
  while (r > 1 && w[r] <= 0.f) --r;
  fillPadded(line, n, C, r, r, edge, padded);
  for (int i = 0; i < n; ++i) {
    float acc[4] = {0, 0, 0, 0};
    for (int k = -r; k <= r; ++k) {
      const float wk = w[k < 0 ? -k : k];
      for (int c = 0; c < C; ++c) acc[c] += wk * padded[static_cast<size_t>(i + k + r) * C + c];
    }
    for (int c = 0; c < C; ++c) line[static_cast<size_t>(i) * C + c] = acc[c];
  }
}

// Blur flavours. Skia (hence Chrome) blurs images (`filter: blur()`, drop-shadow(), backdrop-filter) with the three-box
// approximation at every sigma (measured: sigma 1 gives the kernel [1 3 4 3 1] / 12; a one pixel box, d <= 1, leaves the
// image untouched), but blurs shadow masks below sigma 2 with the tabulated kernel above, so `Flavor::Mask` uses that there.
enum class Flavor { Image, Mask };

void blurLine(float* line, int n, int C, float sigma, EdgeMode edge, Flavor flavor, std::vector<float>& padded) {
  // d = floor(s * 3 * sqrt(2 pi) / 4 + 0.5); odd d: three centred boxes; even d: two offset boxes of size d and a
  // centred box of size d + 1 (Filter Effects 1 section 9).
  int d = static_cast<int>(std::floor(sigma * 3.f * std::sqrt(2.f * 3.14159265358979f) / 4.f + 0.5f));
  if (flavor == Flavor::Mask && sigma < 2) {
    maskPass(line, n, C, sigma, edge, padded);
    return;
  }
  if (d <= 1) return;  // a one pixel box is the identity (Chrome leaves filter: blur(0.5px) unchanged)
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
  if (area(IntRect(0, 0, bitmap.width(), bitmap.height())) > kMaxBlurPixels) return;
  std::vector<float> px = toPremultipliedFloat(bitmap);
  blurImage(px, bitmap.width(), bitmap.height(), 4, sx, sy, edge, Flavor::Image);
  fromPremultipliedFloat(px, bitmap);
}

// --- coverage masks ---------------------------------------------------------------------------------------------------

// --- Skia-compatible analytic coverage --------------------------------------------------------------------------------
//
// Chrome rasterises a shadow's source shape (and the clip of an inset shadow) with Skia's analytic anti-aliasing,
// SkScan_AAAPath. To reproduce its partial alphas, not just the exact area, this is a fixed point port of it:
//   * edge setup (SkAnalyticEdge): coordinates truncated to 1/256 px, y snapped to a quarter pixel, slopes by quick_div;
//   * arcs and rounded corners (cubics in Path, recognised again) become 2^k quads (SkAutoConicToQuads, tolerance 1/4);
//     quads and cubics are cut at their y extrema and walked by forward differencing, each step being one line piece
//     (updateQuadratic / updateCubic); in non-convex paths every cubic step restarts from the end of the previous line piece
//     (keepContinuous), which pulls long cubic edges slightly inwards;
//   * convex single-contour paths are filled like aaa_walk_convex_edges (x snapped to 1/16, a rectangle fast path, "smooth"
//     curve pieces merged into whole rows), other paths strip by strip like aaa_walk_edges (no x snapping, quarter and half
//     row strips at fractional ends, a strip also ends where two edges cross, as in a self-intersecting star);
//   * every strip becomes a trapezoid row (blit_trapezoid_row) with Skia's fixed point partial-triangle and trapezoid alphas.
// Measured against Chrome pixel by pixel: lines and rectangles exact, curves within 3 to 5 levels (tests/probes). Not ported:
// Skia's edge clipper (clipEdgesToBand bounds the work instead), the "smooth jump" of aaa_walk_edges (strips end at every
// piece), and SkPath::isConvex proper (isConvexPath is a simplified test).
int clz32(uint32_t v) { return v == 0 ? 32 : __builtin_clz(v); }

// True when the cubic is the standard 4/3 (sqrt 2 - 1) approximation of an elliptical quarter arc (in any affine image);
// `corner` is then the control point of the equivalent conic of weight sqrt(1/2).
bool quarterArcCorner(Point p0, Point p1, Point p2, Point p3, Point& corner) {
  constexpr double kappa = 0.5522847498;
  const double cx = p0.x + (p1.x - p0.x) / kappa, cy = p0.y + (p1.y - p0.y) / kappa;
  const double e0x = cx - p0.x, e0y = cy - p0.y, e3x = cx - p3.x, e3y = cy - p3.y;
  const double scale = std::hypot(e0x, e0y) + std::hypot(e3x, e3y);
  if (!(scale > 1e-6) || !std::isfinite(scale)) return false;
  if (std::fabs(e0x * e3y - e0y * e3x) < 0.05 * std::hypot(e0x, e0y) * std::hypot(e3x, e3y)) return false;  // not a bend
  if (std::fabs(p2.x - (p3.x + kappa * e3x)) > 2e-3 * scale || std::fabs(p2.y - (p3.y + kappa * e3y)) > 2e-3 * scale) return false;
  corner = Point(static_cast<float>(cx), static_cast<float>(cy));
  return true;
}

using Fx = int64_t;
constexpr Fx kFxOne = 65536;
constexpr Fx kMaxS32 = INT32_MAX;
inline Fx fxMul(Fx a, Fx b) { return (a * b) >> 16; }
inline int fxFloor(Fx x) { return static_cast<int>(x >> 16); }
inline int fxCeil(Fx x) { return static_cast<int>((x + 65535) >> 16); }
inline Fx fxCeilToFixed(Fx x) { return (x + 65535) & ~Fx(65535); }
inline Fx snapY(Fx y) { return (y + 8192) >> 14 << 14; }
// SkFDot6Div: (a << 16) / b.
inline Fx fdot6DivExact(Fx a, Fx b) { return (a * 65536) / b; }
// Skia's quick_div for FDot6 operands: a * (2^24 / |b|) >> 8 from the inverse table when 8 <= |b| < 1024 (magnitude
// truncated, sign restored), exact division otherwise.
inline Fx fdot6Div(Fx a, Fx b) {
  Fx ab = b < 0 ? -b : b;
  if (ab < 8 || ab >= 1024) return (a * 65536) / b;
  const Fx inv = (Fx(1) << 24) / ab;
  const Fx aa = b < 0 ? -a : a;
  const Fx r = ((aa < 0 ? -aa : aa) * inv) >> 8;
  return aa < 0 ? -r : r;
}

int diffToShift2(Fx dx, Fx dy) {
  dx = std::llabs(dx);
  dy = std::llabs(dy);
  Fx dist = dx > dy ? dx + (dy >> 1) : dy + (dx >> 1);
  dist = (dist + 16) >> 5;
  return (32 - clz32(static_cast<uint32_t>(std::min<Fx>(dist, 0x7fffffff)))) >> 1;
}

struct Piece {
  Fx x0, y0, y1;  // fUpperX, fUpperY, fLowerY
  Fx dx, dy;      // fDX (slope), fDY (|1/slope|)
  bool smooth;    // curve pieces: Skia's is_smooth_enough state after producing this piece
  bool last = true;  // the piece that exhausts its curve (fCurveCount == 0): smoothness then follows the line rule
};

struct AEdge {
  std::vector<Piece> pieces;
  int winding = 1;
  bool curve = false;
  // walker state
  size_t cur = 0;
  Fx x = 0, y = 0;  // fX, fY
  const Piece& p() const { return pieces[cur]; }
  Fx upperY() const { return pieces[cur].y0; }
  Fx lowerY() const { return pieces[cur].y1; }
  Fx dX() const { return pieces[cur].dx; }
  Fx dY() const { return pieces[cur].dy; }
  void reset() {
    cur = 0;
    x = pieces[0].x0;
    y = pieces[0].y0;
  }
  bool update() {
    if (cur + 1 >= pieces.size()) return false;
    ++cur;
    x = pieces[cur].x0;
    y = pieces[cur].y0;
    return true;
  }
  void goY(Fx ny) {
    if (ny == y + kFxOne) {
      x += dX();
      y = ny;
    } else if (ny != y) {
      x = pieces[cur].x0 + fxMul(dX(), ny - pieces[cur].y0);
      y = ny;
    }
  }
};

// Bounds the memory of the edge list: a path with more line pieces than this (hostile input) is cut off, not rasterised
// whole. Real shapes need a few hundred.
constexpr size_t kMaxPieces = 1 << 17;
constexpr size_t kMaxActiveEdges = 8192;  // edges crossing one strip; a denser strip is left out

class EdgeBuilder {
 public:
  EdgeBuilder(float ox, float oy, bool reanchor) : ox_(ox), oy_(oy), reanchor_(reanchor) {}
  std::vector<AEdge> edges;

  struct P {
    float x = 0, y = 0;
  };
  P map(Point p) const {
    auto fix = [](float v) {
      if (!std::isfinite(v)) return 0.f;
      v = std::clamp(v, -1e7f, 1e7f);
      // Arcs built from cos/sin land a few ulps off the 1/256 grid the edges truncate to (an extremum at 59.999999 for 60);
      // Skia's own ovals have exact coordinates, so noise that close to the grid is snapped onto it.
      const float g = v * 256.f, r = std::round(g);
      return std::fabs(g - r) < 0.02f ? r / 256.f : v;
    };
    return {fix(p.x - ox_), fix(p.y - oy_)};
  }

  static Piece linePiece(Fx x0, Fx y0, Fx x1, Fx y1, Fx slope) {
    const Fx dx6 = (x1 - x0) >> 10, dy6 = (y1 - y0) >> 10;
    Fx dy = (dx6 == 0 || slope == 0) ? kMaxS32 : std::llabs(fdot6Div(dy6, dx6));
    return Piece{x0, y0, y1, slope, dy, false};
  }

  void line(P a, P b) {
    if (pieces_ >= kMaxPieces) return;
    Fx x0 = toFd8(a.x) << 8, y0 = snapY(toFd8(a.y) << 8), x1 = toFd8(b.x) << 8, y1 = snapY(toFd8(b.y) << 8);
    int winding = 1;
    if (y0 > y1) {
      std::swap(x0, x1);
      std::swap(y0, y1);
      winding = -1;
    }
    const Fx dy6 = (y1 - y0) >> 10;
    if (dy6 == 0) return;
    const Fx dx6 = (x1 - x0) >> 10;
    AEdge e;
    e.winding = winding;
    e.pieces.push_back(linePiece(x0, y0, x1, y1, fdot6Div(dx6, dy6)));
    ++pieces_;
    edges.push_back(std::move(e));
  }

  void quad(P p0, P p1, P p2) {
    float a = p0.y, b = p1.y, c = p2.y;
    auto notMonotonic = [](float a, float b, float c) {
      float ab = a - b, bc = b - c;
      if (ab < 0) bc = -bc;
      return ab == 0 || bc < 0;
    };
    if (notMonotonic(a, b, c)) {
      const float num = a - b, den = a - b - b + c;
      float t = -1;
      if (den != 0 && num != 0 && (num < 0) == (den < 0) && std::fabs(num) < std::fabs(den)) t = num / den;
      if (t > 0 && t < 1) {
        P p01{p0.x + (p1.x - p0.x) * t, p0.y + (p1.y - p0.y) * t}, p12{p1.x + (p2.x - p1.x) * t, p1.y + (p2.y - p1.y) * t};
        P m{p01.x + (p12.x - p01.x) * t, p01.y + (p12.y - p01.y) * t};
        p01.y = p12.y = m.y;
        monoQuad(p0, p01, m);
        monoQuad(m, p12, p2);
        return;
      }
      b = std::fabs(a - b) < std::fabs(b - c) ? a : c;
      p1.y = b;
    }
    monoQuad(p0, p1, p2);
  }

  void conic(P p0, P p1, P p2, float w) {
    const float a = w - 1, k = a / (4 * (2 + a));
    const float x = k * (p0.x - 2 * p1.x + p2.x), y = k * (p0.y - 2 * p1.y + p2.y);
    float err = std::sqrt(x * x + y * y);
    int pow2 = 0;
    for (; pow2 < 5; ++pow2) {
      if (err <= 0.25f) break;
      err *= 0.25f;
    }
    conicChop(p0, p1, p2, w, pow2);
  }

  void cubic(P p0, P p1, P p2, P p3) {
    const float a = p0.y, b = p1.y, c = p2.y, d = p3.y;
    const float qa = d - a + 3 * (b - c), qb = 2 * (a - b - b + c), qc = b - a;
    float roots[2];
    int n = 0;
    auto unitRoot = [&](float t) {
      if (t > 0 && t < 1) roots[n++] = t;
    };
    if (qa == 0) {
      if (qb != 0) unitRoot(-qc / qb);
    } else {
      const float disc = qb * qb - 4 * qa * qc;
      if (disc >= 0) {
        const float sq = std::sqrt(disc);
        const float q = qb < 0 ? -(qb - sq) / 2 : -(qb + sq) / 2;
        if (q != 0) unitRoot(qc / q);
        unitRoot(q / qa);
        if (n == 2 && roots[0] > roots[1]) std::swap(roots[0], roots[1]);
        if (n == 2 && roots[0] == roots[1]) n = 1;
      }
    }
    if (n == 0) {
      monoCubic(p0, p1, p2, p3);
      return;
    }
    P piece[4] = {p0, p1, p2, p3};
    float consumed = 0;
    auto lerp = [](P u, P v, float t) { return P{u.x + (v.x - u.x) * t, u.y + (v.y - u.y) * t}; };
    for (int i = 0; i < n; ++i) {
      const float t = (roots[i] - consumed) / (1 - consumed);
      P ab = lerp(piece[0], piece[1], t), bc = lerp(piece[1], piece[2], t), cd = lerp(piece[2], piece[3], t);
      P abc = lerp(ab, bc, t), bcd = lerp(bc, cd, t), m = lerp(abc, bcd, t);
      abc.y = bcd.y = m.y;
      monoCubic(piece[0], ab, abc, m);
      piece[0] = m;
      piece[1] = bcd;
      piece[2] = cd;
      consumed = roots[i];
    }
    monoCubic(piece[0], piece[1], piece[2], piece[3]);
  }

 private:
  float ox_, oy_;
  bool reanchor_;
  size_t pieces_ = 0;

  static Fx toFd8(float v) { return static_cast<Fx>(static_cast<int64_t>(v * 256.f)); }  // scaled FDot6 (x4)

  void conicChop(P p0, P p1, P p2, float w, int level) {
    if (level == 0) {
      quad(p0, p1, p2);
      return;
    }
    const float scale = 1 / (1 + w), nw = std::sqrt(0.5f + w * 0.5f);
    const P wp1{w * p1.x, w * p1.y};
    const P m{(p0.x + 2 * wp1.x + p2.x) * scale * 0.5f, (p0.y + 2 * wp1.y + p2.y) * scale * 0.5f};
    const P a{(p0.x + wp1.x) * scale, (p0.y + wp1.y) * scale}, b{(wp1.x + p2.x) * scale, (wp1.y + p2.y) * scale};
    conicChop(p0, a, m, nw, level - 1);
    conicChop(m, b, p2, nw, level - 1);
  }

  void monoQuad(P q0, P q1, P q2) {
    if (pieces_ >= kMaxPieces) return;
    Fx x0 = toFd8(q0.x), y0 = toFd8(q0.y), x1 = toFd8(q1.x), y1 = toFd8(q1.y), x2 = toFd8(q2.x), y2 = toFd8(q2.y);
    int winding = 1;
    if (y0 > y2) {
      std::swap(x0, x2);
      std::swap(y0, y2);
      winding = -1;
    }
    if (((y0 + 32) >> 6) == ((y2 + 32) >> 6)) return;
    int shift = diffToShift2(((x1 * 2) - x0 - x2) >> 2, ((y1 * 2) - y0 - y2) >> 2);
    if (shift <= 0) shift = 1;
    else if (shift > 6) shift = 6;
    Fx Ax = (x0 - x1 - x1 + x2) << 9, Bx = (x1 - x0) << 10;
    Fx Ay = (y0 - y1 - y1 + y2) << 9, By = (y1 - y0) << 10;
    Fx qx = (x0 << 10) >> 2, qy = snapY((y0 << 10) >> 2);
    Fx qdx = (Bx + (Ax >> shift)) >> 2, qdy = (By + (Ay >> shift)) >> 2;
    Fx qddx = (Ax >> (shift - 1)) >> 2, qddy = (Ay >> (shift - 1)) >> 2;
    Fx lastX = (x2 << 10) >> 2, lastY = snapY((y2 << 10) >> 2);
    Fx snX = qx, snY = qy;
    int count = 1 << shift;
    Fx oldx = qx, oldy = qy, dx = qdx, dy = qdy;
    AEdge e;
    e.winding = winding;
    e.curve = true;
    for (;;) {
      Fx slope, newx, newy, nsx, nsy;
      if (--count > 0) {
        newx = oldx + (dx >> (shift - 1));
        newy = oldy + (dy >> (shift - 1));
        if (std::llabs(dy >> (shift - 1)) >= kFxOne * 2) {
          const Fx diffY = (newy - snY) >> 10;
          slope = diffY ? fdot6Div((newx - snX) >> 10, diffY) : kMaxS32;
          nsy = std::min<Fx>(lastY, (newy + 32768) >> 16 << 16);
          nsx = newx - fxMul(slope, newy - nsy);
        } else {
          nsy = std::min(lastY, snapY(newy));
          nsx = newx;
          Fx diffY = (nsy - snY) >> 10;
          slope = diffY ? fdot6Div((newx - snX) >> 10, diffY) : kMaxS32;
        }
        dx += qddx;
        dy += qddy;
      } else {
        newx = lastX;
        newy = lastY;
        nsy = newy;
        nsx = newx;
        Fx diffY = (newy - snY) >> 10;
        slope = diffY ? fdot6Div((newx - snX) >> 10, diffY) : kMaxS32;
      }
      const bool smooth = (std::llabs(dx) >> 1) >= std::llabs(qddx) && (std::llabs(dy) >> 1) >= std::llabs(qddy) &&
                          ((dy - qddy) >> (shift - 1)) >= kFxOne;
      bool success = false;
      if (slope < kMaxS32) {
        Fx ax = snX, ay = snY, bx = nsx, by = nsy;
        // SkAnalyticEdge::updateLine: pieces always run downwards for monotonic edges
        if (by > ay && ((by - ay) >> 10) != 0) {
          Piece pc = linePiece(ax, ay, bx, by, slope);
          pc.smooth = smooth;
          pc.last = count <= 0;
          e.pieces.push_back(pc);
          success = true;
        }
      }
      oldx = newx;
      oldy = newy;
      if (success || count <= 0) {
        snX = nsx;
        snY = nsy;
      }
      if (count <= 0) break;
    }
    pieces_ += e.pieces.size();
    if (!e.pieces.empty()) edges.push_back(std::move(e));
  }

  void monoCubic(P q0, P q1, P q2, P q3) {
    if (pieces_ >= kMaxPieces) return;
    Fx x0 = toFd8(q0.x), y0 = toFd8(q0.y), x1 = toFd8(q1.x), y1 = toFd8(q1.y), x2 = toFd8(q2.x), y2 = toFd8(q2.y), x3 = toFd8(q3.x),
       y3 = toFd8(q3.y);
    int winding = 1;
    if (y0 > y3) {
      std::swap(x0, x3);
      std::swap(x1, x2);
      std::swap(y0, y3);
      std::swap(y1, y2);
      winding = -1;
    }
    if (((y0 + 32) >> 6) == ((y3 + 32) >> 6)) return;
    auto cubicDelta = [](Fx a, Fx b, Fx c, Fx d) {
      const Fx oneThird = ((a * 8 - b * 15 + 6 * c + d) * 19) >> 9;
      const Fx twoThird = ((a + 6 * b - c * 15 + d * 8) * 19) >> 9;
      return std::max(std::llabs(oneThird), std::llabs(twoThird));
    };
    int shift = diffToShift2(cubicDelta(x0, x1, x2, x3), cubicDelta(y0, y1, y2, y3)) + 1;
    if (shift > 6) shift = 6;
    int upShift = 6, downShift = shift + upShift - 10;
    if (downShift < 0) {
      downShift = 0;
      upShift = 10 - shift;
    }
    auto coeffs = [&](Fx c0, Fx c1, Fx c2, Fx c3, Fx& cx0, Fx& d1, Fx& d2, Fx& d3) {
      const Fx B = (3 * (c1 - c0)) << upShift, C = (3 * (c0 - c1 - c1 + c2)) << upShift, D = (c3 + 3 * (c1 - c2) - c0) << upShift;
      cx0 = c0 << 10;
      d1 = B + (C >> shift) + (D >> (2 * shift));
      d2 = 2 * C + ((3 * D) >> (shift - 1));
      d3 = (3 * D) >> (shift - 1);
    };
    Fx cx, cdx, cddx, cdddx, cy, cdy, cddy, cdddy;
    coeffs(x0, x1, x2, x3, cx, cdx, cddx, cdddx);
    coeffs(y0, y1, y2, y3, cy, cdy, cddy, cdddy);
    cx >>= 2; cy >>= 2; cdx >>= 2; cdy >>= 2; cddx >>= 2; cddy >>= 2; cdddx >>= 2; cdddy >>= 2;
    const Fx lastX = (x3 << 10) >> 2;
    const Fx lastY = snapY((y3 << 10) >> 2);
    cy = snapY(cy);
    Fx snY = cy;
    int count = -(1 << shift);
    Fx oldx = cx, oldy = cy;
    AEdge e;
    e.winding = winding;
    e.curve = true;
    for (;;) {
      Fx newx, newy;
      if (++count < 0) {
        newx = oldx + (cdx >> downShift);
        cdx += cddx >> shift;
        cddx += cdddx;
        newy = oldy + (cdy >> downShift);
        cdy += cddy >> shift;
        cddy += cdddy;
      } else {
        newx = lastX;
        newy = lastY;
      }
      if (newy < oldy) newy = oldy;
      Fx nsy = snapY(newy);
      if (lastY < nsy) {
        nsy = lastY;
        count = 0;
      }
      const Fx d6 = (nsy - snY) >> 10;
      Fx slope = d6 == 0 ? kMaxS32 : fdot6DivExact((newx - oldx) >> 10, d6);
      const bool smooth = (std::llabs(cdx) >> 1) >= (std::llabs(cddx) >> shift) && (std::llabs(cdy) >> 1) >= (std::llabs(cddy) >> shift) &&
                          ((cdy - (cddy >> shift)) >> downShift) >= kFxOne;
      if (slope < kMaxS32 && d6 != 0) {
        Piece pc = linePiece(oldx, snY, newx, nsy, slope);
        pc.smooth = smooth;
        pc.last = count >= 0;
        e.pieces.push_back(pc);
        // aaa_walk_edges calls keepContinuous() before each updateCubic(): the next step starts from where the line piece
        // actually ends (its slope was truncated), not from the curve.
        if (reanchor_) newx = pc.x0 + fxMul(pc.dx, pc.y1 - pc.y0);
      }
      oldx = newx;
      oldy = newy;
      snY = nsy;
      if (count >= 0) break;
    }
    pieces_ += e.pieces.size();
    if (!e.pieces.empty()) edges.push_back(std::move(e));
  }
};

// ---- alpha plane (the additive blitter) --------------------------------------------------------------------------------

struct AlphaPlane {
  int w, h;
  std::vector<uint8_t> a;
  AlphaPlane(int w_, int h_) : w(w_), h(h_), a(static_cast<size_t>(w_) * h_, 0) {}
  void add(int x, int y, int d) {
    if (x < 0 || y < 0 || x >= w || y >= h || d <= 0) return;
    uint8_t& v = a[static_cast<size_t>(y) * w + x];
    int t = v + d;
    t -= t >> 8;
    v = static_cast<uint8_t>(std::min(t, 255));
  }
  void addH(int x, int y, int len, int alpha) {
    if (y < 0 || y >= h) return;
    const int64_t lo = std::max<int64_t>(x, 0), hi = std::min<int64_t>(static_cast<int64_t>(x) + len, w);
    for (int64_t i = lo; i < hi; ++i) add(static_cast<int>(i), y, alpha);
  }
  void addRect(int x, int y, int width, int height, int leftAlpha, int rightAlpha) {
    const int j0 = std::max(y, 0), j1 = static_cast<int>(std::min<int64_t>(static_cast<int64_t>(y) + height, h));
    for (int j = j0; j < j1; ++j) {
      add(x, j, leftAlpha);
      addH(x + 1, j, width, 255);
      add(x + 1 + width, j, rightAlpha);
    }
  }
};

inline int partialAlpha(int alpha, Fx pm) { return static_cast<int>((alpha * static_cast<int64_t>(pm) + 0x8000) >> 16); }
inline int partialAlphaA(int alpha, int full) { return (alpha * full) >> 8; }
inline int fixedToAlpha(Fx f) { return partialAlpha(255, f); }
inline int trapezoidToAlpha(Fx l1, Fx l2) { return static_cast<int>((static_cast<int64_t>(l1) + l2) / 2 >> 8); }
inline int partialTriangleToAlpha(Fx a, Fx b) {
  int64_t r = static_cast<int64_t>(a >> 11) * (a >> 11) * (static_cast<int64_t>(b) >> 11) >> 8;
  return static_cast<int>(std::min<int64_t>(r, 255));
}

void computeAlphaAboveLine(int* alphas, Fx l, Fx r, Fx dY, int fullAlpha) {
  int R = fxCeil(r);
  if (R == 0) return;
  if (R == 1) {
    alphas[0] = partialAlphaA(static_cast<int>(((static_cast<int64_t>(R) << 17) - l - r) >> 9), fullAlpha);
  } else {
    Fx first = kFxOne - l;
    Fx last = r - ((R - 1) << 16);
    Fx firstH = fxMul(first, dY);
    alphas[0] = fxMul(first, firstH) >> 9;
    int64_t alpha16 = static_cast<int64_t>(firstH) + (dY >> 1);
    for (int i = 1; i < R - 1; ++i) {
      alphas[i] = static_cast<int>((alpha16 >> 8) & 0xFF);
      alpha16 += dY;
    }
    alphas[R - 1] = fullAlpha - partialTriangleToAlpha(last, dY);
  }
}

void computeAlphaBelowLine(int* alphas, Fx l, Fx r, Fx dY, int fullAlpha) {
  int R = fxCeil(r);
  if (R == 0) return;
  if (R == 1) {
    alphas[0] = partialAlphaA(trapezoidToAlpha(l, r), fullAlpha);
  } else {
    Fx first = kFxOne - l;
    Fx last = r - ((R - 1) << 16);
    Fx lastH = fxMul(last, dY);
    alphas[R - 1] = fxMul(last, lastH) >> 9;
    int64_t alpha16 = static_cast<int64_t>(lastH) + (dY >> 1);
    for (int i = R - 2; i > 0; --i) {
      alphas[i] = static_cast<int>((alpha16 >> 8) & 0xFF);
      alpha16 += dY;
    }
    alphas[0] = fullAlpha - partialTriangleToAlpha(first, dY);
  }
}

void blitAaaTrapezoidRow(AlphaPlane& pl, int y, Fx ul, Fx ur, Fx ll, Fx lr, Fx lDY, Fx rDY, int fullAlpha) {
  int L = fxFloor(ul), R = fxCeil(lr);
  int len = R - L;
  if (len <= 0) return;
  if (len == 1) {
    int alpha = trapezoidToAlpha(ur - ul, lr - ll);
    pl.add(L, y, partialAlphaA(alpha, fullAlpha));
    if (fullAlpha == 255) pl.add(L, y, alpha - partialAlphaA(alpha, fullAlpha));
    return;
  }
  std::vector<int> alphas(len + 1, fullAlpha), temp(len + 1, 0);
  int uL = fxFloor(ul), lL = fxCeil(ll);
  if (uL + 2 == lL) {
    Fx first = (static_cast<Fx>(uL) << 16) + kFxOne - ul;
    Fx second = ll - ul - first;
    int a1 = fullAlpha - partialTriangleToAlpha(first, lDY);
    int a2 = partialTriangleToAlpha(second, lDY);
    alphas[0] = alphas[0] > a1 ? alphas[0] - a1 : 0;
    alphas[1] = alphas[1] > a2 ? alphas[1] - a2 : 0;
  } else {
    std::fill(temp.begin(), temp.end(), 0);
    computeAlphaBelowLine(temp.data() + uL - L, ul - (static_cast<Fx>(uL) << 16), ll - (static_cast<Fx>(uL) << 16), lDY, fullAlpha);
    for (int i = uL; i < lL; ++i) alphas[i - L] = alphas[i - L] > temp[i - L] ? alphas[i - L] - temp[i - L] : 0;
  }
  int uR = fxFloor(ur), lR = fxCeil(lr);
  if (uR + 2 == lR) {
    Fx first = (static_cast<Fx>(uR) << 16) + kFxOne - ur;
    Fx second = lr - ur - first;
    int a1 = partialTriangleToAlpha(first, rDY);
    int a2 = fullAlpha - partialTriangleToAlpha(second, rDY);
    if (len >= 2) {
      alphas[len - 2] = alphas[len - 2] > a1 ? alphas[len - 2] - a1 : 0;
      alphas[len - 1] = alphas[len - 1] > a2 ? alphas[len - 1] - a2 : 0;
    }
  } else {
    std::fill(temp.begin(), temp.end(), 0);
    computeAlphaAboveLine(temp.data() + uR - L, ur - (static_cast<Fx>(uR) << 16), lr - (static_cast<Fx>(uR) << 16), rDY, fullAlpha);
    for (int i = uR; i < lR; ++i) alphas[i - L] = alphas[i - L] > temp[i - L] ? alphas[i - L] - temp[i - L] : 0;
  }
  for (int i = 0; i < len; ++i) pl.add(L + i, y, alphas[i]);
}

// Skia's blit_trapezoid_row. (lt, rt) are the left and right edge x at the top of the strip, (lb, rb) at the bottom.
void blitTrapezoidRow(AlphaPlane& pl, int y, Fx lt, Fx rt, Fx lb, Fx rb, Fx lDY, Fx rDY, int fullAlpha) {
  if (lt > rt) return;
  if (lb > rb) lb = rb = (lb + rb) >> 1;
  const Fx ul = std::min(lt, lb), ll = std::max(lt, lb), ur = std::min(rt, rb), lr = std::max(rt, rb);
  if (ul == ur && ll == lr) return;
  int joinLeft = fxCeil(ll), joinRite = fxFloor(ur);
  if (joinLeft <= joinRite) {
    if (ul < ll || fxFloor(ul) < joinLeft) blitAaaTrapezoidRow(pl, y, ul, static_cast<Fx>(joinLeft) << 16, ll, static_cast<Fx>(joinLeft) << 16, lDY, kMaxS32, fullAlpha);
    if (joinLeft < joinRite) pl.addH(joinLeft, y, joinRite - joinLeft, fullAlpha);
    if (ur < lr || fxCeil(lr) > joinRite) blitAaaTrapezoidRow(pl, y, static_cast<Fx>(joinRite) << 16, ur, static_cast<Fx>(joinRite) << 16, lr, kMaxS32, rDY, fullAlpha);
  } else {
    blitAaaTrapezoidRow(pl, y, ul, ur, ll, lr, lDY, rDY, fullAlpha);
  }
}

// Edges far outside the mask region matter only through their winding. Pieces entirely left or right of the band
// [xmin, xmax] become vertical walls at its border and pieces crossing it are cut there, so no trapezoid row is wider than
// the band (the work and memory of a row stay bounded whatever the input).
void clipEdgesToBand(std::vector<AEdge>& edges, Fx xmin, Fx xmax) {
  for (AEdge& e : edges) {
    bool needed = false;
    for (const Piece& p : e.pieces) {
      const Fx xe = p.x0 + fxMul(p.dx, p.y1 - p.y0);
      if (std::min(p.x0, xe) < xmin || std::max(p.x0, xe) > xmax) {
        needed = true;
        break;
      }
    }
    if (!needed) continue;
    std::vector<Piece> out;
    for (const Piece& p : e.pieces) {
      const Fx xe = p.x0 + fxMul(p.dx, p.y1 - p.y0);
      if (std::min(p.x0, xe) >= xmin && std::max(p.x0, xe) <= xmax) {
        out.push_back(p);
        continue;
      }
      Fx cuts[4];
      int n = 0;
      cuts[n++] = p.y0;
      if (p.dx != 0) {
        Fx inner[2];
        int m = 0;
        for (Fx b : {xmin, xmax}) {
          const Fx yb = snapY(p.y0 + ((b - p.x0) * kFxOne) / p.dx);
          if (yb > p.y0 && yb < p.y1) inner[m++] = yb;
        }
        if (m == 2 && inner[0] > inner[1]) std::swap(inner[0], inner[1]);
        for (int i = 0; i < m; ++i) cuts[n++] = inner[i];
      }
      cuts[n++] = p.y1;
      for (int i = 0; i + 1 < n; ++i) {
        const Fx ya = cuts[i], yb = cuts[i + 1];
        if (yb <= ya) continue;
        const Fx xm = p.x0 + fxMul(p.dx, (ya + yb) / 2 - p.y0);
        Piece q = p;
        q.y0 = ya;
        q.y1 = yb;
        q.last = p.last && i + 2 == n;
        if (xm < xmin || xm > xmax) {
          q.x0 = xm < xmin ? xmin : xmax;
          q.dx = 0;
          q.dy = kMaxS32;
          q.smooth = false;
        } else {
          q.x0 = p.x0 + fxMul(p.dx, ya - p.y0);
        }
        out.push_back(q);
      }
    }
    if (out.empty()) out.push_back(Piece{xmin, e.pieces.front().y0, e.pieces.front().y0 + 1, 0, kMaxS32, false});
    e.pieces = std::move(out);
  }
}

// ---- smoothness (Skia is_smooth_enough) ------------------------------------------------------------------------------------

bool smoothEnough(const AEdge& thisE, const AEdge& nextE) {
  if (thisE.curve && !thisE.p().last) return thisE.p().smooth;
  return std::llabs(nextE.dX() - thisE.dX()) <= kFxOne && nextE.lowerY() - nextE.upperY() >= kFxOne;
}

bool smoothEnough(const AEdge& l, const AEdge& r, const AEdge& cur, const AEdge& cur2, int stopY) {
  if (cur.upperY() >= (static_cast<Fx>(stopY) << 16)) return false;
  if (l.lowerY() + kFxOne < r.lowerY()) return smoothEnough(l, cur);
  if (l.lowerY() > r.lowerY() + kFxOne) return smoothEnough(r, cur);
  return smoothEnough(l, cur) && smoothEnough(r, cur2);
}

inline int mulLow(Fx a, Fx b) { return static_cast<int>((a >> 8) * (b >> 8)); }

// ---- convex walker (aaa_walk_convex_edges) -------------------------------------------------------------------------------

void walkConvex(AlphaPlane& pl, std::vector<AEdge*>& list, int stopY, Fx leftBound, Fx riteBound) {
  // list ends with sentinel edges that start below every row, so `at` never runs off the end.
  auto at = [&](size_t i) -> AEdge* { return list[std::min(i, list.size() - 1)]; };
  // The sentinel starts at kMaxS32 (row 32768 in 16.16); a region taller than that must still stop at it instead of spinning on
  // an edge that never ends.
  auto pastEnd = [&](const AEdge* e) { return e->upperY() >= kMaxS32 || fxFloor(e->upperY()) >= stopY; };
  size_t next = 2;
  AEdge* leftE = list[0];
  AEdge* riteE = list[1];
  AEdge* currE = at(next);
  Fx y = std::max(leftE->upperY(), riteE->upperY());
  for (;;) {
    while (leftE->lowerY() <= y) {
      if (!leftE->update()) {
        if (pastEnd(currE)) return;
        leftE = currE;
        currE = at(++next);
      }
    }
    while (riteE->lowerY() <= y) {
      if (!riteE->update()) {
        if (pastEnd(currE)) return;
        riteE = currE;
        currE = at(++next);
      }
    }
    if (fxFloor(y) >= stopY) break;
    if (y < 0) {  // rows above the region are never drawn: jump to its top or the next piece end
      y = std::min({leftE->lowerY(), riteE->lowerY(), Fx(0)});
      leftE->goY(y);
      riteE->goY(y);
      continue;
    }
    leftE->goY(y);
    riteE->goY(y);
    if (leftE->x > riteE->x || (leftE->x == riteE->x && leftE->dX() > riteE->dX())) std::swap(leftE, riteE);

    Fx localBot = std::min(leftE->lowerY(), riteE->lowerY());
    if (smoothEnough(*leftE, *riteE, *currE, *at(next + 1), stopY)) localBot = fxCeilToFixed(localBot);
    localBot = std::min(localBot, static_cast<Fx>(stopY) << 16);

    Fx left = std::max(leftBound, leftE->x);
    const Fx dLeft = leftE->dX();
    Fx rite = std::min(riteBound, riteE->x);
    const Fx dRite = riteE->dX();
    if ((dLeft | dRite) == 0) {
      int fullLeft = fxCeil(left), fullRite = fxFloor(rite);
      Fx partialLeft = (static_cast<Fx>(fullLeft) << 16) - left, partialRite = rite - (static_cast<Fx>(fullRite) << 16);
      int fullTop = fxCeil(y), fullBot = fxFloor(localBot);
      Fx partialTop = (static_cast<Fx>(fullTop) << 16) - y, partialBot = localBot - (static_cast<Fx>(fullBot) << 16);
      if (fullTop > fullBot) {
        partialTop -= (kFxOne - partialBot);
        partialBot = 0;
      }
      if (fullRite >= fullLeft) {
        if (partialTop > 0) {
          if (partialLeft > 0) pl.add(fullLeft - 1, fullTop - 1, fixedToAlpha(mulLow(partialTop, partialLeft)));
          pl.addH(fullLeft, fullTop - 1, fullRite - fullLeft, fixedToAlpha(partialTop));
          if (partialRite > 0) pl.add(fullRite, fullTop - 1, fixedToAlpha(mulLow(partialTop, partialRite)));
        }
        if (fullBot > fullTop && (partialLeft > 0 || partialRite > 0 || fullRite > fullLeft))
          pl.addRect(fullLeft - 1, fullTop, fullRite - fullLeft, fullBot - fullTop, fixedToAlpha(partialLeft), fixedToAlpha(partialRite));
        if (partialBot > 0) {
          if (partialLeft > 0) pl.add(fullLeft - 1, fullBot, fixedToAlpha(mulLow(partialBot, partialLeft)));
          pl.addH(fullLeft, fullBot, fullRite - fullLeft, fixedToAlpha(partialBot));
          if (partialRite > 0) pl.add(fullRite, fullBot, fixedToAlpha(mulLow(partialBot, partialRite)));
        }
      } else {
        if (partialTop > 0) pl.add(fullLeft - 1, fullTop - 1, fixedToAlpha(mulLow(partialTop, rite - left)));
        if (fullBot > fullTop)
          for (int j = fullTop; j < fullBot; ++j) pl.add(fullLeft - 1, j, fixedToAlpha(rite - left));
        if (partialBot > 0) pl.add(fullLeft - 1, fullBot, fixedToAlpha(mulLow(partialBot, rite - left)));
      }
      y = localBot;
    } else {
      constexpr Fx kSnapDigit = kFxOne >> 4, kSnapHalf = kSnapDigit >> 1, kSnapMask = ~(kSnapDigit - 1);
      left += kSnapHalf;
      rite += kSnapHalf;
      int count = fxCeil(localBot) - fxFloor(y);
      if (count > 1) {
        if ((y & 0xFFFF) != 0) {
          --count;
          const Fx nextY = fxCeilToFixed(y + 1), dY = nextY - y;
          const Fx nextLeft = left + fxMul(dLeft, dY), nextRite = rite + fxMul(dRite, dY);
          blitTrapezoidRow(pl, fxFloor(y), left & kSnapMask, rite & kSnapMask, nextLeft & kSnapMask, nextRite & kSnapMask, leftE->dY(), riteE->dY(),
                           partialAlpha(255, dY));
          left = nextLeft;
          rite = nextRite;
          y = nextY;
        }
        while (count > 1) {
          --count;
          const Fx nextY = y + kFxOne;
          const Fx nextLeft = left + dLeft, nextRite = rite + dRite;
          blitTrapezoidRow(pl, fxFloor(y), left & kSnapMask, rite & kSnapMask, nextLeft & kSnapMask, nextRite & kSnapMask, leftE->dY(), riteE->dY(), 255);
          left = nextLeft;
          rite = nextRite;
          y = nextY;
        }
      }
      if (count > 0) {
        const Fx dY = localBot - y;
        const Fx nextLeft = left + fxMul(dLeft, dY), nextRite = rite + fxMul(dRite, dY);
        blitTrapezoidRow(pl, fxFloor(y), left & kSnapMask, rite & kSnapMask, nextLeft & kSnapMask, nextRite & kSnapMask, leftE->dY(), riteE->dY(),
                         partialAlpha(255, dY));
        left = nextLeft;
        rite = nextRite;
        y = localBot;
      }
      left -= kSnapHalf;
      rite -= kSnapHalf;
    }
    leftE->x = left;
    riteE->x = rite;
    leftE->y = riteE->y = y;
  }
}

// ---- Skia's convexity test, simplified -----------------------------------------------------------------------------------

bool isConvexPath(const Path& path) {
  std::vector<Point> pts;
  int moves = 0;
  for (const Path::Element& e : path.elements()) {
    switch (e.verb) {
      case Path::Verb::Move:
        if (++moves > 1) return false;
        pts.push_back(e.points[0]);
        break;
      case Path::Verb::Line: pts.push_back(e.points[0]); break;
      case Path::Verb::Quad: pts.push_back(e.points[0]); pts.push_back(e.points[1]); break;
      case Path::Verb::Cubic: pts.push_back(e.points[0]); pts.push_back(e.points[1]); pts.push_back(e.points[2]); break;
      case Path::Verb::Close: break;
    }
  }
  if (pts.size() < 3) return false;
  // Points closer than float noise are one point (a full circle's end lands a few ulps off its start).
  auto same = [](const Point& a, const Point& b) {
    const float tol = 1e-6f * std::max({std::fabs(a.x), std::fabs(a.y), 100.f});
    return std::fabs(a.x - b.x) <= tol && std::fabs(a.y - b.y) <= tol;
  };
  std::vector<Point> p;
  for (const Point& q : pts)
    if (p.empty() || !same(q, p.back())) p.push_back(q);
  while (p.size() > 1 && same(p.front(), p.back())) p.pop_back();
  const size_t n = p.size();
  if (n < 3) return false;
  int signCross = 0, xFlips = 0, yFlips = 0;
  int lastSx = 0, lastSy = 0, firstSx = 0, firstSy = 0;
  for (size_t i = 0; i < n; ++i) {
    const Point& a = p[i];
    const Point& b = p[(i + 1) % n];
    const Point& c = p[(i + 2) % n];
    const double abx = b.x - a.x, aby = b.y - a.y, bcx = c.x - b.x, bcy = c.y - b.y;
    const double cross = abx * bcy - aby * bcx;
    // Collinear control points (the handles of a quarter arc at an extremum) are only collinear up to the float rounding of
    // their absolute coordinates, which would otherwise read as a reflex turn depending on where the shape sits.
    if (std::fabs(cross) > 1e-5 * std::hypot(abx, aby) * std::hypot(bcx, bcy)) {
      const int s = cross > 0 ? 1 : -1;
      if (signCross != 0 && s != signCross) return false;
      signCross = s;
    }
    const double eps = 1e-4 * (std::fabs(abx) + std::fabs(aby));  // float noise on an axis-parallel handle is not a direction
    const int sx = abx > eps ? 1 : abx < -eps ? -1 : 0, sy = aby > eps ? 1 : aby < -eps ? -1 : 0;
    if (sx != 0) {
      if (lastSx != 0 && sx != lastSx) ++xFlips;
      if (firstSx == 0) firstSx = sx;
      lastSx = sx;
    }
    if (sy != 0) {
      if (lastSy != 0 && sy != lastSy) ++yFlips;
      if (firstSy == 0) firstSy = sy;
      lastSy = sy;
    }
  }
  if (firstSx != 0 && lastSx != firstSx) ++xFlips;
  if (firstSy != 0 && lastSy != firstSy) ++yFlips;
  return xFlips <= 2 && yFlips <= 2;
}

// ---- strip walker for non-convex paths (aaa_walk_edges) -------------------------------------------------------------------
//
// The active edges are kept in x order; each strip runs from y to the earliest end of a current line piece (or the next
// edge start, or the next whole row) and is cut into quarter / half row strips where the end is not on a whole row, as
// Skia does. Edge x at the strip top and bottom come from the piece covering that y. No x snapping happens here.

Fx xAtPiece(const AEdge& e, size_t idx, Fx y) { return e.pieces[idx].x0 + fxMul(e.pieces[idx].dx, y - e.pieces[idx].y0); }

void walkGeneric(AlphaPlane& pl, std::vector<AEdge*>& pending, FillRule rule, int stopY) {
  std::vector<AEdge*> active;
  size_t nextPending = 0;
  Fx y = pending.empty() ? 0 : pending[0]->upperY();
  struct Cross { AEdge* e; Fx xt, xb; };
  std::vector<Cross> cr;
  while ((!active.empty() || nextPending < pending.size()) && fxFloor(y) < stopY) {
    while (nextPending < pending.size() && pending[nextPending]->upperY() <= y) {
      AEdge* e = pending[nextPending++];
      e->reset();
      active.push_back(e);
    }
    if (active.empty()) {
      y = pending[nextPending]->upperY();
      continue;
    }
    if (y < 0) {  // rows above the region are never drawn: bring every edge to the top row at once
      while (nextPending < pending.size() && pending[nextPending]->upperY() <= 0) {
        AEdge* e = pending[nextPending++];
        e->reset();
        active.push_back(e);
      }
      for (size_t i = 0; i < active.size();) {
        AEdge* e = active[i];
        while (e->pieces[e->cur].y1 <= 0 && e->update()) {
        }
        if (e->pieces[e->cur].y1 <= 0) active.erase(active.begin() + i);
        else ++i;
      }
      y = 0;
      continue;
    }
    Fx nextY = fxCeilToFixed(y + 1);
    if (nextPending < pending.size()) nextY = std::min(nextY, pending[nextPending]->upperY());
    for (const AEdge* e : active) nextY = std::min(nextY, e->lowerY());
    if (nextY <= y) nextY = y + 1;
    if (((nextY - y) & (kFxOne >> 2)) != 0) nextY = y + (kFxOne >> 2);
    else if (((nextY - y) & (kFxOne >> 1)) != 0) nextY = y + (kFxOne >> 1);
    if (active.size() >= 2 && active.size() <= kMaxActiveEdges) {
      // Two edges that swap sides inside the strip (the arms of a self-intersecting star) end it where they meet.
      std::vector<std::pair<Fx, Fx>> sides;
      for (const AEdge* e : active) sides.emplace_back(xAtPiece(*e, e->cur, y), xAtPiece(*e, e->cur, nextY));
      std::sort(sides.begin(), sides.end());
      Fx meet = nextY;
      for (size_t i = 0; i + 1 < sides.size(); ++i) {
        const Fx gapTop = sides[i + 1].first - sides[i].first, gapBottom = sides[i].second - sides[i + 1].second;
        if (gapTop > 0 && gapBottom > 0) meet = std::min(meet, y + static_cast<Fx>(static_cast<double>(nextY - y) * gapTop / (gapTop + gapBottom)));
      }
      if (meet > y + 256 && meet < nextY) nextY = meet;
    }
    const int fullAlpha = fixedToAlpha(nextY - y);
    cr.clear();
    // A strip crossed by more edges than any real shape has (hostile input) is skipped to keep the work bounded.
    if (active.size() <= kMaxActiveEdges) {
      for (AEdge* e : active) cr.push_back(Cross{e, xAtPiece(*e, e->cur, y), xAtPiece(*e, e->cur, nextY)});
      std::sort(cr.begin(), cr.end(), [](const Cross& p, const Cross& q) { return p.xt + p.xb < q.xt + q.xb; });
    }
    int winding = 0;
    const Cross* leftC = nullptr;
    for (const Cross& c : cr) {
      bool was, is;
      if (rule == FillRule::EvenOdd) { was = winding & 1; winding += 1; is = winding & 1; }
      else { was = winding != 0; winding += c.e->winding; is = winding != 0; }
      if (!was && is) leftC = &c;
      else if (was && !is && leftC) blitTrapezoidRow(pl, fxFloor(y), leftC->xt, c.xt, leftC->xb, c.xb, leftC->e->dY(), c.e->dY(), fullAlpha);
    }
    for (size_t i = 0; i < active.size();) {
      AEdge* e = active[i];
      while (e->pieces[e->cur].y1 <= nextY && e->update()) {
      }
      if (e->pieces[e->cur].y1 <= nextY) active.erase(active.begin() + i);
      else ++i;
    }
    y = nextY;
  }
}

// Builds the edge objects of a device-space path whose origin is the region's.
std::vector<AEdge> buildEdgeObjects(const Path& path, const IntRect& region, bool reanchor) {
  EdgeBuilder b(static_cast<float>(region.x), static_cast<float>(region.y), reanchor);
  using P = EdgeBuilder::P;
  P cur, start;
  Point curRaw;
  bool open = false;
  auto closeSub = [&] {
    if (open && (cur.x != start.x || cur.y != start.y)) b.line(cur, start);
    cur = start;
  };
  for (const Path::Element& e : path.elements()) {
    switch (e.verb) {
      case Path::Verb::Move:
        closeSub();
        start = cur = b.map(e.points[0]);
        curRaw = e.points[0];
        open = true;
        break;
      case Path::Verb::Line: {
        P to = b.map(e.points[0]);
        b.line(cur, to);
        cur = to;
        curRaw = e.points[0];
        break;
      }
      case Path::Verb::Quad: {
        P c = b.map(e.points[0]), to = b.map(e.points[1]);
        b.quad(cur, c, to);
        cur = to;
        curRaw = e.points[1];
        break;
      }
      case Path::Verb::Cubic: {
        P c1 = b.map(e.points[0]), c2 = b.map(e.points[1]), to = b.map(e.points[2]);
        Point corner;
        if (quarterArcCorner(curRaw, e.points[0], e.points[1], e.points[2], corner))
          b.conic(cur, b.map(corner), to, 0.70710678f);
        else
          b.cubic(cur, c1, c2, to);
        cur = to;
        curRaw = e.points[2];
        break;
      }
      case Path::Verb::Close:
        closeSub();
        break;
    }
  }
  closeSub();
  return std::move(b.edges);
}

std::vector<float> rasterizeCoverage(const Path& devicePath, FillRule rule, const IntRect& region) {
  std::vector<float> plane(static_cast<size_t>(std::max<int64_t>(0, area(region))), 0.f);
  if (plane.empty() || area(region) > kMaxMaskPixels || devicePath.isEmpty()) return plane;
  const bool convexPath = isConvexPath(devicePath) && rule == FillRule::NonZero;
  std::vector<AEdge> edges = buildEdgeObjects(devicePath, region, !convexPath);
  if (edges.empty()) return plane;
  clipEdgesToBand(edges, -(Fx(8) << 16), (Fx(region.width) + 8) << 16);
  AlphaPlane pl(region.width, region.height);
  const bool convex = convexPath && edges.size() >= 2;
  if (convex) {
    Fx minX = INT64_MAX, maxX = INT64_MIN, maxY = INT64_MIN;
    std::vector<AEdge*> list;
    for (AEdge& e : edges) {
      e.reset();
      list.push_back(&e);
      for (const Piece& p : e.pieces) {
        minX = std::min(minX, std::min(p.x0, p.x0 + fxMul(p.dx, p.y1 - p.y0)));
        maxX = std::max(maxX, std::max(p.x0, p.x0 + fxMul(p.dx, p.y1 - p.y0)));
        maxY = std::max(maxY, p.y1);
      }
    }
    std::stable_sort(list.begin(), list.end(), [](const AEdge* a, const AEdge* b) {
      if (a->upperY() != b->upperY()) return a->upperY() < b->upperY();
      if (a->x != b->x) return a->x < b->x;
      return a->dX() < b->dX();
    });
    AEdge tail;
    tail.pieces.push_back(Piece{0, kMaxS32, kMaxS32, 0, kMaxS32, false});
    tail.reset();
    list.push_back(&tail);
    list.push_back(&tail);
    list.push_back(&tail);
    const int stopY = std::min<int>(region.height, fxCeil(maxY));
    walkConvex(pl, list, stopY, (minX >> 16) << 16, static_cast<Fx>(fxCeil(maxX)) << 16);
  } else {
    {
    std::vector<AEdge*> pend;
    for (AEdge& e : edges) {
      e.reset();
      pend.push_back(&e);
    }
    std::stable_sort(pend.begin(), pend.end(), [](const AEdge* a, const AEdge* b) {
      if (a->upperY() != b->upperY()) return a->upperY() < b->upperY();
      if (a->x != b->x) return a->x < b->x;
      return a->dX() < b->dX();
    });
    Fx maxY = 0;
    for (const AEdge& e : edges) maxY = std::max(maxY, e.pieces.back().y1);
    walkGeneric(pl, pend, rule, std::min<int>(region.height, fxCeil(maxY)));
  }
  }
  for (size_t i = 0; i < plane.size(); ++i) plane[i] = pl.a[i] / 255.f;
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
  // The box the shadow belongs to (device space): an outer shadow is kept outside it, an inset shadow inside it. Applied
  // after the blur with Skia's anti-aliased coverage of the box (Chrome clips with an anti-aliased rounded rect).
  std::optional<Path> box;
  bool keepOutsideBox = false;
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
// `boxCoverage` (visible-sized, optional) multiplies the alpha, or its complement when `outside` is set.
RefPtr<Bitmap> tintPlane(const std::vector<uint8_t>& alpha, const IntRect& plane, const IntRect& visible, Color color,
                         const std::vector<float>* boxCoverage = nullptr, bool outside = false) {
  auto out = makeRef<Bitmap>(visible.width, visible.height);
  const uint8_t r = color.r8(), g = color.g8(), b = color.b8();
  const float ca = std::clamp(color.a, 0.f, 1.f);
  for (int y = 0; y < visible.height; ++y) {
    const uint8_t* s = &alpha[static_cast<size_t>(visible.y - plane.y + y) * plane.width + (visible.x - plane.x)];
    uint8_t* d = out->row(y);
    const float* bc = boxCoverage ? &(*boxCoverage)[static_cast<size_t>(y) * visible.width] : nullptr;
    for (int x = 0; x < visible.width; ++x, d += 4) {
      float k = ca;
      if (bc) k *= outside ? 1.f - bc[x] : bc[x];
      int a = static_cast<int>(s[x] * k + 0.5f);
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

// The copy keeps the box's cornerShape: a bevel, squircle or notch corner stays that shape and only its extent and radius
// follow the spread (the radius rule above is the round-corner one; Backgrounds 3 does not define it for other shapes, and
// RoundedRect::toPath honours cornerShape only once gfx-raster-core lands, see the skipped BoxShadowKeepsCornerShape test).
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
  std::vector<float> boxCoverage;
  if (job.box) boxCoverage = rasterizeCoverage(*job.box, FillRule::NonZero, visible);
  RefPtr<Bitmap> tinted = tintPlane(*alphaPlane, job.region, visible, color, job.box ? &boxCoverage : nullptr, job.keepOutsideBox);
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
    job.box = box.toPath().transformed(T);
    job.keepOutsideBox = true;
    paintMask(*target_, std::move(job), natural, clip, shadow.color, alpha, pad);
    return;
  }

  // Inset shadow (Backgrounds 3 section 7.2): the area outside the hole (the box shrunk by the spread and moved by the
  // offset) is blurred and clipped to the box.
  Path boxDev = box.toPath().transformed(T);
  IntRect boxBounds = safeEnclosing(boxDev.bounds());
  IntRect natural = boxBounds.inflated(pad, pad);
  if (boxBounds.intersection(clip).isEmpty()) return;
  // The hole is the box moved by the offset and shrunk by the spread; a negative spread grows it the way an outer shadow's
  // spread does (zero radii stay square), see shadowShape.
  RoundedRect hole = shadowShape(box, -spread, offset);
  job.invert = true;
  job.edge = EdgeMode::Duplicate;
  if (hole.rect.width > 0 && hole.rect.height > 0) {
    hole.constrainRadii();
    if (!hole.isRounded() && T.preservesAxisAlignment()) {
      job.rect = T.mapRect(hole.rect);
    } else {
      // Chrome fills "outer rectangle minus hole" even-odd, which Skia rasterises as a non-convex path; the rectangle only
      // has to reach past the mask region.
      const IntRect reach = natural.inflated(2, 2);
      job.path.addRect(Rect(static_cast<float>(reach.x), static_cast<float>(reach.y), static_cast<float>(reach.width), static_cast<float>(reach.height)));
      job.path.addPath(hole.toPath().transformed(T));
      job.rule = FillRule::EvenOdd;
      job.invert = false;
    }
  } else {
    job.rect = Rect(0, 0, 0, 0);  // empty hole: everything inside the box is shadow
  }
  job.box = std::move(boxDev);
  paintMask(*target_, std::move(job), natural, clip, shadow.color, alpha, pad);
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
