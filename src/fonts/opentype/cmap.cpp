// Owner: fonts-outlines. 'cmap' subtable formats 0, 2, 4, 6, 10, 12, 13, 14 (see cmap.h).
#include "fonts/opentype/cmap.h"

#include <algorithm>

#include "fonts/opentype/metrics.h"

namespace web::fonts::opentype {

namespace {

constexpr uint32_t kMaxCodePoint = 0x10FFFF;

bool formatSupported(uint16_t f) { return f == 0 || f == 2 || f == 4 || f == 6 || f == 10 || f == 12 || f == 13; }

// Subtable preference (higher is better); -1 = not a character subtable we use.
int scoreFor(uint16_t platform, uint16_t encoding) {
  if (platform == 3 && encoding == 10) return 100;
  if (platform == 0 && encoding == 6) return 99;
  if (platform == 0 && encoding == 4) return 98;
  if (platform == 3 && encoding == 1) return 90;
  if (platform == 0 && encoding == 3) return 89;
  if (platform == 0 && encoding == 2) return 88;
  if (platform == 0 && encoding == 1) return 87;
  if (platform == 0 && encoding == 0) return 86;
  if (platform == 3 && encoding == 0) return 50;  // Microsoft Symbol
  if (platform == 1 && encoding == 0) return 10;  // Macintosh Roman
  return -1;
}

int macRomanCodeFor(uint32_t cp) {
  if (cp < 0x80) return static_cast<int>(cp);
  for (int c = 0x80; c < 0x100; ++c)
    if (macRomanToUnicode(static_cast<uint8_t>(c)) == cp) return c;
  return -1;
}

}  // namespace

std::optional<Cmap> Cmap::parse(ByteSpan table) {
  if (table.size() < 4) return std::nullopt;
  ByteReader r(table);
  r.u16be();  // version
  uint16_t n = r.u16be();
  Cmap cmap;
  cmap.data_ = table;
  int best = -1;
  for (uint16_t i = 0; i < n; ++i) {
    uint16_t platform = r.u16be(), encoding = r.u16be();
    uint32_t offset = r.u32be();
    if (r.failed()) break;
    if (offset + 2 > table.size()) continue;
    uint16_t format = r.u16beAt(offset);
    if (format == 14 && platform == 0 && encoding == 5) {
      if (!cmap.uvsOffset_) cmap.uvsOffset_ = offset;
      continue;
    }
    if (!formatSupported(format)) continue;
    int score = scoreFor(platform, encoding);
    if (score > best) {
      best = score;
      cmap.main_ = {offset, format, platform, encoding};
    }
  }
  if (best < 0) return std::nullopt;
  return cmap;
}

GlyphId Cmap::lookup(uint32_t cp) const {
  if (cp > kMaxCodePoint) return kMissingGlyph;
  if (main_.platform == 1) {  // Macintosh Roman subtable: translate the code point to a Mac Roman code first
    int code = macRomanCodeFor(cp);
    return code < 0 ? kMissingGlyph : lookupIn(main_, static_cast<uint32_t>(code));
  }
  GlyphId g = lookupIn(main_, cp);
  if (g == kMissingGlyph && main_.platform == 3 && main_.encoding == 0 && cp < 0x100) g = lookupIn(main_, 0xF000 + cp);
  return g;
}

GlyphId Cmap::lookupIn(const Subtable& st, uint32_t cp) const {
  ByteReader r(data_);
  const size_t base = st.offset;
  switch (st.format) {
    case 0: {  // 0: byte encoding table, 256 glyph ids
      if (cp > 0xFF) return kMissingGlyph;
      return r.u8At(base + 6 + cp);
    }
    case 2: {  // 2: high-byte mapping through table (legacy CJK)
      if (cp > 0xFFFF) return kMissingGlyph;
      const size_t headers = base + 6 + 512;  // after subHeaderKeys[256]
      size_t sub;
      uint32_t low;
      if (cp < 0x100) {
        if (r.u16beAt(base + 6 + cp * 2) != 0) return kMissingGlyph;  // a lead byte alone is not a character
        sub = 0;
        low = cp;
      } else {
        sub = r.u16beAt(base + 6 + (cp >> 8) * 2) / 8;
        if (sub == 0) return kMissingGlyph;
        low = cp & 0xFF;
      }
      const size_t h = headers + sub * 8;  // firstCode, entryCount, idDelta, idRangeOffset
      uint16_t firstCode = r.u16beAt(h), entryCount = r.u16beAt(h + 2);
      int16_t idDelta = r.i16beAt(h + 4);
      uint16_t idRangeOffset = r.u16beAt(h + 6);
      if (low < firstCode || low - firstCode >= entryCount) return kMissingGlyph;
      uint16_t g = r.u16beAt(h + 6 + idRangeOffset + (low - firstCode) * 2);
      return g ? static_cast<GlyphId>((g + idDelta) & 0xFFFF) : kMissingGlyph;
    }
    case 4: {  // 4: segment mapping to delta values
      if (cp > 0xFFFF) return kMissingGlyph;
      const uint32_t segCount = r.u16beAt(base + 6) / 2;
      const size_t ends = base + 14, starts = ends + segCount * 2 + 2, deltas = starts + segCount * 2,
                   offsets = deltas + segCount * 2;
      uint32_t lo = 0, hi = segCount;  // first segment whose endCode >= cp
      while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (r.u16beAt(ends + mid * 2) < cp) lo = mid + 1;
        else hi = mid;
      }
      if (lo >= segCount) return kMissingGlyph;
      uint16_t start = r.u16beAt(starts + lo * 2);
      if (cp < start) return kMissingGlyph;
      uint16_t delta = r.u16beAt(deltas + lo * 2), rangeOffset = r.u16beAt(offsets + lo * 2);
      if (rangeOffset == 0) return static_cast<GlyphId>((cp + delta) & 0xFFFF);
      if (rangeOffset == 0xFFFF) return kMissingGlyph;  // the usual last-segment filler: no glyph array entry
      uint16_t g = r.u16beAt(offsets + lo * 2 + rangeOffset + (cp - start) * 2);
      return g ? static_cast<GlyphId>((g + delta) & 0xFFFF) : kMissingGlyph;
    }
    case 6: {  // 6: trimmed table mapping
      if (cp > 0xFFFF) return kMissingGlyph;
      uint32_t first = r.u16beAt(base + 6), count = r.u16beAt(base + 8);
      return cp >= first && cp - first < count ? r.u16beAt(base + 10 + (cp - first) * 2) : kMissingGlyph;
    }
    case 10: {  // 10: trimmed array (32-bit)
      uint32_t first = r.u32beAt(base + 12), count = r.u32beAt(base + 16);
      return cp >= first && cp - first < count ? r.u16beAt(base + 20 + static_cast<size_t>(cp - first) * 2) : kMissingGlyph;
    }
    case 12:
    case 13: {  // 12: segmented coverage (consecutive glyphs); 13: many-to-one (every code point maps to startGlyph)
      const size_t groups = base + 16;
      const uint32_t n = std::min<uint64_t>(r.u32beAt(base + 12), data_.size() > groups ? (data_.size() - groups) / 12 : 0);
      uint32_t lo = 0, hi = n;
      while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        size_t at = groups + static_cast<size_t>(mid) * 12;
        uint32_t start = r.u32beAt(at), end = r.u32beAt(at + 4);
        if (cp < start) hi = mid;
        else if (cp > end) lo = mid + 1;
        else {
          uint32_t g = r.u32beAt(at + 8);
          if (st.format == 12) g += cp - start;
          return g > 0xFFFF ? kMissingGlyph : static_cast<GlyphId>(g);
        }
      }
      return kMissingGlyph;
    }
  }
  return kMissingGlyph;
}

