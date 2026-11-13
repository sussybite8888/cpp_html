// image-color tests: ICC parsing and transforms (every curve type; matrix/TRC, Gray and lookup-table profiles), PNG
// color precedence (cICP, sRGB, iCCP, gAMA/cHRM), JPEG APP2 assembly, WebP ICCP, malformed-profile fuzzing and
// the decoders against Chrome's color-managed decode (tests/data/images/icc/expected, made by
// tests/probes/image-color/gen_expected.py).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <regex>
#include <string>
#include <vector>

#include "base/bytes.h"
#include "codec/color/transform.h"
#include "codec/image_decoder.h"
#include "codec/inflate.h"
#include "codec/jpeg.h"
#include "codec/png.h"
#include "codec/webp.h"
#include "framework/test.h"

using namespace web;
using namespace web::codec;
using color::Space;

namespace {

std::string imagesDir() { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/images"; }

Bytes readFile(const std::string& path) {
  std::ifstream f(path, std::ios::binary);
  return Bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// --- Reference arithmetic (double precision, written independently of the implementation) -----------------------------

double srgbEncode(double x) {
  x = std::clamp(x, 0.0, 1.0);
  return x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1 / 2.4) - 0.055;
}
double srgbDecode(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
int to8(double v) { return static_cast<int>(std::lround(std::clamp(v, 0.0, 1.0) * 255)); }

// XYZ (D50) -> linear sRGB, rounded from the ICC sRGB colorants.
void xyzToLinearSrgb(const double xyz[3], double rgb[3]) {
  static const double m[9] = {3.1338561, -1.6168667, -0.4906146, -0.9787684, 1.9161415, 0.0334540, 0.0719453, -0.2289914, 1.4052427};
  for (int i = 0; i < 3; ++i) rgb[i] = m[i * 3] * xyz[0] + m[i * 3 + 1] * xyz[1] + m[i * 3 + 2] * xyz[2];
}
const double kSrgbToXyz[9] = {0.4360747, 0.3850649, 0.1430804, 0.2225045, 0.7168786, 0.0606169, 0.0139322, 0.0971045, 0.7141733};

// --- ICC profile writer ----------------------------------------------------------------------------------------------

void put32(Bytes& b, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) b.push_back(static_cast<uint8_t>(v >> s));
}
void put16(Bytes& b, uint32_t v) {
  b.push_back(static_cast<uint8_t>(v >> 8));
  b.push_back(static_cast<uint8_t>(v));
}
void putFixed(Bytes& b, double v) { put32(b, static_cast<uint32_t>(static_cast<int32_t>(std::lround(v * 65536)))); }
void putSig(Bytes& b, const char* s) {
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(s[i]));
}
uint32_t sigOf(const char* s) { return (uint32_t(uint8_t(s[0])) << 24) | (uint8_t(s[1]) << 16) | (uint8_t(s[2]) << 8) | uint8_t(s[3]); }

struct Tag {
  const char* sig;
  Bytes data;
};

Bytes iccProfile(const char* space, const char* pcs, const std::vector<Tag>& tags, int major = 4) {
  Bytes body;
  Bytes table;
  size_t offset = 132 + tags.size() * 12;
  for (const Tag& t : tags) {
    putSig(table, t.sig);
    put32(table, static_cast<uint32_t>(offset + body.size()));
    put32(table, static_cast<uint32_t>(t.data.size()));
    body.insert(body.end(), t.data.begin(), t.data.end());
    while (body.size() % 4) body.push_back(0);
  }
  Bytes p;
  put32(p, static_cast<uint32_t>(offset + body.size()));
  put32(p, 0);
  put32(p, static_cast<uint32_t>(major) << 24);
  putSig(p, "mntr");
  putSig(p, space);
  putSig(p, pcs);
  p.resize(36, 0);
  putSig(p, "acsp");
  p.resize(128, 0);
  put32(p, static_cast<uint32_t>(tags.size()));
  p.insert(p.end(), table.begin(), table.end());
  p.insert(p.end(), body.begin(), body.end());
  return p;
}

Bytes xyzTag(double x, double y, double z) {
  Bytes b;
  putSig(b, "XYZ ");
  put32(b, 0);
  putFixed(b, x);
  putFixed(b, y);
  putFixed(b, z);
  return b;
}
Bytes curvTag(const std::vector<uint16_t>& table) {
  Bytes b;
  putSig(b, "curv");
  put32(b, 0);
  put32(b, static_cast<uint32_t>(table.size()));
  for (uint16_t v : table) put16(b, v);
  return b;
}
Bytes paraTag(int type, const std::vector<double>& params) {
  Bytes b;
  putSig(b, "para");
  put32(b, 0);
  put16(b, static_cast<uint32_t>(type));
  put16(b, 0);
  for (double p : params) putFixed(b, p);
  return b;
}

Bytes grayProfile(const Bytes& trc) { return iccProfile("GRAY", "XYZ ", {{"kTRC", trc}}); }

Bytes rgbMatrixProfile(const Bytes& trc, const double xyz[9]) {  // xyz columns: r, g, b colorants
  return iccProfile("RGB ", "XYZ ",
                    {{"rXYZ", xyzTag(xyz[0], xyz[3], xyz[6])}, {"gXYZ", xyzTag(xyz[1], xyz[4], xyz[7])}, {"bXYZ", xyzTag(xyz[2], xyz[5], xyz[8])},
                     {"rTRC", trc}, {"gTRC", trc}, {"bTRC", trc}});
}

// Runs `icc` through parse + transform on RGBA pixels (or gray: the red channel is the gray value).
std::optional<std::array<int, 3>> convert(const Bytes& icc, int r, int g, int b) {
  auto profile = color::parseIcc(icc);
  if (!profile) return std::nullopt;
  auto t = color::Transform::create(*profile);
  if (!t) return std::nullopt;
  uint8_t px[4] = {static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b), 77};
  t->convertRgba(px, 1);
  if (px[3] != 77) return std::nullopt;  // alpha must never change
  return std::array<int, 3>{px[0], px[1], px[2]};
}

int convertGray(const Bytes& icc, int v) {
  auto o = convert(icc, v, v, v);
  return o ? (*o)[0] : -1;
}

// --- PNG / JPEG construction -----------------------------------------------------------------------------------------

Bytes pngChunk(const std::string& type, const Bytes& data) {
  Bytes c;
  put32(c, static_cast<uint32_t>(data.size()));
  Bytes td(type.begin(), type.end());
  td.insert(td.end(), data.begin(), data.end());
  c.insert(c.end(), td.begin(), td.end());
  put32(c, crc32(td));
  return c;
}

struct PngChunk {
  std::string type;
  Bytes data;
};

// A PNG of the given color type and 8-bit samples; `ancillary` chunks go between IHDR and the image data.
Bytes makePng(int w, int h, int colorType, const Bytes& samples, const std::vector<PngChunk>& ancillary) {
  Bytes png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  Bytes ihdr;
  put32(ihdr, static_cast<uint32_t>(w));
  put32(ihdr, static_cast<uint32_t>(h));
  ihdr.insert(ihdr.end(), {8, static_cast<uint8_t>(colorType), 0, 0, 0});
  Bytes c = pngChunk("IHDR", ihdr);
  png.insert(png.end(), c.begin(), c.end());
  for (const PngChunk& a : ancillary) {
    c = pngChunk(a.type, a.data);
    png.insert(png.end(), c.begin(), c.end());
  }
  const int bpp = colorType == 0 ? 1 : colorType == 2 ? 3 : colorType == 3 ? 1 : colorType == 4 ? 2 : 4;
  Bytes raw;
  for (int y = 0; y < h; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), samples.begin() + y * w * bpp, samples.begin() + (y + 1) * w * bpp);
  }
  c = pngChunk("IDAT", deflateZlib(raw, 1));
  png.insert(png.end(), c.begin(), c.end());
  c = pngChunk("IEND", {});
  png.insert(png.end(), c.begin(), c.end());
  return png;
}

