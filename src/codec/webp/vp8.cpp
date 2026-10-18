// VP8 key-frame decoder, RFC 6386. The structure follows the RFC's decoding
// order: frame header (9), segment/filter/partition/quantizer headers (9.3 to
// 9.6), per-macroblock modes (10, 11, 16.1), token decoding (13), dequantization
// and inverse transforms (14), intra prediction (12) and the loop filter (15).
// Intra prediction reads *unfiltered* neighbours (the loop filter runs after
// the whole frame is reconstructed, 15), matching libvpx and libwebp bit for
// bit, including their frame-edge conventions (127 above, 129 left).
#include "codec/webp/vp8.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "codec/webp/tables.h"

namespace web::codec::webp {

namespace {

constexpr int kBps = 32;  // stride of the per-macroblock work buffers
// Deliberate deviation: images over 2^26 pixels (about 67 MP, e.g. 8193x8193) are rejected although the formats
// allow 16383x16383. The whole image is decoded up front into 4 bytes per pixel (plus YUV/ARGB work buffers), so
// this bounds one decode to well under 1 GB on the 8 GB target machine.
constexpr size_t kMaxPixels = size_t{1} << 26;

// Sub-block / macroblock prediction modes, in the order of kBModeProba.
enum Mode : uint8_t { DC_PRED = 0, TM_PRED, V_PRED, H_PRED, RD_PRED, VR_PRED, LD_PRED, VL_PRED, HD_PRED, HU_PRED };

// RFC 6386 7.3: boolean entropy decoder. `range_` holds range - 1 and `value_`
// the not yet consumed bits, `bits_` is the position of the 8-bit window.
class BoolDecoder {
 public:
  void init(const uint8_t* p, size_t n) {
    buf_ = p;
    end_ = p + n;
    value_ = 0;
    range_ = 254;
    bits_ = -8;
    eof_ = false;
    load();
  }
  int bit(int prob) {
    uint32_t range = range_;
    if (bits_ < 0) load();
    const int pos = bits_;
    const uint32_t split = (range * static_cast<uint32_t>(prob)) >> 8;
    const uint32_t value = static_cast<uint32_t>(value_ >> pos);
    int result;
    if (value > split) {
      range -= split;
      value_ -= static_cast<uint64_t>(split + 1) << pos;
      result = 1;
    } else {
      range = split + 1;
      result = 0;
    }
    const int shift = 7 ^ (31 - __builtin_clz(range));
    range <<= shift;
    bits_ -= shift;
    range_ = range - 1;
    return result;
  }
  // RFC 6386 8.1: unsigned literal, most significant bit first.
  int literal(int n) {
    int v = 0;
    while (n-- > 0) v |= bit(128) << n;
    return v;
  }
  int signedLiteral(int n) {
    const int v = literal(n);
    return bit(128) ? -v : v;
  }
  // True once the decoder needed more bytes than the partition held.
  bool eof() const { return eof_; }

