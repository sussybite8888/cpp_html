// Baseline JFIF encoder, 4:2:0, sequential Huffman with the Annex K typical
// tables (ITU T.81 Annex K, JFIF 1.02). Color conversion, chroma
// downsampling, forward DCT (jfdctint "islow") and quantization follow
// libjpeg so output quality matches what Chrome's toDataURL produces.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "codec/jpeg.h"
#include "codec/jpeg/tables.h"

namespace web::codec {
namespace {

using namespace jpeg;

constexpr int kConstBits = 13, kPass1Bits = 2;
inline int32_t descale(int32_t x, int n) { return (x + (1 << (n - 1))) >> n; }

// Forward 8x8 DCT, A.3.3, scaled by 8 (jfdctint.c). `block` holds level-shifted samples and is transformed in place.
void forwardDct(int32_t* block) {
  for (int pass = 0; pass < 2; ++pass) {
    const int step = pass == 0 ? 1 : 8, next = pass == 0 ? 8 : 1;
    for (int i = 0; i < 8; ++i) {
      int32_t* d = block + i * next;
      int32_t tmp0 = d[0] + d[7 * step], tmp7 = d[0] - d[7 * step];
      int32_t tmp1 = d[step] + d[6 * step], tmp6 = d[step] - d[6 * step];
      int32_t tmp2 = d[2 * step] + d[5 * step], tmp5 = d[2 * step] - d[5 * step];
      int32_t tmp3 = d[3 * step] + d[4 * step], tmp4 = d[3 * step] - d[4 * step];
      int32_t t10 = tmp0 + tmp3, t13 = tmp0 - tmp3, t11 = tmp1 + tmp2, t12 = tmp1 - tmp2;
      const int evenShift = pass == 0 ? kConstBits - kPass1Bits : kConstBits + kPass1Bits;
      if (pass == 0) {
        d[0] = (t10 + t11) * (1 << kPass1Bits);
        d[4 * step] = (t10 - t11) * (1 << kPass1Bits);
      } else {
        d[0] = descale(t10 + t11, kPass1Bits);
        d[4 * step] = descale(t10 - t11, kPass1Bits);
      }
      int32_t z1 = (t12 + t13) * 4433;  // FIX_0_541196100
      d[2 * step] = descale(z1 + t13 * 6270, evenShift);
      d[6 * step] = descale(z1 + t12 * -15137, evenShift);
      z1 = tmp4 + tmp7;
      int32_t z2 = tmp5 + tmp6, z3 = tmp4 + tmp6, z4 = tmp5 + tmp7, z5 = (z3 + z4) * 9633;
      tmp4 *= 2446;
      tmp5 *= 16819;
      tmp6 *= 25172;
      tmp7 *= 12299;
      z1 *= -7373;
      z2 *= -20995;
      z3 = z3 * -16069 + z5;
      z4 = z4 * -3196 + z5;
      d[7 * step] = descale(tmp4 + z1 + z3, evenShift);
      d[5 * step] = descale(tmp5 + z2 + z4, evenShift);
      d[3 * step] = descale(tmp6 + z2 + z3, evenShift);
      d[step] = descale(tmp7 + z1 + z4, evenShift);
    }
  }
}

class BitWriter {
 public:
  explicit BitWriter(Bytes& out) : out_(out) {}
  void put(uint32_t code, int size) {
    if (size == 0) return;
    acc_ = (acc_ << size) | (code & ((1u << size) - 1));
    bits_ += size;
    while (bits_ >= 8) {
      uint8_t b = static_cast<uint8_t>(acc_ >> (bits_ - 8));
      out_.push_back(b);
      if (b == 0xff) out_.push_back(0);  // B.1.1.5 byte stuffing
      bits_ -= 8;
    }
  }
  void flush() { put(0x7f, 7); }  // pad the last byte with 1 bits (F.1.2.3)

