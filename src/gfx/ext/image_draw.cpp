// Owner: gfx-raster-core. Bitmap drawing: drawBitmap with high-quality resampling, tiling and the projective warp.
//
// cpp_canvas can only blit at integer positions without filtering, so the source is resampled on the CPU straight
// into device pixels (fractional offsets and the AA of a fractional destination edge baked in), written with
// putImageData and composited 1:1 (capabilities §11.3). HighQuality follows Chrome's medium filter quality for
// `image-rendering: auto`: a box-filtered mip chain, the level chosen from the reduction ratio, then bilinear
// (verified against tests/probes/gfx-raster-core/images.ref.png); enlargement is bilinear.
#include <algorithm>
#include <cmath>
#include <memory>

#include "gfx/canvas_ext.h"
#include "gfx/ext/ext_internal.h"

namespace web::gfx {

namespace {

// --- mip chains ----------------------------------------------------------------------------------------------

// Premultiplied 8-bit levels of a bitmap region (straight alpha when the region is opaque).
struct Chain {
  bool opaque = false;
  std::vector<RefPtr<Bitmap>> levels;
};

struct ChainKey {
  uint64_t uid;
  uint32_t generation;
  int x, y, w, h;
  bool operator==(const ChainKey&) const = default;
};
struct ChainKeyHash {
  size_t operator()(const ChainKey& k) const {
    size_t h = std::hash<uint64_t>()(k.uid);
    for (int v : {static_cast<int>(k.generation), k.x, k.y, k.w, k.h}) h = h * 1000003u + static_cast<size_t>(v);
    return h;
  }
};
LruCache<ChainKey, std::shared_ptr<Chain>, ChainKeyHash>& chainCache() {
  static LruCache<ChainKey, std::shared_ptr<Chain>, ChainKeyHash> cache(96u << 20);
  return cache;
}

// Resampled results for repeated draws of the same bitmap at the same integer-aligned size.
struct DrawKey {
  ChainKey chain;
  int dw, dh;
  bool flipX, flipY;
  ImageSampling sampling;
  bool operator==(const DrawKey&) const = default;
};
struct DrawKeyHash {
  size_t operator()(const DrawKey& k) const {
    size_t h = ChainKeyHash()(k.chain);
    for (int v : {k.dw, k.dh, k.flipX ? 1 : 0, k.flipY ? 1 : 0, static_cast<int>(k.sampling)}) h = h * 1000003u + static_cast<size_t>(v);
    return h;
  }
};
LruCache<DrawKey, RefPtr<Bitmap>, DrawKeyHash>& drawCache() {
  static LruCache<DrawKey, RefPtr<Bitmap>, DrawKeyHash> cache(64u << 20);
  return cache;
}


std::shared_ptr<Chain> chainFor(const Bitmap& bm, const IntRect& region) {
  ChainKey key{bm.uid(), bm.generation(), region.x, region.y, region.width, region.height};
  if (auto* hit = chainCache().find(key)) return *hit;
  auto chain = std::make_shared<Chain>();
  const bool whole = region == IntRect(0, 0, bm.width(), bm.height());
  // Level 0 is always a private copy: callers may free or mutate their bitmap while the cache entry lives on.
  RefPtr<Bitmap> base = whole ? bm.clone() : bm.cropped(region);
  chain->opaque = base->isOpaque();
  if (!chain->opaque) base->premultiply();
  chain->levels.push_back(base);
  size_t cost = static_cast<size_t>(region.width) * region.height * 4 * 4 / 3 + 64;
  chainCache().insert(key, chain, cost);
  return chain;
}

// --- axis-aligned resampling -------------------------------------------------------------------------------------

struct Taps {
  std::vector<int> i0, i1;
  std::vector<uint8_t> sub;  // weight of i1 in sixteenths (bilinear)
};

// Taps for `count` output pixels starting at device index `first`, reproducing Skia's software sampler (what Chrome
// rasterises `<img>` with): sample positions come from single-precision pixel-centre arithmetic, bilinear weights are
// the top four fractional bits (floor(frac * 16)) and the products truncate. Verified against Chrome
// (tests/probes/gfx-raster-core/images.ref.png: most cells are pixel-exact).
// The destination spans [devStart, devStart + devLen) along this axis and shows source [srcStart, srcStart + srcLen)
// (region pixels, level-0 units); `flip` mirrors; `lo..hi` bound the usable texels of the level.
Taps buildTaps(int first, int count, double devStart, double devLen, double srcStart, double srcLen, bool flip, int levelSize, int baseSize,
               ImageSampling mode, bool perPixel) {
  Taps t;
  t.i0.resize(count);
  t.i1.resize(count);
  t.sub.assign(count, 0);
  // A mip level is an image in its own right (ceil(n / 2) pixels for odd n), so it maps to the destination with its own
  // size ratio, not exactly 1 / 2^level.
  const double scale = static_cast<double>(levelSize) / static_cast<double>(baseSize);
  const int lo = std::max(0, static_cast<int>(std::floor(srcStart * scale + 1e-6)));
  const int hi = std::min(levelSize - 1, std::max(lo, static_cast<int>(std::ceil((srcStart + srcLen) * scale - 1e-6)) - 1));
  const int firstPixel = static_cast<int>(std::floor(devStart));
  const float step = static_cast<float>(srcLen * scale) / static_cast<float>(devLen);
  const float dir = flip ? -step : step;
  const float origin = static_cast<float>((flip ? srcStart + srcLen : srcStart) * scale);
  // Skia's software sampler walks a span with a fixed-point position that starts at the first pixel's centre mapped
  // through the float matrix; vertically it maps every row's centre afresh. Chrome's images are positioned at integer
  // offsets and the two behave differently exactly at sample ties (an edge on a sample centre), which the 4-bit weights
  // make visible: horizontally the start is relative to the destination origin and the step is the fixed-point value of
  // the float scale; vertically each row is `centre * scale + translate` in single precision with the translation taken
  // from the absolute destination origin, rounded to 16.16. Both reproduce Chrome's pixels (cells 0-5, 7, 11-14 of
  // images.ref.png exactly).
  const __int128 one = static_cast<__int128>(1) << 32;
  auto fixedOf = [](double v) { return static_cast<__int128>(std::floor(std::clamp(v, -1e9, 1e9) * 4294967296.0)); };
  const __int128 fixedStep = fixedOf(static_cast<double>(dir));
  const float firstCentre = static_cast<float>(firstPixel + 0.5 - devStart);
  float translate;
  {
    float product = static_cast<float>(devStart) * dir;  // two statements: no fused multiply-add
    translate = origin - product;
  }
  auto rowToSource = [&](int pixel) {
    float s = (static_cast<float>(pixel) + 0.5f) * dir;
    s += translate;
    return s;
  };
  __int128 pos = fixedOf(static_cast<double>(firstCentre * dir + origin));
  pos += fixedStep * (first - firstPixel);
  for (int k = 0; k < count; ++k) {
    if (perPixel) pos = static_cast<__int128>(std::llround(std::clamp(static_cast<double>(rowToSource(first + k)), -1e9, 1e9) * 65536.0)) << 16;  // 16.16, rounded
    else if (k > 0) pos += fixedStep;
    __int128 p = mode == ImageSampling::Nearest ? pos : pos - one / 2;
    int64_t j = static_cast<int64_t>(p >> 32);
    if (mode == ImageSampling::Nearest) {
      int i = static_cast<int>(std::clamp<int64_t>(j, lo, hi));
      t.i0[k] = t.i1[k] = i;
    } else {
      t.sub[k] = static_cast<uint8_t>((p >> 28) & 15);
      t.i0[k] = static_cast<int>(std::clamp<int64_t>(j, lo, hi));
      t.i1[k] = static_cast<int>(std::clamp<int64_t>(j + 1, lo, hi));
    }
  }
  return t;
}

// One halving step of a mip chain, per axis. An even dimension averages pairs (a 2x2 box with truncation, exact against
// Chrome). An odd dimension is not halved by SkMipmap's 3-tap filter: Chrome's software image decode cache pre-scales
// to ceil(n / 2) (cc/paint MipMapUtil::GetLevelSize, SoftwareImageDecodeCache) with Skia's bilinear sampler, so the
// odd axis is a bilinear resample of the previous level to the ceil size. Verified against Chrome (images.ref.png cell 8).
RefPtr<Bitmap> halve(const Bitmap& s) {
  const int sw = s.width(), sh = s.height();
  const int dw = std::max(1, (sw + 1) / 2), dh = std::max(1, (sh + 1) / 2);
  auto out = makeRef<Bitmap>(dw, dh);
  if (sw % 2 == 0 && sh % 2 == 0) {
    // Even x even: plain 2x2 box with truncation.
    for (int y = 0; y < dh; ++y) {
      const uint8_t* r0 = s.row(2 * y);
      const uint8_t* r1 = s.row(2 * y + 1);
      uint8_t* d = out->row(y);
      for (int x = 0; x < dw; ++x) {
        const uint8_t* a = r0 + x * 8;
        const uint8_t* b = r1 + x * 8;
        for (int c = 0; c < 4; ++c) d[x * 4 + c] = static_cast<uint8_t>((4u * (a[c] + a[c + 4] + b[c] + b[c + 4])) / 16);
      }
    }
    return out;
  }
  // Odd axes: sample position (i + 0.5) * n / dn - 0.5 with full-precision weights (Skia's scalePixels, unlike the draw-time
  // sampler, does not quantise them to 4 bits; measured against Chrome on a 255 px source).
  struct FTaps {
    std::vector<int> i0, i1;
    std::vector<float> f;
  };
  auto axis = [](int sn, int dn) {
    FTaps t;
    t.i0.resize(dn);
    t.i1.resize(dn);
    t.f.assign(dn, 0.5f);
    for (int i = 0; i < dn; ++i) {
      if (sn % 2 == 0 || sn == 1) {
        t.i0[i] = std::min(2 * i, sn - 1);
        t.i1[i] = std::min(2 * i + 1, sn - 1);
        continue;
      }
      double pos = (i + 0.5) * static_cast<double>(sn) / dn - 0.5;
      double fl = std::floor(pos);
      t.f[i] = static_cast<float>(pos - fl);
      t.i0[i] = std::clamp(static_cast<int>(fl), 0, sn - 1);
      t.i1[i] = std::clamp(static_cast<int>(fl) + 1, 0, sn - 1);
    }
    return t;
  };
  const FTaps tx = axis(sw, dw), ty = axis(sh, dh);
  for (int y = 0; y < dh; ++y) {
    const uint8_t* r0 = s.row(ty.i0[y]);
    const uint8_t* r1 = s.row(ty.i1[y]);
    const float wy = ty.f[y];
    uint8_t* d = out->row(y);
    for (int x = 0; x < dw; ++x, d += 4) {
      const float wx = tx.f[x];
      const uint8_t* a = r0 + tx.i0[x] * 4;
      const uint8_t* b = r0 + tx.i1[x] * 4;
      const uint8_t* c = r1 + tx.i0[x] * 4;
      const uint8_t* e = r1 + tx.i1[x] * 4;
      for (int ch = 0; ch < 4; ++ch) {
        float top = a[ch] + (b[ch] - a[ch]) * wx, bot = c[ch] + (e[ch] - c[ch]) * wx;
        d[ch] = static_cast<uint8_t>(top + (bot - top) * wy + 0.5f);
      }
    }
  }
  return out;
}

// Builds levels up to `level` (fewer when the chain reaches 1x1) and returns the index actually available.
int ensureLevel(Chain& chain, int level) {
  while (static_cast<int>(chain.levels.size()) <= level) {
    const Bitmap& last = *chain.levels.back();
    if (last.width() == 1 && last.height() == 1) break;
    chain.levels.push_back(halve(last));
  }
  return std::min(level, static_cast<int>(chain.levels.size()) - 1);
}
// Mip level for a reduction ratio (HighQuality only): the largest level whose size still covers the destination
// (Chrome's MipMapUtil::GetLevelForSize).
int levelFor(double reductionX, double reductionY, ImageSampling mode) {
  if (mode != ImageSampling::HighQuality) return 0;
  double r = std::min(reductionX, reductionY);
  return r < 2 ? 0 : static_cast<int>(std::floor(std::log2(r) + 1e-9));
}

// Premultiplied bilinear sample (4-bit weights, truncating like Skia's legacy sampler) written as straight RGBA.
inline void storeSample(uint8_t* d, const unsigned p[4], bool opaque, float cov) {
  if (opaque) {
    d[0] = static_cast<uint8_t>(p[0]);
    d[1] = static_cast<uint8_t>(p[1]);
    d[2] = static_cast<uint8_t>(p[2]);
    d[3] = cov >= 1.f ? 255 : static_cast<uint8_t>(255.f * cov + 0.5f);
  } else if (p[3] > 0) {
    float k = 255.f / static_cast<float>(p[3]);
    d[0] = static_cast<uint8_t>(std::min(255.f, static_cast<float>(p[0]) * k + 0.5f));
    d[1] = static_cast<uint8_t>(std::min(255.f, static_cast<float>(p[1]) * k + 0.5f));
    d[2] = static_cast<uint8_t>(std::min(255.f, static_cast<float>(p[2]) * k + 0.5f));
    d[3] = static_cast<uint8_t>(std::min(255.f, static_cast<float>(p[3]) * cov + 0.5f));
  }
}

// Straight-alpha RGBA for the device rect `out`, sampling `chain` so that `dev` shows the source rect `src`
// (region pixel units). Pixels at the edges of a fractional `dev` get proportional alpha.
RefPtr<Bitmap> renderAxisAligned(Chain& chain, const Rect& src, const Rect& dev, bool flipX, bool flipY, const IntRect& out,
                                 ImageSampling mode) {
  auto result = makeRef<Bitmap>(out.width, out.height);
  if (result->width() != out.width || result->height() != out.height) return result;  // over the bitmap size cap
  const int level = levelFor(src.width / dev.width, src.height / dev.height, mode);
  const int actual = ensureLevel(chain, level);
  const Bitmap& lv = *chain.levels[actual];
  Taps tx = buildTaps(out.x, out.width, dev.x, dev.width, src.x, src.width, flipX, lv.width(), chain.levels[0]->width(), mode, false);
  Taps ty = buildTaps(out.y, out.height, dev.y, dev.height, src.y, src.height, flipY, lv.height(), chain.levels[0]->height(), mode, mode != ImageSampling::Nearest);
  const bool fracX = std::fabs(dev.x - std::round(dev.x)) > 1e-4f || std::fabs(dev.right() - std::round(dev.right())) > 1e-4f;
  std::vector<float> covX(out.width, 1.f);
  if (fracX)
    for (int x = 0; x < out.width; ++x) covX[x] = std::clamp(std::min<float>(out.x + x + 1, dev.right()) - std::max<float>(out.x + x, dev.x), 0.f, 1.f);
  std::vector<unsigned> top(static_cast<size_t>(out.width) * 4), bot(static_cast<size_t>(out.width) * 4);
  for (int y = 0; y < out.height; ++y) {
    float cy = std::clamp(std::min<float>(out.y + y + 1, dev.bottom()) - std::max<float>(out.y + y, dev.y), 0.f, 1.f);
    const uint8_t* r0 = lv.row(ty.i0[y]);
    const uint8_t* r1 = lv.row(ty.i1[y]);
    const unsigned wy = ty.sub[y];
    uint8_t* d = result->row(y);
    if (mode == ImageSampling::Nearest) {
      for (int x = 0; x < out.width; ++x, d += 4) {
        const uint8_t* a = r0 + tx.i0[x] * 4;
        unsigned p[4] = {a[0], a[1], a[2], a[3]};
        storeSample(d, p, chain.opaque, covX[x] * cy);
      }
      continue;
    }
    for (int x = 0; x < out.width; ++x) {
      const unsigned wx = tx.sub[x];
      const uint8_t* a = r0 + tx.i0[x] * 4;
      const uint8_t* b = r0 + tx.i1[x] * 4;
      const uint8_t* c = r1 + tx.i0[x] * 4;
      const uint8_t* e = r1 + tx.i1[x] * 4;
      for (int ch = 0; ch < 4; ++ch) {
        top[x * 4 + ch] = a[ch] * (16 - wx) + b[ch] * wx;
        bot[x * 4 + ch] = c[ch] * (16 - wx) + e[ch] * wx;
      }
    }
    for (int x = 0; x < out.width; ++x, d += 4) {
      unsigned p[4];
      for (int ch = 0; ch < 4; ++ch) p[ch] = (top[x * 4 + ch] * (16 - wy) + bot[x * 4 + ch] * wy) >> 8;
      storeSample(d, p, chain.opaque, covX[x] * cy);
    }
  }
  return result;
}

// --- general warps ------------------------------------------------------------------------------------------------

struct Homography {
  double m[9];  // device (x, y, 1) -> (u w, v w, w) in region pixels
};

std::optional<Homography> invertHomography(const double h[9]) {
  double a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7], i = h[8];
  double A = e * i - f * hh, B = -(d * i - f * g), C = d * hh - e * g;
  double det = a * A + b * B + c * C;
  if (!(std::fabs(det) > 1e-18) || !std::isfinite(det)) return std::nullopt;
  double k = 1 / det;
  Homography r{{A * k, -(b * i - c * hh) * k, (b * f - c * e) * k, B * k, (a * i - c * g) * k, -(a * f - c * d) * k, C * k,
                -(a * hh - b * g) * k, (a * e - b * d) * k}};
  return r;
}

// Resamples `chain` for every device pixel of `out` by inverse mapping pixel centres through `inv`; the level comes
// from the screen-space derivative (floor of log2 of the footprint, HighQuality only). Positions outside the source
// clamp to its edge; the caller multiplies in the coverage of the destination shape.
RefPtr<Bitmap> renderWarp(Chain& chain, const Homography& inv, const IntRect& out, ImageSampling mode, bool quantised) {
  auto result = makeRef<Bitmap>(out.width, out.height);
  if (result->width() != out.width || result->height() != out.height) return result;  // over the bitmap size cap
  const double* h = inv.m;
  for (int y = 0; y < out.height; ++y) {
    uint8_t* d = result->row(y);
    for (int x = 0; x < out.width; ++x, d += 4) {
      double X = out.x + x + 0.5, Y = out.y + y + 0.5;
      double ww = h[6] * X + h[7] * Y + h[8];
      if (!(ww > 1e-12)) continue;
      double u = (h[0] * X + h[1] * Y + h[2]) / ww, v = (h[3] * X + h[4] * Y + h[5]) / ww;
      int level = 0;
      if (mode == ImageSampling::HighQuality) {
        double dudx = (h[0] - u * h[6]) / ww, dvdx = (h[3] - v * h[6]) / ww;
        double dudy = (h[1] - u * h[7]) / ww, dvdy = (h[4] - v * h[7]) / ww;
        double foot = std::max(std::hypot(dudx, dvdx), std::hypot(dudy, dvdy));
        if (foot >= 2) level = static_cast<int>(std::floor(std::log2(foot) + 1e-9));
      }
      const int actual = ensureLevel(chain, level);
      const Bitmap& lv = *chain.levels[actual];
      double pu = u * lv.width() / chain.levels[0]->width(), pv = v * lv.height() / chain.levels[0]->height();
      if (!std::isfinite(pu) || !std::isfinite(pv)) continue;
      unsigned p[4];
      if (mode == ImageSampling::Nearest) {
        int ix = std::clamp(static_cast<int>(std::floor(std::clamp(pu, -1e9, 1e9))), 0, lv.width() - 1);
        int iy = std::clamp(static_cast<int>(std::floor(std::clamp(pv, -1e9, 1e9))), 0, lv.height() - 1);
        const uint8_t* px = lv.row(iy) + ix * 4;
        for (int c = 0; c < 4; ++c) p[c] = px[c];
      } else {
        // Affine warps use Skia's sampler (4-bit bilinear weights, truncating products: cell 9 of images.ref.png); Chrome's
        // perspective images match full-precision weights better (cell 10).
        double qu = std::clamp(pu, -1e9, 1e9) - 0.5, qv = std::clamp(pv, -1e9, 1e9) - 0.5;
        double fu = std::floor(qu), fv = std::floor(qv);
        const double kw = quantised ? 16 : 256;
        unsigned wx = static_cast<unsigned>((qu - fu) * kw), wy = static_cast<unsigned>((qv - fv) * kw);
        int x0 = std::clamp(static_cast<int>(fu), 0, lv.width() - 1), x1 = std::clamp(static_cast<int>(fu) + 1, 0, lv.width() - 1);
        int y0 = std::clamp(static_cast<int>(fv), 0, lv.height() - 1), y1 = std::clamp(static_cast<int>(fv) + 1, 0, lv.height() - 1);
        const uint8_t* a = lv.row(y0) + x0 * 4;
        const uint8_t* b = lv.row(y0) + x1 * 4;
        const uint8_t* c = lv.row(y1) + x0 * 4;
        const uint8_t* e = lv.row(y1) + x1 * 4;
        const unsigned one = quantised ? 16 : 256, shift = quantised ? 8 : 16;
        for (int ch = 0; ch < 4; ++ch) {
          unsigned top = a[ch] * (one - wx) + b[ch] * wx, bot = c[ch] * (one - wx) + e[ch] * wx;
          p[ch] = (top * (one - wy) + bot * wy) >> shift;
        }
      }
      storeSample(d, p, chain.opaque, 1.f);
    }
  }
  return result;
}

// Multiplies the alpha of `bmp` (placed at `rect`) by `mask`.
void applyMask(Bitmap& bmp, const IntRect& rect, const CoverageMask& mask) {
  for (int y = 0; y < bmp.height(); ++y) {
    uint8_t* d = bmp.row(y);
    for (int x = 0; x < bmp.width(); ++x, d += 4) {
      unsigned c = mask.at(rect.x + x, rect.y + y);
      if (c != 255) d[3] = static_cast<uint8_t>((d[3] * c + 127) / 255);
    }
  }
}

bool allFinite(const Rect& r) { return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height); }
}  // namespace

