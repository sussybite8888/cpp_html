#include <algorithm>
#include <cstdlib>
#include <random>

#include "codec/image_decoder.h"
#include "codec/inflate.h"
#include "codec/png.h"
#include "framework/test.h"

using namespace web;
using namespace web::codec;

namespace {

uint32_t px(const gfx::Bitmap& b, int x, int y) {
  const uint8_t* p = b.row(y) + x * 4;
  return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}
constexpr uint32_t rgba(int r, int g, int b, int a = 255) {
  return (static_cast<uint32_t>(r) << 24) | (g << 16) | (b << 8) | a;
}

void put32(Bytes& b, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(v >> s));
}
void chunk(Bytes& png, const char* type, const Bytes& body) {
  put32(png, static_cast<uint32_t>(body.size()));
  Bytes tb(type, type + 4);
  tb.insert(tb.end(), body.begin(), body.end());
  png.insert(png.end(), tb.begin(), tb.end());
  put32(png, crc32(tb));
}
Bytes signature() { return {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}; }
Bytes ihdr(int w, int h, int depth, int ctype, int interlace) {
  Bytes b;
  put32(b, w);
  put32(b, h);
  b.insert(b.end(), {static_cast<uint8_t>(depth), static_cast<uint8_t>(ctype), 0, 0, static_cast<uint8_t>(interlace)});
  return b;
}

// Test image model: `value(x, y, channel)` in [0, 2^depth).
struct Model {
  int w, h, depth, ctype;
  int channels() const { return ctype == 0 || ctype == 3 ? 1 : ctype == 2 ? 3 : ctype == 4 ? 2 : 4; }
  int maxv() const { return (1 << depth) - 1; }
  int value(int x, int y, int c) const {
    uint32_t v = static_cast<uint32_t>(x * 2654435761u + y * 40503u + c * 977u + 12345u);
    v ^= v >> 13;
    v *= 0x5bd1e995u;
    v ^= v >> 15;
    return static_cast<int>(v & maxv());
  }
};

// Packs one scanline of samples at `depth` bits.
Bytes packRow(const Model& m, const std::vector<std::pair<int, int>>& pixels /*(x,y)*/) {
  Bytes row;
  int bits = 0;
  uint32_t acc = 0;
  for (auto [x, y] : pixels)
    for (int c = 0; c < m.channels(); ++c) {
      int v = m.value(x, y, c);
      if (m.depth == 16) {
        row.push_back(static_cast<uint8_t>(v >> 8));
        row.push_back(static_cast<uint8_t>(v));
      } else if (m.depth == 8) {
        row.push_back(static_cast<uint8_t>(v));
      } else {
        acc = (acc << m.depth) | v;
        bits += m.depth;
        if (bits == 8) { row.push_back(static_cast<uint8_t>(acc)); acc = 0; bits = 0; }
      }
    }
  if (bits) row.push_back(static_cast<uint8_t>(acc << (8 - bits)));
  return row;
}

int paeth(int a, int b, int c) {
  int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}
// Filters `rows` (raw scanlines) cycling through filter types 0..4 starting at `firstFilter`.
Bytes filterRows(const std::vector<Bytes>& rows, int bpp, int firstFilter) {
  Bytes out;
  for (size_t y = 0; y < rows.size(); ++y) {
    int f = (static_cast<int>(y) + firstFilter) % 5;
    out.push_back(static_cast<uint8_t>(f));
    for (size_t i = 0; i < rows[y].size(); ++i) {
      int a = i >= static_cast<size_t>(bpp) ? rows[y][i - bpp] : 0;
      int b = y ? rows[y - 1][i] : 0;
      int c = y && i >= static_cast<size_t>(bpp) ? rows[y - 1][i - bpp] : 0;
      int v = rows[y][i];
      switch (f) {
        case 1: v -= a; break;
        case 2: v -= b; break;
        case 3: v -= (a + b) / 2; break;
        case 4: v -= paeth(a, b, c); break;
        default: break;
      }
      out.push_back(static_cast<uint8_t>(v));
    }
  }
  return out;
}

