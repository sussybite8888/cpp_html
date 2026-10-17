#include <random>

#include "codec/bmp.h"
#include "codec/image_decoder.h"
#include "codec/png.h"
#include "framework/test.h"

using namespace web;
using namespace web::codec;

namespace {

uint32_t px(const gfx::Bitmap& b, int x, int y) {
  const uint8_t* p = b.row(y) + x * 4;
  return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}
constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
  return (static_cast<uint32_t>(r) << 24) | (g << 16) | (b << 8) | a;
}

struct W {
  Bytes d;
  void u8(int v) { d.push_back(static_cast<uint8_t>(v)); }
  void u16(int v) { u8(v); u8(v >> 8); }
  void u32(uint32_t v) { u16(v & 0xFFFF); u16(v >> 16); }
  void pad4() { while (d.size() % 4) u8(0); }
};

// Builds a BMP file: `headerSize` 40/108/124 (or 12 for OS/2 core); `palette` is BGR0 entries.
struct Spec {
  int w = 0, h = 0, bpp = 24, compression = 0, headerSize = 40;
  std::vector<uint32_t> palette;     // 0xRRGGBB
  std::vector<uint32_t> masks;       // optional R,G,B[,A]
  Bytes pixels;                      // already laid out
  int clrUsed = 0;
};
Bytes buildBmp(const Spec& s) {
  W w;
  w.u8('B'); w.u8('M');
  w.u32(0); w.u32(0);
  size_t offPos = w.d.size();
  w.u32(0);
  bool core = s.headerSize == 12;
  w.u32(s.headerSize);
  if (core) {
    w.u16(s.w); w.u16(s.h); w.u16(1); w.u16(s.bpp);
  } else {
    w.u32(s.w); w.u32(static_cast<uint32_t>(s.h)); w.u16(1); w.u16(s.bpp); w.u32(s.compression);
    w.u32(static_cast<uint32_t>(s.pixels.size())); w.u32(2835); w.u32(2835); w.u32(s.clrUsed); w.u32(0);
    if (s.headerSize >= 52) {  // masks live inside V2+ headers
      for (int i = 0; i < (s.headerSize >= 56 ? 4 : 3); ++i) w.u32(i < static_cast<int>(s.masks.size()) ? s.masks[i] : 0);
      while (w.d.size() < 14 + static_cast<size_t>(s.headerSize)) w.u8(0);
    } else if (!s.masks.empty()) {  // 40-byte header: masks trail it
      for (int i = 0; i < (s.compression == 6 ? 4 : 3); ++i) w.u32(i < static_cast<int>(s.masks.size()) ? s.masks[i] : 0);
    }
  }
  for (uint32_t c : s.palette) {
    w.u8(c & 255); w.u8(c >> 8); w.u8(c >> 16);
    if (!core) w.u8(0);
  }
  uint32_t off = static_cast<uint32_t>(w.d.size());
  std::memcpy(&w.d[offPos], &off, 4);
  w.d.insert(w.d.end(), s.pixels.begin(), s.pixels.end());
  return w.d;
}

const uint32_t kRed = 0xFF0000, kGreen = 0x00FF00, kBlue = 0x0000FF, kWhite = 0xFFFFFF;
uint32_t rgbaOf(uint32_t c) { return rgba(c >> 16, c >> 8, c); }

}  // namespace

