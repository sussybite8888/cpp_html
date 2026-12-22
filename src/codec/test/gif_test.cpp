#include <map>
#include <random>

#include "codec/gif.h"
#include "codec/image_decoder.h"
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

// Reference GIF LZW encoder (GIF89a Appendix F) with growing code sizes and a clear code when the table fills.
Bytes lzwEncode(const std::vector<uint8_t>& pixels, int minCode) {
  Bytes out;
  uint32_t acc = 0;
  int nacc = 0;
  auto emit = [&](int code, int size) {
    acc |= static_cast<uint32_t>(code) << nacc;
    nacc += size;
    while (nacc >= 8) {
      out.push_back(static_cast<uint8_t>(acc));
      acc >>= 8;
      nacc -= 8;
    }
  };
  const int clear = 1 << minCode, eoi = clear + 1;
  std::map<std::pair<int, int>, int> dict;
  int next = eoi + 1, size = minCode + 1;
  emit(clear, size);
  int w = -1;
  for (uint8_t k : pixels) {
    if (w < 0) { w = k; continue; }
    auto it = dict.find({w, k});
    if (it != dict.end()) { w = it->second; continue; }
    emit(w, size);
    dict[{w, k}] = next++;
    if (next - 1 == (1 << size) && size < 12) ++size;
    if (next == 4096) {
      emit(clear, size);
      dict.clear();
      next = eoi + 1;
      size = minCode + 1;
    }
    w = k;
  }
  if (w >= 0) emit(w, size);
  emit(eoi, size);
  if (nacc) out.push_back(static_cast<uint8_t>(acc));
  return out;
}

struct GifBuilder {
  Bytes d;
  int palBits;
  void u16(int v) { d.push_back(v & 255); d.push_back(v >> 8); }
  GifBuilder(int w, int h, const std::vector<uint32_t>& palette, int loop = -1, bool v87 = false) {
    const char* sig = v87 ? "GIF87a" : "GIF89a";
    d.insert(d.end(), sig, sig + 6);
    u16(w); u16(h);
    palBits = 1;
    while ((2 << (palBits - 1)) < static_cast<int>(palette.size())) ++palBits;
    d.push_back(0x80 | (palBits - 1));
    d.push_back(0); d.push_back(0);
    table(palette, palBits);
    if (loop >= 0) {
      const uint8_t ext[] = {0x21, 0xFF, 11, 'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0', 3, 1};
      d.insert(d.end(), ext, ext + sizeof ext);
      u16(loop);
      d.push_back(0);
    }
  }
  void table(const std::vector<uint32_t>& pal, int bits) {
    for (int i = 0; i < (1 << bits); ++i) {
      uint32_t c = i < static_cast<int>(pal.size()) ? pal[i] : 0;
      d.push_back(c >> 16); d.push_back(c >> 8); d.push_back(c);
    }
  }
  void gce(int disposal, int delayCs, int transparent = -1) {
    d.push_back(0x21); d.push_back(0xF9); d.push_back(4);
    d.push_back(static_cast<uint8_t>((disposal << 2) | (transparent >= 0 ? 1 : 0)));
    u16(delayCs);
    d.push_back(transparent >= 0 ? transparent : 0);
    d.push_back(0);
  }
  void frame(int x, int y, int w, int h, const std::vector<uint8_t>& idx, bool interlaced = false, int minCode = 0) {
    if (!minCode) minCode = std::max(2, palBits);
    d.push_back(0x2C);
    u16(x); u16(y); u16(w); u16(h);
    d.push_back(interlaced ? 0x40 : 0);
    d.push_back(static_cast<uint8_t>(minCode));
    Bytes z = lzwEncode(idx, minCode);
    for (size_t i = 0; i < z.size(); i += 255) {
      size_t n = std::min<size_t>(255, z.size() - i);
      d.push_back(static_cast<uint8_t>(n));
      d.insert(d.end(), z.begin() + i, z.begin() + i + n);
    }
    d.push_back(0);
  }
  Bytes finish() { d.push_back(0x3B); return d; }
};

const std::vector<uint32_t> kPal = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF};

}  // namespace

