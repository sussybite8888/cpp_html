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