PngChunk gama(uint32_t v) {
  Bytes d;
  put32(d, v);
  return {"gAMA", d};
}
PngChunk chrm(const uint32_t v[8]) {
  Bytes d;
  for (int i = 0; i < 8; ++i) put32(d, v[i]);
  return {"cHRM", d};
}
PngChunk cicp(int p, int t, int m, int r) { return {"cICP", {uint8_t(p), uint8_t(t), uint8_t(m), uint8_t(r)}}; }
PngChunk iccp(const Bytes& profile) {
  Bytes d = {'i', 'c', 'c', 0, 0};
  Bytes z = deflateZlib(profile, 6);
  d.insert(d.end(), z.begin(), z.end());
  return {"iCCP", d};
}

// The gray ramp 0..255 as a 256x1 gray image, and an RGB image whose pixel i is (i, 3i mod 256, 255 - i).
Bytes grayRamp(const std::vector<PngChunk>& chunks) {
  Bytes s(256);
  for (int i = 0; i < 256; ++i) s[static_cast<size_t>(i)] = static_cast<uint8_t>(i);
  return makePng(256, 1, 0, s, chunks);
}
Bytes rgbRamp(const std::vector<PngChunk>& chunks) {
  Bytes s;
  for (int i = 0; i < 256; ++i) s.insert(s.end(), {uint8_t(i), uint8_t((i * 3) & 255), uint8_t(255 - i)});
  return makePng(256, 1, 2, s, chunks);
}

RefPtr<gfx::Bitmap> decoded(const Bytes& data) {
  auto img = decodeImage(data);
  return img ? img->frameAt(0) : nullptr;
}

std::array<int, 3> pixel(const gfx::Bitmap& b, int x) {
  const uint8_t* p = b.row(0) + x * 4;
  return {p[0], p[1], p[2]};
}

// Chrome's results for the gray ramp at i = 0, 1, 2, 5, 10, 20, 50, 100, 128, 200, 255 (canvas getImageData probe).
const int kRampAt[11] = {0, 1, 2, 5, 10, 20, 50, 100, 128, 200, 255};
void expectGrayRamp(const Bytes& png, const int (&want)[11], const char* what) {
  auto bm = decoded(png);
  ASSERT_TRUE(bm) << what;
  for (int k = 0; k < 11; ++k) {
    EXPECT_NEAR(pixel(*bm, kRampAt[k])[0], want[k], 1) << what << " at " << kRampAt[k];
    EXPECT_EQ(pixel(*bm, kRampAt[k])[0], pixel(*bm, kRampAt[k])[1]) << what;
  }
}

struct Diff {
  double mean = 0;
  int max = 0;
  bool sameSize = false;
};
// RGB difference over pixels that are opaque in both; alpha must agree within one level elsewhere.
Diff compareToExpected(const gfx::Bitmap& a, const gfx::Bitmap& b) {
  Diff d;
  d.sameSize = a.width() == b.width() && a.height() == b.height();
  if (!d.sameSize) return d;
  double sum = 0;
  size_t n = 0;
  for (size_t i = 0; i + 3 < a.bytes().size(); i += 4) {
    if (std::abs(a.bytes()[i + 3] - b.bytes()[i + 3]) > 1) d.max = 255;
    if (a.bytes()[i + 3] != 255 || b.bytes()[i + 3] != 255) continue;
    for (int c = 0; c < 3; ++c) {
      int e = std::abs(a.bytes()[i + c] - b.bytes()[i + c]);
      d.max = std::max(d.max, e);
      sum += e;
      ++n;
    }
  }
  d.mean = n ? sum / static_cast<double>(n) : 0;
  return d;
}

RefPtr<gfx::Bitmap> expectedPng(const std::string& name) {
  Bytes png = readFile(imagesDir() + "/icc/expected/" + name + ".png");
  return png.empty() ? nullptr : decodePng(png);
}

// ICC profile of a JPEG (the single APP2 of the fixtures).
Bytes jpegProfile(const Bytes& jpeg) {
  for (size_t i = 2; i + 18 < jpeg.size();) {
    if (jpeg[i] != 0xFF) break;
    uint8_t m = jpeg[i + 1];
    size_t len = (jpeg[i + 2] << 8) | jpeg[i + 3];
    if (m == 0xE2 && len > 16 && std::memcmp(&jpeg[i + 4], "ICC_PROFILE\0", 12) == 0)
      return Bytes(jpeg.begin() + static_cast<long>(i) + 18, jpeg.begin() + static_cast<long>(i + 2 + len));
    if (m == 0xDA) break;
    i += 2 + len;
  }
  return {};
}

struct App2 {
  int seq, count;
  Bytes payload;
};
// Rebuilds `jpeg` without its APP2 segments and with `chunks` inserted in their place (in the given order).
Bytes withApp2(const Bytes& jpeg, const std::vector<App2>& chunks) {
  Bytes out = {0xFF, 0xD8};
  for (const App2& c : chunks) {
    size_t len = 2 + 14 + c.payload.size();
    out.insert(out.end(), {0xFF, 0xE2, uint8_t(len >> 8), uint8_t(len)});
    const char* id = "ICC_PROFILE";
    out.insert(out.end(), id, id + 12);
    out.push_back(static_cast<uint8_t>(c.seq));
    out.push_back(static_cast<uint8_t>(c.count));
    out.insert(out.end(), c.payload.begin(), c.payload.end());
  }
  for (size_t i = 2; i < jpeg.size();) {
    uint8_t m = jpeg[i + 1];
    size_t len = (jpeg[i + 2] << 8) | jpeg[i + 3];
    size_t end = m == 0xDA ? jpeg.size() : i + 2 + len;
    if (!(m == 0xE2 && std::memcmp(&jpeg[i + 4], "ICC_PROFILE\0", 12) == 0)) out.insert(out.end(), jpeg.begin() + static_cast<long>(i), jpeg.begin() + static_cast<long>(end));
    if (m == 0xDA) break;
    i = end;
  }
  return out;
}

std::vector<App2> split(const Bytes& profile, int parts) {
  std::vector<App2> v;
  size_t per = (profile.size() + static_cast<size_t>(parts) - 1) / static_cast<size_t>(parts);
  for (int i = 0; i < parts; ++i) {
    size_t a = std::min(profile.size(), per * static_cast<size_t>(i)), b = std::min(profile.size(), a + per);
    v.push_back({i + 1, parts, Bytes(profile.begin() + static_cast<long>(a), profile.begin() + static_cast<long>(b))});
  }
  return v;
}

bool sameBitmap(const gfx::Bitmap& a, const gfx::Bitmap& b) { return a.width() == b.width() && a.height() == b.height() && a.bytes() == b.bytes(); }

}  // namespace

// --- Curves ----------------------------------------------------------------------------------------------------------