Cmap::VariationResult Cmap::lookupVariation(uint32_t cp, uint32_t selector, GlyphId& glyph) const {
  // Format 14 (Unicode Variation Sequences): header u16 format, u32 length, u32 numVarSelectorRecords; records of
  // 11 bytes: u24 varSelector, u32 defaultUVSOffset, u32 nonDefaultUVSOffset (offsets from the subtable start).
  glyph = kMissingGlyph;
  if (!uvsOffset_) return VariationResult::NotInSequence;
  ByteReader r(data_);
  const size_t base = uvsOffset_;
  const uint32_t n = std::min<uint64_t>(r.u32beAt(base + 6), data_.size() > base + 10 ? (data_.size() - base - 10) / 11 : 0);
  uint32_t lo = 0, hi = n;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    size_t rec = base + 10 + static_cast<size_t>(mid) * 11;
    uint32_t vs = (static_cast<uint32_t>(r.u8At(rec)) << 16) | r.u16beAt(rec + 1);
    if (selector < vs) hi = mid;
    else if (selector > vs) lo = mid + 1;
    else {
      uint32_t defOff = r.u32beAt(rec + 3), nonDefOff = r.u32beAt(rec + 7);
      if (nonDefOff) {  // non-default UVS: u32 numUVSMappings, then {u24 unicodeValue, u16 glyphID}
        size_t t = base + nonDefOff;
        uint32_t count = std::min<uint64_t>(r.u32beAt(t), data_.size() > t + 4 ? (data_.size() - t - 4) / 5 : 0);
        uint32_t a = 0, b = count;
        while (a < b) {
          uint32_t m = (a + b) / 2;
          size_t e = t + 4 + static_cast<size_t>(m) * 5;
          uint32_t uv = (static_cast<uint32_t>(r.u8At(e)) << 16) | r.u16beAt(e + 1);
          if (cp < uv) b = m;
          else if (cp > uv) a = m + 1;
          else {
            glyph = r.u16beAt(e + 3);
            return VariationResult::NonDefault;
          }
        }
      }
      if (defOff) {  // default UVS: u32 numUnicodeValueRanges, then {u24 startUnicodeValue, u8 additionalCount}
        size_t t = base + defOff;
        uint32_t count = std::min<uint64_t>(r.u32beAt(t), data_.size() > t + 4 ? (data_.size() - t - 4) / 4 : 0);
        uint32_t a = 0, b = count;
        while (a < b) {
          uint32_t m = (a + b) / 2;
          size_t e = t + 4 + static_cast<size_t>(m) * 4;
          uint32_t start = (static_cast<uint32_t>(r.u8At(e)) << 16) | r.u16beAt(e + 1), extra = r.u8At(e + 3);
          if (cp < start) b = m;
          else if (cp > start + extra) a = m + 1;
          else return VariationResult::UseDefault;
        }
      }
      return VariationResult::NotInSequence;
    }
  }
  return VariationResult::NotInSequence;
}

