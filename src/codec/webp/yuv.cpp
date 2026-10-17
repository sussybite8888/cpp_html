#include "codec/webp/yuv.h"

namespace web::codec::webp {

namespace {

// ITU-R BT.601 "video range" conversion in 14-bit fixed point, as libwebp's yuv.h.
inline int multHi(int v, int coeff) { return (v * coeff) >> 8; }
inline uint8_t clip8(int v) { return (v & ~((256 << 6) - 1)) == 0 ? static_cast<uint8_t>(v >> 6) : v < 0 ? 0 : 255; }

inline void putPixel(int y, int u, int v, uint8_t* dst) {
  dst[0] = clip8(multHi(y, 19077) + multHi(v, 26149) - 14234);
  dst[1] = clip8(multHi(y, 19077) - multHi(u, 6419) - multHi(v, 13320) + 8708);
  dst[2] = clip8(multHi(y, 19077) + multHi(u, 33050) - 17685);
  dst[3] = 255;
}

inline uint32_t loadUv(const uint8_t* u, const uint8_t* v, int x) { return u[x] | (static_cast<uint32_t>(v[x]) << 16); }
inline void putUv(const uint8_t* y, uint32_t uv, uint8_t* dst) { putPixel(*y, uv & 0xff, uv >> 16, dst); }

// Converts one pair of luma rows (`bottomY` may be null) using the chroma rows
// above and below the pair: each output pixel is interpolated 9:3:3:1 from the
// four nearest chroma samples (RFC-independent; libwebp upsampling.c).
void upsamplePair(const uint8_t* topY, const uint8_t* bottomY, const uint8_t* topU, const uint8_t* topV,
                  const uint8_t* curU, const uint8_t* curV, uint8_t* topDst, uint8_t* bottomDst, int len) {
  const int lastPair = (len - 1) >> 1;
  uint32_t tl = loadUv(topU, topV, 0);
  uint32_t l = loadUv(curU, curV, 0);
  putUv(topY, (3 * tl + l + 0x00020002u) >> 2, topDst);
  if (bottomY) putUv(bottomY, (3 * l + tl + 0x00020002u) >> 2, bottomDst);
  for (int x = 1; x <= lastPair; ++x) {
    const uint32_t t = loadUv(topU, topV, x);
    const uint32_t uv = loadUv(curU, curV, x);
    const uint32_t avg = tl + t + l + uv + 0x00080008u;
    const uint32_t diag12 = (avg + 2 * (t + l)) >> 3;
    const uint32_t diag03 = (avg + 2 * (tl + uv)) >> 3;
    putUv(topY + 2 * x - 1, (diag12 + tl) >> 1, topDst + (2 * x - 1) * 4);
    putUv(topY + 2 * x, (diag03 + t) >> 1, topDst + (2 * x) * 4);
    if (bottomY) {
      putUv(bottomY + 2 * x - 1, (diag03 + l) >> 1, bottomDst + (2 * x - 1) * 4);
      putUv(bottomY + 2 * x, (diag12 + uv) >> 1, bottomDst + (2 * x) * 4);
    }
    tl = t;
    l = uv;
  }
  if (!(len & 1)) {
    putUv(topY + len - 1, (3 * tl + l + 0x00020002u) >> 2, topDst + (len - 1) * 4);
    if (bottomY) putUv(bottomY + len - 1, (3 * l + tl + 0x00020002u) >> 2, bottomDst + (len - 1) * 4);
  }
}

}  // namespace

void yuvToRgba(const Yuv420& yuv, int rows, uint8_t* rgba) {
  const int w = yuv.width;
  const size_t stride = static_cast<size_t>(w) * 4;
  auto yRow = [&](int r) { return yuv.y.data() + static_cast<size_t>(r) * yuv.yStride; };
  auto uRow = [&](int r) { return yuv.u.data() + static_cast<size_t>(r) * yuv.uvStride; };
  auto vRow = [&](int r) { return yuv.v.data() + static_cast<size_t>(r) * yuv.uvStride; };
  // The first row mirrors the first chroma row; afterwards rows (2k - 1, 2k)
  // sit between chroma rows k - 1 and k. An unpaired last row mirrors row k - 1.
  upsamplePair(yRow(0), nullptr, uRow(0), vRow(0), uRow(0), vRow(0), rgba, nullptr, w);
  for (int k = 1; 2 * k - 1 < rows; ++k) {
    const int top = 2 * k - 1, bottom = 2 * k;
    const bool hasBottom = bottom < rows;
    const int curRow = hasBottom ? k : k - 1;
    upsamplePair(yRow(top), hasBottom ? yRow(bottom) : nullptr, uRow(k - 1), vRow(k - 1), uRow(curRow), vRow(curRow),
                 rgba + top * stride, hasBottom ? rgba + bottom * stride : nullptr, w);
  }
}

}  // namespace web::codec::webp