TEST(ColorCurves, ParametricTypes0To4MatchTheirFormulas) {
  struct Case {
    int type;
    std::vector<double> p;
    double (*f)(double);
  };
  const Case cases[] = {
      {0, {2.2}, [](double x) { return std::pow(x, 2.2); }},
      {1, {2.4, 1.1, -0.1}, [](double x) { return x >= 0.1 / 1.1 ? std::pow(1.1 * x - 0.1, 2.4) : 0.0; }},
      {2, {2.4, 1.1, -0.1, 0.02}, [](double x) { return x >= 0.1 / 1.1 ? std::pow(1.1 * x - 0.1, 2.4) + 0.02 : 0.02; }},
      {3, {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045}, [](double x) { return srgbDecode(x); }},
      {4, {2.2, 0.9, 0.1, 0.3, 0.1, 0.05, 0.02}, [](double x) { return x >= 0.1 ? std::pow(0.9 * x + 0.1, 2.2) + 0.05 : 0.3 * x + 0.02; }},
  };
  for (const Case& c : cases) {
    Bytes icc = grayProfile(paraTag(c.type, c.p));
    for (int v = 0; v < 256; v += 3) {
      int want = to8(srgbEncode(std::clamp(c.f(v / 255.0), 0.0, 1.0)));
      EXPECT_NEAR(convertGray(icc, v), want, 1) << "para type " << c.type << " at " << v;
    }
  }
}

TEST(ColorCurves, CurvIdentityGammaAndSampledTables) {
  // count 0 is the identity: the gray ramp 0..255 is then the sRGB encode of linear = v.
  Bytes identity = grayProfile(curvTag({}));
  for (int v = 0; v < 256; v += 5) EXPECT_NEAR(convertGray(identity, v), to8(srgbEncode(v / 255.0)), 1) << v;
  // count 1 is a u8Fixed8 gamma.
  Bytes gamma = grayProfile(curvTag({0x0233}));  // 2.19921875
  for (int v = 0; v < 256; v += 5) EXPECT_NEAR(convertGray(gamma, v), to8(srgbEncode(std::pow(v / 255.0, 563 / 256.0))), 1) << v;
  // a sampled table interpolates linearly between its entries.
  const std::vector<uint16_t> t = {0, 1000, 5000, 30000, 65535};
  Bytes sampled = grayProfile(curvTag(t));
  for (int v = 0; v < 256; v += 5) {
    double pos = v / 255.0 * 4;
    size_t i = std::min<size_t>(3, static_cast<size_t>(pos));
    double y = (t[i] + (t[i + 1] - t[i]) * (pos - static_cast<double>(i))) / 65535.0;
    EXPECT_NEAR(convertGray(sampled, v), to8(srgbEncode(y)), 1) << v;
  }
}

TEST(ColorCurves, SrgbParametricGrayIsRecognisedAsSrgb) {
  auto p = color::parseIcc(grayProfile(paraTag(3, {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045})));
  ASSERT_TRUE(p);
  auto t = color::Transform::create(*p);
  ASSERT_TRUE(t);
  EXPECT_TRUE(t->isSrgbEquivalent());
  auto g22 = color::Transform::create(*color::parseIcc(grayProfile(paraTag(0, {2.2}))));
  ASSERT_TRUE(g22);
  EXPECT_FALSE(g22->isSrgbEquivalent());
}

// --- Matrix/TRC, gray and lookup-table profiles ------------------------------------------------------------------------

TEST(ColorTransform, MatrixTrcWithSrgbPrimariesIsPerChannelCurve) {
  Bytes icc = rgbMatrixProfile(paraTag(0, {1.8}), kSrgbToXyz);
  for (int v = 0; v < 256; v += 17) {
    auto o = convert(icc, v, 255 - v, (v * 5) & 255);
    ASSERT_TRUE(o);
    EXPECT_NEAR((*o)[0], to8(srgbEncode(std::pow(v / 255.0, 1.8))), 1);
    EXPECT_NEAR((*o)[1], to8(srgbEncode(std::pow((255 - v) / 255.0, 1.8))), 1);
    EXPECT_NEAR((*o)[2], to8(srgbEncode(std::pow(((v * 5) & 255) / 255.0, 1.8))), 1);
  }
}

TEST(ColorTransform, DisplayP3StyleMatrixConvertsToSrgb) {
  const double p3[9] = {0.5151, 0.2920, 0.1571, 0.2412, 0.6922, 0.0666, -0.0011, 0.0419, 0.7841};  // Display P3 colorants (D50)
  Bytes icc = rgbMatrixProfile(paraTag(3, {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045}), p3);
  const int samples[][3] = {{200, 100, 50}, {255, 0, 0}, {0, 255, 0}, {10, 30, 245}, {128, 128, 128}, {255, 255, 255}, {0, 0, 0}};
  for (const auto& s : samples) {
    auto o = convert(icc, s[0], s[1], s[2]);
    ASSERT_TRUE(o);
    double lin[3], xyz[3], out[3];
    for (int i = 0; i < 3; ++i) lin[i] = srgbDecode(s[i] / 255.0);
    for (int i = 0; i < 3; ++i) xyz[i] = p3[i * 3] * lin[0] + p3[i * 3 + 1] * lin[1] + p3[i * 3 + 2] * lin[2];
    xyzToLinearSrgb(xyz, out);
    for (int c = 0; c < 3; ++c) EXPECT_NEAR((*o)[static_cast<size_t>(c)], to8(srgbEncode(out[c])), 1) << s[0] << "," << s[1] << "," << s[2] << " ch " << c;
  }
  EXPECT_EQ(*convert(icc, 200, 100, 50), (std::array<int, 3>{215, 93, 31}));  // what Chrome shows for this color
}

// lut16Type, XYZ PCS: a 2x2x2 CLUT that applies the sRGB colorant matrix to device values taken as linear.
TEST(ColorTransform, Lut16WithXyzPcs) {
  Bytes lut;
  putSig(lut, "mft2");
  put32(lut, 0);
  lut.insert(lut.end(), {3, 3, 2, 0});
  for (double m : {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0}) putFixed(lut, m);
  put16(lut, 2);
  put16(lut, 2);
  for (int c = 0; c < 3; ++c) { put16(lut, 0); put16(lut, 65535); }  // input tables: identity
  for (int r = 0; r < 2; ++r)
    for (int g = 0; g < 2; ++g)
      for (int b = 0; b < 2; ++b)
        for (int c = 0; c < 3; ++c) {
          double xyz = kSrgbToXyz[c * 3] * r + kSrgbToXyz[c * 3 + 1] * g + kSrgbToXyz[c * 3 + 2] * b;
          put16(lut, static_cast<uint32_t>(std::lround(xyz * 32768 / 65535 * 65535)));  // u1Fixed15 in a 16-bit entry
        }
  for (int c = 0; c < 3; ++c) { put16(lut, 0); put16(lut, 65535); }  // output tables: identity
  Bytes icc = iccProfile("RGB ", "XYZ ", {{"A2B0", lut}}, 2);
  for (int v : {0, 40, 128, 200, 255}) {
    auto o = convert(icc, v, 255 - v, v / 2);
    ASSERT_TRUE(o);
    EXPECT_NEAR((*o)[0], to8(srgbEncode(v / 255.0)), 1) << v;
    EXPECT_NEAR((*o)[1], to8(srgbEncode((255 - v) / 255.0)), 1) << v;
    EXPECT_NEAR((*o)[2], to8(srgbEncode((v / 2) / 255.0)), 1) << v;
  }
}

