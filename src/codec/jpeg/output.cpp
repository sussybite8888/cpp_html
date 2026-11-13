// Decoder back end: dequantization + inverse DCT (jidctint.c "islow"), chroma
// upsampling (jdsample.c, including the "fancy" triangle filters) and color
// conversion (jdcolor.c) with libjpeg-turbo's fixed-point arithmetic, so that
// the output agrees with Chrome's decoder bit for bit on valid streams.
#include <algorithm>
#include <new>

#include "codec/color/transform.h"
#include "codec/jpeg/decoder.h"

namespace web::codec::jpeg {
namespace {

// --- IDCT: ITU T.81 A.3.3 via the Loeffler/Ligtenberg/Moschytz factorisation, 13-bit constants (jidctint.c).
constexpr int kConstBits = 13, kPass1Bits = 2;
constexpr int32_t kF0_298 = 2446, kF0_390 = 3196, kF0_541 = 4433, kF0_765 = 6270, kF0_899 = 7373, kF1_175 = 9633,
                  kF1_501 = 12299, kF1_847 = 15137, kF1_961 = 16069, kF2_053 = 16819, kF2_562 = 20995, kF3_072 = 25172;

inline int32_t descale(int32_t x, int n) { return (x + (1 << (n - 1))) >> n; }

// libjpeg's post-IDCT range_limit table: clamps near the range and wraps modulo 1024 beyond it (prepare_range_limit_table).
inline uint8_t rangeLimit(int32_t x) {
  int v = x & 1023;
  if (v < 128) return static_cast<uint8_t>(v + 128);
  if (v < 512) return 255;
  if (v < 896) return 0;
  return static_cast<uint8_t>(v - 896);
}

// One 1-D 8-point inverse transform of in[0], in[s], ... in[7s] producing the even/odd butterflies; writes o[0..7].
// Computed in 64 bits so that corrupt coefficients (libjpeg lets them wrap) cannot overflow; for valid streams the
// results equal jidctint.c's 32-bit ones.
inline void idct1d(const int32_t* in, int stride, int32_t o[8], int shift) {
  auto rd = [](int64_t x, int n) { return static_cast<int32_t>((x + (int64_t{1} << (n - 1))) >> n); };
  int64_t z2 = in[2 * stride], z3 = in[6 * stride];
  int64_t z1 = (z2 + z3) * kF0_541;
  int64_t tmp2 = z1 + z3 * -kF1_847, tmp3 = z1 + z2 * kF0_765;
  z2 = in[0];
  z3 = in[4 * stride];
  int64_t tmp0 = (z2 + z3) * (1 << kConstBits), tmp1 = (z2 - z3) * (1 << kConstBits);
  int64_t t10 = tmp0 + tmp3, t13 = tmp0 - tmp3, t11 = tmp1 + tmp2, t12 = tmp1 - tmp2;
  tmp0 = in[7 * stride];
  tmp1 = in[5 * stride];
  tmp2 = in[3 * stride];
  tmp3 = in[1 * stride];
  z1 = tmp0 + tmp3;
  z2 = tmp1 + tmp2;
  z3 = tmp0 + tmp2;
  int64_t z4 = tmp1 + tmp3, z5 = (z3 + z4) * kF1_175;
  tmp0 *= kF0_298;
  tmp1 *= kF2_053;
  tmp2 *= kF3_072;
  tmp3 *= kF1_501;
  z1 *= -kF0_899;
  z2 *= -kF2_562;
  z3 = z3 * -kF1_961 + z5;
  z4 = z4 * -kF0_390 + z5;
  tmp0 += z1 + z3;
  tmp1 += z2 + z4;
  tmp2 += z2 + z3;
  tmp3 += z1 + z4;
  o[0] = rd(t10 + tmp3, shift);
  o[7] = rd(t10 - tmp3, shift);
  o[1] = rd(t11 + tmp2, shift);
  o[6] = rd(t11 - tmp2, shift);
  o[2] = rd(t12 + tmp1, shift);
  o[5] = rd(t12 - tmp1, shift);
  o[3] = rd(t13 + tmp0, shift);
  o[4] = rd(t13 - tmp0, shift);
}

void idctBlock(const int16_t* coef, const uint16_t* quant, uint8_t* out, size_t stride) {
  int32_t in[64], ws[64];
  bool acZero = true;
  for (int i = 0; i < 64; ++i) {
    // Dequantize; valid streams stay below 2^12, the clamp only keeps corrupt data from overflowing int32.
    in[i] = std::clamp(static_cast<int32_t>(coef[i]) * quant[i], -8192, 8191);
    if (i >= 8 && in[i] != 0) acZero = false;
  }
  if (acZero) {  // columns 1..7 and AC row terms all zero: every output sample is the DC value
    for (int i = 1; i < 8; ++i) acZero = acZero && in[i] == 0;
  }
  if (acZero) {
    uint8_t v = rangeLimit(descale(in[0], 3));
    for (int r = 0; r < 8; ++r) std::fill_n(out + r * stride, 8, v);
    return;
  }
  int32_t col[8];
  for (int c = 0; c < 8; ++c) {  // pass 1: columns, results scaled up by 2^kPass1Bits
    bool zero = true;
    for (int r = 1; r < 8 && zero; ++r) zero = in[c + 8 * r] == 0;
    if (zero) {
      int32_t dc = in[c] * (1 << kPass1Bits);
      for (int r = 0; r < 8; ++r) ws[c + 8 * r] = dc;
    } else {
      idct1d(in + c, 8, col, kConstBits - kPass1Bits);
      for (int r = 0; r < 8; ++r) ws[c + 8 * r] = col[r];
    }
  }
  int32_t row[8];
  for (int r = 0; r < 8; ++r) {  // pass 2: rows, then remove the 2^kPass1Bits scale and the 1/8 of the 2-D transform
    idct1d(ws + 8 * r, 1, row, kConstBits + kPass1Bits + 3);
    for (int c = 0; c < 8; ++c) out[r * stride + c] = rangeLimit(row[c]);
  }
}

// --- Upsampling (jdsample.c). `y` is an output row; the component plane has stride widthBlocks*8 and
// c.width x c.height valid samples. Returns a pointer to W samples (the plane row itself when no scaling is needed).
struct Scratch {
  std::vector<uint8_t> row;
  std::vector<int32_t> sums;
};

inline const uint8_t* planeRow(const Component& c, int y) {
  y = std::clamp(y, 0, c.height - 1);  // rows past the bottom replicate the last real row (set_bottom_pointers)
  return c.plane.data() + static_cast<size_t>(y) * static_cast<size_t>(c.widthBlocks) * 8;
}

const uint8_t* upsampleRow(const Component& c, int y, int W, int hmax, int vmax, Scratch& s) {
  if (c.h == hmax && c.v == vmax) return planeRow(c, y);
  uint8_t* out = s.row.data();
  const int n = c.width;
  if (hmax == 2 * c.h && c.v == vmax && n > 2) {  // h2v1_fancy_upsample: triangle filter, 3/4 nearer + 1/4 farther
    const uint8_t* in = planeRow(c, y);
    out[0] = in[0];
    out[1] = static_cast<uint8_t>((in[0] * 3 + in[1] + 2) >> 2);
    for (int i = 1; i < n - 1; ++i) {
      int v = in[i] * 3;
      out[2 * i] = static_cast<uint8_t>((v + in[i - 1] + 1) >> 2);
      out[2 * i + 1] = static_cast<uint8_t>((v + in[i + 1] + 2) >> 2);
    }
    out[2 * n - 2] = static_cast<uint8_t>((in[n - 1] * 3 + in[n - 2] + 1) >> 2);
    out[2 * n - 1] = in[n - 1];
    return out;
  }
  if (hmax == 2 * c.h && vmax == 2 * c.v && n > 2) {  // h2v2_fancy_upsample: 9/16, 3/16, 3/16, 1/16 weights
    int near = y >> 1, far = std::clamp((y & 1) ? near + 1 : near - 1, 0, c.height - 1);
    const uint8_t *in0 = planeRow(c, near), *in1 = planeRow(c, far);
    int32_t* cs = s.sums.data();
    for (int i = 0; i < n; ++i) cs[i] = in0[i] * 3 + in1[i];
    out[0] = static_cast<uint8_t>((cs[0] * 4 + 8) >> 4);
    out[1] = static_cast<uint8_t>((cs[0] * 3 + cs[1] + 7) >> 4);
    for (int i = 1; i < n - 1; ++i) {
      out[2 * i] = static_cast<uint8_t>((cs[i] * 3 + cs[i - 1] + 8) >> 4);
      out[2 * i + 1] = static_cast<uint8_t>((cs[i] * 3 + cs[i + 1] + 7) >> 4);
    }
    out[2 * n - 2] = static_cast<uint8_t>((cs[n - 1] * 3 + cs[n - 2] + 8) >> 4);
    out[2 * n - 1] = static_cast<uint8_t>((cs[n - 1] * 4 + 7) >> 4);
    return out;
  }
  if (c.h == hmax && vmax == 2 * c.v) {  // h1v2_fancy_upsample (libjpeg-turbo): vertical triangle filter
    int near = y >> 1, far = std::clamp((y & 1) ? near + 1 : near - 1, 0, c.height - 1);
    const uint8_t *in0 = planeRow(c, near), *in1 = planeRow(c, far);
    int bias = (y & 1) ? 2 : 1;
    for (int i = 0; i < n; ++i) out[i] = static_cast<uint8_t>((in0[i] * 3 + in1[i] + bias) >> 2);
    return out;
  }
  // Box replication (h2v1_upsample, h2v2_upsample, int_upsample); the ratios are integral (parseFrame rejects others).
  const uint8_t* in = planeRow(c, static_cast<int>(static_cast<int64_t>(y) * c.v / vmax));
  for (int x = 0; x < W; ++x) out[x] = in[std::min(n - 1, static_cast<int>(static_cast<int64_t>(x) * c.h / hmax))];
  return out;
}

// --- Color conversion (jdcolor.c). Fixed point with SCALEBITS = 16.
struct YccTables {
  int32_t crR[256], cbB[256], crG[256], cbG[256];
  YccTables() {
    constexpr int32_t half = 1 << 15;
    for (int i = 0; i < 256; ++i) {
      int32_t x = i - 128;
      crR[i] = (91881 * x + half) >> 16;   // FIX(1.40200)
      cbB[i] = (116130 * x + half) >> 16;  // FIX(1.77200)
      crG[i] = -46802 * x;                 // FIX(0.71414)
      cbG[i] = -22554 * x + half;          // FIX(0.34414)
    }
  }
};

inline uint8_t clamp8(int32_t v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); }
inline uint8_t mul255(int a, int b) { return static_cast<uint8_t>((a * b + 127) / 255); }

}  // namespace