namespace ext_internal {
void clearGlyphMaskCache();  // glyphs.cpp
}

void ExtCanvas::clearCaches() {
  chainCache().clear();
  drawCache().clear();
  ext_internal::clearGlyphMaskCache();
}

void ExtCanvas::blendDevice(const Bitmap& src, IntPoint at, BlendMode mode, float opacity) {
  IntRect r = IntRect(at.x, at.y, src.width(), src.height())
                  .intersection(impl_->state.clipBounds)
                  .intersection(IntRect(0, 0, width(), height()));
  if (r.isEmpty()) return;
  RefPtr<Bitmap> dst = readPixels(r);
  if (!dst || dst->isEmpty()) return;
  const float alpha = impl_->state.alpha * opacity;
  for (int y = 0; y < r.height; ++y)
    for (int x = 0; x < r.width; ++x) {
      Color s = src.pixel(r.x - at.x + x, r.y - at.y + y);
      s.a *= alpha;
      if (s.a <= 0) continue;
      dst->setPixel(x, y, blendPixel(s, dst->pixel(x, y), mode));
    }
  // The replacement honours the clip coverage: writePixels clears the area under the clip and draws the result under it.
  float savedAlpha = impl_->state.alpha;
  target_->setGlobalAlpha(1);
  writePixels(*dst, IntPoint(r.x, r.y));
  target_->setGlobalAlpha(savedAlpha);
}