// lut8Type with Lab PCS: a 9^3 CLUT built from the sRGB colors it should reproduce.
TEST(ColorTransform, Lut8WithLabPcsRoundTripsSrgb) {
  const int g = 9;
  Bytes lut;
  putSig(lut, "mft1");
  put32(lut, 0);
  lut.insert(lut.end(), {3, 3, uint8_t(g), 0});
  for (double m : {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0}) putFixed(lut, m);
  for (int c = 0; c < 3; ++c)
    for (int i = 0; i < 256; ++i) lut.push_back(static_cast<uint8_t>(i));
  auto f = [](double t) { return t > 216.0 / 24389 ? std::cbrt(t) : (24389.0 / 27 * t + 16) / 116; };
  for (int r = 0; r < g; ++r)
    for (int gg = 0; gg < g; ++gg)
      for (int b = 0; b < g; ++b) {
        double lin[3] = {srgbDecode(r / 8.0), srgbDecode(gg / 8.0), srgbDecode(b / 8.0)}, xyz[3];
        for (int i = 0; i < 3; ++i) xyz[i] = kSrgbToXyz[i * 3] * lin[0] + kSrgbToXyz[i * 3 + 1] * lin[1] + kSrgbToXyz[i * 3 + 2] * lin[2];
        double fx = f(xyz[0] / 0.9642), fy = f(xyz[1]), fz = f(xyz[2] / 0.8249);
        double L = 116 * fy - 16, a = 500 * (fx - fy), bb = 200 * (fy - fz);
        lut.push_back(static_cast<uint8_t>(std::lround(L * 255 / 100)));
        lut.push_back(static_cast<uint8_t>(std::lround(a + 128)));
        lut.push_back(static_cast<uint8_t>(std::lround(bb + 128)));
      }
  for (int c = 0; c < 3; ++c)
    for (int i = 0; i < 256; ++i) lut.push_back(static_cast<uint8_t>(i));
  Bytes icc = iccProfile("RGB ", "Lab ", {{"A2B0", lut}}, 2);
  // Exactly on grid nodes the only error is the 8-bit Lab quantization.
  for (int node : {0, 2, 4, 6, 8}) {
    int v = static_cast<int>(std::lround(node * 255 / 8.0));
    auto o = convert(icc, v, v, v);
    ASSERT_TRUE(o);
    for (int c = 0; c < 3; ++c) EXPECT_NEAR((*o)[static_cast<size_t>(c)], v, 4) << node;
  }
  auto red = convert(icc, 255, 0, 0);
  ASSERT_TRUE(red);
  EXPECT_NEAR((*red)[0], 255, 4);
  EXPECT_NEAR((*red)[1], 0, 6);
  EXPECT_NEAR((*red)[2], 0, 6);
}

// lutAToBType without a CLUT: M curves (gamma 2.2), a 3x3 matrix to XYZ, identity B curves.
TEST(ColorTransform, MabMatrixStage) {
  Bytes lut;
  putSig(lut, "mAB ");
  put32(lut, 0);
  lut.insert(lut.end(), {3, 3, 0, 0});
  const uint32_t offB = 32, offMatrix = offB + 3 * 12, offM = offMatrix + 48;
  put32(lut, offB);
  put32(lut, offMatrix);
  put32(lut, offM);
  put32(lut, 0);
  put32(lut, 0);
  for (int c = 0; c < 3; ++c) {
    Bytes b = curvTag({});
    lut.insert(lut.end(), b.begin(), b.end());
  }
  for (int i = 0; i < 9; ++i) putFixed(lut, kSrgbToXyz[i] * 32768 / 65535);  // PCS XYZ is encoded as value * 32768/65535
  for (int i = 0; i < 3; ++i) putFixed(lut, 0);
  for (int c = 0; c < 3; ++c) {
    Bytes p = paraTag(0, {2.2});
    lut.insert(lut.end(), p.begin(), p.end());
  }
  Bytes icc = iccProfile("RGB ", "XYZ ", {{"A2B0", lut}});
  for (int v : {0, 30, 100, 180, 255}) {
    auto o = convert(icc, v, 255 - v, 128);
    ASSERT_TRUE(o);
    EXPECT_NEAR((*o)[0], to8(srgbEncode(std::pow(v / 255.0, 2.2))), 1) << v;
    EXPECT_NEAR((*o)[1], to8(srgbEncode(std::pow((255 - v) / 255.0, 2.2))), 1) << v;
    EXPECT_NEAR((*o)[2], to8(srgbEncode(std::pow(128 / 255.0, 2.2))), 1) << v;
  }
}

// A CMYK lut8 with Lab PCS: L falls with ink, a/b follow M and Y. Ink arrives inverted (255 = none) with K folded in.
TEST(ColorTransform, CmykLutFoldsKIntoCmyLikeChrome) {
  const int g = 3;
  Bytes lut;
  putSig(lut, "mft1");
  put32(lut, 0);
  lut.insert(lut.end(), {4, 3, uint8_t(g), 0});
  for (double m : {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0}) putFixed(lut, m);
  for (int c = 0; c < 4; ++c)
    for (int i = 0; i < 256; ++i) lut.push_back(static_cast<uint8_t>(i));
  auto lab = [](double c, double m, double y, double k, double out[3]) {
    out[0] = 100 * (1 - k) * (1 - 0.4 * (c + m + y) / 3);
    out[1] = 40 * (m - c);
    out[2] = 40 * (y - c);
  };
  for (int c = 0; c < g; ++c)
    for (int m = 0; m < g; ++m)
      for (int y = 0; y < g; ++y)
        for (int k = 0; k < g; ++k) {
          double o[3];
          lab(c / 2.0, m / 2.0, y / 2.0, k / 2.0, o);
          lut.push_back(static_cast<uint8_t>(std::lround(o[0] * 255 / 100)));
          lut.push_back(static_cast<uint8_t>(std::lround(o[1] + 128)));
          lut.push_back(static_cast<uint8_t>(std::lround(o[2] + 128)));
        }
  for (int c = 0; c < 3; ++c)
    for (int i = 0; i < 256; ++i) lut.push_back(static_cast<uint8_t>(i));
  auto profile = color::parseIcc(iccProfile("CMYK", "Lab ", {{"A2B0", lut}}, 2));
  ASSERT_TRUE(profile);
  EXPECT_EQ(static_cast<int>(profile->space), static_cast<int>(Space::Cmyk));
  auto t = color::Transform::create(*profile);
  ASSERT_TRUE(t);
  auto run = [&](int c, int m, int y, int k) {
    uint8_t in[4] = {uint8_t(c), uint8_t(m), uint8_t(y), uint8_t(k)}, out[4];
    t->convertCmyk(in, 1, out);
    EXPECT_EQ(out[3], 255);
    return std::array<int, 3>{out[0], out[1], out[2]};
  };
  EXPECT_EQ(run(255, 255, 255, 255), (std::array<int, 3>{255, 255, 255}));  // no ink: Lab (100, 0, 0)
  // K stored as 0 means full black ink: the result no longer depends on CMY (the fold multiplies them by 0), and is
  // the lookup of CMY ink 1, K 0, i.e. the same as stored (0, 0, 0, 255).
  EXPECT_EQ(run(10, 200, 90, 0), run(255, 0, 0, 0));
  EXPECT_EQ(run(10, 200, 90, 0), run(0, 0, 0, 255));
  // Reference lookup: multilinear in the lattice, then Lab -> XYZ -> sRGB, for ink (0.5, 0.25, 0.75), K folded out.
  const int c = 127, m = 191, y = 63, k = 200;  // stored samples
  double ink[3] = {1 - (c * k / 255) / 255.0, 1 - (m * k / 255) / 255.0, 1 - (y * k / 255) / 255.0}, L[3] = {0, 0, 0};
  for (int corner = 0; corner < 8; ++corner) {
    double w = 1, o[3], at[3];
    for (int d = 0; d < 3; ++d) {
      double pos = ink[d] * 2;
      int i0 = std::min(1, static_cast<int>(pos));
      bool hi = (corner >> d) & 1;
      w *= hi ? pos - i0 : 1 - (pos - i0);
      at[d] = (i0 + (hi ? 1 : 0)) / 2.0;
    }
    lab(at[0], at[1], at[2], 0, o);
    for (int i = 0; i < 3; ++i) L[i] += w * o[i];
  }
  double fy = (L[0] + 16) / 116, fx = fy + L[1] / 500, fz = fy - L[2] / 200;
  auto inv = [](double t) { return t > 6.0 / 29 ? t * t * t : 3 * (6.0 / 29) * (6.0 / 29) * (t - 4.0 / 29); };
  double xyz[3] = {0.9642 * inv(fx), inv(fy), 0.8249 * inv(fz)}, rgb[3];
  xyzToLinearSrgb(xyz, rgb);
  auto got = run(c, m, y, k);
  for (int i = 0; i < 3; ++i) EXPECT_NEAR(got[static_cast<size_t>(i)], to8(srgbEncode(rgb[i])), 3) << i;
}

