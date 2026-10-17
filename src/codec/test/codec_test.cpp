#include <algorithm>
#include <random>

#include "codec/brotli.h"
#include "codec/image_decoder.h"
#include "codec/inflate.h"
#include "codec/png.h"
#include "framework/test.h"

using namespace web;
using namespace web::codec;

namespace {
Bytes sampleData() {
  Bytes d;
  std::mt19937 rng(42);
  for (int i = 0; i < 20000; ++i) d.push_back(static_cast<uint8_t>("abcdefgh"[rng() % 8]));
  for (int i = 0; i < 5000; ++i) d.push_back(static_cast<uint8_t>(rng() & 0xFF));
  for (int i = 0; i < 3000; ++i) d.push_back('z');
  return d;
}
}  // namespace

TEST(Inflate, RoundTripAllLevels) {
  Bytes data = sampleData();
  for (int level : {0, 1, 6, 9}) {
    Bytes z = deflateZlib(data, level);
    auto back = inflateZlib(z);
    ASSERT_TRUE(back.has_value()) << "level " << level;
    EXPECT_TRUE(*back == data) << "level " << level;
    if (level > 0) {
      EXPECT_LT(z.size(), data.size());
    }
    Bytes gz = deflateGzip(data, level);
    auto back2 = inflateAuto(gz);
    ASSERT_TRUE(back2.has_value());
    EXPECT_TRUE(*back2 == data);
  }
  Bytes empty;
  EXPECT_TRUE(inflateZlib(deflateZlib(empty)).has_value());
}

namespace {
// Kraft sums (in units of 2^-15) of the three prefix codes in the first dynamic block of a raw deflate stream.
// zlib rejects any code that is not complete (sum == 2^15), so our encoder must never write one.
bool dynamicBlockKrafts(const Bytes& raw, uint32_t out[3]) {
  size_t bit = 0;
  auto get = [&](int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i, ++bit)
      if (bit / 8 < raw.size()) v |= static_cast<uint32_t>((raw[bit / 8] >> (bit % 8)) & 1) << i;
    return v;
  };
  get(1);
  if (get(2) != 2) return false;
  int hlit = static_cast<int>(get(5)) + 257, hdist = static_cast<int>(get(5)) + 1, hclen = static_cast<int>(get(4)) + 4;
  static const int kOrder[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
  uint8_t cl[19] = {};
  for (int i = 0; i < hclen; ++i) cl[kOrder[i]] = static_cast<uint8_t>(get(3));
  auto kraft = [](const uint8_t* len, int n) {
    uint32_t k = 0;
    for (int i = 0; i < n; ++i)
      if (len[i]) k += 32768u >> len[i];
    return k;
  };
  out[0] = kraft(cl, 19);
  // Canonical codes of the code length alphabet (RFC 1951 §3.2.2), then decode the length sequence (§3.2.7).
  int codes[19] = {};
  for (int l = 1, next = 0; l <= 7; ++l, next <<= 1)
    for (int s = 0; s < 19; ++s)
      if (cl[s] == l) codes[s] = next++;
  std::vector<uint8_t> lens;
  while (static_cast<int>(lens.size()) < hlit + hdist) {
    int code = 0, sym = -1;
    for (int len = 1; len <= 7 && sym < 0; ++len) {
      code = (code << 1) | static_cast<int>(get(1));
      for (int s = 0; s < 19; ++s)
        if (cl[s] == len && codes[s] == code) sym = s;
    }
    if (sym < 0) return false;
    if (sym < 16) {
      lens.push_back(static_cast<uint8_t>(sym));
    } else {
      int rep = sym == 16 ? 3 + static_cast<int>(get(2)) : sym == 17 ? 3 + static_cast<int>(get(3)) : 11 + static_cast<int>(get(7));
      uint8_t v = sym == 16 && !lens.empty() ? lens.back() : 0;
      lens.insert(lens.end(), static_cast<size_t>(rep), v);
    }
  }
  out[1] = kraft(lens.data(), hlit);
  out[2] = kraft(lens.data() + hlit, hdist);
  return true;
}
}  // namespace

