// Tests for fonts-containers-color: WOFF 1.0, WOFF 2.0 (incl. transformed glyf/hmtx and collections), CPAL/COLR v0/v1,
// sbix and CBDT/CBLC bitmap strikes, SVG-in-OpenType documents.
//
// Oracles: tests/data/fonts/geist-latin.woff2 was written by Google's woff2 encoder; geist-latin.expected.txt holds table
// and glyph digests computed by fontTools' independent WOFF2 decoder (tests/data/fonts/make_fonts.py). colr-test.chrome.png
// is Chrome 155's rendering of colr-test.ttf (tests/data/fonts/colr-test.html through tools/chrome/chrome_ref.mjs).
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "canvas.h"
#include "codec/image_decoder.h"
#include "codec/inflate.h"
#include "codec/png.h"
#include "fonts/font_data.h"
#include "fonts/opentype/bitmap_glyphs.h"
#include "fonts/opentype/color.h"
#include "fonts/opentype/svg_glyphs.h"
#include "fonts/opentype/woff.h"
#include "fonts/opentype/woff2.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"

using namespace web;
using namespace web::fonts;
using namespace web::fonts::opentype;

// The framework's ASSERT_* only mark a test as failed; these also return from the (void) test body, so a missing fixture
// stops the test instead of dereferencing null.
namespace {
struct Voidify {
  void operator&(const web::testing::FailureStream&) const {}
};
}  // namespace
#define REQUIRE_TRUE(c) \
  if (static_cast<bool>(c)) \
    ;                       \
  else                      \
    return Voidify() & WEB_TEST_FAIL_(true, std::string("Expected " #c " to be true"))
#define REQUIRE_FALSE(c) \
  if (!static_cast<bool>(c)) \
    ;                        \
  else                       \
    return Voidify() & WEB_TEST_FAIL_(true, std::string("Expected " #c " to be false"))
#define WEB_REQUIRE_BINARY_(a, b, op, opname)                                                                         \
  if (auto wt_r_ = ::web::testing::binaryResult((a), (b), [](const auto& x, const auto& y) { return x op y; }); wt_r_.ok) \
    ;                                                                                                                  \
  else                                                                                                                 \
    return Voidify() & WEB_TEST_FAIL_(true, std::string("Expected: " #a " " opname " " #b "\n    Actual:   ") + wt_r_.lhs + " vs " + wt_r_.rhs)
#define REQUIRE_EQ(a, b) WEB_REQUIRE_BINARY_(a, b, ==, "==")
#define REQUIRE_NE(a, b) WEB_REQUIRE_BINARY_(a, b, !=, "!=")
#define REQUIRE_LT(a, b) WEB_REQUIRE_BINARY_(a, b, <, "<")

namespace {

std::string dataPath(const std::string& name) { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/" + name; }

std::optional<Bytes> readFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  return Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

Bytes mustRead(const std::string& name) {
  auto b = readFile(dataPath(name));
  if (!b) {
    ADD_FAILURE() << "missing test data " << name;
    return {};
  }
  return *b;
}

uint64_t fnv(ByteSpan d, uint64_t h = 0xCBF29CE484222325ull) {
  for (uint8_t b : d) h = (h ^ b) * 0x100000001B3ull;
  return h;
}
std::string hex64(uint64_t v) {
  char buf[20];
  std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
  return buf;
}

constexpr uint32_t T(char a, char b, char c, char d) { return makeTag(a, b, c, d); }

struct Sfnt {
  bool ok = false;
  uint32_t flavor = 0;
  std::vector<std::pair<uint32_t, ByteSpan>> tables;  // directory order
  ByteSpan table(uint32_t tag) const {
    for (auto& t : tables)
      if (t.first == tag) return t.second;
    return {};
  }
};

// Strict sfnt directory parser (table offsets aligned, inside the file, tags ascending, checksums valid).
Sfnt parseSfnt(ByteSpan b, size_t base = 0, bool strict = true) {
  Sfnt s;
  ByteReader r(b, base);
  s.flavor = r.u32be();
  uint16_t n = r.u16be();
  r.skip(6);
  if (r.failed()) return s;
  uint32_t prev = 0;
  for (uint16_t i = 0; i < n; ++i) {
    uint32_t tag = r.u32be(), sum = r.u32be(), off = r.u32be(), len = r.u32be();
    if (r.failed() || off > b.size() || len > b.size() - off) return s;
    if (strict && (off % 4 != 0 || (i > 0 && tag <= prev))) return s;
    prev = tag;
    ByteSpan data = b.subspan(off, len);
    if (strict) {
      uint32_t actual = sfntChecksum(data);
      if (tag == T('h', 'e', 'a', 'd') && len >= 12) {
        Bytes copy(data.begin(), data.end());
        std::fill(copy.begin() + 8, copy.begin() + 12, uint8_t{0});
        actual = sfntChecksum(copy);
      }
      if (actual != sum) return s;
    }
    s.tables.emplace_back(tag, data);
  }
  s.ok = true;
  return s;
}

// --- glyph digest, mirrored by glyph_digest() in tests/data/fonts/make_fonts.py -------------------------------------
Bytes glyphDigest(ByteSpan glyf, ByteSpan loca, int locaFormat, uint32_t gid, bool* bad) {
  auto le16 = [](Bytes& o, uint16_t v) {
    o.push_back(static_cast<uint8_t>(v));
    o.push_back(static_cast<uint8_t>(v >> 8));
  };
  ByteReader l(loca);
  uint32_t a = locaFormat ? l.u32beAt(gid * 4ull) : l.u16beAt(gid * 2ull) * 2u;
  uint32_t e = locaFormat ? l.u32beAt((gid + 1) * 4ull) : l.u16beAt((gid + 1) * 2ull) * 2u;
  Bytes out;
  if (e < a || e > glyf.size()) {
    *bad = true;
    return out;
  }
  if (e == a) return {0};
  ByteReader r(glyf.subspan(a, e - a));
  int16_t nc = r.i16be();
  int16_t box[4];
  for (auto& v : box) v = r.i16be();
  if (nc < 0) {
    out.push_back(2);
    for (auto v : box) le16(out, static_cast<uint16_t>(v));
    Bytes ids;
    uint16_t flags, count = 0;
    bool instr = false;
    do {
      flags = r.u16be();
      uint16_t id = r.u16be();
      le16(ids, id);
      ++count;
      r.skip((flags & 1) ? 4 : 2);
      if (flags & 0x08) r.skip(2);
      else if (flags & 0x40) r.skip(4);
      else if (flags & 0x80) r.skip(8);
      instr |= (flags & 0x100) != 0;
    } while ((flags & 0x20) && !r.failed());
    le16(out, count);
    out.insert(out.end(), ids.begin(), ids.end());
    le16(out, instr ? r.u16be() : 0);
    if (r.failed()) *bad = true;
    return out;
  }
  out.push_back(1);
  le16(out, static_cast<uint16_t>(nc));
  for (auto v : box) le16(out, static_cast<uint16_t>(v));
  std::vector<uint16_t> ends;
  for (int i = 0; i < nc; ++i) ends.push_back(r.u16be());
  uint16_t ni = r.u16be();
  ByteSpan ins = r.bytes(ni);
  for (uint16_t v : ends) le16(out, v);
  le16(out, ni);
  out.insert(out.end(), ins.begin(), ins.end());
  size_t np = nc ? static_cast<size_t>(ends.back()) + 1 : 0;
  std::vector<uint8_t> flags;
  while (flags.size() < np && !r.failed()) {
    uint8_t f = r.u8();
    flags.push_back(f);
    if (f & 8) {
      uint8_t n = r.u8();
      while (n-- && flags.size() < np) flags.push_back(f);
    }
  }
  std::vector<int> xs(np), ys(np);
  int v = 0;
  for (size_t i = 0; i < np; ++i) {
    uint8_t f = flags[i];
    if (f & 2) v += (f & 0x10) ? r.u8() : -static_cast<int>(r.u8());
    else if (!(f & 0x10)) v += r.i16be();
    xs[i] = v;
  }
  v = 0;
  for (size_t i = 0; i < np; ++i) {
    uint8_t f = flags[i];
    if (f & 4) v += (f & 0x20) ? r.u8() : -static_cast<int>(r.u8());
    else if (!(f & 0x20)) v += r.i16be();
    ys[i] = v;
  }
  if (r.failed()) *bad = true;
  for (size_t i = 0; i < np; ++i) {
    le16(out, static_cast<uint16_t>(xs[i]));
    le16(out, static_cast<uint16_t>(ys[i]));
    out.push_back(flags[i] & 1);
  }
  return out;
}

uint64_t allGlyphsDigest(const Sfnt& s, uint32_t* count, bool* bad) {
  ByteSpan glyf = s.table(T('g', 'l', 'y', 'f')), loca = s.table(T('l', 'o', 'c', 'a')), head = s.table(T('h', 'e', 'a', 'd'));
  int fmt = ByteReader(head).u16beAt(50);
  uint32_t n = ByteReader(s.table(T('m', 'a', 'x', 'p'))).u16beAt(4);
  *count = n;
  uint64_t h = 0xCBF29CE484222325ull;
  for (uint32_t g = 0; g < n; ++g) {
    Bytes d = glyphDigest(glyf, loca, fmt, g, bad);
    h = fnv(d, h);
  }
  return h;
}

struct Expected {
  std::map<std::string, std::pair<size_t, std::string>> tables;
  uint32_t glyphs = 0;
  std::string glyfDigest;
};
std::vector<Expected> loadExpected(const std::string& name) {
  std::vector<Expected> out;
  std::ifstream in(dataPath(name));
  std::string line;
  while (std::getline(in, line)) {
    if (line.rfind("font ", 0) == 0) out.emplace_back();
    else if (line.rfind("table ", 0) == 0 && !out.empty()) {
      std::string tag = line.substr(6, 4);
      std::istringstream rest(line.substr(11));
      size_t len;
      std::string d;
      rest >> len >> d;
      out.back().tables[tag] = {len, d};
    } else if (line.rfind("glyf ", 0) == 0 && !out.empty()) {
      std::istringstream rest(line.substr(5));
      rest >> out.back().glyphs >> out.back().glyfDigest;
    }
  }
  return out;
}

void checkAgainstExpected(const Sfnt& s, const Expected& e) {
  for (auto& [tag, want] : e.tables) {
    ByteSpan t = s.table(T(tag[0], tag[1], tag[2], tag[3]));
    REQUIRE_EQ(t.size(), want.first) << tag;
    Bytes copy(t.begin(), t.end());
    if (tag == "head") std::fill(copy.begin() + 8, copy.begin() + 12, uint8_t{0});
    EXPECT_EQ(hex64(fnv(copy)), want.second) << tag;
  }
  uint32_t count = 0;
  bool bad = false;
  uint64_t d = allGlyphsDigest(s, &count, &bad);
  EXPECT_FALSE(bad);
  EXPECT_EQ(count, e.glyphs);
  EXPECT_EQ(hex64(d), e.glyfDigest);
}

// Whole-file checksum rule (OpenType 'head'): the sum of all words of the file is 0xB1B0AFBA.
uint32_t fileChecksum(ByteSpan b) { return sfntChecksum(b); }

uint64_t rngState = 0x9E3779B97F4A7C15ull;
uint32_t rnd() {
  rngState ^= rngState << 13;
  rngState ^= rngState >> 7;
  rngState ^= rngState << 17;
  return static_cast<uint32_t>(rngState >> 11);
}

// A WOFF 1.0 encoder for tests: compresses a table only when that is smaller (WOFF 1.0 section 6).
Bytes encodeWoff(const Sfnt& font, int level) {
  struct E {
    uint32_t tag, off, comp, orig, sum;
    Bytes data;
  };
  std::vector<E> es;
  auto sorted = font.tables;
  std::sort(sorted.begin(), sorted.end(), [](auto& a, auto& b) { return a.first < b.first; });
  for (auto& [tag, data] : sorted) {
    E e{tag, 0, 0, static_cast<uint32_t>(data.size()), sfntChecksum(data), {}};
    Bytes z = level ? codec::deflateZlib(data, level) : Bytes();
    if (level && z.size() < data.size()) e.data = std::move(z);
    else e.data.assign(data.begin(), data.end());
    e.comp = static_cast<uint32_t>(e.data.size());
    es.push_back(std::move(e));
  }
  ByteWriter w;
  size_t pos = 44 + 20 * es.size();
  for (auto& e : es) {
    e.off = static_cast<uint32_t>(pos);
    pos += (e.data.size() + 3) & ~size_t{3};
  }
  w.u32be(0x774F4646);
  w.u32be(font.flavor);
  w.u32be(static_cast<uint32_t>(pos));
  w.u16be(static_cast<uint16_t>(es.size()));
  w.u16be(0);
  w.u32be(static_cast<uint32_t>(12 + 16 * es.size()));  // totalSfntSize is not checked beyond a lower bound
  for (int i = 0; i < 6; ++i) w.u32be(i == 0 ? 0x00010000 : 0);
  for (auto& e : es) {
    w.u32be(e.tag);
    w.u32be(e.off);
    w.u32be(e.comp);
    w.u32be(e.orig);
    w.u32be(e.sum);
  }
  for (auto& e : es) {
    w.append(e.data);
    while (w.size() % 4) w.u8(0);
  }
  return std::move(w.bytes());
}

}  // namespace

// ======================================== WOFF 1.0 ====================================================================

namespace {

// Every system font that is not huge, as (path, face index, bytes).
std::vector<std::string> systemFontFiles(size_t maxFiles, uintmax_t maxSize) {
  std::vector<std::string> out;
  for (const char* dir : {"/System/Library/Fonts", "/System/Library/Fonts/Supplemental"}) {
    std::error_code ec;
    for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
      auto ext = e.path().extension().string();
      if ((ext == ".ttf" || ext == ".otf" || ext == ".ttc") && e.file_size(ec) < maxSize) out.push_back(e.path().string());
    }
  }
  std::sort(out.begin(), out.end());
  if (out.size() > maxFiles) out.resize(maxFiles);
  return out;
}

}  // namespace

TEST(Woff, SystemFontsRoundTripThroughOurEncoderAndDecoder) {
  size_t faces = 0, files = 0;
  for (const std::string& path : systemFontFiles(80, 6u << 20)) {
    auto bytes = readFile(path);
    if (!bytes) continue;
    ++files;
    int n = FontData::faceCount(*bytes);
    for (int f = 0; f < std::min(n, 3); ++f) {
      size_t base = 0;
      if (ByteReader(*bytes).u32be() == T('t', 't', 'c', 'f')) base = ByteReader(*bytes).u32beAt(12 + 4ull * f);
      Sfnt s = parseSfnt(*bytes, base, false);
      if (!s.ok) continue;
      for (int level : {0, 6}) {
        Bytes woff = encodeWoff(s, level);
        auto sfnt = decodeWoff(woff);
        REQUIRE_TRUE(sfnt.has_value()) << path << " face " << f;
        Sfnt back = parseSfnt(*sfnt, 0, false);
        REQUIRE_TRUE(back.ok);
        REQUIRE_EQ(back.tables.size(), s.tables.size());
        for (auto& [tag, data] : s.tables) {
          ByteSpan got = back.table(tag);
          REQUIRE_EQ(got.size(), data.size()) << path;
          EXPECT_TRUE(std::equal(got.begin(), got.end(), data.begin())) << path << " table " << std::hex << tag;
        }
        EXPECT_EQ(back.flavor, s.flavor);
      }
      ++faces;
    }
  }
  std::printf("  woff round trip: %zu faces from %zu system font files\n", faces, files);
  if (files) {
    EXPECT_GE(faces, 20u);
  }
}

TEST(Woff, FontToolsWoffMatchesExpectedDigests) {
  Bytes woff = mustRead("geist-latin.woff");
  REQUIRE_TRUE(isWoff(woff));
  auto sfnt = decodeWoff(woff);
  REQUIRE_TRUE(sfnt.has_value());
  Sfnt s = parseSfnt(*sfnt);
  REQUIRE_TRUE(s.ok);
  auto expected = loadExpected("geist-latin.expected.txt");
  REQUIRE_EQ(expected.size(), 2u);
  checkAgainstExpected(s, expected[0]);
  // decodeWebFont is the entry point FontData uses.
  auto viaDispatch = decodeWebFont(woff);
  REQUIRE_TRUE(viaDispatch.has_value());
  EXPECT_TRUE(*viaDispatch == *sfnt);
  EXPECT_FALSE(decodeWebFont(*sfnt).has_value());  // a plain sfnt is not a web font container
}

TEST(Woff, RejectsStructuralErrors) {
  Bytes good = mustRead("geist-latin.woff");
  REQUIRE_TRUE(decodeWoff(good).has_value());
  auto patched = [&](size_t at, uint32_t v) {
    Bytes b = good;
    for (int i = 0; i < 4; ++i) b[at + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
    return b;
  };
  EXPECT_FALSE(decodeWoff(ByteSpan(good).first(43)).has_value());  // short header
  EXPECT_FALSE(decodeWoff(patched(0, 0x774F4632)).has_value());    // wrong signature
  EXPECT_FALSE(decodeWoff(patched(8, 0xFFFFFFF0)).has_value());    // length beyond the file
  Bytes zeroTables = good;
  zeroTables[12] = zeroTables[13] = 0;
  EXPECT_FALSE(decodeWoff(zeroTables).has_value());
  // First directory entry: offset inside the directory, then compLength > origLength, then unsorted tags.
  EXPECT_FALSE(decodeWoff(patched(44 + 4, 20)).has_value());
  uint32_t orig = ByteReader(good).u32beAt(44 + 12);
  EXPECT_FALSE(decodeWoff(patched(44 + 8, orig + 4)).has_value());
  Bytes unsorted = good;
  std::swap_ranges(unsorted.begin() + 44, unsorted.begin() + 64, unsorted.begin() + 64);
  EXPECT_FALSE(decodeWoff(unsorted).has_value());
  // totalSfntSize absurdly large is refused before any allocation.
  EXPECT_FALSE(decodeWoff(patched(16, 0xF0000000)).has_value());
}

TEST(Woff, ZlibBombIsBoundedByDeclaredLength) {
  // 24 MB of zeros deflate to ~24 KB; the table claims 64 bytes, so inflate must stop at 64 bytes instead of allocating.
  Bytes zeros(24u << 20, 0);
  Bytes z = codec::deflateZlib(zeros, 1);
  zeros = Bytes();
  EXPECT_LT(z.size(), 400000u);
  EXPECT_FALSE(inflateBounded(z, 64).has_value());
  auto exact = inflateBounded(z, 24u << 20);
  REQUIRE_TRUE(exact.has_value());
  EXPECT_EQ(exact->size(), 24u << 20);
  // A hostile WOFF built around it.
  ByteWriter w;
  w.u32be(0x774F4646);
  w.u32be(0x00010000);
  w.u32be(static_cast<uint32_t>(44 + 20 + z.size()));
  w.u16be(1);
  w.u16be(0);
  w.u32be(12 + 16 + 64);
  for (int i = 0; i < 6; ++i) w.u32be(0);
  w.u32be(T('h', 'e', 'a', 'd'));
  w.u32be(64);
  w.u32be(static_cast<uint32_t>(z.size()));
  w.u32be(64);
  w.u32be(0);
  w.append(z);
  EXPECT_FALSE(decodeWoff(w.bytes()).has_value());
}

TEST(Woff, InflateBoundedMatchesCodecInflate) {
  for (int round = 0; round < 40; ++round) {
    Bytes data(rnd() % 6000);
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint8_t>((round % 3 == 0) ? rnd() : (i / (1 + round)) * 7);
    for (int level : {0, 1, 4, 9}) {
      Bytes z = codec::deflateZlib(data, level);
      auto got = inflateBounded(z, data.size());
      REQUIRE_TRUE(got.has_value()) << round << " level " << level;
      EXPECT_TRUE(*got == data);
      if (!data.empty()) {
        EXPECT_FALSE(inflateBounded(z, data.size() - 1).has_value());
      }
      Bytes raw = codec::deflateRaw(data, level);
      auto got2 = inflateBounded(raw, data.size(), false);
      REQUIRE_TRUE(got2.has_value());
      EXPECT_TRUE(*got2 == data);
    }
  }
}

TEST(Woff, CorruptionAndTruncationSweepNeverCrashes) {
  auto src = readFile(dataPath("colr-test.ttf"));
  REQUIRE_TRUE(src.has_value());
  Sfnt s = parseSfnt(*src, 0, false);
  REQUIRE_TRUE(s.ok);
  Bytes woff = encodeWoff(s, 6);
  REQUIRE_TRUE(decodeWoff(woff).has_value());
  size_t accepted = 0;
  for (size_t len = 0; len < woff.size(); ++len) {  // every truncation
    if (decodeWoff(ByteSpan(woff).first(len))) ++accepted;
  }
  EXPECT_LE(accepted, 4u);  // only cuts inside the trailing padding can still decode
  for (int i = 0; i < 4000; ++i) {
    Bytes b = woff;
    int hits = 1 + rnd() % 3;
    for (int k = 0; k < hits; ++k) b[rnd() % b.size()] ^= static_cast<uint8_t>(1u << (rnd() % 8));
    (void)decodeWoff(b);
  }
}

// ======================================== WOFF 2.0 ====================================================================

namespace {

// Brotli (RFC 7932) stream made only of uncompressed meta-blocks: lets tests build exact WOFF2 files without an encoder.
Bytes brotliStored(ByteSpan data) {
  Bytes out;
  uint64_t acc = 0;
  int nbits = 0;
  auto put = [&](uint32_t value, int bits) {
    acc |= static_cast<uint64_t>(value) << nbits;
    nbits += bits;
    while (nbits >= 8) {
      out.push_back(static_cast<uint8_t>(acc));
      acc >>= 8;
      nbits -= 8;
    }
  };
  auto align = [&] {
    if (nbits) put(0, 8 - nbits);
  };
  put(0, 1);  // WBITS = 16
  size_t pos = 0;
  while (pos < data.size()) {
    size_t n = std::min<size_t>(65536, data.size() - pos);
    put(0, 1);                              // ISLAST
    put(0, 2);                              // MNIBBLES = 4
    put(static_cast<uint32_t>(n - 1), 16);  // MLEN - 1
    put(1, 1);                              // ISUNCOMPRESSED
    align();
    out.insert(out.end(), data.begin() + static_cast<long>(pos), data.begin() + static_cast<long>(pos + n));
    pos += n;
  }
  put(3, 2);  // ISLAST, ISLASTEMPTY
  align();
  return out;
}

void base128(ByteWriter& w, uint32_t v) {
  uint8_t tmp[5];
  int n = 0;
  do {
    tmp[n++] = v & 0x7F;
    v >>= 7;
  } while (v);
  for (int i = n - 1; i >= 0; --i) w.u8(tmp[i] | (i ? 0x80 : 0));
}
void write255(Bytes& b, uint32_t v) {
  if (v < 253) b.push_back(static_cast<uint8_t>(v));
  else if (v < 506) b.insert(b.end(), {255, static_cast<uint8_t>(v - 253)});
  else if (v < 759) b.insert(b.end(), {254, static_cast<uint8_t>(v - 506)});
  else b.insert(b.end(), {253, static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)});
}

struct W2Table {
  uint32_t tag;
  uint8_t version = 0;  // transform version bits of the directory flags
  Bytes data;           // stored (possibly transformed) bytes
  uint32_t origLength;  // original length
  bool transformed = false;
};

Bytes buildWoff2(uint32_t flavor, const std::vector<W2Table>& tables, bool brotliOverrun = false) {
  Bytes stream;
  ByteWriter dir;
  for (const W2Table& t : tables) {
    dir.u8(static_cast<uint8_t>(63 | (t.version << 6)));
    dir.u32be(t.tag);
    base128(dir, t.origLength);
    if (t.transformed) base128(dir, static_cast<uint32_t>(t.data.size()));
    stream.insert(stream.end(), t.data.begin(), t.data.end());
  }
  if (brotliOverrun) stream.push_back(0);
  Bytes comp = brotliStored(stream);
  ByteWriter w;
  w.u32be(0x774F4632);
  w.u32be(flavor);
  w.u32be(0);
  w.u16be(static_cast<uint16_t>(tables.size()));
  w.u16be(0);
  w.u32be(0);
  w.u32be(static_cast<uint32_t>(comp.size()));
  for (int i = 0; i < 6; ++i) w.u32be(0);
  w.append(dir.bytes());
  w.append(comp);
  while (w.size() % 4) w.u8(0);
  Bytes out = std::move(w.bytes());
  uint32_t len = static_cast<uint32_t>(out.size());
  for (int i = 0; i < 4; ++i) out[8 + i] = static_cast<uint8_t>(len >> (24 - 8 * i));
  return out;
}

struct GPoint {
  int x, y;
  bool on;
};
struct GlyphSpec {
  std::vector<std::vector<GPoint>> contours;
  Bytes instructions;
  bool explicitBbox = false, overlap = false;
  // composite
  bool composite = false;
  std::vector<std::pair<uint16_t, uint16_t>> components;  // glyph id, flags (MORE_COMPONENTS added automatically)
  int16_t bbox[4] = {0, 0, 0, 0};
};

// The reference encoder's triplet encoding (WOFF2 5.2).
void encodeTriplet(Bytes& flags, Bytes& glyph, int dx, int dy, bool on) {
  int ax = std::abs(dx), ay = std::abs(dy);
  int onBit = on ? 0 : 128, xs = dx < 0 ? 0 : 1, ys = dy < 0 ? 0 : 1, signs = xs + 2 * ys;
  if (dx == 0 && ay < 1280) {
    flags.push_back(static_cast<uint8_t>(onBit + ((ay & 0xF00) >> 7) + ys));
    glyph.push_back(static_cast<uint8_t>(ay & 0xFF));
  } else if (dy == 0 && ax < 1280) {
    flags.push_back(static_cast<uint8_t>(onBit + 10 + ((ax & 0xF00) >> 7) + xs));
    glyph.push_back(static_cast<uint8_t>(ax & 0xFF));
  } else if (ax < 65 && ay < 65) {
    flags.push_back(static_cast<uint8_t>(onBit + 20 + ((ax - 1) & 0x30) + (((ay - 1) & 0x30) >> 2) + signs));
    glyph.push_back(static_cast<uint8_t>((((ax - 1) & 0xF) << 4) | ((ay - 1) & 0xF)));
  } else if (ax < 769 && ay < 769) {
    flags.push_back(static_cast<uint8_t>(onBit + 84 + 12 * (((ax - 1) & 0x300) >> 8) + (((ay - 1) & 0x300) >> 6) + signs));
    glyph.push_back(static_cast<uint8_t>((ax - 1) & 0xFF));
    glyph.push_back(static_cast<uint8_t>((ay - 1) & 0xFF));
  } else if (ax < 4096 && ay < 4096) {
    flags.push_back(static_cast<uint8_t>(onBit + 120 + signs));
    glyph.push_back(static_cast<uint8_t>(ax >> 4));
    glyph.push_back(static_cast<uint8_t>(((ax & 0xF) << 4) | (ay >> 8)));
    glyph.push_back(static_cast<uint8_t>(ay & 0xFF));
  } else {
    flags.push_back(static_cast<uint8_t>(onBit + 124 + signs));
    glyph.push_back(static_cast<uint8_t>(ax >> 8));
    glyph.push_back(static_cast<uint8_t>(ax & 0xFF));
    glyph.push_back(static_cast<uint8_t>(ay >> 8));
    glyph.push_back(static_cast<uint8_t>(ay & 0xFF));
  }
}

void bboxOf(const GlyphSpec& g, int16_t out[4]) {
  int x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
  for (auto& c : g.contours)
    for (auto& p : c) x0 = std::min(x0, p.x), x1 = std::max(x1, p.x), y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
  if (x0 > x1) x0 = y0 = x1 = y1 = 0;
  out[0] = static_cast<int16_t>(x0), out[1] = static_cast<int16_t>(y0), out[2] = static_cast<int16_t>(x1), out[3] = static_cast<int16_t>(y1);
}

Bytes encodeTransformedGlyf(const std::vector<GlyphSpec>& glyphs, int indexFormat) {
  Bytes nContour, nPoints, flags, glyph, composite, bboxStream, instr;
  size_t bitmapBytes = ((glyphs.size() + 31) / 32) * 4;
  Bytes bitmap(bitmapBytes, 0), overlap((glyphs.size() + 7) / 8, 0);
  bool anyOverlap = false;
  auto put16 = [](Bytes& b, int16_t v) {
    b.push_back(static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8));
    b.push_back(static_cast<uint8_t>(v));
  };
  for (size_t i = 0; i < glyphs.size(); ++i) {
    const GlyphSpec& g = glyphs[i];
    if (g.composite) {
      put16(nContour, -1);
      bitmap[i >> 3] |= static_cast<uint8_t>(0x80 >> (i & 7));
      for (int16_t v : g.bbox) put16(bboxStream, v);
      bool haveInstr = false;
      for (size_t c = 0; c < g.components.size(); ++c) {
        uint16_t f = g.components[c].second | (c + 1 < g.components.size() ? 0x20 : 0);
        if (f & 0x100) haveInstr = true;
        put16(composite, static_cast<int16_t>(f));
        put16(composite, static_cast<int16_t>(g.components[c].first));
        composite.push_back(static_cast<uint8_t>(c));  // arg1 (bytes) unless ARG_1_AND_2_ARE_WORDS
        composite.push_back(static_cast<uint8_t>(c + 1));
        if (f & 1) composite.insert(composite.end(), 2, 0);
        if (f & 0x08) put16(composite, 0x4000);
        else if (f & 0x40) put16(composite, 0x4000), put16(composite, 0x2000);
        else if (f & 0x80) for (int k = 0; k < 4; ++k) put16(composite, static_cast<int16_t>(k * 100));
      }
      if (haveInstr) {
        write255(glyph, static_cast<uint32_t>(g.instructions.size()));
        instr.insert(instr.end(), g.instructions.begin(), g.instructions.end());
      }
      continue;
    }
    if (g.contours.empty()) {
      put16(nContour, 0);
      continue;
    }
    put16(nContour, static_cast<int16_t>(g.contours.size()));
    int px = 0, py = 0;
    for (auto& c : g.contours) {
      write255(nPoints, static_cast<uint32_t>(c.size()));
      for (auto& p : c) {
        encodeTriplet(flags, glyph, p.x - px, p.y - py, p.on);
        px = p.x, py = p.y;
      }
    }
    write255(glyph, static_cast<uint32_t>(g.instructions.size()));
    instr.insert(instr.end(), g.instructions.begin(), g.instructions.end());
    if (g.explicitBbox) {
      bitmap[i >> 3] |= static_cast<uint8_t>(0x80 >> (i & 7));
      int16_t b[4];
      bboxOf(g, b);
      for (int16_t v : b) put16(bboxStream, v);
    }
    if (g.overlap) overlap[i >> 3] |= static_cast<uint8_t>(0x80 >> (i & 7)), anyOverlap = true;
  }
  Bytes out;
  put16(out, 0);
  put16(out, anyOverlap ? 1 : 0);
  put16(out, static_cast<int16_t>(glyphs.size()));
  put16(out, static_cast<int16_t>(indexFormat));
  for (const Bytes* s : {&nContour, &nPoints, &flags, &glyph, &composite}) {
    uint32_t n = static_cast<uint32_t>(s->size());
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(n >> (24 - 8 * i)));
  }
  uint32_t bn = static_cast<uint32_t>(bitmap.size() + bboxStream.size()), in = static_cast<uint32_t>(instr.size());
  for (uint32_t n : {bn, in})
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(n >> (24 - 8 * i)));
  for (const Bytes* s : {&nContour, &nPoints, &flags, &glyph, &composite}) out.insert(out.end(), s->begin(), s->end());
  out.insert(out.end(), bitmap.begin(), bitmap.end());
  out.insert(out.end(), bboxStream.begin(), bboxStream.end());
  out.insert(out.end(), instr.begin(), instr.end());
  if (anyOverlap) out.insert(out.end(), overlap.begin(), overlap.end());
  return out;
}

// Expected normalized digest of a spec glyph (same layout as glyphDigest()).
Bytes expectedDigest(const GlyphSpec& g) {
  auto le16 = [](Bytes& o, uint16_t v) {
    o.push_back(static_cast<uint8_t>(v));
    o.push_back(static_cast<uint8_t>(v >> 8));
  };
  Bytes out;
  if (g.composite) {
    out.push_back(2);
    for (int16_t v : g.bbox) le16(out, static_cast<uint16_t>(v));
    le16(out, static_cast<uint16_t>(g.components.size()));
    bool instr = false;
    for (auto& c : g.components) {
      le16(out, c.first);
      instr |= (c.second & 0x100) != 0;
    }
    le16(out, instr ? static_cast<uint16_t>(g.instructions.size()) : 0);
    return out;
  }
  if (g.contours.empty()) return {0};
  out.push_back(1);
  le16(out, static_cast<uint16_t>(g.contours.size()));
  int16_t b[4];
  bboxOf(g, b);
  for (int16_t v : b) le16(out, static_cast<uint16_t>(v));
  uint32_t total = 0;
  for (auto& c : g.contours) {
    total += static_cast<uint32_t>(c.size());
    le16(out, static_cast<uint16_t>(total - 1));
  }
  le16(out, static_cast<uint16_t>(g.instructions.size()));
  out.insert(out.end(), g.instructions.begin(), g.instructions.end());
  for (auto& c : g.contours)
    for (auto& p : c) {
      le16(out, static_cast<uint16_t>(p.x));
      le16(out, static_cast<uint16_t>(p.y));
      out.push_back(p.on);
    }
  return out;
}

GlyphSpec randomGlyph(uint32_t id) {
  GlyphSpec g;
  uint32_t kind = rnd() % 10;
  if (kind == 0) return g;  // empty glyph
  if (kind == 1) {
    g.composite = true;
    int n = 1 + rnd() % 4;
    for (int i = 0; i < n; ++i) {
      uint16_t f = 0;
      switch (rnd() % 5) {
        case 1: f |= 0x01; break;
        case 2: f |= 0x08; break;
        case 3: f |= 0x40; break;
        case 4: f |= 0x80; break;
      }
      g.components.emplace_back(static_cast<uint16_t>(rnd() % (id + 1)), f);
    }
    if (rnd() % 2) {
      g.components.back().second |= 0x100;
      g.instructions.resize(rnd() % 300);
      for (auto& b : g.instructions) b = static_cast<uint8_t>(rnd());
    }
    for (int16_t& v : g.bbox) v = static_cast<int16_t>(static_cast<int>(rnd() % 4000) - 2000);
    return g;
  }
  int contours = 1 + rnd() % 3;
  int x = 0, y = 0;
  static const int kRanges[] = {1, 20, 64, 65, 300, 768, 769, 1279, 1280, 4095, 4096, 20000};
  for (int c = 0; c < contours; ++c) {
    std::vector<GPoint> pts;
    int n = 1 + rnd() % 14;
    for (int i = 0; i < n; ++i) {
      int r = kRanges[rnd() % 12];
      auto step = [&](int v) {
        int d = (rnd() % 5 == 0) ? 0 : static_cast<int>(rnd() % (2 * r + 1)) - r;
        int nv = v + d;
        return std::clamp(nv, -32768, 32767);
      };
      x = step(x);
      y = (rnd() % 7 == 0) ? y : step(y);
      pts.push_back({x, y, rnd() % 3 != 0});
    }
    g.contours.push_back(std::move(pts));
  }
  if (rnd() % 3 == 0) {
    g.instructions.resize(rnd() % 700);
    for (auto& b : g.instructions) b = static_cast<uint8_t>(rnd());
  }
  g.explicitBbox = rnd() % 2;
  g.overlap = rnd() % 4 == 0;
  return g;
}

struct SyntheticFont {
  Bytes woff2;
  std::vector<GlyphSpec> glyphs;
  std::vector<int> advances, lsbs;
  int numHMetrics = 0;
};

SyntheticFont makeSynthetic(uint32_t seed, int numGlyphs, int indexFormat, int hmtxFlags, bool transformHmtx = true) {
  rngState = 0x9E3779B97F4A7C15ull ^ (static_cast<uint64_t>(seed) * 0x2545F4914F6CDD1Dull);
  SyntheticFont f;
  for (int i = 0; i < numGlyphs; ++i) f.glyphs.push_back(randomGlyph(static_cast<uint32_t>(i)));
  Bytes glyf = encodeTransformedGlyf(f.glyphs, indexFormat);
  Bytes head(54, 0);
  head[50] = 0, head[51] = static_cast<uint8_t>(indexFormat);
  Bytes maxp = {0, 0, 0x50, 0, static_cast<uint8_t>(numGlyphs >> 8), static_cast<uint8_t>(numGlyphs)};
  f.numHMetrics = std::max(1, numGlyphs - static_cast<int>(rnd() % 4));
  Bytes hhea(36, 0);
  hhea[34] = static_cast<uint8_t>(f.numHMetrics >> 8), hhea[35] = static_cast<uint8_t>(f.numHMetrics);
  // hmtx: advances random; lsb[i] = xMin of glyph i when its bit is omitted (hmtxFlags), else a random value.
  Bytes hmtxT{static_cast<uint8_t>(hmtxFlags)};
  Bytes advanceBytes, lsbProp, lsbMono;
  Bytes hmtxOriginal;
  for (int i = 0; i < numGlyphs; ++i) {
    int16_t b[4] = {0, 0, 0, 0};
    if (f.glyphs[static_cast<size_t>(i)].composite) std::copy(f.glyphs[static_cast<size_t>(i)].bbox, f.glyphs[static_cast<size_t>(i)].bbox + 4, b);
    else bboxOf(f.glyphs[static_cast<size_t>(i)], b);
    int adv = static_cast<int>(rnd() % 3000);
    bool omitted = i < f.numHMetrics ? (hmtxFlags & 1) : (hmtxFlags & 2);
    int lsb = omitted ? b[0] : static_cast<int>(rnd() % 400) - 200;
    f.lsbs.push_back(lsb);
    if (i < f.numHMetrics) {
      f.advances.push_back(adv);
      advanceBytes.insert(advanceBytes.end(), {static_cast<uint8_t>(adv >> 8), static_cast<uint8_t>(adv)});
      if (!omitted) lsbProp.insert(lsbProp.end(), {static_cast<uint8_t>(lsb >> 8), static_cast<uint8_t>(lsb)});
      hmtxOriginal.insert(hmtxOriginal.end(), {static_cast<uint8_t>(adv >> 8), static_cast<uint8_t>(adv)});
    } else if (!omitted) {
      lsbMono.insert(lsbMono.end(), {static_cast<uint8_t>(lsb >> 8), static_cast<uint8_t>(lsb)});
    }
    hmtxOriginal.insert(hmtxOriginal.end(), {static_cast<uint8_t>(lsb >> 8), static_cast<uint8_t>(lsb)});
  }
  hmtxT.insert(hmtxT.end(), advanceBytes.begin(), advanceBytes.end());
  hmtxT.insert(hmtxT.end(), lsbProp.begin(), lsbProp.end());
  hmtxT.insert(hmtxT.end(), lsbMono.begin(), lsbMono.end());
  std::vector<W2Table> tables = {
      {T('g', 'l', 'y', 'f'), 0, glyf, 0, true},
      {T('h', 'e', 'a', 'd'), 0, head, 54, false},
      {T('h', 'h', 'e', 'a'), 0, hhea, 36, false},
      {T('h', 'm', 't', 'x'), transformHmtx ? uint8_t{1} : uint8_t{0}, transformHmtx ? hmtxT : hmtxOriginal, static_cast<uint32_t>(hmtxOriginal.size()), transformHmtx},
      {T('l', 'o', 'c', 'a'), 0, {}, 0, true},
      {T('m', 'a', 'x', 'p'), 0, maxp, 6, false},
  };
  tables[0].origLength = 1;  // ignored for transformed tables
  f.woff2 = buildWoff2(0x00010000, tables);
  return f;
}

}  // namespace

TEST(Woff2, SyntheticGlyfAndHmtxTransformsRoundTrip) {
  int checked = 0;
  for (uint32_t seed = 1; seed <= 24; ++seed) {
    int n = 1 + static_cast<int>(seed * 17 % 90);
    int hflags = 1 + static_cast<int>(seed % 3);  // 0 (nothing omitted) is not a valid transformed hmtx
    SyntheticFont f = makeSynthetic(seed, n, static_cast<int>(seed % 2), hflags);
    auto sfnt = decodeWoff2(f.woff2);
    REQUIRE_TRUE(sfnt.has_value()) << "seed " << seed;
    Sfnt s = parseSfnt(*sfnt);
    REQUIRE_TRUE(s.ok) << "seed " << seed;
    EXPECT_EQ(fileChecksum(*sfnt), 0xB1B0AFBAu);
    ByteSpan glyf = s.table(T('g', 'l', 'y', 'f')), loca = s.table(T('l', 'o', 'c', 'a'));
    int fmt = static_cast<int>(seed % 2);
    EXPECT_EQ(loca.size(), (static_cast<size_t>(n) + 1) * (fmt ? 4 : 2));
    uint32_t prev = 0;
    for (int g = 0; g < n; ++g) {
      bool bad = false;
      Bytes d = glyphDigest(glyf, loca, fmt, static_cast<uint32_t>(g), &bad);
      EXPECT_FALSE(bad);
      EXPECT_TRUE(d == expectedDigest(f.glyphs[static_cast<size_t>(g)])) << "seed " << seed << " glyph " << g;
      ByteReader l(loca);
      uint32_t off = fmt ? l.u32beAt(g * 4ull) : l.u16beAt(g * 2ull) * 2u;
      EXPECT_EQ(off % 4, 0u);
      EXPECT_GE(off, prev);
      prev = off;
      // The overlap bit lives in the first flag of a simple glyph.
      const GlyphSpec& spec = f.glyphs[static_cast<size_t>(g)];
      if (!spec.composite && !spec.contours.empty()) {
        size_t points = 0;
        for (auto& c : spec.contours) points += c.size();
        size_t flagAt = off + 10 + 2 * spec.contours.size() + 2 + spec.instructions.size();
        REQUIRE_LT(flagAt, glyf.size());
        EXPECT_EQ((glyf[flagAt] & 0x40) != 0, spec.overlap) << "seed " << seed << " glyph " << g;
        (void)points;
      }
    }
    ByteSpan hmtx = s.table(T('h', 'm', 't', 'x'));
    REQUIRE_EQ(hmtx.size(), static_cast<size_t>(f.numHMetrics) * 4 + static_cast<size_t>(n - f.numHMetrics) * 2);
    ByteReader h(hmtx);
    for (int g = 0; g < n; ++g) {
      if (g < f.numHMetrics) {
        EXPECT_EQ(h.u16be(), f.advances[static_cast<size_t>(g)]);
      }
      EXPECT_EQ(h.i16be(), f.lsbs[static_cast<size_t>(g)]) << "seed " << seed << " glyph " << g << " flags " << hflags;
    }
    ++checked;
  }
  EXPECT_EQ(checked, 24);
}

TEST(Woff2, RejectsMalformedTransformedTables) {
  SyntheticFont good = makeSynthetic(7, 20, 1, 3);
  REQUIRE_TRUE(decodeWoff2(good.woff2).has_value());
  // Rebuild with damaged glyf streams.
  auto withGlyf = [&](const Bytes& glyf, bool hmtx = false) {
    std::vector<W2Table> t = {{T('g', 'l', 'y', 'f'), 0, glyf, 1, true}, {T('l', 'o', 'c', 'a'), 0, {}, 0, true}};
    (void)hmtx;
    return decodeWoff2(buildWoff2(0x00010000, t));
  };
  Bytes glyf = encodeTransformedGlyf(good.glyphs, 1);
  REQUIRE_TRUE(withGlyf(glyf).has_value());
  for (size_t cut : {size_t{0}, size_t{10}, size_t{35}, glyf.size() / 2, glyf.size() - 1}) {
    Bytes b(glyf.begin(), glyf.begin() + static_cast<long>(cut));
    EXPECT_FALSE(withGlyf(b).has_value()) << "cut " << cut;
  }
  Bytes b = glyf;
  b[1] = 1;  // reserved field must be zero
  EXPECT_FALSE(withGlyf(b).has_value());
  b = glyf;
  b[3] = 5;  // optionFlags: undefined bit
  EXPECT_FALSE(withGlyf(b).has_value());
  b = glyf;
  b[7] = 9;  // indexFormat > 1
  EXPECT_FALSE(withGlyf(b).has_value());
  b = glyf;
  b[4] = 0xFF, b[5] = 0xFF;  // numGlyphs 65535 with streams far too short
  EXPECT_FALSE(withGlyf(b).has_value());
  b = glyf;
  b[8] = 0x7F;  // nContourStreamSize beyond the table
  EXPECT_FALSE(withGlyf(b).has_value());
  // glyf transformed but loca stored: invalid pairing.
  std::vector<W2Table> t = {{T('g', 'l', 'y', 'f'), 0, glyf, 1, true}, {T('l', 'o', 'c', 'a'), 3, Bytes(8, 0), 8, false}};
  EXPECT_FALSE(decodeWoff2(buildWoff2(0x00010000, t)).has_value());
  // loca with a nonzero transformLength.
  t = {{T('g', 'l', 'y', 'f'), 0, glyf, 1, true}, {T('l', 'o', 'c', 'a'), 0, Bytes(4, 0), 0, true}};
  EXPECT_FALSE(decodeWoff2(buildWoff2(0x00010000, t)).has_value());
  // Untransformed (version 3) glyf and loca are plain copies.
  t = {{T('g', 'l', 'y', 'f'), 3, Bytes(8, 0), 8, false}, {T('l', 'o', 'c', 'a'), 3, Bytes(4, 0), 4, false}};
  EXPECT_TRUE(decodeWoff2(buildWoff2(0x00010000, t)).has_value());
  // Unknown transform version for an ordinary table, and a brotli stream longer than the declared sizes.
  t = {{T('n', 'a', 'm', 'e'), 2, Bytes(8, 0), 8, false}};
  EXPECT_FALSE(decodeWoff2(buildWoff2(0x00010000, t)).has_value());
  t = {{T('n', 'a', 'm', 'e'), 0, Bytes(8, 0), 8, false}};
  EXPECT_TRUE(decodeWoff2(buildWoff2(0x00010000, t)).has_value());
  EXPECT_FALSE(decodeWoff2(buildWoff2(0x00010000, t, true)).has_value());
}

TEST(Woff2, HostileHeadersAreRejectedWithoutAllocatingTheirClaims) {
  // Declared table sizes of ~4 GB with a tiny stream: must fail fast (kMaxDecodedFontSize) rather than allocate.
  std::vector<W2Table> t = {{T('n', 'a', 'm', 'e'), 0, Bytes(8, 0), 0xFFFFFFF0u, false}};
  EXPECT_FALSE(decodeWoff2(buildWoff2(0x00010000, t)).has_value());
  t = {{T('n', 'a', 'm', 'e'), 0, Bytes(8, 0), 40u << 20, false}};  // 40 MB claim > 30 MB ceiling
  EXPECT_FALSE(decodeWoff2(buildWoff2(0x00010000, t)).has_value());
  t = {{T('n', 'a', 'm', 'e'), 0, Bytes(8, 0), 8, false}};
  Bytes ok = buildWoff2(0x00010000, t);
  REQUIRE_TRUE(decodeWoff2(ok).has_value());
  EXPECT_EQ(woff2FaceCount(ok), 1);
  // Directory flags: 5-byte base128 with leading 0x80, and one that overflows 32 bits.
  Bytes b = ok;
  size_t at = 48 + 1 + 4;  // first table: flags, tag, origLength
  Bytes lead = {0x80, 0x08};
  Bytes bad = b;
  bad.erase(bad.begin() + static_cast<long>(at), bad.begin() + static_cast<long>(at + 1));
  bad.insert(bad.begin() + static_cast<long>(at), lead.begin(), lead.end());
  EXPECT_FALSE(decodeWoff2(bad).has_value());
  bad = b;
  bad.erase(bad.begin() + static_cast<long>(at), bad.begin() + static_cast<long>(at + 1));
  Bytes overflow = {0xFF, 0xFF, 0xFF, 0xFF, 0x7F};
  bad.insert(bad.begin() + static_cast<long>(at), overflow.begin(), overflow.end());
  EXPECT_FALSE(decodeWoff2(bad).has_value());
  // Signature, tiny file, zero tables.
  EXPECT_FALSE(decodeWoff2(ByteSpan(ok).first(47)).has_value());
  bad = ok;
  bad[3] = '1';
  EXPECT_FALSE(decodeWoff2(bad).has_value());
  EXPECT_EQ(woff2FaceCount(bad), 0);
  bad = ok;
  bad[12] = bad[13] = 0;
  EXPECT_FALSE(decodeWoff2(bad).has_value());
  EXPECT_FALSE(decodeWoff2(ok, 1).has_value());
  EXPECT_FALSE(decodeWoff2(ok, -1).has_value());
}

TEST(Woff2, GeistMatchesFontToolsDecoderAndOtherTablesByteForByte) {
  Bytes file = mustRead("geist-latin.woff2");
  REQUIRE_TRUE(isWoff2(file));
  EXPECT_FALSE(isWoff(file));
  EXPECT_EQ(woff2FaceCount(file), 1);
  auto sfnt = decodeWoff2(file);
  REQUIRE_TRUE(sfnt.has_value());
  Sfnt s = parseSfnt(*sfnt);
  REQUIRE_TRUE(s.ok);
  EXPECT_EQ(fileChecksum(*sfnt), 0xB1B0AFBAu);
  EXPECT_EQ(s.flavor, 0x00010000u);
  auto expected = loadExpected("geist-latin.expected.txt");
  REQUIRE_EQ(expected.size(), 2u);
  checkAgainstExpected(s, expected[0]);
  EXPECT_EQ(s.tables.size(), expected[0].tables.size() + 2);  // plus glyf and loca
  // FontData parses what we produced (WOFF2 -> sfnt -> FontData is how loadFromMemory will use it).
  auto font = FontData::loadFromMemory(SharedBuffer::create(*sfnt));
  REQUIRE_TRUE(font != nullptr);
  EXPECT_EQ(font->glyphCount(), 285);
  EXPECT_NE(font->glyphForCodePoint('A'), kMissingGlyph);
  EXPECT_FALSE(font->outline(font->glyphForCodePoint('A')).isEmpty());
  // The same face through the WOFF 1.0 path gives identical non-glyf tables.
  auto fromWoff1 = decodeWoff(mustRead("geist-latin.woff"));
  REQUIRE_TRUE(fromWoff1.has_value());
  Sfnt s1 = parseSfnt(*fromWoff1);
  for (auto& [tag, data] : s1.tables) {
    if (tag == T('g', 'l', 'y', 'f') || tag == T('l', 'o', 'c', 'a') || tag == T('h', 'e', 'a', 'd')) continue;
    ByteSpan other = s.table(tag);
    EXPECT_TRUE(other.size() == data.size() && std::equal(other.begin(), other.end(), data.begin())) << std::hex << tag;
  }
}

TEST(Woff2, CollectionFacesDecodeIndependently) {
  Bytes file = mustRead("geist-collection.woff2");
  REQUIRE_TRUE(isWoff2(file));
  REQUIRE_EQ(woff2FaceCount(file), 3);
  std::vector<Bytes> faces;
  for (int i = 0; i < 3; ++i) {
    auto sfnt = decodeWoff2(file, i);
    REQUIRE_TRUE(sfnt.has_value()) << "face " << i;
    REQUIRE_TRUE(parseSfnt(*sfnt).ok) << "face " << i;
    EXPECT_EQ(fileChecksum(*sfnt), 0xB1B0AFBAu);
    faces.push_back(std::move(*sfnt));
  }
  EXPECT_FALSE(decodeWoff2(file, 3).has_value());
  Sfnt a = parseSfnt(faces[0]), mono = parseSfnt(faces[1]), alt = parseSfnt(faces[2]);
  // Face 0 is Geist, identical to the single-font decode; face 1 is another font; face 2 shares everything but `name`.
  auto expected = loadExpected("geist-latin.expected.txt");
  REQUIRE_EQ(expected.size(), 2u);
  checkAgainstExpected(a, expected[0]);  // fontTools' decode of the single-font files is the oracle for faces 0 and 1
  checkAgainstExpected(mono, expected[1]);
  EXPECT_NE(a.table(T('g', 'l', 'y', 'f')).size(), mono.table(T('g', 'l', 'y', 'f')).size());
  for (auto& [tag, data] : a.tables) {
    ByteSpan other = alt.table(tag);
    bool same = other.size() == data.size() && std::equal(other.begin(), other.end(), data.begin());
    if (tag == T('n', 'a', 'm', 'e')) {
      EXPECT_FALSE(same);
    } else if (tag != T('h', 'e', 'a', 'd')) {
      EXPECT_TRUE(same) << std::hex << tag;
    }
  }
  auto font = FontData::loadFromMemory(SharedBuffer::create(faces[2]));
  REQUIRE_TRUE(font != nullptr);
  EXPECT_EQ(font->styleInfo().family.toUtf8(), "Geist Alt");
  auto monoFont = FontData::loadFromMemory(SharedBuffer::create(faces[1]));
  REQUIRE_TRUE(monoFont != nullptr);
  EXPECT_TRUE(monoFont->styleInfo().isMonospace || monoFont->advance(monoFont->glyphForCodePoint('i')) == monoFont->advance(monoFont->glyphForCodePoint('W')));
}

namespace {
template <typename F>
bool hasContainerHook() {
  return requires { F::setContainerDecoders(nullptr, nullptr); };
}
}  // namespace

TEST(Woff2, CollectionAsTrueTypeCollectionAndFontDataHook) {
  Bytes file = mustRead("geist-collection.woff2");
  Bytes ttc;
  REQUIRE_TRUE(woff2ContainerDecoder(file, ttc));
  REQUIRE_EQ(ByteReader(ttc).u32be(), T('t', 't', 'c', 'f'));
  REQUIRE_EQ(FontData::faceCount(ttc), 3);
  // Every face of the TTC is the sfnt decodeWoff2() gives for it, with tables shared between faces stored once.
  std::set<uint32_t> distinctOffsets;
  size_t sharedTables = 0, tableCount = 0;
  for (int i = 0; i < 3; ++i) {
    auto single = decodeWoff2(file, i);
    REQUIRE_TRUE(single.has_value());
    Sfnt a = parseSfnt(*single), b = parseSfnt(ttc, ByteReader(ttc).u32beAt(12 + 4ull * i), false);
    REQUIRE_TRUE(a.ok && b.ok);
    REQUIRE_EQ(a.tables.size(), b.tables.size());
    for (size_t k = 0; k < a.tables.size(); ++k) {
      EXPECT_EQ(a.tables[k].first, b.tables[k].first);
      // head differs only in checkSumAdjustment (an sfnt recomputes it, a TTC keeps the collection's original value)
      EXPECT_TRUE(a.tables[k].second.size() == b.tables[k].second.size() &&
                  (a.tables[k].first == T('h', 'e', 'a', 'd') ||
                   std::equal(a.tables[k].second.begin(), a.tables[k].second.end(), b.tables[k].second.begin())))
          << "face " << i << " table " << std::hex << a.tables[k].first;
      ++tableCount;
      if (!distinctOffsets.insert(static_cast<uint32_t>(b.tables[k].second.data() - ttc.data())).second) ++sharedTables;
    }
  }
  EXPECT_GE(sharedTables, 10u);  // face 2 shares all but name/head with face 0
  EXPECT_LT(ttc.size(), file.size() * 12);
  // A plain WOFF2 stays a plain sfnt through the decoder entry point; WOFF 1.0 too.
  Bytes plain, viaWoff;
  REQUIRE_TRUE(woff2ContainerDecoder(mustRead("geist-latin.woff2"), plain));
  EXPECT_EQ(ByteReader(plain).u32be(), 0x00010000u);
  REQUIRE_TRUE(woffContainerDecoder(mustRead("geist-latin.woff"), viaWoff));
  EXPECT_FALSE(woff2ContainerDecoder(mustRead("geist-latin.woff"), plain));
  EXPECT_FALSE(woffContainerDecoder(file, plain));
  EXPECT_FALSE(decodeWoff2Collection(mustRead("geist-latin.woff2")).has_value());
  // FontData loads WOFF/WOFF2 through the installed decoders once fonts-outlines' setContainerDecoders hook exists.
  installContainerDecoders();
  if (hasContainerHook<FontData>()) {
    auto w2 = FontData::loadFromMemory(SharedBuffer::create(mustRead("geist-latin.woff2")));
    REQUIRE_TRUE(w2 != nullptr);
    EXPECT_EQ(w2->glyphCount(), 285);
    auto w1 = FontData::loadFromMemory(SharedBuffer::create(mustRead("geist-latin.woff")));
    REQUIRE_TRUE(w1 != nullptr);
    EXPECT_EQ(w1->glyphCount(), 285);
    EXPECT_EQ(FontData::faceCount(file), 3);
    for (int i = 0; i < 3; ++i) {
      auto face = FontData::loadFromMemory(SharedBuffer::create(file), i);
      REQUIRE_TRUE(face != nullptr);
      EXPECT_EQ(face->styleInfo().family.toUtf8(), i == 0 ? "Geist" : i == 1 ? "Geist Mono" : "Geist Alt");
    }
  }
}

TEST(Woff2, CorruptionAndTruncationSweepNeverCrashes) {
  Bytes file = mustRead("geist-latin.woff2");
  size_t accepted = 0;
  for (size_t len = 0; len < file.size(); len += (len < 200 ? 1 : 7))
    if (decodeWoff2(ByteSpan(file).first(len))) ++accepted;
  EXPECT_EQ(accepted, 0u);
  for (int i = 0; i < 1500; ++i) {
    Bytes b = file;
    int hits = 1 + rnd() % 3;
    // Half the mutations hit the header/directory region, the rest the brotli stream.
    for (int k = 0; k < hits; ++k) b[(i % 2 ? rnd() % 160 : rnd() % b.size())] ^= static_cast<uint8_t>(1u << (rnd() % 8));
    (void)decodeWoff2(b);
  }
  // Synthetic transformed-glyf fonts: corrupt the (stored, so directly mutable) transform streams.
  SyntheticFont f = makeSynthetic(3, 40, 1, 3);
  for (int i = 0; i < 3000; ++i) {
    Bytes b = f.woff2;
    for (int k = 0; k < 1 + static_cast<int>(rnd() % 3); ++k) b[48 + rnd() % (b.size() - 48)] = static_cast<uint8_t>(rnd());
    (void)decodeWoff2(b);
    (void)woff2FaceCount(b);
  }
}

// ======================================== CPAL / COLR ================================================================

namespace {

struct ColrFixture {
  RefPtr<FontData> font;
  Bytes colrCopy;  // lets tests corrupt the table
  std::unique_ptr<ColorGlyphs> colr;
  std::map<char, GlyphId> glyph;  // 'A'.. -> glyph id
};

std::unique_ptr<ColorGlyphs> makeColorGlyphs(const RefPtr<FontData>& font, ByteSpan colr, ByteSpan cpal, std::vector<float> coords = {}) {
  ColorGlyphs::Source src;
  src.colr = colr;
  src.cpal = cpal;
  src.glyphCount = font->glyphCount();
  src.unitsPerEm = font->metrics().unitsPerEm;
  FontData* raw = font.get();
  src.outline = [raw](GlyphId g) -> const gfx::Path& { return raw->outline(g); };
  src.normalizedCoords = std::move(coords);
  return ColorGlyphs::create(std::move(src));
}

ColrFixture loadColr(const char* file = "colr-test.ttf", std::vector<float> coords = {}, char last = 'Y') {
  ColrFixture f;
  f.font = FontData::loadFromMemory(SharedBuffer::create(mustRead(file)));
  if (!f.font) return f;
  ByteSpan colr = f.font->table(T('C', 'O', 'L', 'R'));
  f.colrCopy.assign(colr.begin(), colr.end());
  f.colr = makeColorGlyphs(f.font, f.colrCopy, f.font->table(T('C', 'P', 'A', 'L')), std::move(coords));
  for (char c = 'A'; c <= last; ++c) f.glyph[c] = f.font->glyphForCodePoint(static_cast<uint32_t>(c));
  return f;
}

constexpr int kCell = 100, kGridSize = 500;

RefPtr<gfx::Bitmap> renderGrid(const ColrFixture& f, gfx::Color fg, const ColorPaintOptions& options = {}, char last = 'Y') {
  ::Canvas canvas(kGridSize, kGridSize);
  gfx::ExtCanvas ext(canvas);
  ext.clear(gfx::Color::white());
  int i = 0;
  for (char c = 'A'; c <= last; ++c, ++i) {
    ext.save();
    ext.setTransform(gfx::AffineTransform::translation((i % 5) * kCell + 10, (i / 5) * kCell + 78));
    f.colr->paint(f.glyph.at(c), ext, 80.f, fg, options);
    ext.restore();
  }
  return ext.readPixels(gfx::IntRect(0, 0, kGridSize, kGridSize));
}

// Mean absolute RGB difference (0..255) over one grid cell.
double cellError(const gfx::Bitmap& a, const gfx::Bitmap& b, int cell) {
  int x0 = (cell % 5) * kCell, y0 = (cell / 5) * kCell;
  double sum = 0;
  for (int y = y0; y < y0 + kCell; ++y)
    for (int x = x0; x < x0 + kCell; ++x) {
      const uint8_t *p = a.row(y) + x * 4, *q = b.row(y) + x * 4;
      for (int k = 0; k < 3; ++k) sum += std::abs(p[k] - q[k]);
    }
  return sum / (kCell * kCell * 3.0);
}

}  // namespace

TEST(Cpal, ParsesPalettesAndTypes) {
  RefPtr<FontData> font = FontData::loadFromMemory(SharedBuffer::create(mustRead("colr-test.ttf")));
  REQUIRE_TRUE(font != nullptr);
  auto cpal = Cpal::parse(font->table(T('C', 'P', 'A', 'L')));
  REQUIRE_TRUE(cpal.has_value());
  EXPECT_EQ(cpal->paletteCount(), 2);
  EXPECT_EQ(cpal->entryCount(), 6);
  auto red = cpal->color(0, 0);
  REQUIRE_TRUE(red.has_value());
  EXPECT_EQ(red->r8(), 227);
  EXPECT_EQ(red->g8(), 46);
  EXPECT_EQ(red->b8(), 46);
  EXPECT_EQ(red->a8(), 255);
  EXPECT_EQ(cpal->color(0, 4)->a8(), 128);
  EXPECT_EQ(cpal->color(1, 3)->r8(), 255);
  EXPECT_EQ(cpal->color(1, 3)->b8(), 102);
  EXPECT_FALSE(cpal->color(2, 0).has_value());
  EXPECT_FALSE(cpal->color(0, 6).has_value());
  EXPECT_FALSE(cpal->color(-1, 0).has_value());
  EXPECT_EQ(cpal->paletteType(0), 1u);
  EXPECT_EQ(cpal->paletteType(1), 2u);
  EXPECT_EQ(cpal->firstPaletteWithType(2).value_or(-1), 1);
  EXPECT_EQ(cpal->firstPaletteWithType(1).value_or(-1), 0);
  EXPECT_FALSE(Cpal::parse(ByteSpan(font->table(T('C', 'P', 'A', 'L'))).first(10)).has_value());
}

TEST(Colr, BaseGlyphsLayersAndClipBoxes) {
  ColrFixture f = loadColr();
  REQUIRE_TRUE(f.colr != nullptr);
  EXPECT_EQ(f.colr->version(), 1);
  for (char c = 'A'; c <= 'Y'; ++c) EXPECT_TRUE(f.colr->hasGlyph(f.glyph[c])) << c;
  EXPECT_FALSE(f.colr->hasGlyph(0));
  EXPECT_FALSE(f.colr->hasGlyph(f.font->glyphForCodePoint('a')));  // glyph without a record
  auto layers = f.colr->layersV0(f.glyph['A']);
  REQUIRE_EQ(layers.size(), 2u);
  EXPECT_EQ(layers[0].paletteIndex, 0);
  EXPECT_EQ(layers[1].paletteIndex, 2);
  EXPECT_NE(layers[0].glyph, layers[1].glyph);
  EXPECT_TRUE(f.colr->layersV0(f.glyph['B']).empty());
  EXPECT_FALSE(f.colr->hasPaintGraph(f.glyph['A']));
  EXPECT_TRUE(f.colr->hasPaintGraph(f.glyph['B']));
  auto box = f.colr->clipBox(f.glyph['X']);
  REQUIRE_TRUE(box.has_value());
  EXPECT_EQ(box->x, 200.f);
  EXPECT_EQ(box->y, 200.f);
  EXPECT_EQ(box->width, 600.f);
  EXPECT_EQ(box->height, 600.f);
  EXPECT_FALSE(f.colr->clipBox(f.glyph['B']).has_value());
  EXPECT_EQ(f.colr->paletteColor(0, 2).b8(), 230);
  EXPECT_EQ(f.colr->paletteColor(9, 9), gfx::Color::black());
}

TEST(Colr, PaintGraphMatchesChromeRendering) {
  ColrFixture f = loadColr();
  REQUIRE_TRUE(f.colr != nullptr);
  auto ref = codec::decodeImage(mustRead("colr-test.chrome.png"));
  REQUIRE_TRUE(ref != nullptr);
  RefPtr<gfx::Bitmap> expected = ref->frameAt(0);
  REQUIRE_EQ(expected->width(), kGridSize);
  REQUIRE_EQ(expected->height(), kGridSize);
  RefPtr<gfx::Bitmap> ours = renderGrid(f, gfx::Color::black());
  if (const char* dump = std::getenv("COLR_TEST_DUMP")) {  // debugging aid: write our rendering as a PNG
    Bytes png = codec::encodePng(*ours);
    std::ofstream(dump, std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  }
  // Per-cell mean absolute error against Chrome: measured floor 0.20 (anti-aliasing of curve edges), bound 0.5 of 255.
  constexpr double kBound = 0.5;
  double worst = 0;
  for (int i = 0; i < 25; ++i) {
    double e = cellError(*ours, *expected, i);
    worst = std::max(worst, e);
    if (std::getenv("COLR_TEST_DUMP")) std::printf("    %c %.4f\n", 'A' + i, e);
    EXPECT_LE(e, kBound) << "glyph " << static_cast<char>('A' + i) << " mean abs error " << e;
  }
  std::printf("  COLR vs Chrome: worst cell mean abs error %.3f / 255\n", worst);
}

TEST(Colr, VariablePaintsMatchChromeAtThreeInstances) {
  // colr-var-test.ttf exercises every PaintVar* format, VarColorLine stops, a variable ClipBox, the ItemVariationStore and
  // the 'no variation' marker. Chrome's font-variation-settings 'VARX' 0/500/1000 map to normalized coordinates 0/0.5/1.
  double worst = 0;
  for (int v : {0, 500, 1000}) {
    ColrFixture f = loadColr("colr-var-test.ttf", {v / 1000.f}, 'L');
    REQUIRE_TRUE(f.colr != nullptr);
    auto ref = codec::decodeImage(mustRead("colr-var-test-" + std::to_string(v) + ".chrome.png"));
    REQUIRE_TRUE(ref != nullptr);
    RefPtr<gfx::Bitmap> expected = ref->frameAt(0), ours = renderGrid(f, gfx::Color::black(), {}, 'L');
    if (const char* dump = std::getenv("COLR_TEST_DUMP")) {
      Bytes png = codec::encodePng(*ours);
      std::ofstream(std::string(dump) + ".var" + std::to_string(v) + ".png", std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    }
    for (int i = 0; i < 12; ++i) {
      double e = cellError(*ours, *expected, i);
      worst = std::max(worst, e);
      if (std::getenv("COLR_TEST_DUMP")) std::printf("    VARX %d %c %.4f\n", v, 'A' + i, e);
      EXPECT_LE(e, 0.5) << "VARX " << v << " glyph " << static_cast<char>('A' + i) << " mean abs error " << e;
    }
  }
  std::printf("  variable COLR vs Chrome: worst cell mean abs error %.3f / 255\n", worst);
  // Without coordinates the default instance is drawn (deltas are only applied away from the default).
  ColrFixture d = loadColr("colr-var-test.ttf", {}, 'L'), z = loadColr("colr-var-test.ttf", {0.f}, 'L');
  REQUIRE_TRUE(d.colr != nullptr && z.colr != nullptr);
  EXPECT_EQ(cellError(*renderGrid(d, gfx::Color::black(), {}, 'L'), *renderGrid(z, gfx::Color::black(), {}, 'L'), 0), 0.0);
}

TEST(Colr, ForegroundPaletteSelectionAndOverrides) {
  ColrFixture f = loadColr();
  REQUIRE_TRUE(f.colr != nullptr);
  // RGBA32 of the pixel at (dx, dy) inside the cell of `glyph`; the pen origin of a cell is (10, 78) at 80 px, so a glyph box
  // (100..900 units) covers x 18..82, y 6..70 and the circle (center 500,500, r 400) is centered at (50, 38) with r 32.
  auto pixelAt = [&](const gfx::Bitmap& b, char glyph, int dx, int dy) {
    int i = glyph - 'A';
    return b.pixel((i % 5) * kCell + dx, (i / 5) * kCell + dy).toRGBA32();
  };
  auto rgb = [](int r, int g, int b) { return gfx::Color::fromRGBA8(static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)).toRGBA32(); };
  const uint32_t white = rgb(255, 255, 255), red = rgb(227, 46, 46);
  auto black = renderGrid(f, gfx::Color::black());
  auto green = renderGrid(f, gfx::Color::fromRGBA8(0, 160, 0));
  EXPECT_EQ(pixelAt(*black, 'W', 50, 38), rgb(0, 0, 0));  // palette index 0xFFFF = foreground
  EXPECT_EQ(pixelAt(*green, 'W', 50, 38), rgb(0, 160, 0));
  EXPECT_EQ(pixelAt(*green, 'B', 50, 38), pixelAt(*black, 'B', 50, 38));  // other glyphs ignore it
  // Palette 1 (dark) and an override of entry 0.
  ColorPaintOptions dark;
  dark.palette = 1;
  auto d = renderGrid(f, gfx::Color::black(), dark);
  EXPECT_EQ(pixelAt(*d, 'B', 50, 38), rgb(255, 128, 128));
  ColorPaintOptions over;
  over.overrides.push_back({0, gfx::Color::fromRGBA8(1, 2, 3)});
  auto o = renderGrid(f, gfx::Color::black(), over);
  EXPECT_EQ(pixelAt(*o, 'B', 50, 38), rgb(1, 2, 3));
  EXPECT_EQ(pixelAt(*o, 'V', 50, 38), rgb(1, 2, 3));  // through PaintColrGlyph
  // Out-of-range palette: layers that cannot resolve a color are skipped, nothing crashes.
  ColorPaintOptions missing;
  missing.palette = 7;
  auto m = renderGrid(f, gfx::Color::black(), missing);
  EXPECT_EQ(pixelAt(*m, 'B', 50, 38), white);
  EXPECT_EQ(pixelAt(*m, 'W', 50, 38), rgb(0, 0, 0));
  // Spot checks of the paint semantics themselves (the Chrome comparison above covers the rest).
  EXPECT_EQ(pixelAt(*black, 'A', 50, 38), rgb(38, 76, 230));  // v0: circle layer over the square layer
  EXPECT_EQ(pixelAt(*black, 'A', 22, 10), red);
  EXPECT_EQ(pixelAt(*black, 'Q', 50, 38), white);  // DEST_OUT punches the circle out of the square
  EXPECT_EQ(pixelAt(*black, 'Q', 22, 10), red);
  EXPECT_EQ(pixelAt(*black, 'X', 22, 38), white);  // left of the ClipBox (200 units = x 26): nothing is drawn
  EXPECT_EQ(pixelAt(*black, 'X', 30, 20), rgb(46, 178, 64));
  EXPECT_EQ(pixelAt(*black, 'X', 70, 58), rgb(46, 178, 64));
  EXPECT_EQ(pixelAt(*black, 'X', 78, 38), white);  // right of the box (800 units = x 74)
  uint32_t left = pixelAt(*black, 'C', 22, 30), right = pixelAt(*black, 'C', 78, 30);  // linear gradient runs red -> blue
  EXPECT_GT(left >> 24, right >> 24);
  EXPECT_LT((left >> 8) & 255, (right >> 8) & 255);
}

namespace {

// Hand-built COLR v1 tables for the graph-safety tests (header 34 bytes, BaseGlyphList, LayerList).
Bytes colrHeader(uint32_t baseList, uint32_t layerList) {
  ByteWriter w;
  w.u16be(1);
  w.u16be(0);
  w.u32be(0);
  w.u32be(0);
  w.u16be(0);
  w.u32be(baseList);
  w.u32be(layerList);
  w.u32be(0);
  w.u32be(0);
  w.u32be(0);
  return std::move(w.bytes());
}

}  // namespace

TEST(Colr, CyclesAndExponentialGraphsAreBounded) {
  RefPtr<FontData> font = FontData::loadFromMemory(SharedBuffer::create(mustRead("colr-test.ttf")));
  REQUIRE_TRUE(font != nullptr);
  ::Canvas canvas(64, 64);
  gfx::ExtCanvas ext(canvas);
  // Glyph 1 paints PaintColrGlyph(glyph 1): a one-paint cycle.
  {
    Bytes t = colrHeader(34, 0);
    ByteWriter w;
    w.u32be(1);
    w.u16be(1);
    w.u32be(10);
    t.insert(t.end(), w.bytes().begin(), w.bytes().end());
    t.insert(t.end(), {11, 0, 1});
    auto colr = makeColorGlyphs(font, t, {});
    REQUIRE_TRUE(colr != nullptr);
    EXPECT_TRUE(colr->hasPaintGraph(1));
    EXPECT_FALSE(colr->paint(1, ext, 40, gfx::Color::black()));
  }
  // 24 levels of PaintColrLayers with two layers each pointing at the next level: 2^24 paints without a node budget.
  {
    const int levels = 24;
    ByteWriter list;
    list.u32be(2 * levels);
    size_t listSize = 4 + 8 * levels;
    size_t baseListSize = 4 + 6;
    size_t paintsStart = 34 + baseListSize + listSize;  // absolute offset of level 0's paint
    // Paint offsets in the layer list are relative to the layer list start.
    for (int i = 0; i < levels; ++i) {
      uint32_t target = static_cast<uint32_t>(paintsStart - (34 + baseListSize) + 6 * (i + 1));
      list.u32be(target);
      list.u32be(target);
    }
    Bytes t = colrHeader(34, static_cast<uint32_t>(34 + baseListSize));
    ByteWriter base;
    base.u32be(1);
    base.u16be(1);
    base.u32be(static_cast<uint32_t>(baseListSize + listSize));  // paint of level 0, relative to the base glyph list
    t.insert(t.end(), base.bytes().begin(), base.bytes().end());
    t.insert(t.end(), list.bytes().begin(), list.bytes().end());
    for (int i = 0; i < levels; ++i) {
      ByteWriter p;
      p.u8(1);
      p.u8(2);
      p.u32be(static_cast<uint32_t>(2 * i));
      t.insert(t.end(), p.bytes().begin(), p.bytes().end());
    }
    t.insert(t.end(), {2, 0xFF, 0xFF, 0x40, 0x00});  // final PaintSolid, foreground
    auto colr = makeColorGlyphs(font, t, {});
    REQUIRE_TRUE(colr != nullptr);
    EXPECT_FALSE(colr->paint(1, ext, 40, gfx::Color::black()));  // budget exhausted, returns instead of 16M paints
  }
}

TEST(Colr, CorruptTablesNeverCrash) {
  ColrFixture f = loadColr();
  REQUIRE_TRUE(f.colr != nullptr);
  ByteSpan cpal = f.font->table(T('C', 'P', 'A', 'L'));
  ::Canvas canvas(48, 48);
  gfx::ExtCanvas ext(canvas);
  int created = 0, painted = 0;
  auto exercise = [&](const Bytes& colr) {
    auto c = makeColorGlyphs(f.font, colr, cpal);
    if (!c) return;
    ++created;
    for (char g = 'A'; g <= 'Y'; ++g) {
      ext.save();
      if (c->paint(f.glyph[g], ext, 40.f, gfx::Color::black())) ++painted;
      (void)c->clipBox(f.glyph[g]);
      (void)c->layersV0(f.glyph[g]);
      ext.restore();
    }
  };
  for (size_t len = 0; len < f.colrCopy.size(); len += 3) exercise(Bytes(f.colrCopy.begin(), f.colrCopy.begin() + static_cast<long>(len)));
  for (int i = 0; i < 250; ++i) {
    Bytes b = f.colrCopy;
    for (int k = 0; k < 1 + static_cast<int>(rnd() % 4); ++k) b[rnd() % b.size()] = static_cast<uint8_t>(rnd());
    exercise(b);
  }
  EXPECT_GT(created, 100);
  EXPECT_GT(painted, 100);
  // Corrupt CPAL too.
  for (int i = 0; i < 100; ++i) {
    Bytes p(cpal.begin(), cpal.end());
    for (int k = 0; k < 3; ++k) p[rnd() % p.size()] = static_cast<uint8_t>(rnd());
    auto c = makeColorGlyphs(f.font, f.colrCopy, p);
    if (c) c->paint(f.glyph['B'], ext, 40.f, gfx::Color::black());
    (void)Cpal::parse(p);
  }
}

// ======================================== sbix / CBDT / SVG ===========================================================

namespace {

void expectPixel(const RefPtr<gfx::Bitmap>& b, int x, int y, int r, int g, int bl, int a) {
  REQUIRE_TRUE(b != nullptr);
  gfx::Color c = b->pixel(x, y);
  EXPECT_EQ(c.r8(), r);
  EXPECT_EQ(c.g8(), g);
  EXPECT_EQ(c.b8(), bl);
  EXPECT_EQ(c.a8(), a);
}

std::unique_ptr<BitmapGlyphs> bitmapsFrom(const RefPtr<FontData>& font) {
  return BitmapGlyphs::create(font->table(T('s', 'b', 'i', 'x')), font->glyphCount(), font->table(T('C', 'B', 'L', 'C')),
                              font->table(T('C', 'B', 'D', 'T')));
}

}  // namespace

TEST(Sbix, StrikeSelectionOriginsDupeAndPng) {
  RefPtr<FontData> font = FontData::loadFromMemory(SharedBuffer::create(mustRead("bitmap-sbix.ttf")));
  REQUIRE_TRUE(font != nullptr);
  auto bm = bitmapsFrom(font);
  REQUIRE_TRUE(bm != nullptr);
  EXPECT_TRUE((bm->strikePpems() == std::vector<int>{20, 40, 160}));
  EXPECT_TRUE(bm->hasGlyph(1));
  EXPECT_TRUE(bm->hasGlyph(3));
  EXPECT_FALSE(bm->hasGlyph(4));
  EXPECT_FALSE(bm->hasGlyph(0));
  EXPECT_FALSE(bm->hasGlyph(999));
  // Glyph 1: smallest strike >= size, else the largest.
  auto g = bm->glyph(1, 16);
  REQUIRE_TRUE(g.has_value());
  EXPECT_EQ(g->strikePpem, 20);
  EXPECT_NEAR(g->scale, 0.8f, 1e-6);
  EXPECT_EQ(g->bitmap->width(), 8);
  EXPECT_EQ(g->offset.x, 1.f);
  EXPECT_EQ(g->offset.y, -10.f);  // origin offset (1, 2) is the lower-left corner: top = -(2 + 8)
  expectPixel(g->bitmap, 0, 0, 10, 10, 245, 128);
  expectPixel(g->bitmap, 3, 2, 34, 26, 245, 131);
  g = bm->glyph(1, 20);
  EXPECT_EQ(g->strikePpem, 20);
  g = bm->glyph(1, 21);
  EXPECT_EQ(g->strikePpem, 40);
  EXPECT_EQ(g->bitmap->width(), 16);
  EXPECT_EQ(g->offset.y, -20.f);
  g = bm->glyph(1, 100);
  EXPECT_EQ(g->strikePpem, 160);
  EXPECT_NEAR(g->scale, 100.f / 160, 1e-6);
  EXPECT_EQ(g->offset.y, -44.f);  // origin y -20, height 64
  expectPixel(g->bitmap, 5, 5, 50, 50, 245, 255);
  g = bm->glyph(1, 1000);
  EXPECT_EQ(g->strikePpem, 160);
  EXPECT_NEAR(g->scale, 6.25f, 1e-6);
  // 'dupe' at ppem 40 redirects glyph 2 to glyph 1's image; ppem 20 has its own picture.
  g = bm->glyph(2, 40);
  REQUIRE_TRUE(g.has_value());
  EXPECT_EQ(g->bitmap->width(), 16);
  expectPixel(g->bitmap, 0, 0, 10, 10, 245, 128);
  g = bm->glyph(2, 16);
  EXPECT_EQ(g->bitmap->width(), 10);
  expectPixel(g->bitmap, 0, 0, 40, 40, 215, 128);
  // Glyph 3 exists only at ppem 40; negative origin offsets.
  g = bm->glyph(3, 16);
  REQUIRE_TRUE(g.has_value());
  EXPECT_EQ(g->strikePpem, 40);
  EXPECT_EQ(g->bitmap->width(), 12);
  EXPECT_EQ(g->bitmap->height(), 14);
  EXPECT_EQ(g->offset.x, -3.f);
  EXPECT_EQ(g->offset.y, -9.f);
  EXPECT_FALSE(bm->glyph(4, 16).has_value());
  EXPECT_FALSE(bm->glyph(1, 0).has_value());
  EXPECT_FALSE(bm->glyph(1, -3).has_value());
  EXPECT_FALSE(bm->glyph(1, std::nanf("")).has_value());
}

TEST(Cbdt, AllIndexAndImageFormats) {
  RefPtr<FontData> font = FontData::loadFromMemory(SharedBuffer::create(mustRead("bitmap-cbdt.ttf")));
  REQUIRE_TRUE(font != nullptr);
  auto bm = bitmapsFrom(font);
  REQUIRE_TRUE(bm != nullptr);
  EXPECT_TRUE((bm->strikePpems() == std::vector<int>{16, 32, 64, 96, 128}));
  // Index format 1 + image format 17 (small metrics).
  auto g = bm->glyph(1, 16);
  REQUIRE_TRUE(g.has_value());
  EXPECT_EQ(g->strikePpem, 16);
  EXPECT_EQ(g->scale, 1.f);
  EXPECT_EQ(g->bitmap->width(), 8);
  EXPECT_EQ(g->offset.x, 1.f);
  EXPECT_EQ(g->offset.y, -7.f);
  EXPECT_EQ(g->advance, 9.f);
  expectPixel(g->bitmap, 0, 0, 10, 10, 245, 128);
  g = bm->glyph(2, 5);
  EXPECT_EQ(g->strikePpem, 16);
  EXPECT_EQ(g->bitmap->width(), 10);
  EXPECT_EQ(g->offset.y, -6.f);
  EXPECT_EQ(g->advance, 11.f);
  // Index format 3 + image format 18 (big metrics).
  g = bm->glyph(1, 30);
  EXPECT_EQ(g->strikePpem, 32);
  EXPECT_NEAR(g->scale, 30.f / 32, 1e-6);
  EXPECT_EQ(g->offset.x, 2.f);
  EXPECT_EQ(g->offset.y, -14.f);
  EXPECT_EQ(g->advance, 18.f);
  g = bm->glyph(3, 10);  // glyph 3 only exists in the 32 ppem strike
  REQUIRE_TRUE(g.has_value());
  EXPECT_EQ(g->strikePpem, 32);
  EXPECT_EQ(g->offset.x, -1.f);
  EXPECT_EQ(g->offset.y, -13.f);
  EXPECT_EQ(g->bitmap->height(), 14);
  // Index format 2 + image format 19 (metrics from the index subtable).
  g = bm->glyph(2, 64);
  REQUIRE_TRUE(g.has_value());
  EXPECT_EQ(g->strikePpem, 64);
  EXPECT_EQ(g->bitmap->width(), 32);
  EXPECT_EQ(g->offset.x, 3.f);
  EXPECT_EQ(g->offset.y, -30.f);
  EXPECT_EQ(g->advance, 36.f);
  expectPixel(g->bitmap, 0, 0, 40, 40, 215, 128);
  // Index format 4 (sparse glyph/offset pairs) + 17: glyph 4 first appears at ppem 96.
  g = bm->glyph(4, 20);
  REQUIRE_TRUE(g.has_value());
  EXPECT_EQ(g->strikePpem, 96);
  EXPECT_EQ(g->bitmap->width(), 24);
  EXPECT_EQ(g->bitmap->height(), 20);
  EXPECT_EQ(g->offset.y, -18.f);
  expectPixel(g->bitmap, 0, 0, 120, 120, 135, 128);
  // Index format 5 (constant size, glyph id array) + 19: glyphs 2 and 4 at ppem 128.
  g = bm->glyph(2, 100);
  EXPECT_EQ(g->strikePpem, 128);
  EXPECT_EQ(g->bitmap->width(), 40);
  EXPECT_EQ(g->offset.x, 4.f);
  EXPECT_EQ(g->offset.y, -36.f);
  g = bm->glyph(4, 128);
  EXPECT_EQ(g->strikePpem, 128);
  expectPixel(g->bitmap, 39, 0, 120 + 8 * 39 - 256, 120, 135, 128 + 39);
  EXPECT_FALSE(bm->hasGlyph(0));
  EXPECT_FALSE(bm->hasGlyph(5));
  EXPECT_FALSE(bm->glyph(3, 90000).has_value() && bm->glyph(3, 90000)->strikePpem != 32);
  // Sweep: corrupt CBLC/CBDT/sbix bytes never crash.
  ByteSpan cblc = font->table(T('C', 'B', 'L', 'C')), cbdt = font->table(T('C', 'B', 'D', 'T'));
  for (int i = 0; i < 3000; ++i) {
    Bytes a(cblc.begin(), cblc.end()), b(cbdt.begin(), cbdt.end());
    for (int k = 0; k < 1 + static_cast<int>(rnd() % 3); ++k) a[rnd() % a.size()] = static_cast<uint8_t>(rnd());
    if (i % 4 == 0) b[rnd() % b.size()] = static_cast<uint8_t>(rnd());
    if (i % 7 == 0) a.resize(rnd() % a.size());
    auto c = BitmapGlyphs::create(ByteSpan(), 5, a, b);
    if (!c) continue;
    for (GlyphId gid = 0; gid < 6; ++gid)
      for (float size : {8.f, 40.f, 200.f}) (void)c->glyph(gid, size);
  }
  ByteSpan sbix = RefPtr<FontData>(FontData::loadFromMemory(SharedBuffer::create(mustRead("bitmap-sbix.ttf"))))->table(T('s', 'b', 'i', 'x'));
  for (int i = 0; i < 3000; ++i) {
    Bytes a(sbix.begin(), sbix.end());
    for (int k = 0; k < 1 + static_cast<int>(rnd() % 3); ++k) a[rnd() % a.size()] = static_cast<uint8_t>(rnd());
    if (i % 5 == 0) a.resize(rnd() % a.size());
    auto c = BitmapGlyphs::create(a, 5, ByteSpan(), ByteSpan());
    if (!c) continue;
    for (GlyphId gid = 0; gid < 6; ++gid)
      for (float size : {8.f, 40.f, 200.f}) (void)c->glyph(gid, size);
  }
}

TEST(Sbix, AppleColorEmojiBitmapsHaveRealMetrics) {
  const char* path = "/System/Library/Fonts/Apple Color Emoji.ttc";
  auto bytes = readFile(path);
  if (!bytes) return;  // not macOS
  RefPtr<FontData> font = FontData::loadFromMemory(SharedBuffer::create(std::move(*bytes)));
  REQUIRE_TRUE(font != nullptr);
  auto bm = bitmapsFrom(font);
  REQUIRE_TRUE(bm != nullptr);
  auto ppems = bm->strikePpems();
  REQUIRE_FALSE(ppems.empty());
  EXPECT_EQ(ppems.back(), 160);
  size_t found = 0, withPixels = 0;
  for (uint32_t cp : {0x1F600u, 0x1F602u, 0x1F680u, 0x1F34Eu, 0x2764u, 0x1F44Du, 0x1F1FAu}) {
    GlyphId g = font->glyphForCodePoint(cp);
    if (g == kMissingGlyph) continue;
    auto glyph = bm->glyph(g, 16);
    if (!glyph) continue;
    ++found;
    EXPECT_GT(glyph->bitmap->width(), 8);
    EXPECT_GT(glyph->bitmap->height(), 8);
    EXPECT_NEAR(glyph->scale, 16.f / glyph->strikePpem, 1e-5);
    EXPECT_LT(glyph->offset.y, 0.f);  // the image sits above the baseline's descent line
    bool opaque = false;
    for (int y = 0; y < glyph->bitmap->height() && !opaque; ++y)
      for (int x = 0; x < glyph->bitmap->width(); ++x)
        if (glyph->bitmap->pixel(x, y).a8() > 200) {
          opaque = true;
          break;
        }
    if (opaque) ++withPixels;
    if (cp == 0x1F600u) std::printf("  Apple Color Emoji U+1F600 at 16px: strike %d ppem, bitmap %dx%d, offset (%.0f, %.0f)\n", glyph->strikePpem, glyph->bitmap->width(), glyph->bitmap->height(), glyph->offset.x, glyph->offset.y);
  }
  EXPECT_GE(found, 4u);
  EXPECT_EQ(withPixels, found);
}

TEST(Svg, DocumentsAreExposedAsBytes) {
  RefPtr<FontData> font = FontData::loadFromMemory(SharedBuffer::create(mustRead("svg-test.ttf")));
  REQUIRE_TRUE(font != nullptr);
  auto svg = SvgGlyphs::create(font->table(T('S', 'V', 'G', ' ')));
  REQUIRE_TRUE(svg != nullptr);
  EXPECT_EQ(svg->documentCount(), 2u);
  EXPECT_TRUE(svg->hasGlyph(1));
  EXPECT_TRUE(svg->hasGlyph(3));
  EXPECT_FALSE(svg->hasGlyph(0));
  EXPECT_FALSE(svg->hasGlyph(4));
  auto d1 = svg->document(1);
  REQUIRE_TRUE(d1.has_value());
  EXPECT_EQ(d1->elementId, "glyph1");
  EXPECT_EQ(d1->firstGlyph, 1);
  EXPECT_EQ(d1->lastGlyph, 1);
  std::string text1(asStringView(d1->svg->span()));
  EXPECT_EQ(text1.rfind("<svg", 0), 0u);
  EXPECT_NE(text1.find("id=\"glyph1\""), std::string::npos);
  auto d2 = svg->document(2), d3 = svg->document(3);  // one gzip document for glyphs 2..3
  REQUIRE_TRUE(d2.has_value() && d3.has_value());
  EXPECT_EQ(d2->elementId, "glyph2");
  EXPECT_EQ(d3->elementId, "glyph3");
  EXPECT_TRUE(d2->svg.get() == d3->svg.get());  // decompressed once, shared
  std::string text2(asStringView(d2->svg->span()));
  EXPECT_EQ(text2.rfind("<svg", 0), 0u);
  EXPECT_NE(text2.find("id=\"glyph3\""), std::string::npos);
  EXPECT_EQ(d2->firstGlyph, 2);
  EXPECT_EQ(d2->lastGlyph, 3);
  EXPECT_FALSE(svg->document(0).has_value());
  EXPECT_FALSE(svg->document(4).has_value());
}

TEST(Svg, GzipBombAndCorruptTables) {
  // One gzip document that inflates to 20 MB (limit 8 MB): refused without producing 20 MB.
  Bytes zeros(20u << 20, ' ');
  Bytes gz = codec::deflateGzip(zeros, 1);
  zeros = Bytes();
  ByteWriter w;
  w.u16be(0);
  w.u32be(10);
  w.u32be(0);
  w.u16be(1);
  w.u16be(1);
  w.u16be(1);
  w.u32be(14);
  w.u32be(static_cast<uint32_t>(gz.size()));
  w.append(gz);
  auto svg = SvgGlyphs::create(w.bytes());
  REQUIRE_TRUE(svg != nullptr);
  EXPECT_FALSE(svg->document(1).has_value());
  // Hostile tables: truncation and random corruption of the real one.
  RefPtr<FontData> font = FontData::loadFromMemory(SharedBuffer::create(mustRead("svg-test.ttf")));
  ByteSpan t = font->table(T('S', 'V', 'G', ' '));
  for (size_t len = 0; len <= t.size(); ++len) {
    auto s = SvgGlyphs::create(t.first(len));
    if (s)
      for (GlyphId g = 0; g < 5; ++g) (void)s->document(g);
  }
  for (int i = 0; i < 3000; ++i) {
    Bytes b(t.begin(), t.end());
    for (int k = 0; k < 1 + static_cast<int>(rnd() % 3); ++k) b[rnd() % b.size()] = static_cast<uint8_t>(rnd());
    auto s = SvgGlyphs::create(b);
    if (s)
      for (GlyphId g = 0; g < 5; ++g) (void)s->document(g);
  }
}