// --- Chromaticities and code points (PNG gAMA/cHRM/cICP building blocks) ---------------------------------------------

TEST(ColorTransform, ChromaticitiesValidity) {
  using color::Chromaticities;
  EXPECT_TRUE(color::chromaticitiesValid({0.3127, 0.3290, 0.64, 0.33, 0.30, 0.60, 0.15, 0.06}));
  EXPECT_FALSE(color::chromaticitiesValid({0.3127, 0.0, 0.64, 0.33, 0.30, 0.60, 0.15, 0.06}));   // y = 0
  EXPECT_FALSE(color::chromaticitiesValid({0.3127, 0.3290, 0.64, 0.33, 0.64, 0.33, 0.64, 0.33}));  // collinear
  EXPECT_FALSE(color::chromaticitiesValid({0.3127, 0.3290, 0.9, 0.5, 0.30, 0.60, 0.15, 0.06}));     // x + y > 1
  EXPECT_TRUE(color::profileFromCicp(9, 14));
  EXPECT_FALSE(color::profileFromCicp(2, 13));   // unspecified primaries
  EXPECT_FALSE(color::profileFromCicp(1, 16));   // PQ is not handled
  auto srgb = color::profileFromCicp(1, 13);
  ASSERT_TRUE(srgb);
  EXPECT_TRUE(color::Transform::create(*srgb)->isSrgbEquivalent());
}

// --- PNG precedence (every expectation is what Chrome shows for the same file) ------------------------------------------

TEST(PngColor, GammaOnlyChangesTheTransferFunction) {
  expectGrayRamp(grayRamp({gama(100000)}), {0, 13, 22, 38, 56, 79, 122, 168, 188, 229, 255}, "gAMA 1.0");
  expectGrayRamp(grayRamp({gama(35000)}), {0, 0, 0, 0, 0, 2, 25, 74, 104, 187, 255}, "gAMA 0.35");
  expectGrayRamp(grayRamp({gama(70000)}), {0, 1, 3, 12, 25, 45, 88, 140, 164, 219, 255}, "gAMA 0.7");
  expectGrayRamp(grayRamp({gama(250000)}), {0, 93, 106, 126, 143, 162, 191, 216, 226, 244, 255}, "gAMA 2.5");
  // RGB images use the same curve with sRGB primaries.
  auto bm = decoded(rgbRamp({gama(100000)}));
  ASSERT_TRUE(bm);
  EXPECT_EQ(pixel(*bm, 10), (std::array<int, 3>{56, 96, 251}));
  EXPECT_EQ(pixel(*bm, 100), (std::array<int, 3>{168, 115, 205}));
}

TEST(PngColor, GammaNearSrgbIsTreatedAsSrgb) {
  // Chrome treats gAMA within 5% of 1/2.2 as sRGB: 43182..47727 are untouched, 43181 and 47728 are converted.
  const int identity[11] = {0, 1, 2, 5, 10, 20, 50, 100, 128, 200, 255};
  for (uint32_t g : {43182u, 45000u, 45455u, 47727u}) expectGrayRamp(grayRamp({gama(g)}), identity, "near sRGB");
  auto low = decoded(grayRamp({gama(43181)}));
  auto high = decoded(grayRamp({gama(47728)}));
  ASSERT_TRUE(low && high);
  EXPECT_NEAR(pixel(*low, 100)[0], 95, 1);
  EXPECT_NEAR(pixel(*high, 100)[0], 105, 1);
  // With cHRM the gamma is used as is: gAMA 0.45455 with sRGB primaries is a pure 2.2 power.
  const uint32_t srgbPrimaries[8] = {31270, 32900, 64000, 33000, 30000, 60000, 15000, 6000};
  expectGrayRamp(grayRamp({gama(45455), chrm(srgbPrimaries)}), {0, 0, 0, 1, 3, 12, 46, 100, 129, 201, 255}, "gAMA+cHRM");
}

TEST(PngColor, ChromaticitiesNeedGamma) {
  const uint32_t p3[8] = {31270, 32900, 68000, 32000, 26500, 69000, 15000, 6000};
  auto alone = decoded(rgbRamp({chrm(p3)}));
  ASSERT_TRUE(alone);
  EXPECT_EQ(pixel(*alone, 10), (std::array<int, 3>{10, 30, 245}));  // cHRM alone is ignored
  auto both = decoded(rgbRamp({gama(100000), chrm(p3)}));
  ASSERT_TRUE(both);
  auto px = pixel(*both, 10);
  EXPECT_NEAR(px[0], 40, 2);
  EXPECT_NEAR(px[1], 98, 2);
  EXPECT_NEAR(px[2], 255, 2);
  EXPECT_NEAR(pixel(*both, 200)[0], 241, 2);
  // gAMA 0 and an invalid cHRM (y = 0) are ignored.
  const uint32_t bad[8] = {31270, 0, 64000, 33000, 30000, 60000, 15000, 6000};
  const int identity[11] = {0, 1, 2, 5, 10, 20, 50, 100, 128, 200, 255};
  expectGrayRamp(grayRamp({gama(0)}), identity, "gAMA 0");
  expectGrayRamp(grayRamp({gama(45455), chrm(bad)}), identity, "invalid cHRM falls back to gAMA only");
}

TEST(PngColor, SrgbChunkOverridesGammaAndChromaticities) {
  const int identity[11] = {0, 1, 2, 5, 10, 20, 50, 100, 128, 200, 255};
  expectGrayRamp(grayRamp({{"sRGB", {0}}, gama(100000)}), identity, "sRGB + gAMA");
  Bytes profile = grayProfile(paraTag(0, {1.0}));
  expectGrayRamp(grayRamp({{"sRGB", {0}}, iccp(profile)}), identity, "sRGB + iCCP");
}

TEST(PngColor, CicpBeatsEverythingAndNeedsFullRangeRgb) {
  // BT.2020 primaries, BT.709/2020 transfer (Chrome shows it as a pure 2.4 power): gray 32 -> 20, 128 -> 121.
  auto gray = decoded(makePng(2, 1, 2, {32, 32, 32, 128, 128, 128}, {cicp(9, 14, 0, 1)}));
  ASSERT_TRUE(gray);
  EXPECT_NEAR(pixel(*gray, 0)[0], 20, 1);
  EXPECT_NEAR(pixel(*gray, 1)[0], 121, 1);
  auto orange = decoded(makePng(1, 1, 2, {200, 100, 50}, {cicp(9, 14, 0, 1)}));
  ASSERT_TRUE(orange);
  EXPECT_EQ(pixel(*orange, 0), (std::array<int, 3>{239, 63, 5}));
  // It outranks sRGB, gAMA and iCCP.
  for (const std::vector<PngChunk>& extra : {std::vector<PngChunk>{{"sRGB", {0}}}, std::vector<PngChunk>{gama(100000)},
                                             std::vector<PngChunk>{iccp(grayProfile(paraTag(0, {1.0})))}}) {
    std::vector<PngChunk> chunks = extra;
    chunks.push_back(cicp(9, 14, 0, 1));
    auto bm = decoded(makePng(1, 1, 2, {200, 100, 50}, chunks));
    ASSERT_TRUE(bm);
    EXPECT_EQ(pixel(*bm, 0), (std::array<int, 3>{239, 63, 5}));
  }
  // sRGB primaries and transfer: no change. Limited range, a non-RGB matrix and unsupported code points are ignored.
  auto same = decoded(makePng(1, 1, 2, {200, 100, 50}, {cicp(1, 13, 0, 1)}));
  ASSERT_TRUE(same);
  EXPECT_EQ(pixel(*same, 0), (std::array<int, 3>{200, 100, 50}));
  for (PngChunk c : {cicp(9, 14, 0, 0), cicp(9, 14, 1, 1), cicp(2, 14, 0, 1), cicp(9, 2, 0, 1), cicp(9, 16, 0, 1)}) {
    auto bm = decoded(makePng(1, 1, 2, {200, 100, 50}, {c}));
    ASSERT_TRUE(bm);
    EXPECT_EQ(pixel(*bm, 0), (std::array<int, 3>{200, 100, 50}));
  }
  // Ignored cICP leaves the next source in line: gAMA.
  auto fallback = decoded(makePng(1, 1, 2, {200, 100, 50}, {cicp(9, 14, 0, 0), gama(100000)}));
  ASSERT_TRUE(fallback);
  EXPECT_NE(pixel(*fallback, 0), (std::array<int, 3>{200, 100, 50}));
}