TEST(Gif, SingleFrameExactPixels) {
  GifBuilder g(3, 2, kPal);
  g.frame(0, 0, 3, 2, {0, 1, 2, 3, 2, 1});
  Bytes gif = g.finish();
  EXPECT_EQ(sniffImageFormat(gif), ImageFormat::Gif);
  auto img = decodeGif(gif);
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(img->frameCount(), 1u);
  const gfx::Bitmap& b = img->firstFrame();
  EXPECT_EQ(b.width(), 3);
  EXPECT_EQ(b.height(), 2);
  EXPECT_EQ(px(b, 0, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(b, 1, 0), rgba(0, 255, 0));
  EXPECT_EQ(px(b, 2, 0), rgba(0, 0, 255));
  EXPECT_EQ(px(b, 0, 1), rgba(255, 255, 255));
  EXPECT_EQ(px(b, 2, 1), rgba(0, 255, 0));
}

TEST(Gif, Gif87aAndHeader) {
  GifBuilder g(5, 4, kPal, -1, true);
  g.frame(0, 0, 5, 4, std::vector<uint8_t>(20, 1));
  auto h = readGifHeader(g.finish());
  ASSERT_OR_RETURN(h);
  EXPECT_EQ(h->width, 5);
  EXPECT_EQ(h->height, 4);
  EXPECT_FALSE(h->animated);
  EXPECT_FALSE(h->hasAlpha);
}

TEST(Gif, LzwCodeSizeGrowthAndTableReset) {
  // 100x100 noisy 256-color image: exercises code sizes 9..12, table-full clear codes and KwKwK strings.
  std::mt19937 rng(5);
  std::vector<uint32_t> pal(256);
  for (int i = 0; i < 256; ++i) pal[i] = (i * 37 & 255) << 16 | (i * 91 & 255) << 8 | i;
  std::vector<uint8_t> idx(100 * 100);
  for (size_t i = 0; i < idx.size(); ++i) idx[i] = static_cast<uint8_t>(i % 7 < 4 ? rng() % 256 : idx[i - 3]);
  GifBuilder g(100, 100, pal);
  g.frame(0, 0, 100, 100, idx);
  auto img = decodeGif(g.finish());
  ASSERT_OR_RETURN(img);
  const gfx::Bitmap& b = img->firstFrame();
  int bad = 0;
  for (int y = 0; y < 100; ++y)
    for (int x = 0; x < 100; ++x) {
      uint32_t c = pal[idx[y * 100 + x]];
      if (px(b, x, y) != rgba(c >> 16, c >> 8, c)) ++bad;
    }
  EXPECT_EQ(bad, 0);
  // A flat image produces the longest repeat strings (KwKwK chains).
  GifBuilder f(64, 64, kPal);
  f.frame(0, 0, 64, 64, std::vector<uint8_t>(64 * 64, 2));
  auto flat = decodeGif(f.finish());
  ASSERT_OR_RETURN(flat);
  EXPECT_EQ(px(flat->firstFrame(), 63, 63), rgba(0, 0, 255));
}

TEST(Gif, Interlaced) {
  const int H = 11;
  // Stored order: rows 0,8 | 4 | 2,6,10 | 1,3,5,7,9.
  std::vector<int> order = {0, 8, 4, 2, 6, 10, 1, 3, 5, 7, 9};
  std::vector<uint8_t> idx;
  for (int row : order) idx.insert(idx.end(), 2, static_cast<uint8_t>(row % 4));
  GifBuilder g(2, H, kPal);
  g.frame(0, 0, 2, H, idx, true);
  auto img = decodeGif(g.finish());
  ASSERT_OR_RETURN(img);
  for (int y = 0; y < H; ++y) {
    uint32_t c = kPal[y % 4];
    EXPECT_EQ(px(img->firstFrame(), 1, y), rgba(c >> 16, c >> 8, c)) << "row " << y;
  }
}

TEST(Gif, TransparencyAndSubFrameOffset) {
  GifBuilder g(4, 4, kPal);
  g.gce(0, 5, 3);
  g.frame(1, 2, 2, 1, {3, 0});
  auto img = decodeGif(g.finish());
  ASSERT_OR_RETURN(img);
  const gfx::Bitmap& b = img->firstFrame();
  EXPECT_EQ(b.width(), 4);
  EXPECT_EQ(px(b, 1, 2), 0u);                    // transparent index
  EXPECT_EQ(px(b, 2, 2), rgba(255, 0, 0));
  EXPECT_EQ(px(b, 0, 0), 0u);                    // outside the frame
  EXPECT_FALSE(img->isOpaque());
}

TEST(Gif, DisposalMethods) {
  GifBuilder g(2, 1, kPal, 0);
  g.gce(1, 10);  // leave in place
  g.frame(0, 0, 2, 1, {0, 0});
  g.gce(3, 10, 3);  // restore previous after drawing
  g.frame(1, 0, 1, 1, {1});
  g.gce(2, 10, 3);  // restore to background
  g.frame(0, 0, 1, 1, {2});
  g.gce(0, 10, 3);
  g.frame(1, 0, 1, 1, {1});
  auto img = decodeGif(g.finish());
  ASSERT_OR_RETURN(img);
  ASSERT_EQ(img->frameCount(), 4u);
  ASSERT_TRUE(img->isAnimated());
  auto f = [&](int i) { return img->frameAt(i * 0.1 + 0.05); };
  EXPECT_EQ(px(*f(0), 0, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(*f(0), 1, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(*f(1), 1, 0), rgba(0, 255, 0));
  EXPECT_EQ(px(*f(1), 0, 0), rgba(255, 0, 0));
  // Frame 2: frame 1 used method 3, so pixel (1,0) is red again; blue drawn at (0,0).
  EXPECT_EQ(px(*f(2), 1, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(*f(2), 0, 0), rgba(0, 0, 255));
  // Frame 3: frame 2 used method 2: its rectangle (0,0) is cleared, (1,0) stays red then green is drawn.
  EXPECT_EQ(px(*f(3), 0, 0), 0u);
  EXPECT_EQ(px(*f(3), 1, 0), rgba(0, 255, 0));
}

TEST(Gif, DelaysFollowChrome) {
  GifBuilder g(1, 1, kPal);
  g.gce(0, 0);   // 0 -> 100 ms
  g.frame(0, 0, 1, 1, {0});
  g.gce(0, 1);   // 10 ms -> 100 ms
  g.frame(0, 0, 1, 1, {1});
  g.gce(0, 5);   // 50 ms stays
  g.frame(0, 0, 1, 1, {2});
  g.gce(0, 20);  // 200 ms
  g.frame(0, 0, 1, 1, {3});
  auto img = decodeGif(g.finish());
  ASSERT_OR_RETURN(img);
  // Frame boundaries: 0, 0.1, 0.2, 0.25, 0.45.
  EXPECT_EQ(px(*img->frameAt(0.05), 0, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(*img->frameAt(0.15), 0, 0), rgba(0, 255, 0));
  EXPECT_EQ(px(*img->frameAt(0.22), 0, 0), rgba(0, 0, 255));
  EXPECT_EQ(px(*img->frameAt(0.30), 0, 0), rgba(255, 255, 255));
  EXPECT_EQ(px(*img->frameAt(0.44), 0, 0), rgba(255, 255, 255));
}

TEST(Gif, LoopCount) {
  auto build = [](int loop) {
    GifBuilder g(1, 1, kPal, loop);
    g.gce(0, 10);
    g.frame(0, 0, 1, 1, {0});
    g.gce(0, 10);
    g.frame(0, 0, 1, 1, {1});
    return decodeGif(g.finish());
  };
  // No extension: plays once, stays on the last frame.
  auto once = build(-1);
  ASSERT_OR_RETURN(once);
  EXPECT_EQ(px(*once->frameAt(5), 0, 0), rgba(0, 255, 0));
  // Loop 0: forever.
  auto forever = build(0);
  ASSERT_OR_RETURN(forever);
  EXPECT_EQ(px(*forever->frameAt(100.05), 0, 0), rgba(255, 0, 0));
  // Loop 1: the first play plus one repeat = 0.4 s total.
  auto twice = build(1);
  ASSERT_OR_RETURN(twice);
  EXPECT_EQ(px(*twice->frameAt(0.25), 0, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(*twice->frameAt(0.5), 0, 0), rgba(0, 255, 0));
}

TEST(Gif, LocalColorTableAndHeaderAnimated) {
  GifBuilder g(1, 1, kPal);
  g.d.push_back(0x2C);
  g.u16(0); g.u16(0); g.u16(1); g.u16(1);
  g.d.push_back(0x80);  // local table of 2 entries
  g.table({0x123456, 0xABCDEF}, 1);
  g.d.push_back(2);
  g.d.push_back(2); g.d.push_back(0x44); g.d.push_back(0x01); g.d.push_back(0);  // code 1 = index 1 (see below)
  g.frame(0, 0, 1, 1, {0});
  Bytes gif = g.finish();
  auto h = readGifHeader(gif);
  ASSERT_OR_RETURN(h);
  EXPECT_TRUE(h->animated);
  auto img = decodeGif(gif);
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(img->frameCount(), 2u);
  EXPECT_EQ(px(*img->frameAt(10), 0, 0), rgba(255, 0, 0));
  EXPECT_EQ(px(img->firstFrame(), 0, 0) >> 24, 0x12u);
}

// GIF89a §18, §20: both color tables are optional. Chrome 157 decodes a frame with neither (apple.com's 1x1 lazy-load
// placeholder): naturalWidth 1, the transparent index transparent, any other index opaque black.
TEST(Gif, NoColorTable) {
  Bytes gif = {0x47, 0x49, 0x46, 0x38, 0x39, 0x61, 0x01, 0x00, 0x01, 0x00, 0x70, 0x00, 0x00,   // header, no global table
               0x21, 0xF9, 0x04, 0x01, 0x00, 0x00, 0x00, 0x00,                                  // GCE: transparent index 0
               0x2C, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,                      // 1x1 frame, no local table
               0x02, 0x02, 0x44, 0x01, 0x00, 0x3B};                                             // index 0
  auto h = readGifHeader(gif);
  ASSERT_OR_RETURN(h);
  EXPECT_EQ(h->width, 1);
  auto img = decodeGif(gif);
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(px(img->firstFrame(), 0, 0), 0u);
  gif[16] = 0x00;   // no transparency: index 0 is out of range, opaque black
  img = decodeGif(gif);
  ASSERT_OR_RETURN(img);
  EXPECT_EQ(px(img->firstFrame(), 0, 0), rgba(0, 0, 0));
}

TEST(Gif, TruncatedAndCorruptNeverCrash) {
  GifBuilder g(8, 8, kPal, 0);
  for (int f = 0; f < 3; ++f) {
    g.gce(f, 4, f == 1 ? 3 : -1);
    g.frame(f, f, 4, 4, std::vector<uint8_t>(16, static_cast<uint8_t>(f)));
  }
  Bytes gif = g.finish();
  size_t decoded = 0;
  for (size_t n = 0; n <= gif.size(); ++n) {
    auto img = decodeGif(ByteSpan(gif.data(), n));
    if (img) ++decoded;
    readGifHeader(ByteSpan(gif.data(), n));
  }
  EXPECT_GT(decoded, 0u);
  std::mt19937 rng(11);
  // Two frames, because readGifHeader sizes the canvas from the first two; the size check below needs all of them.
  GifBuilder two(8, 8, kPal, 0);
  for (int f = 0; f < 2; ++f) {
    two.gce(f ? 3 : 2, 4, f == 1 ? 3 : -1);
    two.frame(f, f, 4, 4, std::vector<uint8_t>(16, static_cast<uint8_t>(f)));
  }
  const Bytes small = two.finish();
  for (int i = 0; i < 2000; ++i) {
    Bytes m = small;
    for (int k = 0; k < 3; ++k) m[rng() % m.size()] = static_cast<uint8_t>(rng());
    // Corrupt sizes declare canvases of up to 256 MB. macOS caches the freed blocks, so decoding many of them in a row
    // reached 2 GB; HugeDeclaredCanvas covers those sizes with a single file.
    auto h = readGifHeader(m);
    if (h && static_cast<size_t>(h->width) * h->height > (size_t{1} << 20)) continue;
    decodeGif(m);
    decodeImage(m);
  }
  // Truncation inside the first frame keeps the rows that were decoded.
  Bytes cut(gif.begin(), gif.begin() + 13 + 12 + 8 + 10 + 4);
  auto partial = decodeGif(cut);
  if (partial) {
    EXPECT_EQ(partial->firstFrame().width(), 8);
  }
}

// A few dozen bytes that declare an 8192x8192 screen (the pixel limit) decode with one canvas per kept frame, and a
// screen past the limit is refused.
TEST(Gif, HugeDeclaredCanvas) {
  auto file = [](int w, int h) {
    GifBuilder g(w, h, kPal, 0);
    for (int f = 0; f < 3; ++f) {
      g.gce(1, 4, -1);
      g.frame(f, f, 4, 4, std::vector<uint8_t>(16, static_cast<uint8_t>(f)));
    }
    return g.finish();
  };
  {
    auto img = decodeGif(file(8192, 8192));
    ASSERT_OR_RETURN(img);
    EXPECT_EQ(img->frameCount(), 2u);   // the 512 MB frame budget keeps two
    EXPECT_EQ(px(img->firstFrame(), 8191, 8191), 0u);
  }
  EXPECT_FALSE(decodeGif(file(8193, 8192)));
}

TEST(Gif, RejectsNonGif) {
  Bytes junk = {'G', 'I', 'F', '8', '9', 'a', 0, 0, 0, 0, 0, 0, 0, 0x3B};
  EXPECT_FALSE(decodeGif(junk));
  EXPECT_FALSE(readGifHeader(Bytes{1, 2, 3}).has_value());
}