void ExtCanvas::drawBitmap(const Bitmap& bitmap, const Rect& dest, const Rect& srcIn, ImageSampling sampling, float opacity, BlendMode blend) {
  if (bitmap.isEmpty() || !allFinite(dest) || !allFinite(srcIn) || dest.isEmpty() || srcIn.isEmpty() || !(opacity > 0) ||
      impl_->state.alpha <= 0)
    return;
  // Clip the source rect to the bitmap, shrinking the destination in proportion (drawImage semantics).
  Rect s = srcIn.intersection(Rect(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height())));
  if (s.isEmpty()) return;
  Rect d = dest;
  if (!(s == srcIn)) {
    float kx = dest.width / srcIn.width, ky = dest.height / srcIn.height;
    d = Rect(dest.x + (s.x - srcIn.x) * kx, dest.y + (s.y - srcIn.y) * ky, s.width * kx, s.height * ky);
  }
  const IntRect region = enclosingIntRect(s).intersection(IntRect(0, 0, bitmap.width(), bitmap.height()));
  const AffineTransform& t = impl_->state.transform;
  const IntRect canvasRect(0, 0, width(), height());
  auto emit = [&](const Bitmap& out, IntPoint at) {
    if (blend == BlendMode::Normal || blend == BlendMode::SourceOver) compositeDevice(out, at, opacity);
    else blendDevice(out, at, blend, opacity);
  };

  if (t.b == 0 && t.c == 0 && t.a != 0 && t.d != 0) {
    double x0 = t.a * d.x + t.e, x1 = t.a * d.right() + t.e, y0 = t.d * d.y + t.f, y1 = t.d * d.bottom() + t.f;
    const bool flipX = x1 < x0, flipY = y1 < y0;
    if (flipX) std::swap(x0, x1);
    if (flipY) std::swap(y0, y1);
    if (!std::isfinite(x0) || !std::isfinite(y0) || std::fabs(x0) > 1e9 || std::fabs(y0) > 1e9) return;
    // Resampled relative to the image's own whole device pixel (`o`), so the same image moved by whole device pixels gives the
    // same pixels moved: a compositor tile and a full repaint place it at different device positions, and float positions of
    // different magnitudes round differently (as rasterizePath does for paths).
    const IntPoint o(static_cast<int>(std::floor(x0)), static_cast<int>(std::floor(y0)));
    Rect dev(static_cast<float>(x0 - o.x), static_cast<float>(y0 - o.y), static_cast<float>(x1 - x0), static_cast<float>(y1 - y0));
    if (dev.isEmpty() || !allFinite(dev)) return;
    IntRect full = enclosingIntRect(dev).moved(o);
    IntRect vis = full.intersection(impl_->state.clipBounds).intersection(canvasRect);
    if (vis.isEmpty()) return;
    const bool aligned = full.width > 0 && std::fabs(dev.x - (full.x - o.x)) < 1e-3f && std::fabs(dev.y - (full.y - o.y)) < 1e-3f &&
                         std::fabs(dev.width - std::round(dev.width)) < 1e-3f && std::fabs(dev.height - std::round(dev.height)) < 1e-3f;
    // 1:1 integer blit: no resampling at all, the source pixels are the destination pixels.
    if (aligned && !flipX && !flipY && std::round(dev.width) == s.width && std::round(dev.height) == s.height &&
        s == Rect(static_cast<float>(region.x), static_cast<float>(region.y), static_cast<float>(region.width), static_cast<float>(region.height))) {
      RefPtr<Bitmap> crop;
      const Bitmap* blit = &bitmap;
      if (!(region == IntRect(0, 0, bitmap.width(), bitmap.height()))) {
        crop = bitmap.cropped(region);
        blit = crop.get();
      }
      emit(*blit, IntPoint(o.x + static_cast<int>(std::round(dev.x)), o.y + static_cast<int>(std::round(dev.y))));
      return;
    }
    std::shared_ptr<Chain> chain = chainFor(bitmap, region);
    Rect srcRel(s.x - region.x, s.y - region.y, s.width, s.height);
    const bool cacheable = aligned && vis == full;
    DrawKey key{{bitmap.uid(), bitmap.generation(), region.x, region.y, region.width, region.height},
                full.width, full.height, flipX, flipY, sampling};
    // The key omits the source rect, which is fixed by `region` only when s is the whole region: cache that case.
    const bool wholeRegion = s == Rect(static_cast<float>(region.x), static_cast<float>(region.y), static_cast<float>(region.width), static_cast<float>(region.height));
    if (cacheable && wholeRegion) {
      if (auto* hit = drawCache().find(key)) {
        emit(**hit, IntPoint(full.x, full.y));
        return;
      }
    }
    IntRect target = (cacheable && wholeRegion) ? full : vis;
    RefPtr<Bitmap> out = renderAxisAligned(*chain, srcRel, dev, flipX, flipY, target.moved(IntPoint(-o.x, -o.y)), sampling);
    if (cacheable && wholeRegion) drawCache().insert(key, out, static_cast<size_t>(out->width()) * out->height() * 4 + 64);
    emit(*out, IntPoint(target.x, target.y));
    return;
  }

  // Rotation, skew and 90-degree turns: inverse-map every pixel, coverage from the transformed quad.
  auto inv = t.inverse();
  if (!inv) return;
  Point corners[4] = {t.map(Point(d.x, d.y)), t.map(Point(d.right(), d.y)), t.map(Point(d.right(), d.bottom())), t.map(Point(d.x, d.bottom()))};
  std::vector<std::vector<Point>> poly{{corners[0], corners[1], corners[2], corners[3]}};
  IntRect clipArea = impl_->state.clipBounds.intersection(canvasRect);
  CoverageMask mask = rasterizeCoverage(poly, FillRule::NonZero, clipArea);
  if (mask.isEmpty()) return;
  // device -> user -> region pixels
  AffineTransform toSrc = AffineTransform::translation(s.x - region.x, s.y - region.y) *
                          AffineTransform::scaling(s.width / d.width, s.height / d.height) * AffineTransform::translation(-d.x, -d.y) * *inv;
  Homography h{{toSrc.a, toSrc.c, toSrc.e, toSrc.b, toSrc.d, toSrc.f, 0, 0, 1}};
  std::shared_ptr<Chain> chain = chainFor(bitmap, region);
  RefPtr<Bitmap> out = renderWarp(*chain, h, mask.rect, sampling, true);
  applyMask(*out, mask.rect, mask);
  emit(*out, IntPoint(mask.rect.x, mask.rect.y));
}

