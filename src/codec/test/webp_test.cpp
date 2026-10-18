// WebP decoder tests. The reference output in tests/data/images/webp was made
// with libwebp 1.5 (the decoder Chrome ships): `<name>.webp` is the input,
// `<name>.pam` the RGBA pixels from WebPDecodeRGBA (no dithering), and for
// animations `<name>.txt` lists "loop <n>" and then "<duration ms> <frame>.pam"
// per frame, each a full composited canvas from WebPAnimDecoder. The encoder
// settings that produced each file are in the test names (q = quality,
// ll = lossless, pal<N> = N-color palette, parts = token partitions).
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>

#include "base/base64.h"
#include "base/json.h"
#include "codec/image_decoder.h"
#include "codec/webp.h"
#include "codec/webp/alpha.h"
#include "framework/test.h"

using namespace web;
using namespace web::codec;

namespace {

std::string dataPath(const std::string& name) { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/images/webp/" + name; }

Bytes readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

struct Pam {
  int width = 0, height = 0;
  Bytes rgba;
};

Pam readPam(const std::string& name) {
  Bytes raw = readFile(dataPath(name));
  Pam pam;
  std::string text(raw.begin(), raw.end());
  size_t end = text.find("ENDHDR\n");
  if (end == std::string::npos) return pam;
  std::istringstream hdr(text.substr(0, end));
  std::string key;
  while (hdr >> key) {
    if (key == "WIDTH") hdr >> pam.width;
    if (key == "HEIGHT") hdr >> pam.height;
  }
  pam.rgba.assign(raw.begin() + end + 7, raw.end());
  return pam;
}

struct Diff {
  int maxError = 0;
  size_t badPixels = 0;
};

Diff compare(const gfx::Bitmap& bmp, const Pam& ref) {
  Diff d;
  if (bmp.width() != ref.width || bmp.height() != ref.height || ref.rgba.size() != bmp.bytes().size()) {
    d.maxError = 1000;
    return d;
  }
  const Bytes& got = bmp.bytes();
  for (size_t i = 0; i < got.size(); i += 4) {
    int worst = 0;
    for (int c = 0; c < 4; ++c) worst = std::max(worst, std::abs(int(got[i + c]) - int(ref.rgba[i + c])));
    if (worst) ++d.badPixels;
    d.maxError = std::max(d.maxError, worst);
  }
  return d;
}

// Decodes `<name>.webp` and compares with `<name>.pam`; `tolerance` 0 means bit-exact.
void expectMatches(const std::string& name, int tolerance = 0) {
  Bytes file = readFile(dataPath(name + ".webp"));
  ASSERT_FALSE(file.empty()) << name;
  auto image = decodeWebP(file);
  ASSERT_TRUE(image != nullptr) << name;
  Pam ref = readPam(name + ".pam");
  ASSERT_FALSE(ref.rgba.empty()) << name;
  Diff d = compare(image->firstFrame(), ref);
  EXPECT_LE(d.maxError, tolerance) << name << ": " << d.badPixels << " pixels differ";
  auto header = readWebPHeader(file);
  ASSERT_TRUE(header.has_value()) << name;
  EXPECT_EQ(header->width, ref.width) << name;
  EXPECT_EQ(header->height, ref.height) << name;
}

}  // namespace

// Lossless files must reproduce libwebp bit for bit.
TEST(WebPLossless, PhotoLikeAtEveryEffort) {
  for (const char* n : {"ll_photo_z0", "ll_photo_z9", "ll_photo_mid", "ll_smooth_z6", "ll_big_z9", "ll_near50"}) expectMatches(n);
}
TEST(WebPLossless, TinyImages) {
  for (const char* n : {"ll_1x1", "ll_odd_3x5"}) expectMatches(n);
}
TEST(WebPLossless, PaletteImagesWithPixelBundling) {
  // 2 colors pack 8 pixels per byte, 3-4 pack 4, 5-16 pack 2, more use one index per pixel.
  for (const char* n : {"ll_pal2", "ll_pal3", "ll_pal4", "ll_pal5", "ll_pal13", "ll_pal16", "ll_pal17", "ll_pal100", "ll_pal256", "ll_pal2_wide"})
    expectMatches(n);
}
TEST(WebPLossless, BackwardReferencesAndColorCache) {
  for (const char* n : {"ll_repeat_z9", "ll_repeat_z0"}) expectMatches(n);
}
TEST(WebPLossless, WithAlpha) {
  for (const char* n : {"ll_alpha_rand", "ll_alpha_circle"}) expectMatches(n);
}

// Lossy files: libwebp's integer pipeline is reproduced exactly (the brief allows 2).
TEST(WebPLossy, DefaultSettings) {
  for (const char* n : {"lossy_q75", "lossy_q95_sharp", "lossy_q100", "lossy_q0", "lossy_q10_f100"}) expectMatches(n);
}
TEST(WebPLossy, FilterVariants) {
  for (const char* n : {"lossy_odd_simple", "lossy_simple_f20", "lossy_nofilter", "lossy_q10_f100"}) expectMatches(n);
}
TEST(WebPLossy, SegmentsAndPartitions) {
  for (const char* n : {"lossy_parts8", "lossy_parts4_seg1", "lossy_sns100_seg4"}) expectMatches(n);
}
TEST(WebPLossy, OddAndTinySizes) {
  for (const char* n : {"lossy_1x1", "lossy_16x16", "lossy_17x17", "lossy_2x40"}) expectMatches(n);
}

TEST(WebPAlpha, CompressionAndFilters) {
  // raw / VP8L-compressed planes, and none / horizontal / vertical / gradient prediction.
  for (const char* n : {"lossy_alpha_grad", "lossy_alpha_raw", "lossy_alpha_hfilter", "lossy_alpha_vfilter", "lossy_alpha_gradfilter",
                        "lossy_alpha_rawfilt", "lossy_alpha_bin_q20", "lossy_alpha_exact"})
    expectMatches(n);
}

// Chrome 155's own decode of every still image (tests/probes/codec-webp/decode.chrome.json, made by
// tools/chrome/chrome_ref.mjs --probe decode.js). Canvas readback is premultiplied, so translucent
// pixels may be off by a little; pixels with alpha >= 128 must be within 2.
TEST(WebPChrome, StillImagesMatchChromeReadback) {
  std::string path = std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/codec-webp/decode.chrome.json";
  Bytes raw = readFile(path);
  ASSERT_FALSE(raw.empty());
  std::string error;
  auto json = JsonValue::parse(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()), &error);
  ASSERT_TRUE(json.has_value()) << error;
  ASSERT_GT(json->size(), 40u);
  size_t checked = 0;
  for (const auto& [name, entry] : json->asObject()) {
    auto file = readFile(dataPath(name + ".webp"));
    ASSERT_FALSE(file.empty()) << name;
    auto image = decodeWebP(file);
    ASSERT_TRUE(image != nullptr) << name;
    const gfx::Bitmap& bmp = image->firstFrame();
    ASSERT_EQ(bmp.width(), entry["w"].asInt()) << name;
    ASSERT_EQ(bmp.height(), entry["h"].asInt()) << name;
    auto chrome = base64Decode(entry["rgba"].asString());
    ASSERT_TRUE(chrome.has_value()) << name;
    ASSERT_EQ(chrome->size(), bmp.bytes().size()) << name;
    int worst = 0;
    for (size_t i = 0; i < chrome->size(); i += 4) {
      if ((*chrome)[i + 3] < 128) continue;
      for (int c = 0; c < 4; ++c) worst = std::max(worst, std::abs(int(bmp.bytes()[i + c]) - int((*chrome)[i + c])));
    }
    EXPECT_LE(worst, 2) << name;
    ++checked;
  }
  EXPECT_GE(checked, 45u);
}