TEST(PngColor, IccProfileBeatsGammaAndMustMatchTheImage) {
  Bytes gray18 = grayProfile(paraTag(0, {1.8}));
  Bytes rgb18 = rgbMatrixProfile(paraTag(0, {1.8}), kSrgbToXyz);
  auto bm = decoded(rgbRamp({gama(100000), iccp(rgb18)}));
  ASSERT_TRUE(bm);
  EXPECT_NEAR(pixel(*bm, 100)[0], to8(srgbEncode(std::pow(100 / 255.0, 1.8))), 1);  // not the gAMA 1.0 result (168)
  // A profile of the wrong color space is unusable, so gAMA decides.
  auto mismatch = decoded(rgbRamp({gama(100000), iccp(gray18)}));
  ASSERT_TRUE(mismatch);
  EXPECT_EQ(pixel(*mismatch, 100)[0], pixel(*decoded(rgbRamp({gama(100000)})), 100)[0]);
  auto grayImage = decoded(grayRamp({gama(100000), iccp(rgb18)}));
  ASSERT_TRUE(grayImage);
  EXPECT_NEAR(pixel(*grayImage, 100)[0], 168, 1);
  // A gray profile applies to a gray image.
  auto ok = decoded(grayRamp({iccp(gray18)}));
  ASSERT_TRUE(ok);
  EXPECT_NEAR(pixel(*ok, 100)[0], to8(srgbEncode(std::pow(100 / 255.0, 1.8))), 1);
  // Garbage in iCCP: ignored (gAMA decides); a truncated zlib stream too.
  auto garbage = decoded(rgbRamp({gama(100000), {"iCCP", {'x', 0, 0, 1, 2, 3, 4, 5}}}));
  ASSERT_TRUE(garbage);
  EXPECT_EQ(pixel(*garbage, 100)[0], pixel(*decoded(rgbRamp({gama(100000)})), 100)[0]);
  // An sRGB-equivalent profile changes nothing.
  Bytes srgbLike = rgbMatrixProfile(paraTag(3, {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045}), kSrgbToXyz);
  auto same = decoded(rgbRamp({iccp(srgbLike)}));
  ASSERT_TRUE(same);
  EXPECT_EQ(pixel(*same, 77), (std::array<int, 3>{77, 231, 178}));
}

TEST(PngColor, PaletteAlphaAndSixteenBitSourcesAreConverted) {
  // Palette with tRNS: color converted (gAMA 1.0), alpha untouched.
  Bytes plte = {0, 0, 0, 100, 100, 100, 255, 255, 255};
  auto png = makePng(3, 1, 3, {0, 1, 2}, {gama(100000), {"PLTE", plte}, {"tRNS", {255, 128, 7}}});
  auto bm = decoded(png);
  ASSERT_TRUE(bm);
  EXPECT_NEAR(pixel(*bm, 1)[0], 168, 1);
  EXPECT_EQ(bm->row(0)[3], 255);
  EXPECT_EQ(bm->row(0)[7], 128);
  EXPECT_EQ(bm->row(0)[11], 7);
  // RGBA keeps alpha as straight alpha.
  auto rgba = decoded(makePng(1, 1, 6, {100, 100, 100, 99}, {gama(100000)}));
  ASSERT_TRUE(rgba);
  EXPECT_NEAR(pixel(*rgba, 0)[0], 168, 1);
  EXPECT_EQ(rgba->row(0)[3], 99);
}

TEST(PngColor, PngSuiteSubsetMatchesChrome) {
  int checked = 0;
  for (const auto& e : std::filesystem::directory_iterator(imagesDir() + "/icc/expected")) {
    std::string name = e.path().stem().string();
    if (name.rfind("pngsuite_", 0) != 0) continue;
    Bytes png = readFile(imagesDir() + "/pngsuite/" + name.substr(9) + ".png");
    auto got = decoded(png);
    auto want = expectedPng(name);
    ASSERT_TRUE(got && want) << name;
    Diff d = compareToExpected(*got, *want);
    ASSERT_TRUE(d.sameSize) << name;
    EXPECT_LE(d.mean, 0.3) << name;
    EXPECT_LE(d.max, 2) << name;
    ++checked;
  }
  EXPECT_GE(checked, 30);
}

// --- Fixtures tagged with real profiles ---------------------------------------------------------------------------------

TEST(IccFixtures, EveryFixtureMatchesChrome) {
  int checked = 0;
  for (const auto& e : std::filesystem::directory_iterator(imagesDir() + "/icc")) {
    std::string ext = e.path().extension().string();
    if (ext != ".png" && ext != ".jpg" && ext != ".webp") continue;
    std::string name = e.path().filename().string();
    auto got = decoded(readFile(e.path().string()));
    auto want = expectedPng(std::regex_replace(name, std::regex("\\."), "_"));
    ASSERT_TRUE(got && want) << name;
    Diff d = compareToExpected(*got, *want);
    ASSERT_TRUE(d.sameSize) << name;
    EXPECT_LE(d.mean, 0.1) << name;
    EXPECT_LE(d.max, 2) << name;
    ++checked;
  }
  EXPECT_GE(checked, 20);
}

TEST(IccFixtures, ProfilesActuallyChangeThePixels) {
  // Guards the test above against a decoder that ignores the profile: the tagged images differ from the raw samples.
  auto strip = [](const Bytes& jpeg) { return withApp2(jpeg, {}); };
  for (const char* name : {"p3", "adobergb", "romm", "itu2020", "gray18"}) {
    Bytes jpeg = readFile(imagesDir() + std::string("/icc/") + name + ".jpg");
    auto tagged = decoded(jpeg), raw = decoded(strip(jpeg));
    ASSERT_TRUE(tagged && raw) << name;
    Diff d = compareToExpected(*tagged, *raw);
    EXPECT_GE(d.max, 7) << name;
  }
  // The CMYK profile replaces the naive formula.
  Bytes cmyk = readFile(imagesDir() + "/icc/cmyk.jpg");
  EXPECT_GT(compareToExpected(*decoded(cmyk), *decoded(withApp2(cmyk, {}))).max, 6);
  // sRGB-tagged files are bit-identical to untagged ones (sRGB chunk / equivalent profile); so is a gray profile whose
  // curve is the sRGB one (Apple's "Generic Gray Gamma 2.2 Profile" carries an sRGB-shaped table).
  for (const char* name : {"srgb", "gray22"}) {
    Bytes jpeg = readFile(imagesDir() + std::string("/icc/") + name + ".jpg");
    ASSERT_TRUE(decoded(jpeg));
    EXPECT_TRUE(sameBitmap(*decoded(jpeg), *decoded(withApp2(jpeg, {})))) << name;
  }
}

