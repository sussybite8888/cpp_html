#include "codec/color/transform.h"

#include <algorithm>
#include <cmath>

namespace web::codec::color {
namespace {

// sRGB primaries, linear RGB -> XYZ with the D50 PCS white (the colorants of the ICC sRGB profile, Bradford-adapted).
constexpr Mat3 kSrgbToXyzD50 = {0.4360747, 0.3850649, 0.1430804, 0.2225045, 0.7168786, 0.0606169, 0.0139322, 0.0971045, 0.7141733};
constexpr double kD50[3] = {0.9642, 1.0, 0.8249};  // ICC.1 PCS illuminant
constexpr int kEncodeSize = 16384;

// IEC 61966-2-1 encode, linear -> sRGB, sampled finely enough (6e-5) that one table step is below the 8-bit step
// of the steepest part (slope 12.92 near black).
const uint8_t* encodeTable() {
  static const std::array<uint8_t, kEncodeSize + 1> table = [] {
    std::array<uint8_t, kEncodeSize + 1> t{};
    for (int i = 0; i <= kEncodeSize; ++i) {
      double x = static_cast<double>(i) / kEncodeSize;
      double y = x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - 0.055;
      t[static_cast<size_t>(i)] = static_cast<uint8_t>(std::lround(std::clamp(y, 0.0, 1.0) * 255));
    }
    return t;
  }();
  return table.data();
}

inline uint8_t encode(float linear) {
  if (!(linear > 0)) return 0;
  if (linear >= 1) return 255;
  return encodeTable()[static_cast<int>(linear * kEncodeSize + 0.5f)];
}

const Mat3& xyzToSrgb() {
  static const Mat3 m = *invert(kSrgbToXyzD50);
  return m;
}

// CIE L*a*b* (D50) -> XYZ (ICC.1 Annex A).
void labToXyz(float L, float a, float b, float xyz[3]) {
  float fy = (L + 16) / 116, fx = fy + a / 500, fz = fy - b / 200;
  auto inv = [](float t) { return t > 6.0f / 29 ? t * t * t : 3 * (6.0f / 29) * (6.0f / 29) * (t - 4.0f / 29); };
  xyz[0] = static_cast<float>(kD50[0]) * inv(fx);
  xyz[1] = inv(fy);
  xyz[2] = static_cast<float>(kD50[2]) * inv(fz);
}

}  // namespace

std::unique_ptr<Transform> Transform::create(const Profile& p) {
  std::unique_ptr<Transform> t(new Transform());
  t->space_ = p.space;
  const Mat3& inv = xyzToSrgb();
  if (p.space == Space::Rgb && p.hasTrc) {
    Mat3 m = multiply(inv, p.toXYZ);
    for (int c = 0; c < 3; ++c)
      for (int i = 0; i < 256; ++i) t->lin_[c][i] = p.trc[static_cast<size_t>(c)].eval(static_cast<float>(i) / 255);
    bool identity = true;
    for (int i = 0; i < 9; ++i) identity = identity && std::fabs(m[static_cast<size_t>(i)] - ((i % 4 == 0) ? 1.0 : 0.0)) < 1e-3;
    if (identity) {  // sRGB primaries: the transform is three independent curves
      t->mode_ = Mode::Tables;
      for (int c = 0; c < 3; ++c)
        for (int i = 0; i < 256; ++i) t->table_[c][i] = encode(t->lin_[c][i]);
    } else {
      t->mode_ = Mode::Matrix;
      for (int i = 0; i < 9; ++i) t->matrix_[i] = static_cast<float>(m[static_cast<size_t>(i)]);
    }
  } else if (p.space == Space::Gray && p.hasTrc) {
    // Y -> XYZ = Y * D50 white; the sRGB inverse matrix maps D50 white to (1, 1, 1).
    t->mode_ = Mode::Tables;
    for (int i = 0; i < 256; ++i) {
      uint8_t v = encode(p.trc[0].eval(static_cast<float>(i) / 255));
      t->table_[0][i] = t->table_[1][i] = t->table_[2][i] = v;
    }
  } else if (p.a2b) {
    t->mode_ = Mode::Lut;
    t->a2b_ = p.a2b;
    for (int i = 0; i < 9; ++i) t->matrix_[i] = static_cast<float>(inv[static_cast<size_t>(i)]);
    t->aTables_.resize(static_cast<size_t>(p.a2b->inChannels));
    for (size_t c = 0; c < t->aTables_.size(); ++c)
      for (int i = 0; i < 256; ++i) {
        float v = static_cast<float>(i) / 255;
        t->aTables_[c][static_cast<size_t>(i)] = p.a2b->a.empty() ? v : p.a2b->a[c].eval(v);
      }
  } else {
    return nullptr;
  }
  if (p.space != Space::Cmyk) t->measureEquivalence();
  return t;
}

// Multilinear interpolation of the CLUT (trilinear for RGB, quadrilinear for CMYK). Probed against Chrome with a
// CMYK JPEG on a 4^4 lattice of ink values: multilinear matches within one level, tetrahedral does not.
void Transform::interpolate(const float* in, float out[3]) const {
  const A2B& a = *a2b_;
  const int n = a.inChannels;
  size_t stride[4];
  size_t acc = 3;
  for (int d = n - 1; d >= 0; --d) {
    stride[d] = acc;
    acc *= static_cast<size_t>(a.grid[static_cast<size_t>(d)]);
  }
  size_t idx[4];
  float frac[4];
  for (int d = 0; d < n; ++d) {
    int g = a.grid[static_cast<size_t>(d)];
    float x = std::clamp(in[d], 0.0f, 1.0f) * static_cast<float>(g - 1);
    int i = std::min(static_cast<int>(x), g - 2);
    idx[d] = static_cast<size_t>(i);
    frac[d] = x - static_cast<float>(i);
  }
  const float* clut = a.clut.data();
  out[0] = out[1] = out[2] = 0;
  for (int corner = 0; corner < (1 << n); ++corner) {
    float w = 1;
    size_t at = 0;
    for (int d = 0; d < n; ++d) {
      bool hi = (corner >> d) & 1;
      w *= hi ? frac[d] : 1 - frac[d];
      at += (idx[d] + (hi ? 1 : 0)) * stride[d];
    }
    if (w == 0) continue;
    for (int c = 0; c < 3; ++c) out[c] += w * clut[at + static_cast<size_t>(c)];
  }
}

// A2B pipeline on already curve-mapped inputs, ending in linear sRGB (unclamped).
void Transform::lutToLinear(const float* in, float out[3]) const {
  const A2B& a = *a2b_;
  float v[3];
  if (a.clut.empty()) {
    for (int c = 0; c < 3; ++c) v[c] = in[c];
  } else {
    interpolate(in, v);
  }
  if (!a.m.empty() || a.hasMatrix) {
    if (!a.m.empty())
      for (int c = 0; c < 3; ++c) v[c] = a.m[static_cast<size_t>(c)].eval(v[c]);
    if (a.hasMatrix) {
      const auto& m = a.matrix;
      float r[3];
      for (int i = 0; i < 3; ++i)
        r[i] = static_cast<float>(m[static_cast<size_t>(i * 3)] * v[0] + m[static_cast<size_t>(i * 3 + 1)] * v[1] +
                                  m[static_cast<size_t>(i * 3 + 2)] * v[2] + m[static_cast<size_t>(9 + i)]);
      for (int c = 0; c < 3; ++c) v[c] = std::clamp(r[c], 0.0f, 1.0f);
    }
  }
  if (!a.b.empty())
    for (int c = 0; c < 3; ++c) v[c] = a.b[static_cast<size_t>(c)].eval(v[c]);
  float xyz[3];
  switch (a.pcs) {
    case A2B::Pcs::Xyz:  // u1Fixed15 encoding: 1.0 is 0x8000, so the normalized range covers 0 .. 1 + 32767/32768
      for (int c = 0; c < 3; ++c) xyz[c] = std::clamp(v[c], 0.0f, 1.0f) * (65535.0f / 32768.0f);
      break;
    case A2B::Pcs::LabLegacy16:  // ICC.1 table 42/43: L* = 100 * v / (0xFF00/0xFFFF), a*, b* = 255.99609 * v - 128
      labToXyz(v[0] * (100.0f * 65535.0f / 65280.0f), v[1] * (65535.0f / 256.0f) - 128, v[2] * (65535.0f / 256.0f) - 128, xyz);
      break;
    default:  // 8-bit and v4 Lab: L* = 100 v, a*, b* = 255 v - 128
      labToXyz(v[0] * 100, v[1] * 255 - 128, v[2] * 255 - 128, xyz);
      break;
  }
  for (int i = 0; i < 3; ++i) out[i] = matrix_[i * 3] * xyz[0] + matrix_[i * 3 + 1] * xyz[1] + matrix_[i * 3 + 2] * xyz[2];
}

// `in` points at the source samples of one pixel: 1 (Gray), 3 (RGB) or 4 (CMYK, ink coverage 0..255) bytes.
void Transform::convertPixel(const uint8_t* in, uint8_t* out) const {
  switch (mode_) {
    case Mode::Tables:
      for (int c = 0; c < 3; ++c) out[c] = table_[c][space_ == Space::Gray ? in[0] : in[c]];
      break;
    case Mode::Matrix: {
      float r = lin_[0][in[0]], g = lin_[1][in[1]], b = lin_[2][in[2]];
      for (int i = 0; i < 3; ++i) out[i] = encode(matrix_[i * 3] * r + matrix_[i * 3 + 1] * g + matrix_[i * 3 + 2] * b);
      break;
    }
    case Mode::Lut: {
      float v[4], lin[3];
      for (int c = 0; c < a2b_->inChannels; ++c) v[c] = aTables_[static_cast<size_t>(c)][in[c]];
      lutToLinear(v, lin);
      for (int c = 0; c < 3; ++c) out[c] = encode(lin[c]);
      break;
    }
  }
}

void Transform::convertRgba(uint8_t* rgba, size_t pixels) const {
  if (equivalent_ || space_ == Space::Cmyk) return;
  const bool gray = space_ == Space::Gray;
  switch (mode_) {
    case Mode::Tables:
      for (size_t i = 0; i < pixels; ++i, rgba += 4) {
        uint8_t r = rgba[0], g = gray ? r : rgba[1], b = gray ? r : rgba[2];
        rgba[0] = table_[0][r];
        rgba[1] = table_[1][g];
        rgba[2] = table_[2][b];
      }
      break;
    case Mode::Matrix:
      for (size_t i = 0; i < pixels; ++i, rgba += 4) {
        float r = lin_[0][rgba[0]], g = lin_[1][rgba[1]], b = lin_[2][rgba[2]];
        rgba[0] = encode(matrix_[0] * r + matrix_[1] * g + matrix_[2] * b);
        rgba[1] = encode(matrix_[3] * r + matrix_[4] * g + matrix_[5] * b);
        rgba[2] = encode(matrix_[6] * r + matrix_[7] * g + matrix_[8] * b);
      }
      break;
    case Mode::Lut: {
      uint8_t last[3] = {}, lastOut[3] = {};
      bool have = false;
      for (size_t i = 0; i < pixels; ++i, rgba += 4) {
        uint8_t src[3] = {rgba[0], gray ? rgba[0] : rgba[1], gray ? rgba[0] : rgba[2]};
        if (!(have && std::equal(src, src + 3, last))) {  // runs of equal pixels are common (flat backgrounds)
          convertPixel(src, lastOut);
          std::copy(src, src + 3, last);
          have = true;
        }
        std::copy(lastOut, lastOut + 3, rgba);
      }
      break;
    }
  }
}

void Transform::convertCmyk(const uint8_t* cmyk, size_t pixels, uint8_t* rgba) const {
  uint8_t last[4] = {}, lastOut[3] = {};
  bool have = false;
  for (size_t i = 0; i < pixels; ++i, cmyk += 4, rgba += 4) {
    // Chrome folds K into the other three samples before the profile sees them (probed: the result equals the A2B
    // lookup of ink (255 - c*k/255, 255 - m*k/255, 255 - y*k/255, 0), integer division), so K only darkens CMY.
    uint8_t src[4];
    for (int c = 0; c < 3; ++c) src[c] = static_cast<uint8_t>(255 - cmyk[c] * cmyk[3] / 255);
    src[3] = 0;
    if (!(have && std::equal(src, src + 4, last))) {
      convertPixel(src, lastOut);
      std::copy(src, src + 4, last);
      have = true;
    }
    std::copy(lastOut, lastOut + 3, rgba);
    rgba[3] = 255;
  }
}

// A profile is "sRGB" when it leaves a gray ramp and a color lattice within one level.
void Transform::measureEquivalence() {
  int worst = 0;
  auto probe = [&](const uint8_t* rgb) {
    uint8_t out[3];
    convertPixel(rgb, out);
    for (int c = 0; c < 3; ++c) worst = std::max(worst, std::abs(out[c] - rgb[space_ == Space::Gray ? 0 : c]));
  };
  for (int i = 0; i < 256; ++i) {
    uint8_t g[3] = {static_cast<uint8_t>(i), static_cast<uint8_t>(i), static_cast<uint8_t>(i)};
    probe(g);
  }
  if (space_ == Space::Rgb) {
    for (int r = 0; r <= 8; ++r)
      for (int g = 0; g <= 8; ++g)
        for (int b = 0; b <= 8; ++b) {
          uint8_t px[3] = {static_cast<uint8_t>(std::min(255, r * 32)), static_cast<uint8_t>(std::min(255, g * 32)), static_cast<uint8_t>(std::min(255, b * 32))};
          probe(px);
        }
  }
  equivalent_ = worst <= 1;
}

bool chromaticitiesValid(const Chromaticities& c) {
  // libpng png_check_cHRM: every point in the positive xy triangle, no zero y (division by y below).
  const double v[8] = {c.wx, c.wy, c.rx, c.ry, c.gx, c.gy, c.bx, c.by};
  for (double x : v)
    if (!std::isfinite(x) || x < 0 || x > 1) return false;
  for (int i = 0; i < 4; ++i)
    if (v[i * 2 + 1] <= 0 || v[i * 2] + v[i * 2 + 1] > 1) return false;
  Mat3 p = {c.rx / c.ry, c.gx / c.gy, c.bx / c.by, 1, 1, 1, (1 - c.rx - c.ry) / c.ry, (1 - c.gx - c.gy) / c.gy, (1 - c.bx - c.by) / c.by};
  return invert(p).has_value();
}

std::optional<Profile> profileFromGamma(double gamma, const Chromaticities* chrm) {
  if (!(gamma > 0) || !std::isfinite(gamma)) return std::nullopt;
  return makeRgbProfile(Curve::gamma(static_cast<float>(1 / gamma)), chrm);
}

std::optional<Profile> profileFromCicp(int primaries, int transfer) {
  static const double kD65[2] = {0.3127, 0.3290};
  Chromaticities xy;
  switch (primaries) {
    case 1: xy = {kD65[0], kD65[1], 0.640, 0.330, 0.300, 0.600, 0.150, 0.060}; break;      // BT.709, sRGB
    case 4: xy = {0.310, 0.316, 0.67, 0.33, 0.21, 0.71, 0.14, 0.08}; break;                // BT.470 System M
    case 5: xy = {kD65[0], kD65[1], 0.64, 0.33, 0.29, 0.60, 0.15, 0.06}; break;            // BT.470 System B, G
    case 6: case 7: xy = {kD65[0], kD65[1], 0.630, 0.340, 0.310, 0.595, 0.155, 0.070}; break;  // SMPTE 170M / 240M
    case 8: xy = {0.310, 0.316, 0.681, 0.319, 0.243, 0.692, 0.145, 0.049}; break;          // generic film
    case 9: xy = {kD65[0], kD65[1], 0.708, 0.292, 0.170, 0.797, 0.131, 0.046}; break;      // BT.2020
    case 11: xy = {0.314, 0.351, 0.680, 0.320, 0.265, 0.690, 0.150, 0.060}; break;         // SMPTE 431 (DCI P3)
    case 12: xy = {kD65[0], kD65[1], 0.680, 0.320, 0.265, 0.690, 0.150, 0.060}; break;     // SMPTE 432 (Display P3)
    case 22: xy = {kD65[0], kD65[1], 0.630, 0.340, 0.295, 0.605, 0.155, 0.077}; break;     // EBU Tech 3213
    default: return std::nullopt;
  }
  Curve trc;
  switch (transfer) {
    case 1: case 6: case 11: case 14: case 15: trc = Curve::gamma(2.4f); break;
    case 4: trc = Curve::gamma(2.2f); break;
    case 5: trc = Curve::gamma(2.8f); break;
    case 17: trc = Curve::gamma(2.6f); break;
    case 8: trc = Curve::gamma(1.0f); break;
    case 13: trc = Curve::parametric({2.4f, 1 / 1.055f, 0.055f / 1.055f, 1 / 12.92f, 0.04045f, 0, 0}); break;
    case 7: trc = Curve::parametric({1 / 0.45f, 1 / 1.1115f, 0.1115f / 1.1115f, 1 / 4.0f, 0.0913f, 0, 0}); break;
    default: return std::nullopt;
  }
  return makeRgbProfile(trc, &xy);
}

std::optional<Profile> makeRgbProfile(const Curve& trc, const Chromaticities* chrm) {
  Profile p;
  p.space = Space::Rgb;
  p.hasTrc = true;
  for (Curve& c : p.trc) c = trc;
  if (!chrm) {
    p.toXYZ = kSrgbToXyzD50;
    return p;
  }
  if (!chromaticitiesValid(*chrm)) return std::nullopt;
  // Primaries -> XYZ relative to the file's white point (Lindbloom "RGB to XYZ matrix"), then Bradford to D50.
  Mat3 prim = {chrm->rx / chrm->ry, chrm->gx / chrm->gy, chrm->bx / chrm->by, 1, 1, 1,
               (1 - chrm->rx - chrm->ry) / chrm->ry, (1 - chrm->gx - chrm->gy) / chrm->gy, (1 - chrm->bx - chrm->by) / chrm->by};
  auto inv = invert(prim);
  if (!inv) return std::nullopt;
  const double white[3] = {chrm->wx / chrm->wy, 1, (1 - chrm->wx - chrm->wy) / chrm->wy};
  double s[3];
  for (int i = 0; i < 3; ++i) s[i] = (*inv)[static_cast<size_t>(i * 3)] * white[0] + (*inv)[static_cast<size_t>(i * 3 + 1)] * white[1] + (*inv)[static_cast<size_t>(i * 3 + 2)] * white[2];
  Mat3 toXyz;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j) toXyz[static_cast<size_t>(i * 3 + j)] = prim[static_cast<size_t>(i * 3 + j)] * s[j];
  static const Mat3 bradford = {0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296};
  const Mat3 bInv = *invert(bradford);
  double src[3], dst[3];
  for (int i = 0; i < 3; ++i) {
    src[i] = bradford[static_cast<size_t>(i * 3)] * white[0] + bradford[static_cast<size_t>(i * 3 + 1)] * white[1] + bradford[static_cast<size_t>(i * 3 + 2)] * white[2];
    dst[i] = bradford[static_cast<size_t>(i * 3)] * kD50[0] + bradford[static_cast<size_t>(i * 3 + 1)] * kD50[1] + bradford[static_cast<size_t>(i * 3 + 2)] * kD50[2];
  }
  Mat3 scale = {dst[0] / src[0], 0, 0, 0, dst[1] / src[1], 0, 0, 0, dst[2] / src[2]};
  p.toXYZ = multiply(multiply(multiply(bInv, scale), bradford), toXyz);
  for (double v : p.toXYZ)
    if (!std::isfinite(v)) return std::nullopt;
  return p;
}

}  // namespace web::codec::color