TEST(Bmp, TwentyFourBitBottomUpAndPadding) {
  // 3x2: rows are padded to 4 bytes; file order is bottom row first.
  Spec s; s.w = 3; s.h = 2; s.bpp = 24;
  W p;
  for (uint32_t c : {kWhite, kBlue, kRed}) { p.u8(c); p.u8(c >> 8); p.u8(c >> 16); }  // bottom row (BGR)
  p.pad4();
  for (uint32_t c : {kRed, kGreen, kBlue}) { p.u8(c); p.u8(c >> 8); p.u8(c >> 16); }
  p.pad4();
  s.pixels = p.d;
  Bytes bmp = buildBmp(s);
  EXPECT_EQ(sniffImageFormat(bmp), ImageFormat::Bmp);
  auto h = readBmpHeader(bmp);
  ASSERT_OR_RETURN(h);
  EXPECT_EQ(h->width, 3);
  EXPECT_EQ(h->height, 2);
  EXPECT_FALSE(h->hasAlpha);
  auto img = decodeBmp(bmp);
  ASSERT_OR_RETURN(img);
  const gfx::Bitmap& b = img->firstFrame();
  EXPECT_EQ(px(b, 0, 0), rgbaOf(kRed));
  EXPECT_EQ(px(b, 2, 0), rgbaOf(kBlue));
  EXPECT_EQ(px(b, 0, 1), rgbaOf(kWhite));
  EXPECT_EQ(px(b, 2, 1), rgbaOf(kRed));
}

TEST(Bmp, TopDownNegativeHeight) {
  Spec s; s.w = 1; s.h = -2; s.bpp = 24;
  W p;
  p.u8(0); p.u8(0); p.u8(255); p.pad4();  // top row: red
  p.u8(255); p.u8(0); p.u8(0); p.pad4();  // second row: blue
  s.pixels = p.d;
  auto img = decodeBmp(buildBmp(s));
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(px(img->firstFrame(), 0, 0), rgbaOf(kRed));
  EXPECT_EQ(px(img->firstFrame(), 0, 1), rgbaOf(kBlue));
}

TEST(Bmp, PalettizedDepths) {
  for (int bpp : {1, 4, 8}) {
    Spec s; s.w = 5; s.h = 2; s.bpp = bpp;
    int n = 1 << bpp;
    s.palette = {kRed, kGreen};
    s.palette.resize(std::min(n, 16), kBlue);
    W p;
    size_t stride = ((5 * bpp + 31) / 32) * 4;
    for (int row = 0; row < 2; ++row) {
      size_t start = p.d.size();
      p.d.resize(start + stride, 0);
      for (int x = 0; x < 5; ++x) {
        int idx = (x + (row == 0 ? 1 : 0)) & 1;  // bottom row (file row 0) starts with index 1
        size_t bit = x * bpp;
        p.d[start + bit / 8] |= static_cast<uint8_t>(idx << (8 - bpp - (bit & 7)));
      }
    }
    s.pixels = p.d;
    auto img = decodeBmp(buildBmp(s));
    ASSERT_TRUE(img) << bpp;
    const gfx::Bitmap& b = img->firstFrame();
    EXPECT_EQ(px(b, 0, 1), rgbaOf(kGreen)) << bpp;  // bottom row, x=0: index 1
    EXPECT_EQ(px(b, 1, 1), rgbaOf(kRed)) << bpp;
    EXPECT_EQ(px(b, 0, 0), rgbaOf(kRed)) << bpp;
    EXPECT_EQ(px(b, 4, 0), rgbaOf(kRed)) << bpp;
  }
}

