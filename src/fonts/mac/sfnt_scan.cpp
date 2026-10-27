// Owner: fonts-database. Lightweight sfnt reader for discovery; see sfnt_scan.h.
#include "fonts/mac/sfnt_scan.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace web::fonts::mac {

namespace {

constexpr uint32_t tag4(char a, char b, char c, char d) {
  return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 16) |
         (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 8) | static_cast<uint8_t>(d);
}

struct TableRef {
  uint32_t offset = 0, length = 0;
  bool present = false;
};

// Table directory of one face (OpenType 1.9 "Organization of an OpenType font": offset table + table records).
struct Directory {
  uint32_t tags[64];
  TableRef refs[64];
  int count = 0;
  const TableRef* find(uint32_t tag) const {
    for (int i = 0; i < count; ++i)
      if (tags[i] == tag) return &refs[i];
    return nullptr;
  }
  ByteSpan span(ByteSpan file, uint32_t tag) const {
    const TableRef* r = find(tag);
    if (!r || r->offset > file.size()) return {};
    return file.subspan(r->offset, std::min<size_t>(r->length, file.size() - r->offset));
  }
};

bool readDirectory(ByteSpan file, size_t base, Directory* dir) {
  ByteReader r(file, base);
  uint32_t version = r.u32be();
  if (version != 0x00010000 && version != tag4('O', 'T', 'T', 'O') && version != tag4('t', 'r', 'u', 'e') && version != tag4('t', 'y', 'p', '1'))
    return false;
  uint16_t numTables = r.u16be();
  r.skip(6);
  if (r.failed() || numTables == 0 || numTables > 1024) return false;
  for (uint16_t i = 0; i < numTables; ++i) {
    uint32_t tag = r.u32be();
    r.u32be();  // checksum
    uint32_t off = r.u32be(), len = r.u32be();
    if (r.failed()) break;
    if (dir->count < 64) {
      // Keep only the tables discovery reads or needs to flag.
      static const uint32_t kWanted[] = {tag4('h', 'e', 'a', 'd'), tag4('n', 'a', 'm', 'e'), tag4('O', 'S', '/', '2'), tag4('p', 'o', 's', 't'),
                                         tag4('c', 'm', 'a', 'p'), tag4('f', 'v', 'a', 'r'), tag4('g', 'l', 'y', 'f'), tag4('C', 'F', 'F', ' '),
                                         tag4('C', 'F', 'F', '2'), tag4('C', 'O', 'L', 'R'), tag4('s', 'b', 'i', 'x'), tag4('C', 'B', 'D', 'T'),
                                         tag4('S', 'V', 'G', ' '), tag4('h', 'v', 'g', 'l'), tag4('b', 'd', 'a', 't'), tag4('E', 'B', 'D', 'T'), tag4('b', 'h', 'e', 'd')};
      for (uint32_t w : kWanted)
        if (w == tag) {
          dir->tags[dir->count] = tag;
          dir->refs[dir->count] = {off, len, true};
          ++dir->count;
          break;
        }
    }
  }
  return dir->count > 0;
}

// Mac OS Roman 0x80..0xFF as Unicode.
const char16_t kMacRoman[128] = {
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5, 0x00E7, 0x00E9, 0x00E8,
    0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4, 0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC,
    0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6, 0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8,
    0x221E, 0x00B1, 0x2264, 0x2265, 0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8,
    0x00BF, 0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5, 0x0152, 0x0153,
    0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
    0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1, 0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4,
    0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9, 0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7};