TEST(Inflate, DynamicBlocksUseCompletePrefixCodes) {
  // Skewed (Fibonacci) symbol frequencies push Huffman depths past the 15-bit and 7-bit limits; text-like data
  // and a single repeated byte cover the common and degenerate cases.
  std::vector<Bytes> inputs;
  Bytes fib;
  uint32_t a = 1, b = 1;
  for (int s = 0; s < 26; ++s) {
    fib.insert(fib.end(), a, static_cast<uint8_t>('A' + s));
    uint32_t c = a + b;
    a = b;
    b = c;
  }
  std::mt19937 rng(7);
  std::shuffle(fib.begin(), fib.end(), rng);
  inputs.push_back(fib);
  inputs.push_back(sampleData());
  inputs.push_back(Bytes(5000, 'q'));
  for (const Bytes& data : inputs) {
    Bytes raw = deflateRaw(data, 6);
    uint32_t k[3] = {};
    ASSERT_OR_RETURN(dynamicBlockKrafts(raw, k));
    EXPECT_EQ(k[0], 32768u);
    EXPECT_EQ(k[1], 32768u);
    EXPECT_EQ(k[2], 32768u);
    auto back = inflateRaw(raw);
    ASSERT_OR_RETURN(back.has_value());
    EXPECT_TRUE(*back == data);
  }
}

TEST(Inflate, RejectsGarbage) {
  Bytes junk = {1, 2, 3, 4, 5, 6, 7, 8};
  EXPECT_FALSE(inflateZlib(junk).has_value());
  EXPECT_FALSE(inflateGzip(junk).has_value());
}

TEST(Png, EncodeDecodeRoundTrip) {
  gfx::Bitmap bmp(37, 23);
  for (int y = 0; y < bmp.height(); ++y)
    for (int x = 0; x < bmp.width(); ++x)
      bmp.setPixel(x, y, gfx::Color::fromRGBA8(static_cast<uint8_t>(x * 7), static_cast<uint8_t>(y * 11),
                                               static_cast<uint8_t>(x ^ y), static_cast<uint8_t>(255 - x)));
  Bytes png = encodePng(bmp);
  EXPECT_TRUE(isPng(png));
  EXPECT_EQ(sniffImageFormat(png), ImageFormat::Png);
  auto info = readPngInfo(png);
  ASSERT_TRUE(info.has_value());
  EXPECT_EQ(info->width, 37);
  EXPECT_EQ(info->colorType, 6);
  auto decoded = decodePng(png);
  ASSERT_TRUE(decoded);
  EXPECT_TRUE(decoded->bytes() == bmp.bytes());
  // Opaque image encodes as RGB (color type 2) and decodes with alpha 255.
  gfx::Bitmap opaque(5, 5);
  opaque.fill(gfx::Color(0.2f, 0.4f, 0.6f, 1));
  auto info2 = readPngInfo(encodePng(opaque));
  ASSERT_TRUE(info2.has_value());
  EXPECT_EQ(info2->colorType, 2);
  auto dec2 = decodePng(encodePng(opaque));
  ASSERT_TRUE(dec2);
  EXPECT_EQ(dec2->pixel(2, 2).a8(), 255);
  EXPECT_EQ(dec2->pixel(2, 2).r8(), opaque.pixel(2, 2).r8());
}

