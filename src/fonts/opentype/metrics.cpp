// Owner: fonts-outlines. head, maxp, hhea, vhea, hmtx, vmtx, VORG, OS/2, post, name (see metrics.h).
#include "fonts/opentype/metrics.h"

#include <algorithm>
#include <cstdlib>

namespace web::fonts::opentype {

char16_t macRomanToUnicode(uint8_t c) {
  static const char16_t kHigh[128] = {
      0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8,
      0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC,
      0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
      0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8,
      0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153,
      0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
      0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4,
      0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7};
  return c < 0x80 ? c : kHigh[c - 0x80];
}

HeadInfo parseHead(ByteSpan head) {
  HeadInfo h;
  if (head.size() < 54) return h;
  ByteReader r(head);
  h.valid = true;
  h.flags = r.u16beAt(16);
  h.unitsPerEm = r.u16beAt(18);
  if (h.unitsPerEm == 0) h.unitsPerEm = 1000;  // out-of-spec (valid range is 16..16384): fall back like Blink's default
  h.xMin = r.i16beAt(36);
  h.yMin = r.i16beAt(38);
  h.xMax = r.i16beAt(40);
  h.yMax = r.i16beAt(42);
  h.macStyle = r.u16beAt(44);
  h.indexToLocFormat = r.i16beAt(50) != 0 ? 1 : 0;
  return h;
}

int parseNumGlyphs(ByteSpan maxp) { return maxp.size() >= 6 ? ByteReader(maxp).u16beAt(4) : 0; }

void LongMetrics::init(ByteSpan table, uint32_t n) {
  data_ = table;
  count_ = static_cast<uint32_t>(std::min<size_t>(n, table.size() / 4));
}

int LongMetrics::advance(GlyphId g) const {
  if (!count_) return 0;
  return ByteReader(data_).u16beAt(static_cast<size_t>(std::min<uint32_t>(g, count_ - 1)) * 4);
}

int LongMetrics::bearing(GlyphId g) const {
  if (!count_) return 0;
  ByteReader r(data_);
  if (g < count_) return r.i16beAt(static_cast<size_t>(g) * 4 + 2);
  return r.i16beAt(static_cast<size_t>(count_) * 4 + static_cast<size_t>(g - count_) * 2);
}

void VerticalOrigins::init(ByteSpan table) {
  if (table.size() < 8) return;
  ByteReader r(table);
  data_ = table;
  defaultY_ = r.i16beAt(4);
  count_ = static_cast<uint32_t>(std::min<size_t>(r.u16beAt(6), (table.size() - 8) / 4));
  valid_ = true;
}

int VerticalOrigins::originY(GlyphId g) const {
  ByteReader r(data_);
  uint32_t lo = 0, hi = count_;
  while (lo < hi) {  // records are sorted by glyph index
    uint32_t mid = (lo + hi) / 2;
    uint16_t id = r.u16beAt(8 + static_cast<size_t>(mid) * 4);
    if (g < id) hi = mid;
    else if (g > id) lo = mid + 1;
    else return r.i16beAt(8 + static_cast<size_t>(mid) * 4 + 2);
  }
  return defaultY_;
}

// --- name -----------------------------------------------------------------------------

NameTable::NameTable(ByteSpan table) : data_(table) {
  if (table.size() < 6) return;
  ByteReader r(table);
  count_ = static_cast<uint32_t>(std::min<size_t>(r.u16beAt(2), (table.size() - 6) / 12));
  stringOffset_ = r.u16beAt(4);
}

bool NameTable::decode(uint32_t index, NameEntry& e) const {
  ByteReader r(data_);
  size_t rec = 6 + static_cast<size_t>(index) * 12;
  e.platform = r.u16beAt(rec);
  e.encoding = r.u16beAt(rec + 2);
  e.language = r.u16beAt(rec + 4);
  e.nameId = r.u16beAt(rec + 6);
  size_t length = r.u16beAt(rec + 8), at = static_cast<size_t>(stringOffset_) + r.u16beAt(rec + 10);
  if (at > data_.size() || length > data_.size() - at) return false;
  ByteSpan s = data_.subspan(at, length);
  if (e.platform == 0 || e.platform == 3) {  // UTF-16BE (Windows symbol and UCS-4 encodings are rare: treat as UTF-16)
    std::u16string u;
    for (size_t k = 0; k + 1 < s.size(); k += 2) u.push_back(static_cast<char16_t>((s[k] << 8) | s[k + 1]));
    e.value = String(StringView(u));
  } else if (e.platform == 1 && e.encoding == 0) {
    std::u16string u;
    for (uint8_t c : s) u.push_back(macRomanToUnicode(c));
    e.value = String(StringView(u));
  } else {
    return false;  // other platforms and legacy CJK encodings are not decoded
  }
  return true;
}

std::vector<NameEntry> NameTable::all(uint16_t nameId) const {
  std::vector<NameEntry> out;
  ByteReader r(data_);
  for (uint32_t i = 0; i < count_; ++i) {
    if (r.u16beAt(6 + static_cast<size_t>(i) * 12 + 6) != nameId) continue;
    NameEntry e;
    if (decode(i, e)) out.push_back(std::move(e));
  }
  return out;
}

std::vector<NameEntry> NameTable::allRecords() const {
  std::vector<NameEntry> out;
  for (uint32_t i = 0; i < count_; ++i) {
    NameEntry e;
    if (decode(i, e)) out.push_back(std::move(e));
  }
  return out;
}

String NameTable::get(uint16_t nameId) const {
  const NameEntry* best = nullptr;
  int bestScore = -1;
  std::vector<NameEntry> entries = all(nameId);
  for (const NameEntry& e : entries) {
    // English first (Windows en-US, Mac English, any Unicode-platform record, other English Windows locales), then
    // the remaining Windows languages, then other Mac languages: Blink/CoreText report English family names.
    int score = 0;
    if (e.platform == 3 && (e.encoding == 1 || e.encoding == 10)) score = e.language == 0x409 ? 6 : (e.language & 0xFF) == 0x09 ? 3 : 2;
    else if (e.platform == 1) score = e.language == 0 ? 5 : 1;
    else if (e.platform == 0) score = 4;
    if (e.value.isEmpty()) score = -1;
    if (score > bestScore) {
      bestScore = score;
      best = &e;
    }
  }
  return best ? best->value : String();
}

// --- everything else ---------------------------------------------------------------------

namespace {
int clampInt(int v, int lo, int hi) { return std::max(lo, std::min(hi, v)); }
}  // namespace

void parseFaceTables(const SfntDirectory& dir, FaceTables& t, FontMetrics& m, FontStyleInfo& s) {
  // Apple bitmap-only fonts store the head table as 'bhed' (same layout).
  t.head = parseHead(dir.hasTable(makeTag('h', 'e', 'a', 'd')) ? dir.table(makeTag('h', 'e', 'a', 'd')) : dir.table(makeTag('b', 'h', 'e', 'd')));
  t.numGlyphs = parseNumGlyphs(dir.table(makeTag('m', 'a', 'x', 'p')));
  m.unitsPerEm = t.head.unitsPerEm;

  // hhea (§hhea): ascender 4, descender 6, lineGap 8, advanceWidthMax 10, numberOfHMetrics 34.
  ByteSpan hhea = dir.table(makeTag('h', 'h', 'e', 'a'));
  ByteReader hr(hhea);
  if (hhea.size() >= 36) {
    m.ascent = hr.i16beAt(4);
    m.descent = -hr.i16beAt(6);
    m.lineGap = hr.i16beAt(8);
    m.maxCharWidth = hr.u16beAt(10);
    t.numHMetrics = hr.u16beAt(34);
  }
  t.hmtx.init(dir.table(makeTag('h', 'm', 't', 'x')), t.numHMetrics);

  // vhea (§vhea): ascent 4, descent 6 (both relative to the vertical center line), numOfLongVerMetrics 34.
  ByteSpan vhea = dir.table(makeTag('v', 'h', 'e', 'a'));
  if (vhea.size() >= 36) {
    ByteReader vr(vhea);
    t.numVMetrics = vr.u16beAt(34);
    t.vmtx.init(dir.table(makeTag('v', 'm', 't', 'x')), t.numVMetrics);
    if (t.vmtx.valid()) {
      m.hasVerticalMetrics = true;
      m.verticalAscent = vr.i16beAt(4);
      m.verticalDescent = std::abs(static_cast<int>(vr.i16beAt(6)));
    }
  }
  t.vorg.init(dir.table(makeTag('V', 'O', 'R', 'G')));

  // OS/2 (§OS/2): xAvgCharWidth 2, usWeightClass 4, usWidthClass 6, yStrikeoutSize 26, yStrikeoutPosition 28,
  // panose 32, fsSelection 62, sTypoAscender 68, sTypoDescender 70, sTypoLineGap 72, usWinAscent 74,
  // usWinDescent 76; version >= 2: sxHeight 86, sCapHeight 88.
  ByteSpan os2 = dir.table(makeTag('O', 'S', '/', '2'));
  uint16_t fsSelection = 0;
  bool haveOs2 = os2.size() >= 78;
  int weight = 0;
  bool panoseMono = false;
  if (haveOs2) {
    ByteReader o(os2);
    uint16_t version = o.u16beAt(0);
    m.avgCharWidth = o.i16beAt(2);
    weight = o.u16beAt(4);
    int wc = o.u16beAt(6);
    s.width = wc >= 1 && wc <= 9 ? wc : 5;
    m.strikeoutThickness = o.i16beAt(26);
    m.strikeoutPosition = o.i16beAt(28);
    panoseMono = o.u8At(32) == 2 && o.u8At(35) == 9;  // bFamilyType Latin Text, bProportion Monospaced
    fsSelection = o.u16beAt(62);
    m.typoAscent = o.i16beAt(68);
    m.typoDescent = o.i16beAt(70);
    m.typoLineGap = o.i16beAt(72);
    m.winAscent = o.u16beAt(74);
    m.winDescent = o.u16beAt(76);
    m.useTypoMetrics = version >= 4 && (fsSelection & 0x80) != 0;  // USE_TYPO_METRICS is defined from version 4
    if (version >= 2 && os2.size() >= 90) {
      m.xHeight = o.i16beAt(86);
      m.capHeight = o.i16beAt(88);
    }
  }
  // Without usable hhea ascent/descent, fall back to the OS/2 typo then win values (what FreeType and Skia do).
  if (m.ascent == 0 && m.descent == 0 && haveOs2) {
    if (m.typoAscent != 0 || m.typoDescent != 0) {
      m.ascent = m.typoAscent;
      m.descent = -m.typoDescent;
      m.lineGap = m.typoLineGap;
    } else {
      m.ascent = m.winAscent;
      m.descent = m.winDescent;
    }
  }
  if (!t.head.valid) m.unitsPerEm = 1000;

  weight = weight == 0 ? ((t.head.macStyle & 1) ? 700 : 400) : weight;
  if (weight < 10) weight *= 100;  // some fonts store 1..9 instead of 100..900
  s.weight = clampInt(weight, 1, 1000);
  s.italic = haveOs2 ? (fsSelection & 1) != 0 : (t.head.macStyle & 2) != 0;
  s.oblique = haveOs2 && (fsSelection & 0x200) != 0;

  // post (§post): italicAngle 4 (16.16), underlinePosition 8, underlineThickness 10, isFixedPitch 12.
  ByteSpan post = dir.table(makeTag('p', 'o', 's', 't'));
  bool fixedPitch = false;
  if (post.size() >= 16) {
    ByteReader p(post);
    s.slantDegrees = static_cast<float>(static_cast<int32_t>(p.u32beAt(4)) / 65536.0);
    m.underlinePosition = p.i16beAt(8);
    m.underlineThickness = p.i16beAt(10);
    fixedPitch = p.u32beAt(12) != 0;
  }
  s.isMonospace = fixedPitch || panoseMono;

  NameTable names(dir.table(makeTag('n', 'a', 'm', 'e')));
  s.family = names.get(16);
  if (s.family.isEmpty()) s.family = names.get(1);
  s.subfamily = names.get(17);
  if (s.subfamily.isEmpty()) s.subfamily = names.get(2);
  s.fullName = names.get(4);
  s.postScriptName = names.get(6);

  s.isColor = dir.hasTable(makeTag('s', 'b', 'i', 'x')) || dir.hasTable(makeTag('C', 'O', 'L', 'R')) ||
              dir.hasTable(makeTag('C', 'B', 'D', 'T')) || dir.hasTable(makeTag('S', 'V', 'G', ' '));
}

}  // namespace web::fonts::opentype