// name table (OpenType 'name' table, format 0/1). Collects the IDs discovery uses.
void readNames(ByteSpan name, const std::vector<uint16_t>& extraIds, ScannedFace* out) {
  if (name.size() < 6) return;
  ByteReader r(name);
  r.u16be();
  uint16_t count = r.u16be();
  uint16_t stringOffset = r.u16be();
  for (uint16_t i = 0; i < count && !r.failed(); ++i) {
    uint16_t platform = r.u16be(), encoding = r.u16be(), language = r.u16be(), nameId = r.u16be();
    uint16_t length = r.u16be(), offset = r.u16be();
    if (r.failed()) break;
    bool wanted = nameId == 1 || nameId == 2 || nameId == 4 || nameId == 6 || nameId == 16 || nameId == 17 ||
                  (nameId >= 256 && std::find(extraIds.begin(), extraIds.end(), nameId) != extraIds.end());
    if (!wanted) continue;
    size_t at = static_cast<size_t>(stringOffset) + offset;
    if (at > name.size() || length > name.size() - at) continue;
    ByteSpan s = name.subspan(at, length);
    NameEntry e;
    e.platform = platform;
    e.language = language;
    if (platform == 3 || platform == 0) {
      if (platform == 3 && encoding != 1 && encoding != 10 && encoding != 0) continue;
      std::u16string u;
      u.reserve(s.size() / 2);
      for (size_t k = 0; k + 1 < s.size(); k += 2) u.push_back(static_cast<char16_t>((s[k] << 8) | s[k + 1]));
      e.text = String(StringView(u));
    } else if (platform == 1 && encoding == 0 && language == 0) {
      e.text = macRomanToString(s);
    } else {
      continue;
    }
    if (e.text.isEmpty()) continue;
    switch (nameId) {
      case 1: out->family.push_back(std::move(e)); break;
      case 2: out->subfamily.push_back(std::move(e)); break;
      case 4: out->fullName.push_back(std::move(e)); break;
      case 6: out->postScriptName.push_back(std::move(e)); break;
      case 16: out->typographicFamily.push_back(std::move(e)); break;
      case 17: out->typographicSubfamily.push_back(std::move(e)); break;
      default: out->idNames.emplace_back(nameId, std::move(e)); break;
    }
  }
}

void markRange(std::vector<uint64_t>& cov, uint32_t lo, uint32_t hi) {
  if (hi < lo) return;
  int a = coveragePage(lo), b = coveragePage(hi);
  if (a < 0 && b < 0) {
    // A range crossing the gap between plane 3 and the tag pages: clip to the covered parts.
    if (lo < 0x40000 && hi >= 0xE0000) {
      markRange(cov, lo, 0x3FFFF);
      markRange(cov, 0xE0000, std::min<uint32_t>(hi, 0xE01FF));
    }
    return;
  }
  if (a < 0) {
    if (lo < 0x40000) a = coveragePage(lo);
    else a = 1024;
  }
  if (b < 0) b = hi >= 0xE0200 ? 1025 : 1023;
  if (lo < 0x40000 && hi >= 0x40000) {
    markRange(cov, lo, 0x3FFFF);
    if (hi >= 0xE0000) markRange(cov, 0xE0000, std::min<uint32_t>(hi, 0xE01FF));
    return;
  }
  for (int p = a; p <= b && p < 1026; ++p) cov[p >> 6] |= uint64_t{1} << (p & 63);
}