TEST(WebPHeader, ReportsSizeAndAlpha) {
  auto opaque = readWebPHeader(readFile(dataPath("lossy_q75.webp")));
  ASSERT_TRUE(opaque.has_value());
  EXPECT_EQ(opaque->format, ImageFormat::WebP);
  EXPECT_EQ(opaque->width, 64);
  EXPECT_EQ(opaque->height, 48);
  EXPECT_FALSE(opaque->hasAlpha);
  EXPECT_FALSE(opaque->animated);
  auto alpha = readWebPHeader(readFile(dataPath("lossy_alpha_grad.webp")));
  ASSERT_TRUE(alpha.has_value());
  EXPECT_TRUE(alpha->hasAlpha);
  auto lossless = readWebPHeader(readFile(dataPath("ll_alpha_circle.webp")));
  ASSERT_TRUE(lossless.has_value());
  EXPECT_TRUE(lossless->hasAlpha);
  EXPECT_EQ(lossless->width, 60);
  auto anim = readWebPHeader(readFile(dataPath("anim_dispose_bg.webp")));
  ASSERT_TRUE(anim.has_value());
  EXPECT_TRUE(anim->animated);
  EXPECT_EQ(anim->width, 48);
  EXPECT_EQ(anim->height, 40);
}

TEST(WebPHeader, DispatchThroughImageDecoder) {
  Bytes file = readFile(dataPath("lossy_q75.webp"));
  EXPECT_EQ(sniffImageFormat(file), ImageFormat::WebP);
  auto header = readImageHeader(file);
  ASSERT_TRUE(header.has_value());
  EXPECT_EQ(header->width, 64);
  auto image = decodeImage(file, 2.0f);
  ASSERT_TRUE(image != nullptr);
  EXPECT_EQ(image->density, 2.0f);
  EXPECT_FALSE(image->isAnimated());
}