Bytes imageStream(const Model& m, bool interlaced) {
  int bpp = std::max(1, m.channels() * m.depth / 8);
  Bytes raw;
  if (!interlaced) {
    std::vector<Bytes> rows;
    for (int y = 0; y < m.h; ++y) {
      std::vector<std::pair<int, int>> px;
      for (int x = 0; x < m.w; ++x) px.push_back({x, y});
      rows.push_back(packRow(m, px));
    }
    raw = filterRows(rows, bpp, 0);
  } else {
    static const int sx[7] = {0, 4, 0, 2, 0, 1, 0}, sy[7] = {0, 0, 4, 0, 2, 0, 1};
    static const int dx[7] = {8, 8, 4, 4, 2, 2, 1}, dy[7] = {8, 8, 8, 4, 4, 2, 2};
    for (int p = 0; p < 7; ++p) {
      std::vector<Bytes> rows;
      for (int y = sy[p]; y < m.h; y += dy[p]) {
        std::vector<std::pair<int, int>> px;
        for (int x = sx[p]; x < m.w; x += dx[p]) px.push_back({x, y});
        if (!px.empty()) rows.push_back(packRow(m, px));
      }
      Bytes f = filterRows(rows, bpp, p);
      raw.insert(raw.end(), f.begin(), f.end());
    }
  }
  return deflateZlib(raw, 6);
}

struct Pal { uint8_t c[3]; };
Pal palette(int i) { return {{static_cast<uint8_t>(i * 37), static_cast<uint8_t>(i * 91 + 7), static_cast<uint8_t>(i * 5 + 100)}}; }
int paletteAlpha(int i) { return 255 - (i % 25) * 10; }

// Expected RGBA for the model, following PNG spec sample scaling (16-bit keeps the high byte).
uint32_t expected(const Model& m, int x, int y, bool withTrns, int trnsGrey = 0) {
  auto v8 = [&](int v) { return m.depth == 16 ? v >> 8 : m.depth == 8 ? v : v * 255 / m.maxv(); };
  switch (m.ctype) {
    case 0: {
      int v = m.value(x, y, 0);
      return rgba(v8(v), v8(v), v8(v), withTrns && v == trnsGrey ? 0 : 255);
    }
    case 2: return rgba(v8(m.value(x, y, 0)), v8(m.value(x, y, 1)), v8(m.value(x, y, 2)));
    case 3: {
      int i = m.value(x, y, 0);
      return rgba(palette(i).c[0], palette(i).c[1], palette(i).c[2], withTrns ? paletteAlpha(i) : 255);
    }
    case 4: return rgba(v8(m.value(x, y, 0)), v8(m.value(x, y, 0)), v8(m.value(x, y, 0)), v8(m.value(x, y, 1)));
    default: return rgba(v8(m.value(x, y, 0)), v8(m.value(x, y, 1)), v8(m.value(x, y, 2)), v8(m.value(x, y, 3)));
  }
}

Bytes buildPng(const Model& m, bool interlaced, bool trns, int trnsGrey = 0) {
  Bytes png = signature();
  chunk(png, "IHDR", ihdr(m.w, m.h, m.depth, m.ctype, interlaced));
  chunk(png, "gAMA", Bytes{0, 0, 0xB1, 0x8F});  // ignored
  if (m.ctype == 3) {
    Bytes pl;
    for (int i = 0; i < (1 << m.depth); ++i) {
      Pal e = palette(i);
      pl.insert(pl.end(), e.c, e.c + 3);
    }
    chunk(png, "PLTE", pl);
    if (trns) {
      Bytes t;
      for (int i = 0; i < (1 << m.depth); ++i) t.push_back(static_cast<uint8_t>(paletteAlpha(i)));
      chunk(png, "tRNS", t);
    }
  } else if (m.ctype == 0 && trns) {
    chunk(png, "tRNS", Bytes{static_cast<uint8_t>(trnsGrey >> 8), static_cast<uint8_t>(trnsGrey)});
  }
  Bytes z = imageStream(m, interlaced);
  // Split the stream over several IDATs.
  size_t half = z.size() / 3;
  chunk(png, "IDAT", Bytes(z.begin(), z.begin() + half));
  chunk(png, "IDAT", Bytes(z.begin() + half, z.end()));
  chunk(png, "IEND", {});
  return png;
}

}  // namespace