TEST(Png, DecodesChromeStylePng) {
  // 2x2 RGB 8-bit PNG (red, green / blue, white) with valid chunk lengths and CRCs
  // (the previous literal had an IDAT length that ran into the CRC and made the
  // decoder return null, after which the test dereferenced the null result).
  static const uint8_t kPng[] = {
      0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00,
      0x02, 0x00, 0x00, 0x00, 0x02, 0x08, 0x02, 0x00, 0x00, 0x00, 0xFD, 0xD4, 0x9A, 0x73, 0x00, 0x00, 0x00, 0x12, 0x49,
      0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0xF8, 0xCF, 0xC0, 0xC0, 0x00, 0xC2, 0x0C, 0xFF, 0x81, 0x00, 0x00, 0x1F, 0xEE,
      0x05, 0xFB, 0xF1, 0xAB, 0xBA, 0x77, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
  auto bmp = decodePng(ByteSpan(kPng, sizeof kPng));
  ASSERT_OR_RETURN(bmp);
  EXPECT_EQ(bmp->width(), 2);
  EXPECT_EQ(bmp->height(), 2);
  EXPECT_EQ(bmp->pixel(0, 0).r8(), 255);
  EXPECT_EQ(bmp->pixel(0, 0).g8(), 0);
  EXPECT_EQ(bmp->pixel(0, 0).a8(), 255);
  EXPECT_EQ(bmp->pixel(1, 0).g8(), 255);
  EXPECT_EQ(bmp->pixel(0, 1).b8(), 255);
  EXPECT_EQ(bmp->pixel(1, 1).r8(), 255);
}

TEST(Brotli, DecodesKnownStream) {
  // "hello" compressed with brotli -q 11.
  static const uint8_t kBr[] = {0x0b, 0x02, 0x80, 0x68, 0x65, 0x6c, 0x6c, 0x6f, 0x03};
  auto out = brotliDecode(ByteSpan(kBr, sizeof kBr));
  ASSERT_TRUE(out.has_value());
  EXPECT_EQ(std::string(out->begin(), out->end()), std::string("hello"));
}

namespace {
Bytes bmff(const char* major, std::initializer_list<const char*> compat) {
  Bytes b = {0, 0, 0, 0, 'f', 't', 'y', 'p'};
  b.insert(b.end(), major, major + 4);
  b.insert(b.end(), {0, 0, 0, 0});
  for (const char* c : compat) b.insert(b.end(), c, c + 4);
  b[3] = static_cast<uint8_t>(b.size());
  return b;
}
}  // namespace

TEST(ImageDispatch, SniffsEveryFormat) {
  auto sniff = [](std::initializer_list<int> bytes) {
    Bytes b;
    for (int v : bytes) b.push_back(static_cast<uint8_t>(v));
    b.resize(std::max<size_t>(b.size(), 32), 0);
    return sniffImageFormat(b);
  };
  EXPECT_EQ(sniff({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}), ImageFormat::Png);
  EXPECT_EQ(sniff({0xFF, 0xD8, 0xFF, 0xE0}), ImageFormat::Jpeg);
  EXPECT_EQ(sniff({'G', 'I', 'F', '8', '7', 'a'}), ImageFormat::Gif);
  EXPECT_EQ(sniff({'G', 'I', 'F', '8', '9', 'a'}), ImageFormat::Gif);
  EXPECT_EQ(sniff({'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'E', 'B', 'P'}), ImageFormat::WebP);
  EXPECT_EQ(sniff({'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E'}), ImageFormat::Unknown);
  EXPECT_EQ(sniff({'B', 'M'}), ImageFormat::Bmp);
  EXPECT_EQ(sniff({0, 0, 1, 0, 1, 0}), ImageFormat::Ico);
  EXPECT_EQ(sniff({0, 0, 2, 0, 1, 0}), ImageFormat::Ico);
  EXPECT_EQ(sniff({0, 0, 2, 0, 0, 0}), ImageFormat::Unknown);
  EXPECT_EQ(sniff({'<', 's', 'v', 'g'}), ImageFormat::Unknown);
  EXPECT_EQ(sniffImageFormat(Bytes{}), ImageFormat::Unknown);
  EXPECT_EQ(sniffImageFormat(bmff("avif", {"mif1", "avif"})), ImageFormat::Avif);
  EXPECT_EQ(sniffImageFormat(bmff("avis", {})), ImageFormat::Avif);
  EXPECT_EQ(sniffImageFormat(bmff("heic", {"mif1"})), ImageFormat::Heic);
  EXPECT_EQ(sniffImageFormat(bmff("mif1", {"heic"})), ImageFormat::Heic);
  EXPECT_EQ(sniffImageFormat(bmff("mif1", {"miaf", "avif"})), ImageFormat::Avif);
  EXPECT_EQ(sniffImageFormat(bmff("isom", {"mp41"})), ImageFormat::Unknown);  // MP4 video is not an image
  EXPECT_STREQ(mimeTypeFor(ImageFormat::Avif), "image/avif");
  EXPECT_STREQ(mimeTypeFor(ImageFormat::Heic), "image/heic");
}

TEST(ImageDispatch, UnsupportedFormatsDecodeToNull) {
  Bytes avif = bmff("avif", {"mif1"});
  EXPECT_FALSE(decodeImage(avif));
  EXPECT_FALSE(readImageHeader(avif).has_value());
  Bytes heic = bmff("heic", {});
  EXPECT_FALSE(decodeImage(heic));
  Bytes tiff = {'I', 'I', '*', 0, 8, 0, 0, 0};
  EXPECT_FALSE(decodeImage(tiff));
}