// cmap (OpenType 'cmap'): prefer Unicode full repertoire (3,10 / 0,4+), then BMP (3,1 / 0,3-). Formats 4, 12 and 13 supply ranges.
void readCoverage(ByteSpan cmap, uint32_t cmapFileOffset, ScannedFace* face) {
  std::vector<uint64_t>* cov = &face->coverage;
  cov->assign(kCoverageWords, 0);
  if (cmap.size() < 4) return;
  ByteReader r(cmap);
  r.u16be();
  uint16_t n = r.u16be();
  struct Sub {
    uint32_t offset;
    int rank;
    CmapRef::Kind kind;
  };
  std::vector<Sub> subs;
  for (uint16_t i = 0; i < n && !r.failed(); ++i) {
    uint16_t platform = r.u16be(), encoding = r.u16be();
    uint32_t off = r.u32be();
    if (r.failed()) break;
    int rank = -1;
    CmapRef::Kind kind = CmapRef::Unicode;
    if (platform == 3 && encoding == 10) rank = 4;
    else if (platform == 0 && (encoding == 4 || encoding == 6)) rank = 3;
    else if (platform == 3 && encoding == 1) rank = 2;
    else if (platform == 0) rank = 1;
    else if (platform == 3 && encoding == 0) { rank = 1; kind = CmapRef::Symbol; }
    else if (platform == 1 && encoding == 0) { rank = 1; kind = CmapRef::MacRoman; }
    if (rank > 0 && off + 2 <= cmap.size()) subs.push_back({off, rank, kind});
  }
  std::stable_sort(subs.begin(), subs.end(), [](const Sub& a, const Sub& b) { return a.rank > b.rank; });
  bool haveUnicode = false;
  for (const Sub& sub : subs) {
    CmapRef ref;
    ref.offset = cmapFileOffset + sub.offset;
    ref.format = ByteReader(cmap).u16beAt(sub.offset);
    ref.kind = sub.kind;
    int slot = sub.kind == CmapRef::Unicode ? 0 : sub.kind == CmapRef::Symbol ? 1 : 2;
    if (slot == 0 && haveUnicode) {
      // A second Unicode subtable (e.g. (3,1) next to (3,10)) only adds to the coverage summary.
    } else if (face->cmaps[slot].format == 0) {
      face->cmaps[slot] = ref;
      if (slot == 0) haveUnicode = true;
    }
    ByteReader t(cmap, sub.offset);
    uint16_t format = t.u16be();
    if (format == 4) {
      t.u16be();  // length
      t.u16be();  // language
      uint16_t segX2 = t.u16be();
      t.skip(6);
      uint16_t segCount = segX2 / 2;
      size_t endAt = t.position(), startAt = endAt + segX2 + 2;
      ByteReader ends(cmap, endAt), starts(cmap, startAt);
      for (uint16_t s = 0; s < segCount; ++s) {
        uint32_t e = ends.u16be(), st = starts.u16be();
        if (ends.failed() || starts.failed()) break;
        if (st == 0xFFFF) continue;
        if (sub.kind == CmapRef::Symbol) {
          if (e >= 0xF000 && st <= 0xF0FF) (*cov)[0] |= 1;  // symbol fonts answer U+0000-00FF through U+F000-F0FF
        } else if (sub.kind == CmapRef::MacRoman) {
          if (st < 0x100) (*cov)[0] |= 1;
          continue;
        }
        markRange(*cov, st, e);
      }
    } else if (format == 12 || format == 13) {
      t.skip(10);  // reserved, length, language
      uint32_t groups = t.u32be();
      // Bounded work on hostile tables: each group marks at most 1026 pages, so cap the groups (real fonts have a few
      // thousand) and stop once every page is set.
      for (uint32_t g = 0; g < groups && g < (1u << 16); ++g) {
        if ((g & 255) == 255) {
          bool full = true;
          for (int w = 0; w < kCoverageWords - 1 && full; ++w) full = (*cov)[w] == ~uint64_t{0};
          if (full && ((*cov)[kCoverageWords - 1] & 3) == 3) break;
        }
        uint32_t st = t.u32be(), e = t.u32be();
        t.u32be();
        if (t.failed()) break;
        markRange(*cov, st, e);
      }
    } else if (format == 0 || format == 6) {
      (*cov)[0] |= 1;  // byte-encoded tables (Mac Roman, symbol): the low page
    }
  }
}

float fixed(int32_t v) { return static_cast<float>(v) / 65536.0f; }

void readFvar(ByteSpan fvar, ScannedFace* out) {
  if (fvar.size() < 16) return;
  ByteReader r(fvar);
  r.u32be();  // version
  uint16_t axesOffset = r.u16be();
  r.u16be();  // reserved
  uint16_t axisCount = r.u16be(), axisSize = r.u16be(), instanceCount = r.u16be(), instanceSize = r.u16be();
  if (r.failed() || axisCount == 0 || axisCount > 64 || axisSize < 20) return;
  out->hasFvar = true;
  for (uint16_t i = 0; i < axisCount; ++i) {
    ByteReader a(fvar, static_cast<size_t>(axesOffset) + static_cast<size_t>(i) * axisSize);
    ScannedAxis ax;
    ax.tag = a.u32be();
    ax.minValue = fixed(a.i32be());
    ax.defaultValue = fixed(a.i32be());
    ax.maxValue = fixed(a.i32be());
    a.u16be();  // flags
    ax.nameId = a.u16be();
    if (a.failed()) return;
    out->axes.push_back(ax);
  }
  size_t instStart = static_cast<size_t>(axesOffset) + static_cast<size_t>(axisCount) * axisSize;
  bool hasPs = instanceSize >= 4 + axisCount * 4 + 2;
  for (uint16_t i = 0; i < instanceCount && i < 512; ++i) {
    ByteReader a(fvar, instStart + static_cast<size_t>(i) * instanceSize);
    ScannedInstance inst;
    inst.subfamilyNameId = a.u16be();
    a.u16be();  // flags
    for (uint16_t k = 0; k < axisCount; ++k) inst.coordinates.push_back(fixed(a.i32be()));
    inst.postScriptNameId = hasPs ? a.u16be() : 0xFFFF;
    if (a.failed()) break;
    out->instances.push_back(std::move(inst));
  }
}

}  // namespace