TEST(WebPHeader, RejectsGarbage) {
  EXPECT_FALSE(readWebPHeader(Bytes{}).has_value());
  EXPECT_FALSE(readWebPHeader(asBytes("RIFF\x04\0\0\0WEBP")).has_value());
  EXPECT_TRUE(decodeWebP(asBytes("not a webp file at all")) == nullptr);
  // A RIFF/WEBP shell with an unknown chunk only.
  Bytes shell = {'R', 'I', 'F', 'F', 12, 0, 0, 0, 'W', 'E', 'B', 'P', 'J', 'U', 'N', 'K', 0, 0, 0, 0};
  EXPECT_TRUE(decodeWebP(shell) == nullptr);
}

namespace {

struct AnimRef {
  int loop = -1;
  std::vector<std::pair<int, Pam>> frames;  // duration ms, canvas
};

AnimRef readAnim(const std::string& name) {
  AnimRef a;
  std::ifstream in(dataPath(name + ".txt"));
  std::string word;
  in >> word >> a.loop;
  int ms;
  std::string file;
  while (in >> ms >> file) a.frames.push_back({ms, readPam(file)});
  return a;
}

// Every frame is shown at the middle of its slot and must equal libwebp's canvas.
void expectAnimation(const std::string& name) {
  Bytes file = readFile(dataPath(name + ".webp"));
  auto image = decodeWebP(file);
  ASSERT_TRUE(image != nullptr) << name;
  AnimRef ref = readAnim(name);
  ASSERT_FALSE(ref.frames.empty()) << name;
  EXPECT_EQ(image->frameCount(), ref.frames.size()) << name;
  double t = 0;
  int worst = 0;
  for (size_t i = 0; i < ref.frames.size(); ++i) {
    double dur = ref.frames[i].first / 1000.0;
    auto frame = image->frameAt(t + dur / 2);
    ASSERT_TRUE(frame != nullptr) << name;
    Diff d = compare(*frame, ref.frames[i].second);
    worst = std::max(worst, d.maxError);
    EXPECT_EQ(d.maxError, 0) << name << " frame " << i << ": " << d.badPixels << " pixels differ";
    t += dur;
  }
  (void)worst;
}

}  // namespace