void ExtCanvas::drawBitmapProjective(const Bitmap& bitmap, const Transform& transform, float opacity, ImageSampling sampling) {
  if (bitmap.isEmpty() || !(opacity > 0) || impl_->state.alpha <= 0) return;
  // Homography bitmap pixel -> device (the x, y, w rows and columns of the 4x4).
  double fwd[9] = {transform.at(0, 0), transform.at(0, 1), transform.at(0, 3), transform.at(1, 0), transform.at(1, 1),
                   transform.at(1, 3), transform.at(3, 0), transform.at(3, 1), transform.at(3, 3)};
  for (double v : fwd)
    if (!std::isfinite(v)) return;
  auto inv = invertHomography(fwd);
  if (!inv) return;
  // The image quad in device space, clipped to the half space w > epsilon (points behind the eye are dropped).
  struct V {
    double x, y, w;
  };
  const double bw = bitmap.width(), bh = bitmap.height();
  const double pts[4][2] = {{0, 0}, {bw, 0}, {bw, bh}, {0, bh}};
  std::vector<V> in;
  for (auto& p : pts) in.push_back({fwd[0] * p[0] + fwd[1] * p[1] + fwd[2], fwd[3] * p[0] + fwd[4] * p[1] + fwd[5], fwd[6] * p[0] + fwd[7] * p[1] + fwd[8]});
  constexpr double kEps = 1e-4;
  std::vector<V> clipped;
  for (size_t i = 0; i < in.size(); ++i) {
    V a = in[i], b = in[(i + 1) % in.size()];
    bool ain = a.w > kEps, bin = b.w > kEps;
    if (ain) clipped.push_back(a);
    if (ain != bin) {
      double k = (kEps - a.w) / (b.w - a.w);
      clipped.push_back({a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, kEps});
    }
  }
  if (clipped.size() < 3) return;
  std::vector<Point> poly;
  for (const V& v : clipped)
    poly.push_back(Point(static_cast<float>(std::clamp(v.x / v.w, -1e7, 1e7)), static_cast<float>(std::clamp(v.y / v.w, -1e7, 1e7))));
  CoverageMask mask = rasterizeCoverage({poly}, FillRule::NonZero, impl_->state.clipBounds.intersection(IntRect(0, 0, width(), height())));
  if (mask.isEmpty()) return;
  std::shared_ptr<Chain> chain = chainFor(bitmap, IntRect(0, 0, bitmap.width(), bitmap.height()));
  RefPtr<Bitmap> out = renderWarp(*chain, *inv, mask.rect, sampling, false);
  applyMask(*out, mask.rect, mask);
  compositeDevice(*out, IntPoint(mask.rect.x, mask.rect.y), opacity);
}