TEST(Bmp, SixteenBitDefaultAndBitfields) {
  Spec s; s.w = 2; s.h = 1; s.bpp = 16;
  W p;
  p.u16(0x7C00); p.u16(0x001F);  // 555: red, blue
  s.pixels = p.d;
  auto img = decodeBmp(buildBmp(s));
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(px(img->firstFrame(), 0, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(img->firstFrame(), 1, 0), rgba(0, 0, 255));
  // 565 via BITFIELDS (masks trail the 40-byte header).
  Spec t; t.w = 2; t.h = 1; t.bpp = 16; t.compression = 3; t.masks = {0xF800, 0x07E0, 0x001F};
  W q;
  q.u16(0x07E0); q.u16(0xFFFF);
  t.pixels = q.d;
  auto img2 = decodeBmp(buildBmp(t));
  ASSERT_OR_RETURN(img2);
  EXPECT_EQ(px(img2->firstFrame(), 0, 0), rgba(0, 255, 0));
  EXPECT_EQ(px(img2->firstFrame(), 1, 0), rgba(255, 255, 255));
}

TEST(Bmp, ThirtyTwoBitAlphaRules) {
  Spec s; s.w = 2; s.h = 1; s.bpp = 32;
  W p;
  p.u8(0); p.u8(0); p.u8(255); p.u8(128);   // red, alpha 128
  p.u8(255); p.u8(0); p.u8(0); p.u8(0);     // blue, alpha 0
  s.pixels = p.d;
  auto img = decodeBmp(buildBmp(s));
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(px(img->firstFrame(), 0, 0), rgba(255, 0, 0, 128));
  EXPECT_EQ(px(img->firstFrame(), 1, 0), rgba(0, 0, 255, 0));
  // Entirely zero alpha: opaque.
  Spec z; z.w = 1; z.h = 1; z.bpp = 32;
  W q; q.u8(0); q.u8(255); q.u8(0); q.u8(0);
  z.pixels = q.d;
  auto img2 = decodeBmp(buildBmp(z));
  ASSERT_OR_RETURN(img2);
  EXPECT_EQ(px(img2->firstFrame(), 0, 0), rgba(0, 255, 0, 255));
}

TEST(Bmp, V4AndV5HeadersWithMasks) {
  for (int hs : {108, 124}) {
    Spec s; s.w = 1; s.h = 1; s.bpp = 32; s.compression = 3; s.headerSize = hs;
    s.masks = {0x000000FF, 0x0000FF00, 0x00FF0000, 0xFF000000};  // RGBA byte order
    W p; p.u8(10); p.u8(20); p.u8(30); p.u8(200);
    s.pixels = p.d;
    auto img = decodeBmp(buildBmp(s));
    ASSERT_TRUE(img) << hs;
    EXPECT_EQ(px(img->firstFrame(), 0, 0), rgba(10, 20, 30, 200)) << hs;
  }
}

TEST(Bmp, Os2CoreHeader) {
  Spec s; s.w = 2; s.h = 1; s.bpp = 8; s.headerSize = 12;
  s.palette = {kRed, kGreen};
  W p; p.u8(1); p.u8(0); p.pad4();
  s.pixels = p.d;
  auto img = decodeBmp(buildBmp(s));
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(px(img->firstFrame(), 0, 0), rgbaOf(kGreen));
  EXPECT_EQ(px(img->firstFrame(), 1, 0), rgbaOf(kRed));
}

TEST(Bmp, Rle8WithEscapes) {
  Spec s; s.w = 4; s.h = 3; s.bpp = 8; s.compression = 1;
  s.palette = {kRed, kGreen, kBlue, kWhite};
  // Bottom row: run of 3 index 1, then 1 index 2, EOL. Middle: delta over 2 px then run 2 of idx 3, EOL.
  // Top: absolute run of 3 (indices 0,1,2 + pad), EOL, EOF.
  s.pixels = {3, 1, 1, 2, 0, 0,  0, 2, 2, 0, 2, 3, 0, 0,  0, 3, 0, 1, 2, 0, 0, 0, 0, 1};
  auto img = decodeBmp(buildBmp(s));
  ASSERT_OR_RETURN(img);
  const gfx::Bitmap& b = img->firstFrame();
  EXPECT_EQ(px(b, 0, 2), rgbaOf(kGreen));
  EXPECT_EQ(px(b, 2, 2), rgbaOf(kGreen));
  EXPECT_EQ(px(b, 3, 2), rgbaOf(kBlue));
  EXPECT_EQ(px(b, 0, 1), 0u);  // skipped by the delta: transparent
  EXPECT_EQ(px(b, 2, 1), rgbaOf(kWhite));
  EXPECT_EQ(px(b, 3, 1), rgbaOf(kWhite));
  EXPECT_EQ(px(b, 0, 0), rgbaOf(kRed));
  EXPECT_EQ(px(b, 2, 0), rgbaOf(kBlue));
  EXPECT_EQ(px(b, 3, 0), 0u);
}

TEST(Bmp, Rle4) {
  Spec s; s.w = 9; s.h = 1; s.bpp = 4; s.compression = 2;
  s.palette = {kRed, kGreen, kBlue};
  // Run of 4 alternating 0/1 (0x01), run of 2 pixels of index 2 (0x22), absolute run of 3 (0,1,2), EOF.
  s.pixels = {4, 0x01, 2, 0x22, 0, 3, 0x01, 0x20, 0, 1};
  auto img = decodeBmp(buildBmp(s));
  ASSERT_OR_RETURN(img);
  const gfx::Bitmap& b = img->firstFrame();
  EXPECT_EQ(px(b, 0, 0), rgbaOf(kRed));
  EXPECT_EQ(px(b, 1, 0), rgbaOf(kGreen));
  EXPECT_EQ(px(b, 2, 0), rgbaOf(kRed));
  EXPECT_EQ(px(b, 3, 0), rgbaOf(kGreen));
  EXPECT_EQ(px(b, 4, 0), rgbaOf(kBlue));
  EXPECT_EQ(px(b, 5, 0), rgbaOf(kBlue));
  EXPECT_EQ(px(b, 6, 0), rgbaOf(kRed));
  EXPECT_EQ(px(b, 7, 0), rgbaOf(kGreen));
  EXPECT_EQ(px(b, 8, 0), rgbaOf(kBlue));
}

namespace {
// ICO entry: DIB with BITMAPINFOHEADER (height doubled), 32 bpp or 8 bpp + AND mask.
Bytes icoDib32(int w, int h, uint32_t bgra, bool zeroAlpha, bool andMaskSet) {
  W d;
  d.u32(40); d.u32(w); d.u32(h * 2); d.u16(1); d.u16(32); d.u32(0); d.u32(0); d.u32(0); d.u32(0); d.u32(0); d.u32(0);
  for (int i = 0; i < w * h; ++i) d.u32(zeroAlpha ? (bgra & 0x00FFFFFF) : bgra);
  size_t maskStride = ((w + 31) / 32) * 4;
  for (int y = 0; y < h; ++y)
    for (size_t i = 0; i < maskStride; ++i) d.u8(andMaskSet ? 0xFF : 0);
  return d.d;
}
Bytes buildIco(const std::vector<std::pair<std::pair<int, int>, Bytes>>& entries, int type = 1) {
  W w;
  w.u16(0); w.u16(type); w.u16(static_cast<int>(entries.size()));
  size_t offset = 6 + entries.size() * 16;
  for (auto& [dim, data] : entries) {
    w.u8(dim.first >= 256 ? 0 : dim.first); w.u8(dim.second >= 256 ? 0 : dim.second);
    w.u8(0); w.u8(0); w.u16(1); w.u16(32);
    w.u32(static_cast<uint32_t>(data.size())); w.u32(static_cast<uint32_t>(offset));
    offset += data.size();
  }
  for (auto& e : entries) w.d.insert(w.d.end(), e.second.begin(), e.second.end());
  return w.d;
}
}  // namespace

TEST(Ico, PicksLargestEntry) {
  Bytes ico = buildIco({{{2, 2}, icoDib32(2, 2, 0xFF0000FF, false, false)},
                        {{4, 4}, icoDib32(4, 4, 0xFF00FF00, false, false)},
                        {{3, 3}, icoDib32(3, 3, 0xFFFF0000, false, false)}});
  EXPECT_EQ(sniffImageFormat(ico), ImageFormat::Ico);
  auto h = readImageHeader(ico);
  ASSERT_OR_RETURN(h);
  EXPECT_EQ(h->width, 4);
  EXPECT_EQ(h->height, 4);
  auto img = decodeImage(ico);
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(img->firstFrame().width(), 4);
  EXPECT_EQ(px(img->firstFrame(), 1, 1), rgba(0, 255, 0));
}

TEST(Ico, AndMaskAppliesWhenAlphaUnused) {
  // 32 bpp with all-zero alpha: the AND mask decides transparency.
  Bytes opaqueMask = buildIco({{{2, 2}, icoDib32(2, 2, 0x00FF0000, true, false)}});
  auto a = decodeImage(opaqueMask);
  ASSERT_OR_RETURN(a);
  EXPECT_EQ(px(a->firstFrame(), 0, 0), rgba(255, 0, 0));
  Bytes transparentMask = buildIco({{{2, 2}, icoDib32(2, 2, 0x00FF0000, true, true)}});
  auto b = decodeImage(transparentMask);
  ASSERT_OR_RETURN(b);
  EXPECT_EQ(px(b->firstFrame(), 0, 0), 0u);
  // With a real alpha channel, the mask is ignored.
  Bytes withAlpha = buildIco({{{2, 2}, icoDib32(2, 2, 0x80FF0000, false, true)}});
  auto c = decodeImage(withAlpha);
  ASSERT_OR_RETURN(c);
  EXPECT_EQ(px(c->firstFrame(), 0, 0), rgba(255, 0, 0, 128));
}

TEST(Ico, PngEntryAndCursor) {
  gfx::Bitmap small(2, 2), big(8, 8);
  small.fill(gfx::Color::fromRGBA8(255, 0, 0, 255));
  big.fill(gfx::Color::fromRGBA8(0, 128, 0, 255));
  Bytes ico = buildIco({{{2, 2}, encodePng(small)}, {{8, 8}, encodePng(big)}});
  auto img = decodeImage(ico);
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(img->firstFrame().width(), 8);
  EXPECT_EQ(px(img->firstFrame(), 3, 3), rgba(0, 128, 0));
  auto h = readImageHeader(ico);
  ASSERT_OR_RETURN(h);
  EXPECT_EQ(h->width, 8);
  // Cursor (type 2) directories decode too.
  Bytes cur = buildIco({{{2, 2}, icoDib32(2, 2, 0xFF0000FF, false, false)}}, 2);
  EXPECT_EQ(sniffImageFormat(cur), ImageFormat::Ico);
  auto c = decodeImage(cur);
  ASSERT_OR_RETURN(c);
  EXPECT_EQ(px(c->firstFrame(), 0, 0), rgba(0, 0, 255));
}

TEST(Bmp, MalformedNeverCrashes) {
  Spec s; s.w = 7; s.h = 5; s.bpp = 8; s.compression = 1;
  s.palette = {kRed, kGreen, kBlue, kWhite};
  s.pixels = {3, 1, 0, 2, 5, 0, 0, 0, 0, 0, 3, 0, 1, 2, 0, 0, 0, 1};
  Bytes bmp = buildBmp(s);
  Bytes ico = buildIco({{{4, 4}, icoDib32(4, 4, 0xFF0000FF, false, true)}});
  std::mt19937 rng(3);
  for (const Bytes* src : {&bmp, &ico}) {
    for (size_t n = 0; n <= src->size(); ++n) {
      decodeBmp(ByteSpan(src->data(), n));
      readBmpHeader(ByteSpan(src->data(), n));
    }
    for (int i = 0; i < 3000; ++i) {
      Bytes m = *src;
      for (int k = 0; k < 4; ++k) m[rng() % m.size()] = static_cast<uint8_t>(rng());
      decodeBmp(m);
      readBmpHeader(m);
    }
  }
  // Absurd dimensions are rejected, not allocated.
  Spec huge; huge.w = 60000; huge.h = 60000; huge.bpp = 24;
  EXPECT_FALSE(decodeBmp(buildBmp(huge)));
}