 private:
  void load() {
    if (end_ - buf_ >= 7) {
      uint64_t b = 0;
      for (int i = 0; i < 7; ++i) b = (b << 8) | *buf_++;
      value_ = (value_ << 56) | b;
      bits_ += 56;
    } else if (buf_ < end_) {
      bits_ += 8;
      value_ = (value_ << 8) | *buf_++;
    } else if (!eof_) {
      value_ <<= 8;
      bits_ += 8;
      eof_ = true;
    } else {
      bits_ = 0;  // keep shifts defined once far past the end
    }
  }
  const uint8_t* buf_ = nullptr;
  const uint8_t* end_ = nullptr;
  uint64_t value_ = 0;
  uint32_t range_ = 254;
  int bits_ = -8;
  bool eof_ = false;
};

inline int clip8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
inline int avg2(int a, int b) { return (a + b + 1) >> 1; }
inline int avg3(int a, int b, int c) { return (a + 2 * b + c + 2) >> 2; }

struct Quant {
  int y1[2], y2[2], uv[2];  // [0] = DC factor, [1] = AC factor
};

struct NzContext {  // "has non-zero coefficients" flags of the neighbours (13.3)
  uint8_t y[4] = {}, uv[2][2] = {}, dc = 0;
};

struct MbInfo {
  uint8_t isI4x4 = 0, uvMode = 0, segment = 0, skip = 0;
  uint8_t modes[16] = {};  // sub-block modes (or the 16x16 mode in [0])
};

struct FilterInfo {
  uint8_t limit = 0, ilevel = 0, hevThresh = 0, inner = 0;
};

// RFC 6386 14.3 inverse Walsh-Hadamard transform of the Y2 block; writes the
// 16 luma DC coefficients (one per 4x4 block, 16 coefficients apart).
void inverseWht(const int16_t* in, int16_t* out) {
  int tmp[16];
  for (int i = 0; i < 4; ++i) {
    const int a0 = in[0 + i] + in[12 + i];
    const int a1 = in[4 + i] + in[8 + i];
    const int a2 = in[4 + i] - in[8 + i];
    const int a3 = in[0 + i] - in[12 + i];
    tmp[0 + i] = a0 + a1;
    tmp[8 + i] = a0 - a1;
    tmp[4 + i] = a3 + a2;
    tmp[12 + i] = a3 - a2;
  }
  for (int i = 0; i < 4; ++i) {
    const int dc = tmp[0 + i * 4] + 3;  // rounder
    const int a0 = dc + tmp[3 + i * 4];
    const int a1 = tmp[1 + i * 4] + tmp[2 + i * 4];
    const int a2 = tmp[1 + i * 4] - tmp[2 + i * 4];
    const int a3 = dc - tmp[3 + i * 4];
    out[0] = static_cast<int16_t>((a0 + a1) >> 3);
    out[16] = static_cast<int16_t>((a3 + a2) >> 3);
    out[32] = static_cast<int16_t>((a0 - a1) >> 3);
    out[48] = static_cast<int16_t>((a3 - a2) >> 3);
    out += 64;
  }
}

// RFC 6386 14.4 inverse DCT; the residual is added to the prediction in `dst`.
// Corrupt streams can push intermediate values past 32 bits; multiply as unsigned so that wraps like libwebp's.
inline int mul1(int a) { return (static_cast<int>(static_cast<uint32_t>(a) * 20091u) >> 16) + a; }
inline int mul2(int a) { return static_cast<int>(static_cast<uint32_t>(a) * 35468u) >> 16; }
void inverseDctAdd(const int16_t* in, uint8_t* dst) {
  int c[16];
  int* tmp = c;
  for (int i = 0; i < 4; ++i) {  // vertical pass
    const int a = in[0] + in[8];
    const int b = in[0] - in[8];
    const int cc = mul2(in[4]) - mul1(in[12]);
    const int d = mul1(in[4]) + mul2(in[12]);
    tmp[0] = a + d;
    tmp[1] = b + cc;
    tmp[2] = b - cc;
    tmp[3] = a - d;
    tmp += 4;
    ++in;
  }
  tmp = c;
  for (int i = 0; i < 4; ++i) {  // horizontal pass
    const int dc = tmp[0] + 4;
    const int a = dc + tmp[8];
    const int b = dc - tmp[8];
    const int cc = mul2(tmp[4]) - mul1(tmp[12]);
    const int d = mul1(tmp[4]) + mul2(tmp[12]);
    dst[0] = static_cast<uint8_t>(clip8(dst[0] + ((a + d) >> 3)));
    dst[1] = static_cast<uint8_t>(clip8(dst[1] + ((b + cc) >> 3)));
    dst[2] = static_cast<uint8_t>(clip8(dst[2] + ((b - cc) >> 3)));
    dst[3] = static_cast<uint8_t>(clip8(dst[3] + ((a - d) >> 3)));
    ++tmp;
    dst += kBps;
  }
}

bool anyNonZero(const int16_t* c) {
  for (int i = 0; i < 16; ++i)
    if (c[i]) return true;
  return false;
}

// RFC 6386 12.2/12.3 whole-block predictors on a work buffer: the row above is
// dst[-kBps ..], the column to the left dst[-1 + y * kBps].
void fillBlock(uint8_t* dst, int size, int value) {
  for (int j = 0; j < size; ++j) memset(dst + j * kBps, value, size);
}
void predTrueMotion(uint8_t* dst, int size) {
  const uint8_t* top = dst - kBps;
  const int tl = top[-1];
  for (int y = 0; y < size; ++y) {
    const int l = dst[-1] - tl;
    for (int x = 0; x < size; ++x) dst[x] = static_cast<uint8_t>(clip8(top[x] + l));
    dst += kBps;
  }
}
void predVertical(uint8_t* dst, int size) {
  for (int y = 0; y < size; ++y) memcpy(dst + y * kBps, dst - kBps, size);
}
void predHorizontal(uint8_t* dst, int size) {
  for (int y = 0; y < size; ++y) memset(dst + y * kBps, dst[y * kBps - 1], size);
}
// DC prediction for 16x16 luma (size 16) and 8x8 chroma (size 8); absent edges
// are left out of the average, and with both absent the value is 128.
void predDc(uint8_t* dst, int size, bool hasTop, bool hasLeft) {
  const int shift = size == 16 ? 3 : 2;  // log2(size) - 1
  int sum = 0;
  if (hasTop)
    for (int i = 0; i < size; ++i) sum += dst[i - kBps];
  if (hasLeft)
    for (int i = 0; i < size; ++i) sum += dst[i * kBps - 1];
  int dc;
  if (hasTop && hasLeft)
    dc = (sum + size) >> (shift + 2);
  else if (hasTop || hasLeft)
    dc = (sum + size / 2) >> (shift + 1);
  else
    dc = 0x80;
  fillBlock(dst, size, dc);
}

// RFC 6386 12.3: the ten 4x4 sub-block predictors. A..H are the row above
// (E..H above-right), I..L the left column, X the above-left pixel.
void predSubBlock(int mode, uint8_t* dst) {
  const uint8_t* t = dst - kBps;
  const int X = t[-1];
  const int A = t[0], B = t[1], C = t[2], D = t[3], E = t[4], F = t[5], G = t[6], H = t[7];
  const int I = dst[-1], J = dst[-1 + kBps], K = dst[-1 + 2 * kBps], L = dst[-1 + 3 * kBps];
  auto put = [dst](int x, int y, int v) { dst[x + y * kBps] = static_cast<uint8_t>(v); };
  switch (mode) {
    case DC_PRED: {
      int dc = 4;
      for (int i = 0; i < 4; ++i) dc += t[i] + dst[-1 + i * kBps];
      fillBlock(dst, 4, dc >> 3);
      break;
    }
    case TM_PRED: predTrueMotion(dst, 4); break;
    case V_PRED: {  // smoothed copy of the row above
      const int v[4] = {avg3(X, A, B), avg3(A, B, C), avg3(B, C, D), avg3(C, D, E)};
      for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) put(x, y, v[x]);
      break;
    }
    case H_PRED: {
      const int v[4] = {avg3(X, I, J), avg3(I, J, K), avg3(J, K, L), avg3(K, L, L)};
      for (int y = 0; y < 4; ++y) memset(dst + y * kBps, v[y], 4);
      break;
    }
    case RD_PRED:
      put(0, 3, avg3(J, K, L));
      put(1, 3, avg3(I, J, K)), put(0, 2, avg3(I, J, K));
      put(2, 3, avg3(X, I, J)), put(1, 2, avg3(X, I, J)), put(0, 1, avg3(X, I, J));
      put(3, 3, avg3(A, X, I)), put(2, 2, avg3(A, X, I)), put(1, 1, avg3(A, X, I)), put(0, 0, avg3(A, X, I));
      put(3, 2, avg3(B, A, X)), put(2, 1, avg3(B, A, X)), put(1, 0, avg3(B, A, X));
      put(3, 1, avg3(C, B, A)), put(2, 0, avg3(C, B, A));
      put(3, 0, avg3(D, C, B));
      break;
    case VR_PRED:
      put(0, 0, avg2(X, A)), put(1, 2, avg2(X, A));
      put(1, 0, avg2(A, B)), put(2, 2, avg2(A, B));
      put(2, 0, avg2(B, C)), put(3, 2, avg2(B, C));
      put(3, 0, avg2(C, D));
      put(0, 3, avg3(K, J, I));
      put(0, 2, avg3(J, I, X));
      put(0, 1, avg3(I, X, A)), put(1, 3, avg3(I, X, A));
      put(1, 1, avg3(X, A, B)), put(2, 3, avg3(X, A, B));
      put(2, 1, avg3(A, B, C)), put(3, 3, avg3(A, B, C));
      put(3, 1, avg3(B, C, D));
      break;
    case LD_PRED:
      put(0, 0, avg3(A, B, C));
      put(1, 0, avg3(B, C, D)), put(0, 1, avg3(B, C, D));
      put(2, 0, avg3(C, D, E)), put(1, 1, avg3(C, D, E)), put(0, 2, avg3(C, D, E));
      put(3, 0, avg3(D, E, F)), put(2, 1, avg3(D, E, F)), put(1, 2, avg3(D, E, F)), put(0, 3, avg3(D, E, F));
      put(3, 1, avg3(E, F, G)), put(2, 2, avg3(E, F, G)), put(1, 3, avg3(E, F, G));
      put(3, 2, avg3(F, G, H)), put(2, 3, avg3(F, G, H));
      put(3, 3, avg3(G, H, H));
      break;
    case VL_PRED:
      put(0, 0, avg2(A, B));
      put(1, 0, avg2(B, C)), put(0, 2, avg2(B, C));
      put(2, 0, avg2(C, D)), put(1, 2, avg2(C, D));
      put(3, 0, avg2(D, E)), put(2, 2, avg2(D, E));
      put(0, 1, avg3(A, B, C));
      put(1, 1, avg3(B, C, D)), put(0, 3, avg3(B, C, D));
      put(2, 1, avg3(C, D, E)), put(1, 3, avg3(C, D, E));
      put(3, 1, avg3(D, E, F)), put(2, 3, avg3(D, E, F));
      put(3, 2, avg3(E, F, G));
      put(3, 3, avg3(F, G, H));
      break;
    case HD_PRED:
      put(0, 0, avg2(I, X)), put(2, 1, avg2(I, X));
      put(0, 1, avg2(J, I)), put(2, 2, avg2(J, I));
      put(0, 2, avg2(K, J)), put(2, 3, avg2(K, J));
      put(0, 3, avg2(L, K));
      put(3, 0, avg3(A, B, C));
      put(2, 0, avg3(X, A, B));
      put(1, 0, avg3(I, X, A)), put(3, 1, avg3(I, X, A));
      put(1, 1, avg3(J, I, X)), put(3, 2, avg3(J, I, X));
      put(1, 2, avg3(K, J, I)), put(3, 3, avg3(K, J, I));
      put(1, 3, avg3(L, K, J));
      break;
    default:  // HU_PRED
      put(0, 0, avg2(I, J));
      put(2, 0, avg2(J, K)), put(0, 1, avg2(J, K));
      put(2, 1, avg2(K, L)), put(0, 2, avg2(K, L));
      put(1, 0, avg3(I, J, K));
      put(3, 0, avg3(J, K, L)), put(1, 1, avg3(J, K, L));
      put(3, 1, avg3(K, L, L)), put(1, 2, avg3(K, L, L));
      put(3, 2, L), put(2, 2, L), put(0, 3, L), put(1, 3, L), put(2, 3, L), put(3, 3, L);
      break;
  }
}

// RFC 6386 15.2/15.3 edge filters. `hstride` steps across the edge, `vstride`
// along it. Pixel names follow the RFC: p3..p0 before the edge, q0..q3 after.
inline int sclip1(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }
inline int sclip2(int v) { return v < -16 ? -16 : v > 15 ? 15 : v; }

inline void filter2(uint8_t* p, int step) {
  const int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
  const int a = 3 * (q0 - p0) + sclip1(p1 - q1);
  const int a1 = sclip2((a + 4) >> 3);
  const int a2 = sclip2((a + 3) >> 3);
  p[-step] = static_cast<uint8_t>(clip8(p0 + a2));
  p[0] = static_cast<uint8_t>(clip8(q0 - a1));
}
inline void filter4(uint8_t* p, int step) {
  const int p1 = p[-2 * step], p0 = p[-step], q0 = p[0], q1 = p[step];
  const int a = 3 * (q0 - p0);
  const int a1 = sclip2((a + 4) >> 3);
  const int a2 = sclip2((a + 3) >> 3);
  const int a3 = (a1 + 1) >> 1;
  p[-2 * step] = static_cast<uint8_t>(clip8(p1 + a3));
  p[-step] = static_cast<uint8_t>(clip8(p0 + a2));
  p[0] = static_cast<uint8_t>(clip8(q0 - a1));
  p[step] = static_cast<uint8_t>(clip8(q1 - a3));
}
inline void filter6(uint8_t* p, int step) {
  const int p2 = p[-3 * step], p1 = p[-2 * step], p0 = p[-step];
  const int q0 = p[0], q1 = p[step], q2 = p[2 * step];
  const int a = sclip1(3 * (q0 - p0) + sclip1(p1 - q1));
  const int a1 = (27 * a + 63) >> 7;
  const int a2 = (18 * a + 63) >> 7;
  const int a3 = (9 * a + 63) >> 7;
  p[-3 * step] = static_cast<uint8_t>(clip8(p2 + a3));
  p[-2 * step] = static_cast<uint8_t>(clip8(p1 + a2));
  p[-step] = static_cast<uint8_t>(clip8(p0 + a1));
  p[0] = static_cast<uint8_t>(clip8(q0 - a1));
  p[step] = static_cast<uint8_t>(clip8(q1 - a2));
  p[2 * step] = static_cast<uint8_t>(clip8(q2 - a3));
}
inline bool hev(const uint8_t* p, int step, int thresh) {
  return std::abs(p[-2 * step] - p[-step]) > thresh || std::abs(p[step] - p[0]) > thresh;
}
// 4 * |p0 - q0| + |p1 - q1| <= 2 * limit + 1 is the RFC's (|p0-q0|*2 + |p1-q1|/2) <= limit.
inline bool needsFilter(const uint8_t* p, int step, int t) {
  return 4 * std::abs(p[-step] - p[0]) + std::abs(p[-2 * step] - p[step]) <= t;
}
inline bool needsFilter2(const uint8_t* p, int step, int t, int it) {
  if (4 * std::abs(p[-step] - p[0]) + std::abs(p[-2 * step] - p[step]) > t) return false;
  return std::abs(p[-4 * step] - p[-3 * step]) <= it && std::abs(p[-3 * step] - p[-2 * step]) <= it &&
         std::abs(p[-2 * step] - p[-step]) <= it && std::abs(p[3 * step] - p[2 * step]) <= it &&
         std::abs(p[2 * step] - p[step]) <= it && std::abs(p[step] - p[0]) <= it;
}
void simpleEdge(uint8_t* p, int hstride, int vstride, int count, int thresh) {
  const int t2 = 2 * thresh + 1;
  for (int i = 0; i < count; ++i, p += vstride)
    if (needsFilter(p, hstride, t2)) filter2(p, hstride);
}
// `mbEdge` selects the 6-tap macroblock-edge filter, else the 4-tap sub-block one.
void normalEdge(uint8_t* p, int hstride, int vstride, int count, int thresh, int ithresh, int hevThresh, bool mbEdge) {
  const int t2 = 2 * thresh + 1;
  for (int i = 0; i < count; ++i, p += vstride) {
    if (!needsFilter2(p, hstride, t2, ithresh)) continue;
    if (hev(p, hstride, hevThresh))
      filter2(p, hstride);
    else if (mbEdge)
      filter6(p, hstride);
    else
      filter4(p, hstride);
  }
}

class Decoder {
 public:
  bool run(ByteSpan data, Yuv420& out);