void ExtCanvas::drawBitmapTiled(const Bitmap& bitmap, const Rect& tile, const Rect& area, Size spacing, ImageSampling sampling) {
  if (bitmap.isEmpty() || !allFinite(tile) || !allFinite(area) || tile.isEmpty() || area.isEmpty() || !std::isfinite(spacing.width) ||
      !std::isfinite(spacing.height))
    return;
  spacing.clampNegativeToZero();
  const AffineTransform& t = impl_->state.transform;
  const IntRect canvasRect(0, 0, width(), height());
  const double tw = tile.width * std::fabs(t.a), th = tile.height * std::fabs(t.d);
  const double sx = spacing.width * std::fabs(t.a), sy = spacing.height * std::fabs(t.d);
  auto integral = [](double v) { return std::fabs(v - std::round(v)) < 1e-3; };
  const bool axis = t.b == 0 && t.c == 0 && t.a > 0 && t.d > 0;
  // Resampling a whole tile only pays off when the tile is not much larger than what is visible; a huge tile over a small area
  // goes through the general path, whose cost is bounded by the visible area (drawBitmap renders only the clipped part).
  bool smallTile = false;
  IntRect visInt;
  // Replicating resampled integer tiles is exact only for 1:1 tiles or spaced ones; a scaled tile without spacing goes to the
  // pattern path, which wraps the bilinear footprint across tile edges like Chrome.
  const bool replicable = (spacing.width != 0 || spacing.height != 0) || (tw == bitmap.width() && th == bitmap.height());
  if (replicable && axis && integral(tw) && integral(th) && integral(sx) && integral(sy) && integral(t.a * tile.x + t.e) && integral(t.d * tile.y + t.f)) {
    Rect devArea0 = t.mapRect(area);
    visInt = enclosingIntRect(devArea0).intersection(impl_->state.clipBounds).intersection(canvasRect);
    if (visInt.isEmpty()) return;
    const double tileArea = tw * th, visArea = static_cast<double>(visInt.width) * visInt.height;
    smallTile = tileArea <= std::max(4.0 * visArea, 65536.0);
  }
  if (smallTile) {
    // Integer device tiles: resample one tile, then replicate it across the visible part of `area`.
    IntRect vis = visInt;
    const int w = static_cast<int>(std::lround(tw)), h = static_cast<int>(std::lround(th));
    const int px = w + static_cast<int>(std::lround(sx)), py = h + static_cast<int>(std::lround(sy));
    const int ox = static_cast<int>(std::lround(t.a * tile.x + t.e)), oy = static_cast<int>(std::lround(t.d * tile.y + t.f));
    if (w <= 0 || h <= 0) return;
    IntRect region(0, 0, bitmap.width(), bitmap.height());
    std::shared_ptr<Chain> chain = chainFor(bitmap, region);
    RefPtr<Bitmap> rendered;
    const Bitmap* one = &bitmap;
    if (w != bitmap.width() || h != bitmap.height()) {
      rendered = renderAxisAligned(*chain, Rect(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height())),
                                   Rect(0, 0, static_cast<float>(w), static_cast<float>(h)), false, false, IntRect(0, 0, w, h), sampling);
      one = rendered.get();
      if (!one || one->width() != w || one->height() != h) return;
    }
    Bitmap out(vis.width, vis.height);
    // Pixels outside devArea's fractional edge keep full coverage here: tiled areas are pixel-snapped by the painter.
    for (int y = 0; y < vis.height; ++y) {
      int ty = ((vis.y + y - oy) % py + py) % py;
      if (ty >= h) continue;
      const uint8_t* srow = one->row(ty);
      uint8_t* drow = out.row(y);
      for (int x = 0; x < vis.width; ++x) {
        int tx = ((vis.x + x - ox) % px + px) % px;
        if (tx >= w) continue;
        std::copy(srow + tx * 4, srow + tx * 4 + 4, drow + x * 4);
      }
    }
    compositeDevice(out, IntPoint(vis.x, vis.y));
    return;
  }
  // General case (fractional tile, spacing or offset; flips, rotations and skews). Chrome tiles with an image shader, so
  // the area is filled once from a repeating pattern: no per-tile anti-aliased edges (no seams) and a cost bounded by the
  // visible area, never by the number of tiles.
  Rect devArea = t.mapRect(area);
  auto invT = t.inverse();
  if (devArea.isEmpty() || !allFinite(devArea) || !invT) return;
  const IntRect vis = enclosingIntRect(devArea).intersection(impl_->state.clipBounds).intersection(canvasRect);
  if (vis.isEmpty()) return;
  const double stepX = static_cast<double>(tile.width) + spacing.width, stepY = static_cast<double>(tile.height) + spacing.height;
  // One period (tile plus spacing) in device pixels along each tile axis.
  const double periodX = stepX * std::hypot(t.a, t.b), periodY = stepY * std::hypot(t.c, t.d);
  if (!std::isfinite(periodX) || !std::isfinite(periodY) || !(periodX > 0) || !(periodY > 0) || !std::isfinite(stepX) || !std::isfinite(stepY))
    return;
  constexpr double kMaxPatternDim = 4096, kMaxPatternPixels = 16u << 20;
  const double visArea = static_cast<double>(vis.width) * vis.height;
  if (periodX * periodY > std::min(std::max(4.0 * visArea, 65536.0), kMaxPatternPixels)) {
    // A period much larger than the visible part: only a few tiles are visible, so draw those directly (drawBitmap renders
    // just the clipped part). Count them over the visible range.
    Rect user = invT->mapRect(Rect(static_cast<float>(vis.x), static_cast<float>(vis.y), static_cast<float>(vis.width), static_cast<float>(vis.height)))
                    .intersection(area);
    const double fi0 = std::floor((user.x - tile.x) / stepX), fi1 = std::ceil((user.right() - tile.x) / stepX);
    const double fj0 = std::floor((user.y - tile.y) / stepY), fj1 = std::ceil((user.bottom() - tile.y) / stepY);
    if (std::isfinite(fi0) && std::isfinite(fi1) && std::isfinite(fj0) && std::isfinite(fj1) && std::fabs(fi0) < 1e9 && std::fabs(fi1) < 1e9 &&
        std::fabs(fj0) < 1e9 && std::fabs(fj1) < 1e9 && (fi1 - fi0) * (fj1 - fj0) <= 4096) {
      save();
      clipRect(area);
      Rect srcAll(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height()));
      for (int j = static_cast<int>(fj0); j < static_cast<int>(fj1); ++j)
        for (int i = static_cast<int>(fi0); i < static_cast<int>(fi1); ++i)
          drawBitmap(bitmap, Rect(static_cast<float>(tile.x + i * stepX), static_cast<float>(tile.y + j * stepY), tile.width, tile.height), srcAll, sampling);
      restore();
      return;
    }
    // Many tiles of a thin or enormous period: fall through to a pattern of bounded size (resolution reduced if needed).
  }
  const int pw = static_cast<int>(std::clamp(std::llround(std::min(periodX, kMaxPatternDim)), 1ll, 4096ll));
  const int ph = static_cast<int>(std::clamp(std::llround(std::min(periodY, kMaxPatternDim)), 1ll, 4096ll));
  Paint paint;
  paint.kind = Paint::Kind::Image;
  paint.repeatX = paint.repeatY = true;
  paint.smooth = sampling != ImageSampling::Nearest;
  // Without spacing the pattern is the mip level Skia would pick for the period (level 0 when magnifying), sampled once by
  // the image paint: bilinear with wrap-around at the tile edges, as Chrome's repeating image shader does. Resampling to the
  // rounded period first would filter a fractional tile twice.
  if (spacing.width == 0 && spacing.height == 0) {
    std::shared_ptr<Chain> chain = chainFor(bitmap, IntRect(0, 0, bitmap.width(), bitmap.height()));
    const int level = ensureLevel(*chain, levelFor(bitmap.width() / periodX, bitmap.height() / periodY, sampling));
    RefPtr<Bitmap> lv = chain->levels[level]->clone();
    if (!lv || lv->width() != chain->levels[level]->width()) return;
    if (!chain->opaque) lv->unpremultiply();
    paint.image = lv;
    paint.imageTransform = t * AffineTransform::translation(tile.x, tile.y) *
                           AffineTransform::scaling(static_cast<double>(tile.width) / lv->width(), static_cast<double>(tile.height) / lv->height());
    Path rect;
    rect.addRect(area);
    fillPath(rect, paint);
    return;
  }
  // Resample the tile once to its share of the pattern period (spacing stays transparent), at device resolution.
  int ptw = std::clamp(static_cast<int>(std::lround(pw * static_cast<double>(tile.width) / stepX)), 1, pw);
  int pth = std::clamp(static_cast<int>(std::lround(ph * static_cast<double>(tile.height) / stepY)), 1, ph);
  // A small spacing must not round away: keep at least one transparent pixel of it.
  if (spacing.width > 0 && ptw >= pw && pw > 1) ptw = pw - 1;
  if (spacing.height > 0 && pth >= ph && ph > 1) pth = ph - 1;
  RefPtr<Bitmap> pattern = makeRef<Bitmap>(pw, ph);
  if (pattern->width() != pw || pattern->height() != ph) return;
  RefPtr<Bitmap> one;
  if (ptw == bitmap.width() && pth == bitmap.height()) {
    one = bitmap.clone();
  } else {
    std::shared_ptr<Chain> chain = chainFor(bitmap, IntRect(0, 0, bitmap.width(), bitmap.height()));
    one = renderAxisAligned(*chain, Rect(0, 0, static_cast<float>(bitmap.width()), static_cast<float>(bitmap.height())),
                            Rect(0, 0, static_cast<float>(ptw), static_cast<float>(pth)), false, false, IntRect(0, 0, ptw, pth), sampling);
  }
  if (!one || one->width() != ptw || one->height() != pth) return;
  for (int y = 0; y < pth; ++y) std::copy(one->row(y), one->row(y) + static_cast<size_t>(ptw) * 4, pattern->row(y));
  paint.image = pattern;
  // pattern pixel -> tile period (user space) -> device
  paint.imageTransform = t * AffineTransform::translation(tile.x, tile.y) * AffineTransform::scaling(stepX / pw, stepY / ph);
  Path rect;
  rect.addRect(area);
  fillPath(rect, paint);
}

}  // namespace web::gfx