TEST(Png, EveryColorTypeBitDepthAndInterlace) {
  struct Combo { int ctype; std::vector<int> depths; };
  std::vector<Combo> combos = {{0, {1, 2, 4, 8, 16}}, {2, {8, 16}}, {3, {1, 2, 4, 8}}, {4, {8, 16}}, {6, {8, 16}}};
  int cases = 0;
  for (const Combo& c : combos)
    for (int depth : c.depths)
      for (bool interlaced : {false, true})
        for (int size : {1, 13, 17}) {
          Model m{size, size == 1 ? 1 : 11, depth, c.ctype};
          Bytes png = buildPng(m, interlaced, false);
          auto bmp = decodePng(png);
          ASSERT_TRUE(bmp) << "ct " << c.ctype << " depth " << depth << " il " << interlaced;
          ASSERT_EQ(bmp->width(), m.w);
          int bad = 0;
          for (int y = 0; y < m.h; ++y)
            for (int x = 0; x < m.w; ++x)
              if (px(*bmp, x, y) != expected(m, x, y, false)) ++bad;
          EXPECT_EQ(bad, 0) << "ct " << c.ctype << " depth " << depth << " il " << interlaced << " size " << size;
          ++cases;
        }
  EXPECT_EQ(cases, 15 * 2 * 3);
}

TEST(Png, TransparencyChunk) {
  for (int depth : {1, 2, 4, 8}) {
    Model m{9, 9, depth, 3};
    auto bmp = decodePng(buildPng(m, false, true));
    ASSERT_OR_RETURN(bmp);
    for (int y = 0; y < 9; ++y)
      for (int x = 0; x < 9; ++x) EXPECT_EQ(px(*bmp, x, y), expected(m, x, y, true));
  }
  for (int depth : {2, 8, 16}) {
    Model m{9, 9, depth, 0};
    int key = m.value(3, 4, 0);
    auto bmp = decodePng(buildPng(m, false, true, key));
    ASSERT_OR_RETURN(bmp);
    int transparent = 0;
    for (int y = 0; y < 9; ++y)
      for (int x = 0; x < 9; ++x) {
        EXPECT_EQ(px(*bmp, x, y), expected(m, x, y, true, key));
        if ((px(*bmp, x, y) & 255) == 0) ++transparent;
      }
    EXPECT_GT(transparent, 0);
  }
  // RGB colour key.
  Bytes png = signature();
  chunk(png, "IHDR", ihdr(2, 1, 8, 2, 0));
  chunk(png, "tRNS", Bytes{0, 10, 0, 20, 0, 30});
  chunk(png, "IDAT", deflateZlib(Bytes{0, 10, 20, 30, 10, 20, 31}, 6));
  chunk(png, "IEND", {});
  auto bmp = decodePng(png);
  ASSERT_OR_RETURN(bmp);
  EXPECT_EQ(px(*bmp, 0, 0), rgba(10, 20, 30, 0));
  EXPECT_EQ(px(*bmp, 1, 0), rgba(10, 20, 31, 255));
}

TEST(Png, HeaderInfoAndDispatch) {
  Model m{6, 4, 8, 6};
  Bytes png = buildPng(m, true, false);
  auto info = readPngInfo(png);
  ASSERT_OR_RETURN(info);
  EXPECT_TRUE(info->interlaced);
  EXPECT_FALSE(info->animated);
  EXPECT_TRUE(info->hasTransparency);
  auto h = readImageHeader(png);
  ASSERT_OR_RETURN(h);
  EXPECT_EQ(h->format, ImageFormat::Png);
  EXPECT_EQ(h->width, 6);
  EXPECT_TRUE(h->hasAlpha);
  auto rgb = readImageHeader(buildPng(Model{3, 3, 8, 2}, false, false));
  ASSERT_OR_RETURN(rgb);
  EXPECT_FALSE(rgb->hasAlpha);
  auto img = decodeImage(png, 2.0f);
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(img->density, 2.0f);
}