namespace {
uint32_t cmapLookupRaw(ByteSpan file, uint32_t offset, uint16_t format, uint32_t cp) {
  ByteReader t(file, offset);
  if (t.u16be() != format || t.failed()) return 0;
  switch (format) {
    case 0: {
      t.u16be();
      t.u16be();
      return cp < 256 ? t.u8At(offset + 6 + cp) : 0;
    }
    case 4: {  // OpenType cmap format 4: segment mapping to delta values
      if (cp > 0xFFFF) return 0;
      t.u16be();
      t.u16be();
      uint16_t segCount = t.u16be() / 2;
      size_t endAt = offset + 14, startAt = endAt + 2u * segCount + 2, deltaAt = startAt + 2u * segCount, rangeAt = deltaAt + 2u * segCount;
      ByteReader r(file);
      size_t lo = 0, hi = segCount;
      while (lo < hi) {  // first segment whose endCode >= cp
        size_t mid = (lo + hi) / 2;
        if (r.u16beAt(endAt + 2 * mid) < cp) lo = mid + 1;
        else hi = mid;
      }
      if (lo >= segCount) return 0;
      uint32_t start = r.u16beAt(startAt + 2 * lo);
      if (cp < start) return 0;
      uint16_t delta = r.u16beAt(deltaAt + 2 * lo), rangeOffset = r.u16beAt(rangeAt + 2 * lo);
      if (rangeOffset == 0) return (cp + delta) & 0xFFFF;
      size_t at = rangeAt + 2 * lo + rangeOffset + 2 * (cp - start);
      uint16_t g = r.u16beAt(at);
      return g == 0 ? 0 : (g + delta) & 0xFFFF;
    }
    case 6: {
      t.u16be();
      t.u16be();
      uint16_t first = t.u16be(), count = t.u16be();
      if (cp < first || cp >= static_cast<uint32_t>(first) + count) return 0;
      return ByteReader(file).u16beAt(offset + 10 + 2 * (cp - first));
    }
    case 12:
    case 13: {  // sequential map groups / many-to-one
      t.skip(10);
      uint32_t groups = t.u32be();
      if (t.failed() || groups > (1u << 22)) return 0;
      size_t base = offset + 16;
      ByteReader r(file);
      uint32_t lo = 0, hi = groups;
      while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (r.u32beAt(base + 12ull * mid + 4) < cp) lo = mid + 1;
        else hi = mid;
      }
      if (lo >= groups) return 0;
      uint32_t start = r.u32beAt(base + 12ull * lo), startGlyph = r.u32beAt(base + 12ull * lo + 8);
      if (cp < start) return 0;
      return format == 12 ? startGlyph + (cp - start) : startGlyph;
    }
    default: return 0;
  }
}
}  // namespace

uint32_t cmapLookup(ByteSpan file, const CmapRef& ref, uint32_t cp) {
  if (ref.format == 0) return 0;
  switch (ref.kind) {
    case CmapRef::Symbol:
      if (cp < 0x100) {
        if (uint32_t g = cmapLookupRaw(file, ref.offset, ref.format, 0xF000 + cp)) return g;
      }
      return cmapLookupRaw(file, ref.offset, ref.format, cp);
    case CmapRef::MacRoman: {
      uint32_t byte = cp < 0x80 ? cp : 0x100;
      if (cp >= 0x80)
        for (uint32_t b = 0x80; b < 0x100; ++b)
          if (kMacRoman[b - 0x80] == cp) {
            byte = b;
            break;
          }
      return byte < 0x100 ? cmapLookupRaw(file, ref.offset, ref.format, byte) : 0;
    }
    default: return cmapLookupRaw(file, ref.offset, ref.format, cp);
  }
}

String macRomanToString(ByteSpan bytes) {
  std::u16string u;
  u.reserve(bytes.size());
  for (uint8_t b : bytes) u.push_back(b < 0x80 ? b : kMacRoman[b - 0x80]);
  return String(StringView(u));
}