 private:
  Bytes& out_;
  uint64_t acc_ = 0;
  int bits_ = 0;
};

// Encoder-side code table (Annex C.2): code and size per symbol.
struct HuffCodes {
  uint16_t code[256] = {};
  uint8_t size[256] = {};
  explicit HuffCodes(const HuffSpec& spec) {
    uint32_t c = 0;
    int k = 0;
    for (int l = 1; l <= 16; ++l) {
      for (int i = 0; i < spec.counts[l - 1]; ++i, ++k, ++c) {
        code[spec.symbols[k]] = static_cast<uint16_t>(c);
        size[spec.symbols[k]] = static_cast<uint8_t>(l);
      }
      c <<= 1;
    }
  }
};

inline int bitLength(int v) {  // number of bits of |v| (the magnitude category, F.1.2.1.1)
  int n = 0;
  for (v = std::abs(v); v; v >>= 1) ++n;
  return n;
}

// F.1.2: DC difference then run/size coded AC coefficients of one quantized block (zigzag order input).
void encodeBlock(BitWriter& bw, const int* zz, int& pred, const HuffCodes& dc, const HuffCodes& ac) {
  int diff = zz[0] - pred;
  pred = zz[0];
  int nbits = bitLength(diff);
  bw.put(dc.code[nbits], dc.size[nbits]);
  bw.put(static_cast<uint32_t>(diff < 0 ? diff - 1 : diff), nbits);  // negative values: one's complement of |diff|
  int run = 0;
  for (int k = 1; k < 64; ++k) {
    int v = zz[k];
    if (v == 0) {
      ++run;
      continue;
    }
    for (; run > 15; run -= 16) bw.put(ac.code[0xf0], ac.size[0xf0]);  // ZRL
    int n = bitLength(v), sym = (run << 4) | n;
    bw.put(ac.code[sym], ac.size[sym]);
    bw.put(static_cast<uint32_t>(v < 0 ? v - 1 : v), n);
    run = 0;
  }
  if (run > 0) bw.put(ac.code[0], ac.size[0]);  // EOB
}

void put16(Bytes& o, int v) {
  o.push_back(static_cast<uint8_t>(v >> 8));
  o.push_back(static_cast<uint8_t>(v));
}

void writeDht(Bytes& o, int tcth, const HuffSpec& s) {
  o.insert(o.end(), {0xff, 0xc4});
  put16(o, 2 + 1 + 16 + s.count);
  o.push_back(static_cast<uint8_t>(tcth));
  o.insert(o.end(), s.counts, s.counts + 16);
  o.insert(o.end(), s.symbols, s.symbols + s.count);
}

}  // namespace

Bytes encodeJpeg(const gfx::Bitmap& bitmap, float quality) {
  const int W = bitmap.width(), H = bitmap.height();
  if (W <= 0 || H <= 0 || W > 65535 || H > 65535) return {};
  if (!(quality >= 0.f && quality <= 1.f)) quality = 0.92f;  // HTML: canvas toDataURL quality outside 0..1 -> default
  // jpeg_set_quality / jpeg_quality_scaling (jcparam.c).
  int q = std::clamp(static_cast<int>(std::lround(quality * 100.f)), 1, 100);
  int scale = q < 50 ? 5000 / q : 200 - q * 2;
  uint16_t qt[2][64];  // natural order
  for (int i = 0; i < 64; ++i) {
    qt[0][i] = static_cast<uint16_t>(std::clamp((kStdLumaQuant[i] * scale + 50) / 100, 1, 255));
    qt[1][i] = static_cast<uint16_t>(std::clamp((kStdChromaQuant[i] * scale + 50) / 100, 1, 255));
  }

  // Planes padded to whole 16x16 MCUs by edge replication (jcsample/jccoefct do the same).
  const int mcusX = (W + 15) / 16, mcusY = (H + 15) / 16;
  const int yw = mcusX * 16, yh = mcusY * 16, cw = mcusX * 8, ch = mcusY * 8;
  std::vector<uint8_t> yp(static_cast<size_t>(yw) * static_cast<size_t>(yh));
  std::vector<uint8_t> cbFull(yp.size()), crFull(yp.size());
  for (int y = 0; y < yh; ++y) {
    const uint8_t* src = bitmap.row(std::min(y, H - 1));
    for (int x = 0; x < yw; ++x) {
      const uint8_t* p = src + std::min(x, W - 1) * 4;
      // Canvas spec: image/jpeg has no alpha, the bitmap is composited over black first.
      int a = p[3], r = (p[0] * a + 127) / 255, g = (p[1] * a + 127) / 255, b = (p[2] * a + 127) / 255;
      size_t i = static_cast<size_t>(y) * static_cast<size_t>(yw) + static_cast<size_t>(x);
      // jccolor.c rgb_ycc_convert, SCALEBITS 16.
      yp[i] = static_cast<uint8_t>((19595 * r + 38470 * g + 7471 * b + 32768) >> 16);
      cbFull[i] = static_cast<uint8_t>(std::clamp((-11059 * r - 21709 * g + 32768 * b + (128 << 16) + 32767) >> 16, 0, 255));
      crFull[i] = static_cast<uint8_t>(std::clamp((32768 * r - 27439 * g - 5329 * b + (128 << 16) + 32767) >> 16, 0, 255));
    }
  }
  // h2v2_downsample: 2x2 average with the alternating rounding bias 1, 2 (jcsample.c). Only the (H+1)/2 real chroma rows
  // are averaged; jcprepct.c pads the rest of the iMCU by repeating the last chroma row (not by averaging repeated input rows).
  const int realChromaRows = (H + 1) / 2;
  std::vector<uint8_t> cbp(static_cast<size_t>(cw) * static_cast<size_t>(ch)), crp(cbp.size());
  for (int y = 0; y < ch; ++y)
    for (int x = 0; x < cw; ++x) {
      size_t i = static_cast<size_t>(2 * std::min(y, realChromaRows - 1)) * static_cast<size_t>(yw) + static_cast<size_t>(2 * x);
      int bias = (x & 1) ? 2 : 1;
      cbp[static_cast<size_t>(y) * static_cast<size_t>(cw) + static_cast<size_t>(x)] =
          static_cast<uint8_t>((cbFull[i] + cbFull[i + 1] + cbFull[i + static_cast<size_t>(yw)] + cbFull[i + static_cast<size_t>(yw) + 1] + bias) >> 2);
      crp[static_cast<size_t>(y) * static_cast<size_t>(cw) + static_cast<size_t>(x)] =
          static_cast<uint8_t>((crFull[i] + crFull[i + 1] + crFull[i + static_cast<size_t>(yw)] + crFull[i + static_cast<size_t>(yw) + 1] + bias) >> 2);
    }

  Bytes out;
  out.reserve(static_cast<size_t>(W) * static_cast<size_t>(H) / 4 + 1024);
  out.insert(out.end(), {0xff, 0xd8});
  out.insert(out.end(), {0xff, 0xe0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0});  // JFIF 1.01, 1:1 aspect
  for (int t = 0; t < 2; ++t) {
    out.insert(out.end(), {0xff, 0xdb});
    put16(out, 67);
    out.push_back(static_cast<uint8_t>(t));
    for (int k = 0; k < 64; ++k) out.push_back(static_cast<uint8_t>(qt[t][kZigzag[k]]));
  }
  out.insert(out.end(), {0xff, 0xc0});
  put16(out, 17);
  out.push_back(8);
  put16(out, H);
  put16(out, W);
  out.insert(out.end(), {3, 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1});
  writeDht(out, 0x00, stdHuffSpec(false, false));
  writeDht(out, 0x10, stdHuffSpec(true, false));
  writeDht(out, 0x01, stdHuffSpec(false, true));
  writeDht(out, 0x11, stdHuffSpec(true, true));
  out.insert(out.end(), {0xff, 0xda});
  put16(out, 12);
  out.insert(out.end(), {3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0});

  static const HuffCodes dcLuma(stdHuffSpec(false, false)), acLuma(stdHuffSpec(true, false)),
      dcChroma(stdHuffSpec(false, true)), acChroma(stdHuffSpec(true, true));
  BitWriter bw(out);
  int pred[3] = {0, 0, 0};
  // The quantized zigzag-order coefficients of one 8x8 block of `plane` (forward DCT, then jcdctmgr.c quantization).
  auto transform = [&](const std::vector<uint8_t>& plane, int stride, int bx, int by, const uint16_t* quant, int* zz) {
    int32_t d[64];
    for (int r = 0; r < 8; ++r)
      for (int c = 0; c < 8; ++c)
        d[r * 8 + c] = plane[static_cast<size_t>(by * 8 + r) * static_cast<size_t>(stride) + static_cast<size_t>(bx * 8 + c)] - 128;
    forwardDct(d);
    for (int k = 0; k < 64; ++k) {  // divisors are 8 * q: round to nearest, away from zero at .5
      int n = kZigzag[k], div = quant[n] * 8, v = d[n];
      zz[k] = v < 0 ? -((-v + div / 2) / div) : (v + div / 2) / div;
    }
  };
  // Like jccoefct.c compress_data, luma blocks lying wholly outside the image (padding to a whole MCU) are not
  // transformed: they are zero except for a DC copied from the block before them, which costs almost no bits.
  const int realBlocksX = (W + 7) / 8, realBlocksY = (H + 7) / 8;
  for (int my = 0; my < mcusY; ++my)
    for (int mx = 0; mx < mcusX; ++mx) {
      int zz[64], prevDc = 0;
      for (int v = 0; v < 2; ++v)
        for (int h = 0; h < 2; ++h) {
          int bx = mx * 2 + h, by = my * 2 + v;
          if (bx < realBlocksX && by < realBlocksY) {
            transform(yp, yw, bx, by, qt[0], zz);
          } else {
            std::fill(zz, zz + 64, 0);
            zz[0] = prevDc;
          }
          prevDc = zz[0];
          encodeBlock(bw, zz, pred[0], dcLuma, acLuma);
        }
      transform(cbp, cw, mx, my, qt[1], zz);
      encodeBlock(bw, zz, pred[1], dcChroma, acChroma);
      transform(crp, cw, mx, my, qt[1], zz);
      encodeBlock(bw, zz, pred[2], dcChroma, acChroma);
    }
  bw.flush();
  out.insert(out.end(), {0xff, 0xd9});
  return out;
}

}  // namespace web::codec