TEST(WebPAnimation, BlendAndKeepPrevious) { expectAnimation("anim_blend_none"); }
TEST(WebPAnimation, DisposeToBackground) { expectAnimation("anim_dispose_bg"); }
TEST(WebPAnimation, NoBlendMethod) { expectAnimation("anim_noblend"); }
TEST(WebPAnimation, EncoderOutputLossless) { expectAnimation("anim_encoder_lossless"); }
TEST(WebPAnimation, EncoderOutputLossy) { expectAnimation("anim_encoder_lossy"); }

TEST(WebPAnimation, PlaysTheRightFrameAtGivenTimes) {
  // anim_dispose_bg: durations 100, 200, 150, 120, 80 ms, loop count 3.
  auto image = decodeWebP(readFile(dataPath("anim_dispose_bg.webp")));
  ASSERT_TRUE(image != nullptr);
  EXPECT_TRUE(image->isAnimated());
  ASSERT_EQ(image->frameCount(), 5u);
  AnimRef ref = readAnim("anim_dispose_bg");
  EXPECT_EQ(ref.loop, 3);
  struct { double t; int frame; } checks[] = {{0.0, 0}, {0.099, 0}, {0.101, 1}, {0.299, 1}, {0.301, 2}, {0.449, 2},
                                              {0.451, 3}, {0.569, 3}, {0.571, 4}, {0.649, 4}, {0.651, 0}, {0.8, 1}};
  for (auto& c : checks) {
    auto got = image->frameAt(c.t);
    ASSERT_TRUE(got != nullptr);
    EXPECT_EQ(compare(*got, ref.frames[c.frame].second).maxError, 0) << "t=" << c.t << " expected frame " << c.frame;
  }
  // After 3 loops (3 * 0.65 s) the last frame stays.
  auto last = image->frameAt(3 * 0.65 + 0.1);
  ASSERT_TRUE(last != nullptr);
  EXPECT_EQ(compare(*last, ref.frames[4].second).maxError, 0);
}

// Chrome raises frame delays of 10 ms or less to 100 ms, so zero-duration frames still animate.
TEST(WebPAnimation, ZeroDurationFramesBecome100ms) {
  auto image = decodeWebP(readFile(dataPath("anim_zero_dur.webp")));
  ASSERT_TRUE(image != nullptr);
  ASSERT_EQ(image->frameCount(), 2u);
  AnimRef ref = readAnim("anim_zero_dur");
  struct { double t; int frame; } checks[] = {{0.0, 0}, {0.05, 0}, {0.15, 1}, {0.25, 0}, {0.35, 1}};
  for (auto& c : checks) {
    auto got = image->frameAt(c.t);
    ASSERT_TRUE(got != nullptr);
    EXPECT_EQ(compare(*got, ref.frames[c.frame].second).maxError, 0) << "t=" << c.t << " expected frame " << c.frame;
  }
}

// Chrome 155 ignores EXIF orientation in WebP (unlike JPEG): the stored 30x20 pixels are used as they are.
TEST(WebPOrientation, ExifOrientationIsIgnored) {
  for (int o : {2, 3, 6, 8}) {
    std::string name = "orient_" + std::to_string(o);
    expectMatches(name);
  }
  auto header = readWebPHeader(readFile(dataPath("orient_6.webp")));
  ASSERT_TRUE(header.has_value());
  EXPECT_EQ(header->width, 30);
  EXPECT_EQ(header->height, 20);
}