std::vector<std::pair<uint32_t, uint32_t>> Cmap::ranges() const {
  std::vector<std::pair<uint32_t, uint32_t>> out;
  auto add = [&](uint32_t a, uint32_t b) {
    if (a > b || a > kMaxCodePoint) return;
    b = std::min(b, kMaxCodePoint);
    if (!out.empty() && a <= out.back().second + 1) out.back().second = std::max(out.back().second, b);
    else out.emplace_back(a, b);
  };
  ByteReader r(data_);
  const size_t base = main_.offset;
  if ((main_.format == 12 || main_.format == 13) && main_.platform != 1) {
    const size_t groups = base + 16;
    const uint32_t n = std::min<uint64_t>(r.u32beAt(base + 12), data_.size() > groups ? (data_.size() - groups) / 12 : 0);
    std::vector<std::pair<uint32_t, uint32_t>> raw;
    for (uint32_t i = 0; i < n; ++i) {
      size_t at = groups + static_cast<size_t>(i) * 12;
      uint32_t start = r.u32beAt(at), end = r.u32beAt(at + 4), g = r.u32beAt(at + 8);
      if (end < start) continue;
      if (main_.format == 12 && g == 0) ++start;  // the first code point maps to .notdef
      else if (main_.format == 13 && g == 0) continue;
      raw.emplace_back(start, end);
    }
    std::sort(raw.begin(), raw.end());
    for (auto& [a, b] : raw) add(a, b);
    return out;
  }
  // Small formats: probe every code point they can express.
  uint32_t first = 0, limit = main_.format == 0 ? 0xFF : 0xFFFF;
  if (main_.format == 10) {
    first = r.u32beAt(base + 12);
    limit = first + std::min<uint32_t>(r.u32beAt(base + 16), 0x10000);
  }
  for (uint32_t cp = first; cp <= limit && cp <= kMaxCodePoint; ++cp)
    if (lookup(cp) != kMissingGlyph) add(cp, cp);
  return out;
}

}  // namespace web::fonts::opentype