TEST(IccFixtures, CmykLatticeMatchesChromeOnEveryInkCombination) {
  // 256 flat blocks of exactly known ink (C, M, Y, K in {0, 1/3, 2/3, 1}) through the Generic CMYK profile.
  auto got = decoded(readFile(imagesDir() + "/icc/cmyk_lattice.jpg"));
  auto want = expectedPng("cmyk_lattice_jpg");
  ASSERT_TRUE(got && want);
  Diff d = compareToExpected(*got, *want);
  ASSERT_TRUE(d.sameSize);
  EXPECT_LE(d.mean, 0.1);
  EXPECT_LE(d.max, 2);
}

// --- JPEG APP2 assembly ----------------------------------------------------------------------------------------------

TEST(JpegIcc, MultiChunkProfilesAssembleInAnyOrder) {
  for (const char* name : {"p3", "cmyk"}) {
    Bytes jpeg = readFile(imagesDir() + std::string("/icc/") + name + ".jpg");
    Bytes profile = jpegProfile(jpeg);
    ASSERT_GT(profile.size(), 100u) << name;
    auto whole = decoded(jpeg);
    ASSERT_TRUE(whole);
    for (int parts : {2, 3, 7}) {
      std::vector<App2> chunks = split(profile, parts);
      auto inOrder = decoded(withApp2(jpeg, chunks));
      ASSERT_TRUE(inOrder) << name;
      EXPECT_TRUE(sameBitmap(*inOrder, *whole)) << name << " in " << parts << " chunks";
      std::reverse(chunks.begin(), chunks.end());
      auto reversed = decoded(withApp2(jpeg, chunks));
      ASSERT_TRUE(reversed) << name;
      EXPECT_TRUE(sameBitmap(*reversed, *whole)) << name << " reversed";
      std::rotate(chunks.begin(), chunks.begin() + 1, chunks.end());
      EXPECT_TRUE(sameBitmap(*decoded(withApp2(jpeg, chunks)), *whole)) << name << " rotated";
    }
  }
}

TEST(JpegIcc, BrokenChunkSetsAreIgnoredWholesale) {
  // libjpeg's iccjpeg.c (Chrome's reader) rejects the whole profile when a chunk is missing, duplicated, out of range
  // or disagrees about the count; the image then decodes as untagged.
  Bytes jpeg = readFile(imagesDir() + "/icc/p3.jpg");
  Bytes profile = jpegProfile(jpeg);
  auto untagged = decoded(withApp2(jpeg, {}));
  auto tagged = decoded(jpeg);
  ASSERT_TRUE(untagged && tagged);
  ASSERT_FALSE(sameBitmap(*untagged, *tagged));
  std::vector<App2> good = split(profile, 3);
  auto expectUntagged = [&](std::vector<App2> chunks, const char* what) {
    auto bm = decoded(withApp2(jpeg, chunks));
    ASSERT_TRUE(bm) << what;
    EXPECT_TRUE(sameBitmap(*bm, *untagged)) << what;
  };
  expectUntagged({good[0], good[2]}, "missing chunk 2");
  expectUntagged({good[0], good[1]}, "chunk 3 of 3 missing");
  std::vector<App2> dup = good;
  dup.push_back(good[1]);
  expectUntagged(dup, "duplicate sequence number");
  std::vector<App2> wrongCount = good;
  wrongCount[1].count = 4;
  expectUntagged(wrongCount, "inconsistent chunk count");
  std::vector<App2> zeroSeq = good;
  zeroSeq[0].seq = 0;
  expectUntagged(zeroSeq, "sequence number 0");
  std::vector<App2> beyond = good;
  beyond[2].seq = 4;
  expectUntagged(beyond, "sequence number above the count");
  // A profile cut short (header size larger than the data) is unusable.
  Bytes cut(profile.begin(), profile.begin() + static_cast<long>(profile.size() - 20));
  expectUntagged(split(cut, 1), "truncated profile");
  // Color space must match the image: an RGB profile on a gray JPEG and a gray profile on an RGB JPEG are ignored.
  Bytes grayJpeg = readFile(imagesDir() + "/icc/gray18.jpg");
  auto grayPlain = decoded(withApp2(grayJpeg, {}));
  auto grayWithRgb = decoded(withApp2(grayJpeg, split(profile, 1)));
  ASSERT_TRUE(grayPlain && grayWithRgb);
  EXPECT_TRUE(sameBitmap(*grayPlain, *grayWithRgb));
  Bytes grayProf = jpegProfile(grayJpeg);
  EXPECT_TRUE(sameBitmap(*decoded(withApp2(jpeg, split(grayProf, 1))), *untagged));
  EXPECT_TRUE(sameBitmap(*decoded(withApp2(jpeg, split(jpegProfile(readFile(imagesDir() + "/icc/cmyk.jpg")), 1))), *untagged));
}

// --- WebP ICCP -----------------------------------------------------------------------------------------------------------

TEST(WebpIcc, IccpIsHonoredOnlyWithTheVp8xFlag) {
  for (const char* name : {"p3_lossless", "adobergb_lossy"}) {
    Bytes webp = readFile(imagesDir() + std::string("/icc/") + name + ".webp");
    auto tagged = decoded(webp);
    ASSERT_TRUE(tagged) << name;
    // VP8X chunk payload starts at byte 20 of the file; bit 0x20 is the ICC flag.
    ASSERT_EQ(std::memcmp(&webp[12], "VP8X", 4), 0);
    ASSERT_NE(webp[20] & 0x20, 0);
    Bytes noFlag = webp;
    noFlag[20] &= static_cast<uint8_t>(~0x20);
    auto untagged = decoded(noFlag);
    ASSERT_TRUE(untagged) << name;
    EXPECT_FALSE(sameBitmap(*tagged, *untagged)) << name;
  }
}

// --- Malformed and hostile profiles ---------------------------------------------------------------------------------------

TEST(IccHostile, OversizedAndInconsistentFieldsAreRejected) {
  Bytes base = iccProfile("RGB ", "XYZ ", {{"rTRC", curvTag({0, 65535})}});
  EXPECT_FALSE(color::parseIcc(base));  // no usable model
  EXPECT_FALSE(color::parseIcc({}));
  Bytes tooManyTags = base;
  tooManyTags[128] = tooManyTags[129] = tooManyTags[130] = tooManyTags[131] = 0xFF;
  EXPECT_FALSE(color::parseIcc(tooManyTags));
  Bytes sizeLie = rgbMatrixProfile(paraTag(0, {2.2}), kSrgbToXyz);
  ASSERT_TRUE(color::parseIcc(sizeLie));
  sizeLie[3] += 8;  // header size larger than the data
  EXPECT_FALSE(color::parseIcc(sizeLie));
  Bytes noSignature = rgbMatrixProfile(paraTag(0, {2.2}), kSrgbToXyz);
  noSignature[36] = 'x';
  EXPECT_FALSE(color::parseIcc(noSignature));
  // A curve claiming 4 billion entries; a CLUT claiming 255^4 grid points.
  Bytes hugeCurve = {'c', 'u', 'r', 'v', 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF};
  EXPECT_FALSE(color::parseIcc(grayProfile(hugeCurve)));
  Bytes lut;
  putSig(lut, "mft1");
  put32(lut, 0);
  lut.insert(lut.end(), {4, 3, 255, 0});
  lut.resize(48 + 4 * 256 + 100, 0);
  EXPECT_FALSE(color::parseIcc(iccProfile("CMYK", "Lab ", {{"A2B0", lut}}, 2)));
  // Tag offsets pointing outside the profile.
  Bytes badOffset = rgbMatrixProfile(paraTag(0, {2.2}), kSrgbToXyz);
  for (int i = 0; i < 4; ++i) badOffset[136 + static_cast<size_t>(i)] = 0xFF;  // first tag's offset
  EXPECT_FALSE(color::parseIcc(badOffset));
  // Parametric curves with non-finite or decreasing parameters.
  EXPECT_FALSE(color::parseIcc(grayProfile(paraTag(1, {2.0, 0.0, 0.1}))));   // a = 0 (divides by zero)
  EXPECT_FALSE(color::parseIcc(grayProfile(paraTag(3, {2.0, -1.0, 0.0, 0.1, 0.1}))));  // decreasing
}