bool Decoder::render(Bytes& rgba, const color::Transform* cmykProfile) {
  if (!haveFrame_ || scanCount_ == 0) return false;
  const int W = info_.width, H = info_.height;
  try {
    for (Component& c : comps_) {
      if (!c.quantLatched) {  // never scanned: all-zero coefficients decode to mid-gray whatever the table
        c.quant.fill(1);
        c.quantLatched = true;
      }
      size_t stride = static_cast<size_t>(c.widthBlocks) * 8;
      c.plane.assign(stride * static_cast<size_t>(c.heightBlocks) * 8, 0);
      for (int by = 0; by < c.heightBlocks; ++by)
        for (int bx = 0; bx < c.widthBlocks; ++bx)
          idctBlock(&c.coefs[(static_cast<size_t>(by) * static_cast<size_t>(c.widthBlocks) + static_cast<size_t>(bx)) * 64], c.quant.data(),
                    c.plane.data() + static_cast<size_t>(by) * 8 * stride + static_cast<size_t>(bx) * 8, stride);
      std::vector<int16_t>().swap(c.coefs);
    }
    rgba.assign(static_cast<size_t>(W) * static_cast<size_t>(H) * 4, 0);
  } catch (const std::bad_alloc&) {
    return false;
  }
  static const YccTables tab;
  const int nc = info_.components;
  Scratch scratch[4];
  for (Scratch& s : scratch) {
    s.row.resize(static_cast<size_t>(W) + 16);
    s.sums.resize(static_cast<size_t>(W) + 16);
  }
  const ColorSpace cs = info_.colorSpace;
  for (int y = 0; y < std::min(H, info_.validRows); ++y) {  // the rows below stay transparent (truncated file)
    const uint8_t* p[4] = {};
    for (int i = 0; i < nc; ++i) p[i] = upsampleRow(comps_[static_cast<size_t>(i)], y, W, hmax_, vmax_, scratch[i]);
    uint8_t* const rowStart = rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(W) * 4;
    uint8_t* o = rowStart;
    for (int x = 0; x < W; ++x, o += 4) {
      o[3] = 255;
      switch (cs) {
        case ColorSpace::Gray: o[0] = o[1] = o[2] = p[0][x]; break;
        case ColorSpace::RGB: o[0] = p[0][x]; o[1] = p[1][x]; o[2] = p[2][x]; break;
        case ColorSpace::YCbCr: {
          int yy = p[0][x], cb = p[1][x], cr = p[2][x];
          o[0] = clamp8(yy + tab.crR[cr]);
          o[1] = clamp8(yy + ((tab.cbG[cb] + tab.crG[cr]) >> 16));
          o[2] = clamp8(yy + tab.cbB[cb]);
          break;
        }
        case ColorSpace::CMYK: {
          if (cmykProfile) {  // raw samples; the whole row is converted below
            o[0] = p[0][x]; o[1] = p[1][x]; o[2] = p[2][x]; o[3] = p[3][x];
            break;
          }
          // Adobe-style inverted CMYK (255 = no ink), as Chrome/Skia assume: R = C*K/255
          int k = p[3][x];
          o[0] = mul255(p[0][x], k);
          o[1] = mul255(p[1][x], k);
          o[2] = mul255(p[2][x], k);
          break;
        }
        case ColorSpace::YCCK: {  // ycck_cmyk_convert: C = 255 - R(ycc) ..., K passes through
          int yy = p[0][x], cb = p[1][x], cr = p[2][x], k = p[3][x];
          if (cmykProfile) {
            o[0] = 255 - clamp8(yy + tab.crR[cr]);
            o[1] = 255 - clamp8(yy + ((tab.cbG[cb] + tab.crG[cr]) >> 16));
            o[2] = 255 - clamp8(yy + tab.cbB[cb]);
            o[3] = static_cast<uint8_t>(k);
            break;
          }
          o[0] = mul255(255 - clamp8(yy + tab.crR[cr]), k);
          o[1] = mul255(255 - clamp8(yy + ((tab.cbG[cb] + tab.crG[cr]) >> 16)), k);
          o[2] = mul255(255 - clamp8(yy + tab.cbB[cb]), k);
          break;
        }
      }
    }
    if (cmykProfile && (cs == ColorSpace::CMYK || cs == ColorSpace::YCCK)) cmykProfile->convertCmyk(rowStart, static_cast<size_t>(W), rowStart);
  }
  return true;
}

