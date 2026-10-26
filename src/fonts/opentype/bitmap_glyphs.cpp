// Owner: fonts-containers-color. sbix and CBDT/CBLC bitmap strikes.
#include "fonts/opentype/bitmap_glyphs.h"

#include <algorithm>
#include <cmath>

#include "codec/image_decoder.h"

namespace web::fonts::opentype {

namespace {

constexpr uint32_t kPng = 0x706E6720, kJpg = 0x6A706720, kDupe = 0x64757065;  // 'png ', 'jpg ', 'dupe'
constexpr int kMaxDupeDepth = 4;

struct Strike {
  bool sbix = false;
  int ppem = 0;
  // sbix: offset of the strike in the table. CBLC: offset of the BitmapSize record.
  size_t offset = 0;
  uint16_t startGlyph = 0, endGlyph = 0;
};

// Where one glyph's encoded image lives and its placement in bitmap pixels (y up for sbix origin, bearings for CBDT).
struct Located {
  ByteSpan image;
  bool haveMetrics = false;
  int bearingX = 0, bearingY = 0, advance = 0;  // CBDT; for sbix bearingX/Y are originOffsetX/Y (lower-left, y up)
  bool lowerLeft = false;
};

}  // namespace

struct BitmapGlyphs::Impl {
  ByteSpan sbix, cblc, cbdt;
  int glyphCount = 0;
  std::vector<Strike> strikes;

  // sbix (Apple): strike -> glyphDataOffset[g .. g+1] -> originOffsetX, originOffsetY, graphicType, data.
  bool locateSbix(const Strike& s, GlyphId g, Located& out, int depth = 0) const {
    ByteReader r(sbix);
    size_t table = s.offset + 4 + 4ull * g;
    uint32_t a = r.u32beAt(table), b = r.u32beAt(table + 4);
    if (g >= glyphCount || table + 8 > sbix.size() || b <= a || b - a < 8 || s.offset + b > sbix.size()) return false;
    ByteSpan rec = sbix.subspan(s.offset + a, b - a);
    uint32_t type = ByteReader(rec).u32beAt(4);
    if (type == kDupe) {
      if (rec.size() < 10 || depth >= kMaxDupeDepth) return false;
      return locateSbix(s, ByteReader(rec).u16beAt(8), out, depth + 1);
    }
    if (type != kPng && type != kJpg) return false;
    out.image = rec.subspan(8);
    out.haveMetrics = true;
    out.lowerLeft = true;
    out.bearingX = ByteReader(rec).i16beAt(0);
    out.bearingY = ByteReader(rec).i16beAt(2);
    return true;
  }