TEST(Png, RejectsInvalidHeaders) {
  auto make = [](int w, int h, int depth, int ctype, int interlace) {
    Bytes png = signature();
    chunk(png, "IHDR", ihdr(w, h, depth, ctype, interlace));
    chunk(png, "IDAT", deflateZlib(Bytes(100, 0), 6));
    chunk(png, "IEND", {});
    return png;
  };
  EXPECT_FALSE(decodePng(make(4, 4, 16, 3, 0)));   // palette cannot be 16-bit
  EXPECT_FALSE(decodePng(make(4, 4, 4, 2, 0)));    // RGB needs 8 or 16
  EXPECT_FALSE(decodePng(make(4, 4, 3, 0, 0)));    // depth 3 does not exist
  EXPECT_FALSE(decodePng(make(4, 4, 8, 5, 0)));    // color type 5 does not exist
  EXPECT_FALSE(decodePng(make(0, 4, 8, 0, 0)));
  EXPECT_FALSE(decodePng(make(30000, 30000, 8, 6, 0)));  // allocation guard
  EXPECT_FALSE(readPngInfo(make(4, 4, 8, 2, 2)).has_value());  // interlace method 2
}

TEST(Png, TruncatedKeepsRecoveredRows) {
  Model m{16, 16, 8, 2};
  std::vector<Bytes> rows;
  for (int y = 0; y < 16; ++y) {
    std::vector<std::pair<int, int>> pts;
    for (int x = 0; x < 16; ++x) pts.push_back({x, y});
    rows.push_back(packRow(m, pts));
  }
  Bytes raw = filterRows(rows, 3, 0);
  Bytes png = signature();
  chunk(png, "IHDR", ihdr(16, 16, 8, 2, 0));
  chunk(png, "IDAT", deflateZlib(raw, 0));  // stored: truncation keeps whole rows predictably
  chunk(png, "IEND", {});
  Bytes cut(png.begin(), png.begin() + 8 + 25 + 8 + 2 + 5 + (49 * 8));  // header + 8 full rows of stored data
  auto bmp = decodePng(cut);
  ASSERT_OR_RETURN(bmp);
  EXPECT_EQ(px(*bmp, 5, 0), expected(m, 5, 0, false));
  EXPECT_EQ(px(*bmp, 15, 7), expected(m, 15, 7, false));
  EXPECT_EQ(px(*bmp, 5, 15), 0u);  // not recovered: transparent
  // Corrupt filter byte in row 3: rows 0..2 survive.
  Bytes bad = raw;
  bad[49 * 3] = 9;
  Bytes png2 = signature();
  chunk(png2, "IHDR", ihdr(16, 16, 8, 2, 0));
  chunk(png2, "IDAT", deflateZlib(bad, 6));
  chunk(png2, "IEND", {});
  auto part = decodePng(png2);
  ASSERT_OR_RETURN(part);
  EXPECT_EQ(px(*part, 4, 2), expected(m, 4, 2, false));
  EXPECT_EQ(px(*part, 4, 3), 0u);
}

TEST(Png, ZlibChecksumErrorStillDecodes) {
  Model m{8, 8, 8, 6};
  Bytes png = buildPng(m, false, false);
  // Corrupt the Adler-32 (last 4 bytes of the second IDAT's data, before its CRC + IEND chunk).
  size_t pos = png.size() - 12 - 4 - 4;
  png[pos] ^= 0xFF;
  auto bmp = decodePng(png);
  ASSERT_OR_RETURN(bmp);
  EXPECT_EQ(px(*bmp, 3, 3), expected(m, 3, 3, false));
}

namespace {
Bytes frameData(int w, int h, uint32_t rgbaColor) {
  Bytes raw;
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);
    for (int x = 0; x < w; ++x)
      for (int s = 24; s >= 0; s -= 8) raw.push_back(static_cast<uint8_t>(rgbaColor >> s));
  }
  return deflateZlib(raw, 6);
}
Bytes fctl(uint32_t seq, int w, int h, int x, int y, int num, int den, int dispose, int blend) {
  Bytes b;
  put32(b, seq); put32(b, w); put32(b, h); put32(b, x); put32(b, y);
  b.push_back(num >> 8); b.push_back(num); b.push_back(den >> 8); b.push_back(den);
  b.push_back(static_cast<uint8_t>(dispose)); b.push_back(static_cast<uint8_t>(blend));
  return b;
}
Bytes fdat(uint32_t seq, const Bytes& z) {
  Bytes b;
  put32(b, seq);
  b.insert(b.end(), z.begin(), z.end());
  return b;
}
}  // namespace