TEST(IccHostile, RandomCorruptionNeverCrashesAndStaysBounded) {
  std::vector<Bytes> seeds;
  for (const char* name : {"p3", "adobergb", "gray22", "cmyk"}) seeds.push_back(jpegProfile(readFile(imagesDir() + std::string("/icc/") + name + ".jpg")));
  seeds.push_back(rgbMatrixProfile(paraTag(3, {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045}), kSrgbToXyz));
  // A lut16 and a lutAToB profile as extra shapes.
  {
    Bytes lut;
    putSig(lut, "mft2");
    put32(lut, 0);
    lut.insert(lut.end(), {3, 3, 2, 0});
    for (double m : {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0}) putFixed(lut, m);
    put16(lut, 2);
    put16(lut, 2);
    for (int c = 0; c < 3; ++c) { put16(lut, 0); put16(lut, 65535); }
    for (int i = 0; i < 24; ++i) put16(lut, static_cast<uint32_t>(i * 2000));
    for (int c = 0; c < 3; ++c) { put16(lut, 0); put16(lut, 65535); }
    seeds.push_back(iccProfile("RGB ", "XYZ ", {{"A2B0", lut}}, 2));
    Bytes mab;
    putSig(mab, "mAB ");
    put32(mab, 0);
    mab.insert(mab.end(), {3, 3, 0, 0});
    put32(mab, 32);
    put32(mab, 68);
    put32(mab, 116);
    put32(mab, 0);
    put32(mab, 0);
    for (int c = 0; c < 3; ++c) { Bytes b = curvTag({}); mab.insert(mab.end(), b.begin(), b.end()); }
    for (int i = 0; i < 12; ++i) putFixed(mab, i % 4 == 0 ? 0.5 : 0);
    for (int c = 0; c < 3; ++c) { Bytes p = paraTag(0, {2.2}); mab.insert(mab.end(), p.begin(), p.end()); }
    seeds.push_back(iccProfile("RGB ", "XYZ ", {{"A2B0", mab}}));
  }
  std::mt19937 rng(12345);
  size_t parsed = 0, total = 0;
  uint8_t rgba[16 * 4], cmykOut[16 * 4], cmyk[16 * 4];
  for (size_t i = 0; i < sizeof rgba; ++i) rgba[i] = cmyk[i] = static_cast<uint8_t>(rng());
  for (const Bytes& seed : seeds) {
    for (int iter = 0; iter < 400; ++iter) {
      Bytes p = seed;
      switch (rng() % 4) {
        case 0:  // flip a few bytes anywhere
          for (int k = 0, n = 1 + static_cast<int>(rng() % 6); k < n; ++k) p[rng() % p.size()] = static_cast<uint8_t>(rng());
          break;
        case 1:  // truncate
          p.resize(rng() % p.size());
          break;
        case 2: {  // extreme 32-bit field inside the header, tag table or the first 2 KB of tag data
          static const uint32_t v[] = {0xFFFFFFFFu, 0x7FFFFFFFu, 0x80000000u, 0, 1, 0x10000u, 0xFFFFFFF0u};
          size_t at = (rng() % std::min<size_t>(p.size(), 2048)) & ~size_t{3};
          if (at + 4 <= p.size()) {
            uint32_t value = v[rng() % 7];
            for (int s = 0; s < 4; ++s) p[at + static_cast<size_t>(s)] = static_cast<uint8_t>(value >> (24 - 8 * s));
          }
          break;
        }
        default:  // overwrite a run with random bytes
          for (size_t at = rng() % p.size(), n = rng() % 64; n-- && at < p.size(); ++at) p[at] = static_cast<uint8_t>(rng());
          break;
      }
      ++total;
      auto profile = color::parseIcc(p);
      if (!profile) continue;
      ++parsed;
      auto t = color::Transform::create(*profile);
      if (!t) continue;
      if (t->space() == Space::Cmyk) t->convertCmyk(cmyk, 16, cmykOut);
      else t->convertRgba(rgba, 16);
    }
  }
  EXPECT_GT(parsed, total / 10);  // the corruption is not so heavy that nothing is exercised
}

TEST(IccHostile, CorruptedProfilesInsideImagesDecodeAsUntaggedOrTagged) {
  std::mt19937 rng(777);
  for (const char* name : {"p3.jpg", "cmyk.jpg", "p3.png", "p3_lossless.webp"}) {
    Bytes file = readFile(imagesDir() + std::string("/icc/") + name);
    for (int iter = 0; iter < 60; ++iter) {
      Bytes f = file;
      // Corrupt bytes inside the first 700 bytes, where the profile header and tag table live.
      for (int k = 0, n = 1 + static_cast<int>(rng() % 5); k < n; ++k) f[40 + rng() % std::min<size_t>(f.size() - 40, 660)] = static_cast<uint8_t>(rng());
      auto img = decodeImage(f);
      if (img) {
        auto bm = img->frameAt(0);
        EXPECT_TRUE(bm && bm->width() > 0);
      }
    }
  }
}

// --- Speed ---------------------------------------------------------------------------------------------------------------

TEST(ColorPerformance, TwelveMegapixelDisplayP3ConvertsInUnderASecond) {
  const double p3[9] = {0.5151, 0.2920, 0.1571, 0.2412, 0.6922, 0.0666, -0.0011, 0.0419, 0.7841};
  auto profile = color::parseIcc(rgbMatrixProfile(paraTag(3, {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045}), p3));
  ASSERT_TRUE(profile);
  auto t = color::Transform::create(*profile);
  ASSERT_TRUE(t);
  const size_t pixels = size_t{4000} * 3000;
  Bytes buf(pixels * 4);
  std::mt19937 rng(1);
  for (size_t i = 0; i < buf.size(); i += 4) {
    uint32_t r = static_cast<uint32_t>(rng());
    buf[i] = static_cast<uint8_t>(r);
    buf[i + 1] = static_cast<uint8_t>(r >> 8);
    buf[i + 2] = static_cast<uint8_t>(r >> 16);
    buf[i + 3] = 255;
  }
  auto start = std::chrono::steady_clock::now();
  t->convertRgba(buf.data(), pixels);
  double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
#ifdef NDEBUG
  EXPECT_LT(ms, 1000.0);
#endif
  EXPECT_GE(ms, 0.0);
  // An sRGB-equivalent profile is skipped: the transform object says so and convertRgba does nothing.
  auto srgb = color::Transform::create(*color::parseIcc(rgbMatrixProfile(paraTag(3, {2.4, 1 / 1.055, 0.055 / 1.055, 1 / 12.92, 0.04045}), kSrgbToXyz)));
  ASSERT_TRUE(srgb);
  EXPECT_TRUE(srgb->isSrgbEquivalent());
  Bytes copy(buf.begin(), buf.begin() + 4096);
  srgb->convertRgba(copy.data(), 1024);
  EXPECT_TRUE(std::equal(copy.begin(), copy.end(), buf.begin()));
}