void applyOrientation(Bytes& rgba, int& w, int& h, int orientation) {
  if (orientation <= 1 || orientation > 8) return;
  const bool transpose = orientation >= 5;
  const int nw = transpose ? h : w, nh = transpose ? w : h;
  Bytes out(rgba.size());
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      int nx, ny;  // Exif 2.32 table 6: where source pixel (x, y) lands
      switch (orientation) {
        case 2: nx = w - 1 - x; ny = y; break;                  // mirror horizontal
        case 3: nx = w - 1 - x; ny = h - 1 - y; break;          // rotate 180
        case 4: nx = x; ny = h - 1 - y; break;                  // mirror vertical
        case 5: nx = y; ny = x; break;                          // transpose
        case 6: nx = h - 1 - y; ny = x; break;                  // rotate 90 clockwise
        case 7: nx = h - 1 - y; ny = w - 1 - x; break;          // transverse
        default: nx = y; ny = w - 1 - x; break;                 // 8: rotate 270 clockwise
      }
      std::copy_n(&rgba[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4], 4,
                  &out[(static_cast<size_t>(ny) * static_cast<size_t>(nw) + static_cast<size_t>(nx)) * 4]);
    }
  rgba = std::move(out);
  w = nw;
  h = nh;
}

}  // namespace web::codec::jpeg