TEST(Png, ApngBlendAndDispose) {
  Bytes png = signature();
  chunk(png, "IHDR", ihdr(4, 4, 8, 6, 0));
  Bytes actl; put32(actl, 4); put32(actl, 3);
  chunk(png, "acTL", actl);
  chunk(png, "fcTL", fctl(0, 4, 4, 0, 0, 1, 10, 0, 0));  // 100 ms, no dispose, source
  chunk(png, "IDAT", frameData(4, 4, 0xFF0000FF));
  chunk(png, "fcTL", fctl(1, 2, 2, 1, 1, 1, 10, 1, 1));  // over, then dispose to background
  chunk(png, "fdAT", fdat(2, frameData(2, 2, 0x00FF0080)));
  chunk(png, "fcTL", fctl(3, 2, 2, 0, 0, 10, 0, 2, 0));  // delay 10/0 = 10/100 s; dispose previous
  chunk(png, "fdAT", fdat(4, frameData(2, 2, 0x0000FFFF)));
  chunk(png, "fcTL", fctl(5, 1, 1, 3, 3, 3, 10, 0, 0));
  chunk(png, "fdAT", fdat(6, frameData(1, 1, 0xFFFFFFFF)));
  chunk(png, "IEND", {});
  auto info = readPngInfo(png);
  ASSERT_OR_RETURN(info);
  EXPECT_TRUE(info->animated);
  EXPECT_EQ(info->frameCount, 4);
  auto img = decodePngImage(png);
  ASSERT_OR_RETURN(img);
  ASSERT_EQ(img->frameCount(), 4u);
  EXPECT_TRUE(img->isAnimated());
  auto at = [&](double t) { return img->frameAt(t); };
  // Frame 0: all red.
  EXPECT_EQ(px(*at(0.05), 0, 0), rgba(255, 0, 0));
  // Frame 1 (t 0.1-0.2): green at 50% over red => (127,128,0).
  auto f1 = at(0.15);
  uint32_t mixed = px(*f1, 1, 1);
  EXPECT_LE(std::abs(static_cast<int>(mixed >> 24) - 127), 1);
  EXPECT_LE(std::abs(static_cast<int>((mixed >> 16) & 255) - 128), 1);
  EXPECT_EQ(px(*f1, 0, 0), rgba(255, 0, 0));
  // Frame 2 (t 0.2-0.3): frame 1 disposed to transparent background in (1,1)-(2,2); blue source at (0,0).
  auto f2 = at(0.25);
  EXPECT_EQ(px(*f2, 0, 0), rgba(0, 0, 255));
  EXPECT_EQ(px(*f2, 2, 2), 0u);
  EXPECT_EQ(px(*f2, 3, 0), rgba(255, 0, 0));
  // Frame 3: frame 2 used dispose-previous, restoring the canvas of frame 1's disposal (still transparent hole).
  auto f3 = at(0.35);
  EXPECT_EQ(px(*f3, 0, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(*f3, 2, 2), 0u);
  EXPECT_EQ(px(*f3, 3, 3), rgba(255, 255, 255));
}

TEST(Png, ApngDefaultImageOutsideAnimation) {
  // IDAT precedes the first fcTL: the default image is not an animation frame.
  Bytes png = signature();
  chunk(png, "IHDR", ihdr(2, 2, 8, 6, 0));
  Bytes actl; put32(actl, 2); put32(actl, 2);
  chunk(png, "acTL", actl);
  chunk(png, "IDAT", frameData(2, 2, 0x808080FF));
  chunk(png, "fcTL", fctl(0, 2, 2, 0, 0, 1, 10, 0, 0));
  chunk(png, "fdAT", fdat(1, frameData(2, 2, 0xFF0000FF)));
  chunk(png, "fcTL", fctl(2, 2, 2, 0, 0, 1, 10, 0, 0));
  chunk(png, "fdAT", fdat(3, frameData(2, 2, 0x00FF00FF)));
  chunk(png, "IEND", {});
  auto img = decodePngImage(png);
  ASSERT_OR_RETURN(img);
  ASSERT_EQ(img->frameCount(), 2u);
  EXPECT_EQ(px(img->firstFrame(), 1, 1), rgba(255, 0, 0));
  EXPECT_EQ(px(*img->frameAt(0.15), 1, 1), rgba(0, 255, 0));
  // Loop count 2: stops after two plays on the last frame.
  EXPECT_EQ(px(*img->frameAt(10), 0, 0), rgba(0, 255, 0));
  // decodePng still returns the default image.
  auto def = decodePng(png);
  ASSERT_OR_RETURN(def);
  EXPECT_EQ(px(*def, 0, 0), rgba(128, 128, 128));
}

TEST(Png, ApngBadFrameKeepsEarlierFrames) {
  Bytes png = signature();
  chunk(png, "IHDR", ihdr(2, 2, 8, 6, 0));
  Bytes actl; put32(actl, 2); put32(actl, 0);
  chunk(png, "acTL", actl);
  chunk(png, "fcTL", fctl(0, 2, 2, 0, 0, 1, 10, 0, 0));
  chunk(png, "IDAT", frameData(2, 2, 0xFF0000FF));
  chunk(png, "fcTL", fctl(1, 2, 2, 1, 1, 1, 10, 0, 0));  // exceeds the canvas
  chunk(png, "fdAT", fdat(2, frameData(2, 2, 0x00FF00FF)));
  chunk(png, "IEND", {});
  auto img = decodePngImage(png);
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(img->frameCount(), 1u);
  EXPECT_EQ(px(img->firstFrame(), 0, 0), rgba(255, 0, 0));
}

TEST(Png, CorruptionSweepNeverCrashes) {
  Bytes plain = buildPng(Model{19, 13, 4, 3}, true, true);
  Bytes apng = signature();
  chunk(apng, "IHDR", ihdr(3, 3, 8, 6, 0));
  Bytes actl; put32(actl, 2); put32(actl, 0);
  chunk(apng, "acTL", actl);
  chunk(apng, "fcTL", fctl(0, 3, 3, 0, 0, 1, 10, 2, 1));
  chunk(apng, "IDAT", frameData(3, 3, 0x11223344));
  chunk(apng, "fcTL", fctl(1, 2, 2, 1, 1, 1, 10, 0, 1));
  chunk(apng, "fdAT", fdat(2, frameData(2, 2, 0x55667788)));
  chunk(apng, "IEND", {});
  std::mt19937 rng(21);
  for (const Bytes* src : {&plain, &apng}) {
    for (size_t n = 0; n <= src->size(); ++n) {
      decodePngImage(ByteSpan(src->data(), n));
      readPngInfo(ByteSpan(src->data(), n));
    }
    for (int i = 0; i < 3000; ++i) {
      Bytes m = *src;
      for (int k = 0; k < 3; ++k) m[rng() % m.size()] = static_cast<uint8_t>(rng());
      decodePngImage(m);
      decodeImage(m);
    }
  }
}

TEST(Png, FlatLargeImageIsBoundedAndFast) {
  // 2000x2000 flat RGBA: ~16 MB raw from a few KB of deflate; decodes via the bounded path.
  Bytes raw(static_cast<size_t>(2000) * (2000 * 4 + 1), 0);
  Bytes png = signature();
  chunk(png, "IHDR", ihdr(2000, 2000, 8, 6, 0));
  chunk(png, "IDAT", deflateZlib(raw, 1));
  chunk(png, "IEND", {});
  auto bmp = decodePng(png);
  ASSERT_OR_RETURN(bmp);
  EXPECT_EQ(bmp->width(), 2000);
  EXPECT_EQ(px(*bmp, 1999, 1999), 0u);
}