int faceCount(ByteSpan file) {
  if (file.size() < 12) return 0;
  ByteReader r(file);
  uint32_t tag = r.u32be();
  if (tag == tag4('t', 't', 'c', 'f')) {
    r.u32be();
    uint32_t n = r.u32be();
    return n > 4096 ? 0 : static_cast<int>(n);
  }
  if (tag == 0x00010000 || tag == tag4('O', 'T', 'T', 'O') || tag == tag4('t', 'r', 'u', 'e') || tag == tag4('t', 'y', 'p', '1')) return 1;
  return 0;
}

bool scanFace(ByteSpan file, int index, ScannedFace* out) {
  size_t base = 0;
  ByteReader r(file);
  if (r.u32be() == tag4('t', 't', 'c', 'f')) {
    r.u32be();
    uint32_t n = r.u32be();
    if (index < 0 || static_cast<uint32_t>(index) >= n) return false;
    r.skip(static_cast<size_t>(index) * 4);
    base = r.u32be();
    if (r.failed()) return false;
  } else if (index != 0) {
    return false;
  }
  Directory dir;
  if (!readDirectory(file, base, &dir)) return false;
  ByteSpan head = dir.span(file, tag4('h', 'e', 'a', 'd'));
  if (head.empty()) head = dir.span(file, tag4('b', 'h', 'e', 'd'));  // bitmap-only sfnt
  ByteSpan name = dir.span(file, tag4('n', 'a', 'm', 'e'));
  ByteSpan cmap = dir.span(file, tag4('c', 'm', 'a', 'p'));
  if (head.size() < 54 || name.empty() || cmap.empty()) return false;
  ByteReader h(head);
  h.skip(18);
  out->unitsPerEm = h.u16be();
  out->macStyle = ByteReader(head).u16beAt(44);
  out->hasOutlines = dir.find(tag4('g', 'l', 'y', 'f')) || dir.find(tag4('C', 'F', 'F', ' ')) || dir.find(tag4('C', 'F', 'F', '2')) ||
                     dir.find(tag4('s', 'b', 'i', 'x')) || dir.find(tag4('C', 'B', 'D', 'T'));
  out->hasHvgl = dir.find(tag4('h', 'v', 'g', 'l')) || dir.find(tag4('b', 'd', 'a', 't')) || dir.find(tag4('E', 'B', 'D', 'T'));
  out->hasColorTables = dir.find(tag4('C', 'O', 'L', 'R')) || dir.find(tag4('s', 'b', 'i', 'x')) || dir.find(tag4('C', 'B', 'D', 'T')) ||
                        dir.find(tag4('S', 'V', 'G', ' '));
  ByteSpan os2 = dir.span(file, tag4('O', 'S', '/', '2'));
  if (os2.size() >= 64) {
    ByteReader o(os2);
    out->hasOs2 = true;
    out->weightClass = o.u16beAt(4);
    out->widthClass = o.u16beAt(6);
    out->familyClass = o.u16beAt(30) >> 8;
    out->panoseFamilyType = o.u8At(32);
    out->panoseSerifStyle = o.u8At(33);
    out->panoseProportion = o.u8At(35);
    out->fsSelection = o.u16beAt(62);
  }
  ByteSpan post = dir.span(file, tag4('p', 'o', 's', 't'));
  if (post.size() >= 16) {
    ByteReader p(post);
    out->italicAngle = static_cast<float>(static_cast<int32_t>(p.u32beAt(4)) / 65536.0);
    out->isFixedPitch = p.u32beAt(12) != 0;
  }
  readFvar(dir.span(file, tag4('f', 'v', 'a', 'r')), out);
  std::vector<uint16_t> extraIds;  // name IDs the variation tables point at (axis names, named instances)
  for (const ScannedAxis& ax : out->axes) extraIds.push_back(ax.nameId);
  for (const ScannedInstance& inst : out->instances) {
    extraIds.push_back(inst.subfamilyNameId);
    extraIds.push_back(inst.postScriptNameId);
  }
  readNames(name, extraIds, out);
  readCoverage(cmap, dir.find(tag4('c', 'm', 'a', 'p'))->offset, out);
  return true;
}

}  // namespace web::fonts::mac