  // CBLC/CBDT: BitmapSize -> IndexSubTableArray -> IndexSubTable (formats 1-5) -> CBDT image (formats 17-19).
  bool locateCbdt(const Strike& s, GlyphId g, Located& out) const {
    ByteReader r(cblc);
    uint32_t arrayOffset = r.u32beAt(s.offset), numTables = r.u32beAt(s.offset + 8);
    for (uint32_t i = 0; i < numTables; ++i) {
      size_t rec = static_cast<size_t>(arrayOffset) + 8ull * i;
      if (rec + 8 > cblc.size()) return false;
      uint16_t first = r.u16beAt(rec), last = r.u16beAt(rec + 2);
      if (g < first || g > last) continue;
      size_t sub = static_cast<size_t>(arrayOffset) + r.u32beAt(rec + 4);
      if (sub + 8 > cblc.size()) return false;
      uint16_t indexFormat = r.u16beAt(sub), imageFormat = r.u16beAt(sub + 2);
      uint32_t imageDataOffset = r.u32beAt(sub + 4);
      size_t idx = g - first;
      size_t count = static_cast<size_t>(last) - first + 1;
      uint64_t start = 0, end = 0;
      bool haveBig = false;
      int bigBearingX = 0, bigBearingY = 0, bigAdvance = 0;
      auto bigMetrics = [&](size_t at) {  // BigGlyphMetrics: height, width, horiBearingX, horiBearingY, horiAdvance, vert...
        haveBig = true;
        bigBearingX = static_cast<int8_t>(r.u8At(at + 2));
        bigBearingY = static_cast<int8_t>(r.u8At(at + 3));
        bigAdvance = r.u8At(at + 4);
      };
      switch (indexFormat) {
        case 1:
          if (sub + 8 + 4 * (count + 1) > cblc.size()) return false;
          start = r.u32beAt(sub + 8 + 4 * idx);
          end = r.u32beAt(sub + 8 + 4 * (idx + 1));
          break;
        case 2:
          if (sub + 20 > cblc.size()) return false;
          start = static_cast<uint64_t>(r.u32beAt(sub + 8)) * idx;
          end = start + r.u32beAt(sub + 8);
          bigMetrics(sub + 12);
          break;
        case 3:
          if (sub + 8 + 2 * (count + 1) > cblc.size()) return false;
          start = r.u16beAt(sub + 8 + 2 * idx);
          end = r.u16beAt(sub + 8 + 2 * (idx + 1));
          break;
        case 4: {
          uint32_t n = r.u32beAt(sub + 8);
          if (sub + 12 + 4ull * (n + 1) > cblc.size()) return false;
          bool found = false;
          for (uint32_t k = 0; k < n; ++k)  // glyph/offset pairs, sorted by glyph id; a final pair gives the end
            if (r.u16beAt(sub + 12 + 4ull * k) == g) {
              start = r.u16beAt(sub + 12 + 4ull * k + 2);
              end = r.u16beAt(sub + 12 + 4ull * (k + 1) + 2);
              found = true;
              break;
            }
          if (!found) continue;
          break;
        }
        case 5: {
          if (sub + 24 > cblc.size()) return false;
          uint32_t size = r.u32beAt(sub + 8), n = r.u32beAt(sub + 20);
          if (sub + 24 + 2ull * n > cblc.size()) return false;
          bool found = false;
          for (uint32_t k = 0; k < n; ++k)
            if (r.u16beAt(sub + 24 + 2ull * k) == g) {
              start = static_cast<uint64_t>(size) * k;
              end = start + size;
              found = true;
              break;
            }
          if (!found) continue;
          bigMetrics(sub + 12);
          break;
        }
        default:
          return false;
      }
      if (end <= start) return false;  // an empty range: the glyph has no image in this strike
      uint64_t at = static_cast<uint64_t>(imageDataOffset) + start;
      if (at + (end - start) > cbdt.size()) return false;
      ByteSpan rec2 = cbdt.subspan(static_cast<size_t>(at), static_cast<size_t>(end - start));
      ByteReader d(rec2);
      size_t header;
      if (imageFormat == 17) {  // SmallGlyphMetrics: height, width, bearingX, bearingY, advance; then dataLength
        out.bearingX = static_cast<int8_t>(d.u8At(2));
        out.bearingY = static_cast<int8_t>(d.u8At(3));
        out.advance = d.u8At(4);
        out.haveMetrics = true;
        header = 5;
      } else if (imageFormat == 18) {  // BigGlyphMetrics (8 bytes)
        out.bearingX = static_cast<int8_t>(d.u8At(2));
        out.bearingY = static_cast<int8_t>(d.u8At(3));
        out.advance = d.u8At(4);
        out.haveMetrics = true;
        header = 8;
      } else if (imageFormat == 19) {  // metrics live in the index subtable
        out.bearingX = bigBearingX;
        out.bearingY = bigBearingY;
        out.advance = bigAdvance;
        out.haveMetrics = haveBig;
        header = 0;
      } else {
        return false;  // 1, 2, 5-9 are monochrome/grey bitmap formats: not color glyphs
      }
      uint32_t len = d.u32beAt(header);
      if (header + 4ull + len > rec2.size()) return false;
      out.image = rec2.subspan(header + 4, len);
      return true;
    }
    return false;
  }