 private:
  bool parseHeaders(const uint8_t* buf, size_t size);
  void parseSegmentHeader();
  void parseFilterHeader();
  bool parsePartitions(const uint8_t* buf, size_t size);
  void parseQuant();
  void parseProba();
  void precomputeFilterStrengths();
  void parseIntraMode(MbInfo& mb, int mbx);
  int getCoeffs(BoolDecoder& br, int type, int ctx, const int dq[2], int n, int16_t* out);
  int largeValue(BoolDecoder& br, const uint8_t* p);
  bool parseResiduals(MbInfo& mb, int mbx, BoolDecoder& br, int16_t* coeffs);
  void reconstruct(const MbInfo& mb, int mbx, int mby, int16_t* coeffs, Yuv420& out);
  void loopFilter(Yuv420& out, int rows);

  const uint8_t* proba(int type, int n, int ctx) const {
    return coeffProba_ + ((type * 8 + kBands[n]) * 3 + ctx) * 11;
  }

  BoolDecoder br_;
  BoolDecoder parts_[8];
  int numParts_ = 1;
  int mbW_ = 0, mbH_ = 0;

  bool useSegment_ = false, updateMap_ = false, absoluteDelta_ = true;
  int8_t segQuant_[4] = {}, segFilter_[4] = {};
  uint8_t segProba_[3] = {255, 255, 255};
  int filterType_ = 0, filterLevel_ = 0, sharpness_ = 0;
  bool useLfDelta_ = false;
  int refLfDelta_[4] = {}, modeLfDelta_[4] = {};
  Quant quant_[4] = {};
  uint8_t coeffProba_[4 * 8 * 3 * 11];
  bool useSkipProba_ = false;
  int skipProba_ = 0;
  FilterInfo filterStrength_[4][2] = {};
  std::vector<FilterInfo> finfo_;
  std::vector<uint8_t> intraTop_;  // sub-block modes of the row above, 4 per macroblock
  uint8_t intraLeft_[4] = {};
  std::vector<NzContext> topNz_;
  NzContext leftNz_;
};

// RFC 6386 9.3
void Decoder::parseSegmentHeader() {
  useSegment_ = br_.literal(1);
  updateMap_ = false;
  if (!useSegment_) return;
  updateMap_ = br_.literal(1);
  if (br_.literal(1)) {  // update segment feature data
    absoluteDelta_ = br_.literal(1);
    for (int s = 0; s < 4; ++s) segQuant_[s] = static_cast<int8_t>(br_.literal(1) ? br_.signedLiteral(7) : 0);
    for (int s = 0; s < 4; ++s) segFilter_[s] = static_cast<int8_t>(br_.literal(1) ? br_.signedLiteral(6) : 0);
  }
  if (updateMap_)
    for (int s = 0; s < 3; ++s) segProba_[s] = static_cast<uint8_t>(br_.literal(1) ? br_.literal(8) : 255);
}

// RFC 6386 9.6 and 15.1
void Decoder::parseFilterHeader() {
  const bool simple = br_.literal(1);
  filterLevel_ = br_.literal(6);
  sharpness_ = br_.literal(3);
  useLfDelta_ = br_.literal(1);
  if (useLfDelta_ && br_.literal(1)) {  // mode_ref_lf_delta_update
    for (int i = 0; i < 4; ++i)
      if (br_.literal(1)) refLfDelta_[i] = br_.signedLiteral(6);
    for (int i = 0; i < 4; ++i)
      if (br_.literal(1)) modeLfDelta_[i] = br_.signedLiteral(6);
  }
  // A frame-level strength of 0 disables the filter outright (libvpx, libwebp).
  filterType_ = filterLevel_ == 0 ? 0 : simple ? 1 : 2;
}

// RFC 6386 9.5: token partitions follow the first partition; all but the last
// have a 3-byte little-endian size in front.
bool Decoder::parsePartitions(const uint8_t* buf, size_t size) {
  const int last = (1 << br_.literal(2)) - 1;
  numParts_ = last + 1;
  if (size < 3 * static_cast<size_t>(last)) return false;
  const uint8_t* sz = buf;
  const uint8_t* partStart = buf + 3 * last;
  size_t left = size - 3 * last;
  for (int p = 0; p < last; ++p) {
    size_t psize = sz[0] | (sz[1] << 8) | (sz[2] << 16);
    psize = std::min(psize, left);
    parts_[p].init(partStart, psize);
    partStart += psize;
    left -= psize;
    sz += 3;
  }
  parts_[last].init(partStart, left);
  return true;  // a missing last partition shows up as an early end of data below
}

// RFC 6386 9.6 and 14.1
void Decoder::parseQuant() {
  const int baseQ0 = br_.literal(7);
  const int dqy1Dc = br_.literal(1) ? br_.signedLiteral(4) : 0;
  const int dqy2Dc = br_.literal(1) ? br_.signedLiteral(4) : 0;
  const int dqy2Ac = br_.literal(1) ? br_.signedLiteral(4) : 0;
  const int dquvDc = br_.literal(1) ? br_.signedLiteral(4) : 0;
  const int dquvAc = br_.literal(1) ? br_.signedLiteral(4) : 0;
  auto clip = [](int v, int m) { return v < 0 ? 0 : v > m ? m : v; };
  for (int i = 0; i < 4; ++i) {
    int q;
    if (useSegment_) {
      q = segQuant_[i];
      if (!absoluteDelta_) q += baseQ0;
    } else if (i > 0) {
      quant_[i] = quant_[0];
      continue;
    } else {
      q = baseQ0;
    }
    Quant& m = quant_[i];
    m.y1[0] = kDcQuant[clip(q + dqy1Dc, 127)];
    m.y1[1] = kAcQuant[clip(q, 127)];
    m.y2[0] = kDcQuant[clip(q + dqy2Dc, 127)] * 2;
    m.y2[1] = (kAcQuant[clip(q + dqy2Ac, 127)] * 101581) >> 16;  // * 155 / 100
    if (m.y2[1] < 8) m.y2[1] = 8;
    m.uv[0] = kDcQuant[clip(q + dquvDc, 117)];
    m.uv[1] = kAcQuant[clip(q + dquvAc, 127)];
  }
}

// RFC 6386 13.4 token probability updates and 9.10 skip probability.
void Decoder::parseProba() {
  for (int i = 0; i < 4 * 8 * 3 * 11; ++i)
    coeffProba_[i] = br_.bit(kCoeffUpdateProba[i]) ? static_cast<uint8_t>(br_.literal(8)) : kCoeffProbaDefault[i];
  useSkipProba_ = br_.literal(1);
  if (useSkipProba_) skipProba_ = br_.literal(8);
}

// RFC 6386 15.2 / 9.6: per segment and prediction class loop-filter parameters.
void Decoder::precomputeFilterStrengths() {
  if (filterType_ == 0) return;
  for (int s = 0; s < 4; ++s) {
    int baseLevel = filterLevel_;
    if (useSegment_) {
      baseLevel = segFilter_[s];
      if (!absoluteDelta_) baseLevel += filterLevel_;
    }
    for (int i4x4 = 0; i4x4 <= 1; ++i4x4) {
      FilterInfo& info = filterStrength_[s][i4x4];
      int level = baseLevel;
      if (useLfDelta_) {
        level += refLfDelta_[0];  // intra frame reference
        if (i4x4) level += modeLfDelta_[0];
      }
      level = level < 0 ? 0 : level > 63 ? 63 : level;
      if (level > 0) {
        int ilevel = level;
        if (sharpness_ > 0) {
          ilevel >>= sharpness_ > 4 ? 2 : 1;
          if (ilevel > 9 - sharpness_) ilevel = 9 - sharpness_;
        }
        if (ilevel < 1) ilevel = 1;
        info.ilevel = static_cast<uint8_t>(ilevel);
        info.limit = static_cast<uint8_t>(2 * level + ilevel);
        info.hevThresh = level >= 40 ? 2 : level >= 15 ? 1 : 0;
      } else {
        info.limit = 0;
      }
      info.inner = static_cast<uint8_t>(i4x4);
    }
  }
}

bool Decoder::parseHeaders(const uint8_t* buf, size_t size) {
  br_.literal(2);  // color space and clamping type: pixel values are always clamped
  parseSegmentHeader();
  parseFilterHeader();
  if (!parsePartitions(buf, size)) return false;
  parseQuant();
  br_.literal(1);  // refresh_entropy_probs: irrelevant for a single key frame
  parseProba();
  precomputeFilterStrengths();
  return !br_.eof();
}

// RFC 6386 10, 11.2 to 11.4, 16.1: segment id, skip flag and prediction modes.
void Decoder::parseIntraMode(MbInfo& mb, int mbx) {
  if (updateMap_)
    mb.segment = static_cast<uint8_t>(!br_.bit(segProba_[0]) ? br_.bit(segProba_[1]) : br_.bit(segProba_[2]) + 2);
  else
    mb.segment = 0;
  mb.skip = useSkipProba_ ? static_cast<uint8_t>(br_.bit(skipProba_)) : 0;
  mb.isI4x4 = !br_.bit(145);
  uint8_t* top = &intraTop_[mbx * 4];
  if (!mb.isI4x4) {
    const int ymode = br_.bit(156) ? (br_.bit(128) ? TM_PRED : H_PRED) : (br_.bit(163) ? V_PRED : DC_PRED);
    mb.modes[0] = static_cast<uint8_t>(ymode);
    memset(top, ymode, 4);
    memset(intraLeft_, ymode, 4);
  } else {
    // Sub-block mode tree (RFC 6386 11.2, kf_bmode_tree) with the above/left contexts.
    static const int8_t kTree[18] = {-DC_PRED, 1, -TM_PRED, 2, -V_PRED, 3, 4, 6, -H_PRED, 5, -RD_PRED, -VR_PRED, -LD_PRED, 7, -VL_PRED, 8, -HD_PRED, -HU_PRED};
    uint8_t* modes = mb.modes;
    for (int y = 0; y < 4; ++y) {
      int ymode = intraLeft_[y];
      for (int x = 0; x < 4; ++x) {
        const uint8_t* prob = &kBModeProba[(top[x] * 10 + ymode) * 9];
        int i = kTree[br_.bit(prob[0])];
        while (i > 0) i = kTree[2 * i + br_.bit(prob[i])];
        ymode = -i;
        top[x] = static_cast<uint8_t>(ymode);
      }
      memcpy(modes, top, 4);
      modes += 4;
      intraLeft_[y] = static_cast<uint8_t>(ymode);
    }
  }
  mb.uvMode = static_cast<uint8_t>(!br_.bit(142) ? DC_PRED : !br_.bit(114) ? V_PRED : br_.bit(183) ? TM_PRED : H_PRED);
}

// RFC 6386 13.2: DCT_CAT1 and above (and the literal 2, 3, 4 tokens).
int Decoder::largeValue(BoolDecoder& br, const uint8_t* p) {
  int v;
  if (!br.bit(p[3])) {
    if (!br.bit(p[4]))
      v = 2;
    else
      v = 3 + br.bit(p[5]);
  } else if (!br.bit(p[6])) {
    if (!br.bit(p[7])) {
      v = 5 + br.bit(159);  // DCT_CAT1
    } else {
      v = 7 + 2 * br.bit(165);  // DCT_CAT2
      v += br.bit(145);
    }
  } else {
    static const uint8_t* const kCat[4] = {kCat3, kCat4, kCat5, kCat6};
    const int bit1 = br.bit(p[8]);
    const int bit0 = br.bit(p[9 + bit1]);
    const int cat = 2 * bit1 + bit0;
    v = 0;
    for (const uint8_t* tab = kCat[cat]; *tab; ++tab) v += v + br.bit(*tab);
    v += 3 + (8 << cat);
  }
  return v;
}

// RFC 6386 13: decodes the tokens of one 4x4 block starting at position `n`;
// returns the position after the last decoded coefficient (0 = none).
int Decoder::getCoeffs(BoolDecoder& br, int type, int ctx, const int dq[2], int n, int16_t* out) {
  const uint8_t* p = proba(type, n, ctx);
  for (; n < 16; ++n) {
    if (!br.bit(p[0])) return n;  // end of block
    while (!br.bit(p[1])) {       // run of zeros: no end-of-block check follows a zero
      p = proba(type, ++n, 0);
      if (n == 16) return 16;
    }
    const uint8_t* next;
    int v;
    if (!br.bit(p[2])) {
      v = 1;
      next = proba(type, n + 1, 1);
    } else {
      v = largeValue(br, p);
      next = proba(type, n + 1, 2);
    }
    const int sv = br.bit(128) ? -v : v;
    out[kZigzag[n]] = static_cast<int16_t>(sv * dq[n > 0]);
    p = next;
  }
  return 16;
}

// Returns true if the macroblock has any non-zero residual.
bool Decoder::parseResiduals(MbInfo& mb, int mbx, BoolDecoder& br, int16_t* coeffs) {
  NzContext& top = topNz_[mbx];
  NzContext& left = leftNz_;
  const Quant& q = quant_[mb.segment];
  memset(coeffs, 0, 384 * sizeof(int16_t));
  bool nonZero = false;
  int first, acType;
  if (!mb.isI4x4) {
    int16_t dc[16] = {};
    const int nz = getCoeffs(br, 1, top.dc + left.dc, q.y2, 0, dc);
    top.dc = left.dc = nz > 0;
    inverseWht(dc, coeffs);
    first = 1;
    acType = 0;
  } else {
    first = 0;
    acType = 3;
  }
  for (int y = 0; y < 4; ++y) {
    int l = left.y[y];
    for (int x = 0; x < 4; ++x) {
      int16_t* blk = coeffs + (y * 4 + x) * 16;
      const int nz = getCoeffs(br, acType, l + top.y[x], q.y1, first, blk);
      l = nz > first;
      top.y[x] = static_cast<uint8_t>(l);
      nonZero |= nz > 1 || blk[0] != 0;
    }
    left.y[y] = static_cast<uint8_t>(l);
  }
  for (int ch = 0; ch < 2; ++ch) {
    for (int y = 0; y < 2; ++y) {
      int l = left.uv[ch][y];
      for (int x = 0; x < 2; ++x) {
        int16_t* blk = coeffs + 256 + ch * 64 + (y * 2 + x) * 16;
        const int nz = getCoeffs(br, 2, l + top.uv[ch][x], q.uv, 0, blk);
        l = nz > 0;
        top.uv[ch][x] = static_cast<uint8_t>(l);
        nonZero |= nz > 1 || blk[0] != 0;
      }
      left.uv[ch][y] = static_cast<uint8_t>(l);
    }
  }
  return nonZero;
}

// RFC 6386 12: prediction plus residual for one macroblock in a work buffer
// that carries the neighbouring pixels, then stored into the frame planes.
void Decoder::reconstruct(const MbInfo& mb, int mbx, int mby, int16_t* coeffs, Yuv420& out) {
  uint8_t ybuf[(1 + 16) * kBps], ubuf[(1 + 8) * kBps], vbuf[(1 + 8) * kBps];
  uint8_t* yd = ybuf + kBps + 8;
  uint8_t* ud = ubuf + kBps + 8;
  uint8_t* vd = vbuf + kBps + 8;
  const int x0 = mbx * 16, y0 = mby * 16;
  auto setup = [&](uint8_t* d, const std::vector<uint8_t>& plane, int stride, int size, int px, int py) {
    const uint8_t* above = mby > 0 ? &plane[static_cast<size_t>(py - 1) * stride + px] : nullptr;
    if (above)
      memcpy(d - kBps, above, size);
    else
      memset(d - kBps - 1, 127, size + 1);
    for (int j = 0; j < size; ++j) d[j * kBps - 1] = mbx > 0 ? plane[static_cast<size_t>(py + j) * stride + px - 1] : 129;
    if (above) d[-kBps - 1] = mbx > 0 ? above[-1] : 129;
  };
  setup(yd, out.y, out.yStride, 16, x0, y0);
  setup(ud, out.u, out.uvStride, 8, x0 / 2, y0 / 2);
  setup(vd, out.v, out.uvStride, 8, x0 / 2, y0 / 2);

  const bool hasTop = mby > 0, hasLeft = mbx > 0;
  if (!mb.isI4x4) {
    switch (mb.modes[0]) {
      case DC_PRED: predDc(yd, 16, hasTop, hasLeft); break;
      case TM_PRED: predTrueMotion(yd, 16); break;
      case V_PRED: predVertical(yd, 16); break;
      default: predHorizontal(yd, 16); break;
    }
    for (int n = 0; n < 16; ++n)
      if (anyNonZero(coeffs + n * 16)) inverseDctAdd(coeffs + n * 16, yd + (n & 3) * 4 + (n >> 2) * 4 * kBps);
  } else {
    // The four pixels above and to the right of the macroblock serve the right
    // column of sub-blocks in every row (RFC 6386 12.3).
    uint8_t topRight[4];
    if (!hasTop)
      memset(topRight, 127, 4);
    else if (mbx >= mbW_ - 1)
      memset(topRight, yd[-kBps + 15], 4);
    else
      memcpy(topRight, &out.y[static_cast<size_t>(y0 - 1) * out.yStride + x0 + 16], 4);
    for (int r = -1; r < 16; r += 4) memcpy(yd + r * kBps + 16, topRight, 4);
    for (int n = 0; n < 16; ++n) {
      uint8_t* dst = yd + (n & 3) * 4 + (n >> 2) * 4 * kBps;
      predSubBlock(mb.modes[n], dst);
      if (anyNonZero(coeffs + n * 16)) inverseDctAdd(coeffs + n * 16, dst);
    }
  }
  for (int ch = 0; ch < 2; ++ch) {
    uint8_t* d = ch ? vd : ud;
    switch (mb.uvMode) {
      case DC_PRED: predDc(d, 8, hasTop, hasLeft); break;
      case TM_PRED: predTrueMotion(d, 8); break;
      case V_PRED: predVertical(d, 8); break;
      default: predHorizontal(d, 8); break;
    }
    for (int n = 0; n < 4; ++n) {
      const int16_t* blk = coeffs + 256 + ch * 64 + n * 16;
      if (anyNonZero(blk)) inverseDctAdd(blk, d + (n & 1) * 4 + (n >> 1) * 4 * kBps);
    }
  }
  for (int j = 0; j < 16; ++j) memcpy(&out.y[static_cast<size_t>(y0 + j) * out.yStride + x0], yd + j * kBps, 16);
  for (int j = 0; j < 8; ++j) {
    memcpy(&out.u[static_cast<size_t>(y0 / 2 + j) * out.uvStride + x0 / 2], ud + j * kBps, 8);
    memcpy(&out.v[static_cast<size_t>(y0 / 2 + j) * out.uvStride + x0 / 2], vd + j * kBps, 8);
  }
}

// RFC 6386 15: macroblocks in raster order, each filtering its left edge, the
// inner vertical edges, its top edge and the inner horizontal edges.
void Decoder::loopFilter(Yuv420& out, int rows) {
  if (filterType_ == 0) return;
  for (int mby = 0; mby < rows; ++mby) {
    for (int mbx = 0; mbx < mbW_; ++mbx) {
      const FilterInfo& f = finfo_[static_cast<size_t>(mby) * mbW_ + mbx];
      if (f.limit == 0) continue;
      const int ys = out.yStride, uvs = out.uvStride;
      uint8_t* yp = &out.y[static_cast<size_t>(mby) * 16 * ys + mbx * 16];
      uint8_t* up = &out.u[static_cast<size_t>(mby) * 8 * uvs + mbx * 8];
      uint8_t* vp = &out.v[static_cast<size_t>(mby) * 8 * uvs + mbx * 8];
      const int limit = f.limit, il = f.ilevel, hv = f.hevThresh;
      if (filterType_ == 1) {
        if (mbx > 0) simpleEdge(yp, 1, ys, 16, limit + 4);
        if (f.inner)
          for (int k = 4; k < 16; k += 4) simpleEdge(yp + k, 1, ys, 16, limit);
        if (mby > 0) simpleEdge(yp, ys, 1, 16, limit + 4);
        if (f.inner)
          for (int k = 4; k < 16; k += 4) simpleEdge(yp + k * ys, ys, 1, 16, limit);
      } else {
        if (mbx > 0) {
          normalEdge(yp, 1, ys, 16, limit + 4, il, hv, true);
          normalEdge(up, 1, uvs, 8, limit + 4, il, hv, true);
          normalEdge(vp, 1, uvs, 8, limit + 4, il, hv, true);
        }
        if (f.inner) {
          for (int k = 4; k < 16; k += 4) normalEdge(yp + k, 1, ys, 16, limit, il, hv, false);
          normalEdge(up + 4, 1, uvs, 8, limit, il, hv, false);
          normalEdge(vp + 4, 1, uvs, 8, limit, il, hv, false);
        }
        if (mby > 0) {
          normalEdge(yp, ys, 1, 16, limit + 4, il, hv, true);
          normalEdge(up, uvs, 1, 8, limit + 4, il, hv, true);
          normalEdge(vp, uvs, 1, 8, limit + 4, il, hv, true);
        }
        if (f.inner) {
          for (int k = 4; k < 16; k += 4) normalEdge(yp + k * ys, ys, 1, 16, limit, il, hv, false);
          normalEdge(up + 4 * uvs, uvs, 1, 8, limit, il, hv, false);
          normalEdge(vp + 4 * uvs, uvs, 1, 8, limit, il, hv, false);
        }
      }
    }
  }
}

bool Decoder::run(ByteSpan data, Yuv420& out) {
  Vp8Header hdr;
  if (!parseVp8Header(data, hdr)) return false;
  const uint32_t tag = data[0] | (data[1] << 8) | (data[2] << 16);
  const size_t firstSize = tag >> 5;
  const uint8_t* buf = data.data() + 10;
  size_t size = data.size() - 10;
  if (firstSize > size) return false;  // the first partition holds every header and mode
  br_.init(buf, firstSize);
  buf += firstSize;
  size -= firstSize;
  if (!parseHeaders(buf, size)) return false;

  out.width = hdr.width;
  out.height = hdr.height;
  mbW_ = out.mbWidth = (hdr.width + 15) >> 4;
  mbH_ = out.mbHeight = (hdr.height + 15) >> 4;
  out.yStride = mbW_ * 16;
  out.uvStride = mbW_ * 8;
  out.y.assign(static_cast<size_t>(out.yStride) * mbH_ * 16, 0);
  out.u.assign(static_cast<size_t>(out.uvStride) * mbH_ * 8, 0);
  out.v.assign(static_cast<size_t>(out.uvStride) * mbH_ * 8, 0);
  intraTop_.assign(static_cast<size_t>(mbW_) * 4, DC_PRED);
  topNz_.assign(mbW_, NzContext());
  if (filterType_) finfo_.assign(static_cast<size_t>(mbW_) * mbH_, FilterInfo());

  std::vector<MbInfo> mbs(mbW_);
  int16_t coeffs[384];
  int rowsDone = 0;
  for (int mby = 0; mby < mbH_; ++mby) {
    BoolDecoder& tokens = parts_[mby & (numParts_ - 1)];
    memset(intraLeft_, DC_PRED, sizeof intraLeft_);
    leftNz_ = NzContext();
    for (int mbx = 0; mbx < mbW_; ++mbx) parseIntraMode(mbs[mbx], mbx);
    if (br_.eof()) break;  // "premature end of partition 0"
    bool ok = true;
    for (int mbx = 0; mbx < mbW_ && ok; ++mbx) {
      MbInfo& mb = mbs[mbx];
      bool skip = useSkipProba_ && mb.skip;
      if (!skip) {
        skip = !parseResiduals(mb, mbx, tokens, coeffs);
      } else {
        NzContext& top = topNz_[mbx];
        const uint8_t dcTop = top.dc, dcLeft = leftNz_.dc;
        top = NzContext();
        leftNz_ = NzContext();
        if (mb.isI4x4) top.dc = dcTop, leftNz_.dc = dcLeft;  // I4x4 keeps the Y2 context
        memset(coeffs, 0, sizeof coeffs);
      }
      if (tokens.eof()) {
        ok = false;
        break;
      }
      if (filterType_) {
        FilterInfo f = filterStrength_[mb.segment][mb.isI4x4];
        f.inner |= !skip;
        finfo_[static_cast<size_t>(mby) * mbW_ + mbx] = f;
      }
      reconstruct(mb, mbx, mby, coeffs, out);
    }
    if (!ok) break;
    ++rowsDone;
  }
  if (rowsDone == 0) return false;
  loopFilter(out, rowsDone);
  out.rowsDecoded = std::min(hdr.height, rowsDone * 16);
  return true;
}

}  // namespace

// RFC 6386 9.1, 9.2
bool parseVp8Header(ByteSpan data, Vp8Header& out) {
  if (data.size() < 10) return false;
  const uint32_t tag = data[0] | (data[1] << 8) | (data[2] << 16);
  const bool keyFrame = !(tag & 1);
  const int profile = (tag >> 1) & 7;
  const bool show = (tag >> 4) & 1;
  if (!keyFrame || profile > 3 || !show) return false;
  if (data[3] != 0x9d || data[4] != 0x01 || data[5] != 0x2a) return false;
  const int w = (data[6] | (data[7] << 8)) & 0x3fff;
  const int h = (data[8] | (data[9] << 8)) & 0x3fff;
  if (w == 0 || h == 0 || static_cast<size_t>(w) * h > kMaxPixels) return false;
  out.width = w;
  out.height = h;
  return true;
}

bool decodeVp8(ByteSpan data, Yuv420& out) {
  Decoder dec;
  return dec.run(data, out);
}

}  // namespace web::codec::webp