// A VP8L-compressed ALPH plane cut short leaves the rows it never produced opaque and un-unfiltered.
TEST(WebPAlpha, TruncatedCompressedPlaneKeepsMissingRowsOpaque) {
  Bytes file = readFile(dataPath("lossy_alpha_gradfilter.webp"));
  size_t at = 0;
  for (; at + 8 < file.size(); ++at)
    if (memcmp(&file[at], "ALPH", 4) == 0) break;
  ASSERT_LT(at + 8, file.size());
  const size_t size = file[at + 4] | (file[at + 5] << 8) | (file[at + 6] << 16) | (size_t(file[at + 7]) << 24);
  ASSERT_GT(size, 40u);
  ASSERT_EQ(file[at + 8] & 3, 1);  // compressed
  Pam ref = readPam("lossy_alpha_gradfilter.pam");
  std::vector<uint8_t> plane;
  int rows = -1;
  ByteSpan chunk(&file[at + 8], size / 2);
  if (!webp::decodeAlphaPlane(chunk, ref.width, ref.height, plane, &rows)) return;  // rejecting is fine too
  EXPECT_LE(rows, ref.height);
  for (size_t i = static_cast<size_t>(rows) * ref.width; i < plane.size(); ++i) ASSERT_EQ(plane[i], 255) << i;
}

namespace {
// Runs the decoder over damaged copies of `file`; the only requirement is not crashing.
void sweep(const std::string& name, size_t byteStride) {
  Bytes file = readFile(dataPath(name));
  ASSERT_FALSE(file.empty()) << name;
  for (size_t len = 0; len < file.size(); len += std::max<size_t>(1, file.size() / 400)) {
    Bytes cut(file.begin(), file.begin() + len);
    decodeWebP(cut);
    readWebPHeader(cut);
  }
  std::mt19937 rng(7);
  for (size_t pos = 0; pos < file.size(); pos += byteStride) {
    for (int k = 0; k < 3; ++k) {
      Bytes bad = file;
      bad[pos] = k == 0 ? static_cast<uint8_t>(bad[pos] ^ 0xff) : static_cast<uint8_t>(rng());
      decodeWebP(bad);
    }
  }
}
}  // namespace

TEST(WebPRobustness, TruncatedAndCorruptLossy) {
  sweep("lossy_q75.webp", 1);
  sweep("lossy_parts8.webp", 3);
  sweep("lossy_alpha_hfilter.webp", 2);
}
TEST(WebPRobustness, TruncatedAndCorruptLossless) {
  sweep("ll_pal5.webp", 1);
  sweep("ll_alpha_circle.webp", 5);
  sweep("ll_repeat_z9.webp", 1);
  sweep("ll_photo_mid.webp", 17);
}
TEST(WebPRobustness, TruncatedAndCorruptAnimation) {
  sweep("anim_dispose_bg.webp", 11);
  sweep("anim_encoder_lossy.webp", 3);
}

TEST(WebPRobustness, TruncatedLossyKeepsDecodedRows) {
  Bytes file = readFile(dataPath("lossy_q75.webp"));
  Pam ref = readPam("lossy_q75.pam");
  Bytes cut(file.begin(), file.begin() + file.size() * 3 / 4);
  auto image = decodeWebP(cut);
  ASSERT_TRUE(image != nullptr);
  const gfx::Bitmap& bmp = image->firstFrame();
  ASSERT_EQ(bmp.width(), ref.width);
  // The first macroblock row must match the full decode up to the loop filter's reach.
  int same = 0;
  for (int x = 0; x < bmp.width(); ++x)
    if (std::equal(bmp.row(0) + x * 4, bmp.row(0) + x * 4 + 4, ref.rgba.begin() + x * 4)) ++same;
  EXPECT_GT(same, bmp.width() / 2);
}

TEST(WebPRobustness, HugeDimensionsAreRejectedCheaply) {
  Bytes file = readFile(dataPath("ll_1x1.webp"));
  ASSERT_GT(file.size(), 25u);
  // VP8L header at offset 20: signature, then 14+14 bits of size. Claim 16384 x 16384.
  file[21] = 0xff;
  file[22] = 0xff;
  file[23] = 0xff;
  file[24] = 0x0f;
  EXPECT_TRUE(decodeWebP(file) == nullptr);
}