  bool locate(const Strike& s, GlyphId g, Located& out) const { return s.sbix ? locateSbix(s, g, out) : locateCbdt(s, g, out); }
};

BitmapGlyphs::BitmapGlyphs(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
BitmapGlyphs::~BitmapGlyphs() = default;

std::unique_ptr<BitmapGlyphs> BitmapGlyphs::create(ByteSpan sbix, int glyphCount, ByteSpan cblc, ByteSpan cbdt) {
  auto impl = std::make_unique<Impl>();
  impl->sbix = sbix;
  impl->cblc = cblc;
  impl->cbdt = cbdt;
  impl->glyphCount = glyphCount;
  if (glyphCount > 0 && sbix.size() >= 8) {
    ByteReader r(sbix);
    uint16_t version = r.u16be();
    r.u16be();  // flags
    uint32_t n = r.u32be();
    if (version == 1 && static_cast<uint64_t>(n) * 4 + 8 <= sbix.size()) {
      for (uint32_t i = 0; i < n; ++i) {
        uint32_t off = r.u32be();
        // A strike is ppem, ppi and glyphDataOffset[glyphCount + 1].
        if (static_cast<uint64_t>(off) + 4 + 4ull * (glyphCount + 1) > sbix.size()) continue;
        Strike s;
        s.sbix = true;
        s.offset = off;
        s.ppem = ByteReader(sbix).u16beAt(off);
        s.endGlyph = static_cast<uint16_t>(std::min(glyphCount - 1, 0xFFFF));
        if (s.ppem > 0) impl->strikes.push_back(s);
      }
    }
  }
  if (cblc.size() >= 8 && cbdt.size() >= 4) {
    ByteReader r(cblc);
    uint16_t major = r.u16be();
    r.u16be();
    uint32_t n = r.u32be();
    if ((major == 2 || major == 3) && static_cast<uint64_t>(n) * 48 + 8 <= cblc.size()) {
      for (uint32_t i = 0; i < n; ++i) {
        size_t at = 8 + 48ull * i;
        Strike s;
        s.offset = at;
        s.startGlyph = r.u16beAt(at + 40);
        s.endGlyph = r.u16beAt(at + 42);
        s.ppem = r.u8At(at + 45);  // ppemY
        if (s.ppem > 0) impl->strikes.push_back(s);
      }
    }
  }
  if (impl->strikes.empty()) return nullptr;
  std::stable_sort(impl->strikes.begin(), impl->strikes.end(), [](const Strike& a, const Strike& b) { return a.ppem < b.ppem; });
  return std::unique_ptr<BitmapGlyphs>(new BitmapGlyphs(std::move(impl)));
}

bool BitmapGlyphs::hasGlyph(GlyphId g) const {
  Located loc;
  for (const Strike& s : impl_->strikes)
    if (impl_->locate(s, g, loc)) return true;
  return false;
}

std::vector<int> BitmapGlyphs::strikePpems() const {
  std::vector<int> out;
  for (const Strike& s : impl_->strikes)
    if (out.empty() || out.back() != s.ppem) out.push_back(s.ppem);
  return out;
}

std::optional<BitmapGlyphs::Glyph> BitmapGlyphs::glyph(GlyphId g, float pixelSize) const {
  if (!(pixelSize > 0) || !std::isfinite(pixelSize)) return std::nullopt;
  // Strikes are sorted by ppem: the first with ppem >= pixelSize that holds the glyph, else the largest that does.
  const Strike* best = nullptr;
  Located loc, bestLoc;
  for (const Strike& s : impl_->strikes) {
    if (!impl_->locate(s, g, loc)) continue;
    best = &s;
    bestLoc = loc;
    if (s.ppem >= pixelSize) break;
  }
  if (!best) return std::nullopt;
  auto image = codec::decodeImage(bestLoc.image);
  if (!image || image->frameCount() == 0) return std::nullopt;
  Glyph out;
  out.bitmap = image->frameAt(0);
  if (!out.bitmap || out.bitmap->isEmpty()) return std::nullopt;
  out.strikePpem = best->ppem;
  out.scale = pixelSize / static_cast<float>(best->ppem);
  out.advance = static_cast<float>(bestLoc.advance);
  const float h = static_cast<float>(out.bitmap->height());
  if (bestLoc.lowerLeft) out.offset = gfx::Point(static_cast<float>(bestLoc.bearingX), -(static_cast<float>(bestLoc.bearingY) + h));
  else if (bestLoc.haveMetrics) out.offset = gfx::Point(static_cast<float>(bestLoc.bearingX), -static_cast<float>(bestLoc.bearingY));
  else out.offset = gfx::Point(0, -h);
  return out;
}

}  // namespace web::fonts::opentype
