// Owner: fonts-containers-color. WOFF 2.0 container (brotli, transformed glyf/loca/hmtx, collections).
#include "fonts/opentype/woff2.h"

#include <brotli/decode.h>

#include <algorithm>
#include <cstring>

#include "fonts/font_data.h"

namespace web::fonts::opentype {

namespace {

constexpr uint32_t kWoff2Signature = 0x774F4632;  // 'wOF2'
constexpr uint32_t kTtcf = 0x74746366;
constexpr uint32_t tag4(char a, char b, char c, char d) {
  return (static_cast<uint32_t>(static_cast<uint8_t>(a)) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 16) |
         (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 8) | static_cast<uint8_t>(d);
}
constexpr uint32_t kGlyf = tag4('g', 'l', 'y', 'f'), kLoca = tag4('l', 'o', 'c', 'a'), kHmtx = tag4('h', 'm', 't', 'x'),
                   kHhea = tag4('h', 'h', 'e', 'a'), kMaxp = tag4('m', 'a', 'x', 'p');

// WOFF2 section 5.3 "Table directory": the 63 known tags, by 6-bit index (63 means an explicit tag follows).
const uint32_t kKnownTags[63] = {
    tag4('c', 'm', 'a', 'p'), tag4('h', 'e', 'a', 'd'), tag4('h', 'h', 'e', 'a'), tag4('h', 'm', 't', 'x'), tag4('m', 'a', 'x', 'p'),
    tag4('n', 'a', 'm', 'e'), tag4('O', 'S', '/', '2'), tag4('p', 'o', 's', 't'), tag4('c', 'v', 't', ' '), tag4('f', 'p', 'g', 'm'),
    tag4('g', 'l', 'y', 'f'), tag4('l', 'o', 'c', 'a'), tag4('p', 'r', 'e', 'p'), tag4('C', 'F', 'F', ' '), tag4('V', 'O', 'R', 'G'),
    tag4('E', 'B', 'D', 'T'), tag4('E', 'B', 'L', 'C'), tag4('g', 'a', 's', 'p'), tag4('h', 'd', 'm', 'x'), tag4('k', 'e', 'r', 'n'),
    tag4('L', 'T', 'S', 'H'), tag4('P', 'C', 'L', 'T'), tag4('V', 'D', 'M', 'X'), tag4('v', 'h', 'e', 'a'), tag4('v', 'm', 't', 'x'),
    tag4('B', 'A', 'S', 'E'), tag4('G', 'D', 'E', 'F'), tag4('G', 'P', 'O', 'S'), tag4('G', 'S', 'U', 'B'), tag4('E', 'B', 'S', 'C'),
    tag4('J', 'S', 'T', 'F'), tag4('M', 'A', 'T', 'H'), tag4('C', 'B', 'D', 'T'), tag4('C', 'B', 'L', 'C'), tag4('C', 'O', 'L', 'R'),
    tag4('C', 'P', 'A', 'L'), tag4('S', 'V', 'G', ' '), tag4('s', 'b', 'i', 'x'), tag4('a', 'c', 'n', 't'), tag4('a', 'v', 'a', 'r'),
    tag4('b', 'd', 'a', 't'), tag4('b', 'l', 'o', 'c'), tag4('b', 's', 'l', 'n'), tag4('c', 'v', 'a', 'r'), tag4('f', 'd', 's', 'c'),
    tag4('f', 'e', 'a', 't'), tag4('f', 'm', 't', 'x'), tag4('f', 'v', 'a', 'r'), tag4('g', 'v', 'a', 'r'), tag4('h', 's', 't', 'y'),
    tag4('j', 'u', 's', 't'), tag4('l', 'c', 'a', 'r'), tag4('m', 'o', 'r', 't'), tag4('m', 'o', 'r', 'x'), tag4('o', 'p', 'b', 'd'),
    tag4('p', 'r', 'o', 'p'), tag4('t', 'r', 'a', 'k'), tag4('Z', 'a', 'p', 'f'), tag4('S', 'i', 'l', 'f'), tag4('G', 'l', 'a', 't'),
    tag4('G', 'l', 'o', 'c'), tag4('F', 'e', 'a', 't'), tag4('S', 'i', 'l', 'l')};

// WOFF2 section 5.1 "Variable-length size encodings".
bool readBase128(ByteReader& r, uint32_t& out) {
  uint32_t accum = 0;
  for (int i = 0; i < 5; ++i) {
    uint8_t b = r.u8();
    if (r.failed()) return false;
    if (i == 0 && b == 0x80) return false;  // leading zeros are not allowed
    if (accum & 0xFE000000u) return false;  // would overflow 32 bits
    accum = (accum << 7) | (b & 0x7F);
    if (!(b & 0x80)) {
      out = accum;
      return true;
    }
  }
  return false;
}

// 255UInt16 (section 5.2).
bool read255UShort(ByteReader& r, uint32_t& out) {
  uint8_t code = r.u8();
  if (code == 253) out = r.u16be();
  else if (code == 255) out = r.u8() + 253u;
  else if (code == 254) out = r.u8() + 506u;
  else out = code;
  return !r.failed();
}

struct TableEntry {
  uint32_t tag = 0;
  uint32_t origLength = 0;
  uint32_t transformLength = 0;
  bool transformed = false;
  size_t offset = 0;  // into the decompressed stream
  size_t storedLength() const { return transformed ? transformLength : origLength; }
};

struct FaceEntry {
  uint32_t flavor = 0;
  std::vector<uint32_t> tables;  // indices into the table directory
};

struct Container {
  uint32_t flavor = 0;
  uint32_t totalSfntSize = 0;
  std::vector<TableEntry> tables;
  std::vector<FaceEntry> faces;
  ByteSpan compressed;
  size_t decompressedSize = 0;
};

// Parses the header, table directory and (for a collection) the CollectionDirectory. WOFF2 sections 3, 4, 5.3.
bool parseContainer(ByteSpan file, Container& c) {
  ByteReader r(file);
  if (r.u32be() != kWoff2Signature) return false;
  c.flavor = r.u32be();
  uint32_t length = r.u32be();
  uint32_t numTables = r.u16be();
  r.u16be();  // reserved
  c.totalSfntSize = r.u32be();
  uint32_t totalCompressedSize = r.u32be();
  r.skip(2 + 2 + 4 * 5);  // version, metadata and private block descriptors (ignored)
  if (r.failed() || numTables == 0 || length > file.size()) return false;
  c.tables.reserve(numTables);
  size_t offset = 0;
  for (uint32_t i = 0; i < numTables; ++i) {
    uint8_t flags = r.u8();
    TableEntry t;
    uint32_t index = flags & 0x3F, version = flags >> 6;
    t.tag = index == 63 ? r.u32be() : kKnownTags[index];
    if (!readBase128(r, t.origLength)) return false;
    // Section 5.3: glyf and loca are transformed unless their transform version is 3; hmtx only for version 1; any
    // other table has version 0 and is stored as is.
    if (t.tag == kGlyf || t.tag == kLoca) {
      if (version > 3 || version == 1 || version == 2) return false;
      t.transformed = version == 0;
    } else if (t.tag == kHmtx) {
      if (version > 1) return false;
      t.transformed = version == 1;
    } else if (version != 0) {
      return false;
    }
    if (t.transformed) {
      if (!readBase128(r, t.transformLength)) return false;
      if (t.tag == kLoca && t.transformLength != 0) return false;
    }
    t.offset = offset;
    offset += t.storedLength();
    if (offset > kMaxDecodedFontSize) return false;
    c.tables.push_back(t);
  }
  c.decompressedSize = offset;
  // glyf and loca are transformed together or not at all (5.1).
  bool glyfT = false, locaT = false, haveGlyf = false, haveLoca = false;
  for (const TableEntry& t : c.tables) {
    if (t.tag == kGlyf) haveGlyf = true, glyfT = t.transformed;
    if (t.tag == kLoca) haveLoca = true, locaT = t.transformed;
  }
  if (haveGlyf != haveLoca || glyfT != locaT) return false;

  if (c.flavor == kTtcf) {
    uint32_t version = r.u32be();
    if (version != 0x00010000 && version != 0x00020000) return false;
    uint32_t numFonts;
    if (!read255UShort(r, numFonts) || numFonts == 0) return false;
    for (uint32_t f = 0; f < numFonts; ++f) {
      FaceEntry face;
      uint32_t n;
      if (!read255UShort(r, n) || n == 0) return false;
      face.flavor = r.u32be();
      for (uint32_t k = 0; k < n; ++k) {
        uint32_t idx;
        if (!read255UShort(r, idx) || idx >= numTables) return false;
        face.tables.push_back(idx);
      }
      if (r.failed()) return false;
      c.faces.push_back(std::move(face));
    }
  } else {
    FaceEntry face;
    face.flavor = c.flavor;
    for (uint32_t i = 0; i < numTables; ++i) face.tables.push_back(i);
    c.faces.push_back(std::move(face));
  }
  if (r.failed() || totalCompressedSize > file.size() || r.position() > file.size() - totalCompressedSize) return false;
  c.compressed = file.subspan(r.position(), totalCompressedSize);
  return true;
}

// --- glyf / loca reconstruction (WOFF2 section 5.1) ---------------------------------------------------------------

struct GlyfResult {
  Bytes glyf, loca;
  std::vector<int16_t> xMin;
  uint32_t numGlyphs = 0;
};

constexpr uint16_t kArg1And2AreWords = 0x0001, kWeHaveAScale = 0x0008, kMoreComponents = 0x0020, kWeHaveXYScale = 0x0040,
                   kWeHaveTwoByTwo = 0x0080, kWeHaveInstructions = 0x0100;

struct Point {
  int32_t x, y;
  bool onCurve;
};

// Section 5.2 "Transformed glyf table: triplet encoding" (the reference decoder's TripletDecode).
bool decodeTriplet(uint8_t flag, ByteReader& r, int32_t& dx, int32_t& dy, bool& onCurve) {
  onCurve = !(flag & 0x80);
  int f = flag & 0x7F;
  auto sign = [](int bit, int v) { return (bit & 1) ? v : -v; };
  if (f < 10) {
    int b0 = r.u8();
    dx = 0;
    dy = sign(f, ((f & 14) << 7) + b0);
  } else if (f < 20) {
    int b0 = r.u8();
    dx = sign(f, (((f - 10) & 14) << 7) + b0);
    dy = 0;
  } else if (f < 84) {
    int b = f - 20, b1 = r.u8();
    dx = sign(f, 1 + (b & 0x30) + (b1 >> 4));
    dy = sign(f >> 1, 1 + ((b & 0x0C) << 2) + (b1 & 0x0F));
  } else if (f < 120) {
    int b = f - 84, b0 = r.u8(), b1 = r.u8();
    dx = sign(f, 1 + ((b / 12) << 8) + b0);
    dy = sign(f >> 1, 1 + (((b % 12) >> 2) << 8) + b1);
  } else if (f < 124) {
    int b0 = r.u8(), b1 = r.u8(), b2 = r.u8();
    dx = sign(f, (b0 << 4) + (b1 >> 4));
    dy = sign(f >> 1, ((b1 & 0x0F) << 8) + b2);
  } else {
    int b0 = r.u8(), b1 = r.u8(), b2 = r.u8(), b3 = r.u8();
    dx = sign(f, (b0 << 8) + b1);
    dy = sign(f >> 1, (b2 << 8) + b3);
  }
  return !r.failed();
}

void put16(Bytes& b, uint16_t v) {
  b.push_back(static_cast<uint8_t>(v >> 8));
  b.push_back(static_cast<uint8_t>(v));
}

// glyf "simple glyph" flag bits (OpenType glyf).
constexpr uint8_t kOnCurve = 0x01, kXShort = 0x02, kYShort = 0x04, kRepeat = 0x08, kXSame = 0x10, kYSame = 0x20, kOverlap = 0x40;

void writeSimpleGlyph(Bytes& out, const std::vector<Point>& pts, const std::vector<uint16_t>& endPts, const int16_t bbox[4],
                      ByteSpan instructions, bool overlap) {
  put16(out, static_cast<uint16_t>(endPts.size()));
  for (int i = 0; i < 4; ++i) put16(out, static_cast<uint16_t>(bbox[i]));
  for (uint16_t e : endPts) put16(out, e);
  put16(out, static_cast<uint16_t>(instructions.size()));
  out.insert(out.end(), instructions.begin(), instructions.end());
  Bytes flags, xs, ys;
  int32_t px = 0, py = 0;
  int lastFlag = -1;
  size_t lastFlagAt = 0;
  int repeat = 0;
  for (size_t i = 0; i < pts.size(); ++i) {
    uint8_t flag = pts[i].onCurve ? kOnCurve : 0;
    if (i == 0 && overlap) flag |= kOverlap;
    int32_t dx = pts[i].x - px, dy = pts[i].y - py;
    px = pts[i].x;
    py = pts[i].y;
    if (dx == 0) {
      flag |= kXSame;
    } else if (dx > -256 && dx < 256) {
      flag |= kXShort | (dx > 0 ? kXSame : 0);
      xs.push_back(static_cast<uint8_t>(dx > 0 ? dx : -dx));
    } else {
      put16(xs, static_cast<uint16_t>(dx));
    }
    if (dy == 0) {
      flag |= kYSame;
    } else if (dy > -256 && dy < 256) {
      flag |= kYShort | (dy > 0 ? kYSame : 0);
      ys.push_back(static_cast<uint8_t>(dy > 0 ? dy : -dy));
    } else {
      put16(ys, static_cast<uint16_t>(dy));
    }
    if (flag == lastFlag && repeat != 255) {
      flags[lastFlagAt] |= kRepeat;
      ++repeat;
    } else {
      if (repeat) flags.push_back(static_cast<uint8_t>(repeat));
      repeat = 0;
      lastFlagAt = flags.size();
      flags.push_back(flag);
      lastFlag = flag;
    }
  }
  if (repeat) flags.push_back(static_cast<uint8_t>(repeat));
  out.insert(out.end(), flags.begin(), flags.end());
  out.insert(out.end(), xs.begin(), xs.end());
  out.insert(out.end(), ys.begin(), ys.end());
}

bool reconstructGlyf(ByteSpan t, GlyfResult& res) {
  ByteReader h(t);
  uint32_t reserved = h.u16be(), optionFlags = h.u16be(), numGlyphs = h.u16be(), indexFormat = h.u16be();
  uint32_t sizes[7];
  for (uint32_t& s : sizes) s = h.u32be();
  if (h.failed() || reserved != 0 || (optionFlags & ~1u) != 0 || indexFormat > 1) return false;
  size_t at = h.position();
  ByteSpan streams[7];
  for (int i = 0; i < 7; ++i) {
    if (sizes[i] > t.size() - at) return false;
    streams[i] = t.subspan(at, sizes[i]);
    at += sizes[i];
  }
  ByteSpan overlapBitmap;
  if (optionFlags & 1) {
    size_t n = (numGlyphs + 7) / 8;
    if (n > t.size() - at) return false;
    overlapBitmap = t.subspan(at, n);
  }
  ByteReader nContours(streams[0]), nPoints(streams[1]), flagS(streams[2]), glyphS(streams[3]), compS(streams[4]), instrS(streams[6]);
  size_t bitmapBytes = static_cast<size_t>((numGlyphs + 31) >> 5) << 2;
  if (streams[5].size() < bitmapBytes) return false;
  ByteSpan bboxBitmap = streams[5].first(bitmapBytes);
  ByteReader bboxS(streams[5], bitmapBytes);
  if (static_cast<size_t>(numGlyphs) * 2 > streams[0].size()) return false;

  res.numGlyphs = numGlyphs;
  res.xMin.assign(numGlyphs, 0);
  std::vector<uint32_t> offsets;
  offsets.reserve(numGlyphs + 1);
  std::vector<Point> pts;
  std::vector<uint16_t> endPts;
  for (uint32_t g = 0; g < numGlyphs; ++g) {
    offsets.push_back(static_cast<uint32_t>(res.glyf.size()));
    int16_t nc = nContours.i16be();
    bool hasBbox = (bboxBitmap[g >> 3] & (0x80 >> (g & 7))) != 0;
    if (nContours.failed()) return false;
    if (nc == 0) {
      if (hasBbox) return false;  // an empty glyph carries no bbox (5.1, bboxBitmap)
      continue;
    }
    int16_t bbox[4] = {0, 0, 0, 0};
    if (nc < 0) {
      // Composite glyph: bbox is mandatory; components are copied verbatim (5.1, compositeStream).
      if (nc != -1 || !hasBbox) return false;
      for (int16_t& v : bbox) v = bboxS.i16be();
      if (bboxS.failed()) return false;
      put16(res.glyf, 0xFFFF);
      for (int16_t v : bbox) put16(res.glyf, static_cast<uint16_t>(v));
      bool haveInstructions = false;
      uint32_t flags;
      do {
        flags = compS.u16be();
        compS.u16be();  // glyph index
        size_t size = (flags & kArg1And2AreWords) ? 4 : 2;
        if (flags & kWeHaveAScale) size += 2;
        else if (flags & kWeHaveXYScale) size += 4;
        else if (flags & kWeHaveTwoByTwo) size += 8;
        compS.seek(compS.position() - 4);
        ByteSpan comp = compS.bytes(4 + size);
        if (compS.failed()) return false;
        res.glyf.insert(res.glyf.end(), comp.begin(), comp.end());
        haveInstructions |= (flags & kWeHaveInstructions) != 0;
      } while (flags & kMoreComponents);
      if (haveInstructions) {
        uint32_t n;
        if (!read255UShort(glyphS, n)) return false;
        ByteSpan ins = instrS.bytes(n);
        if (instrS.failed()) return false;
        put16(res.glyf, static_cast<uint16_t>(n));
        res.glyf.insert(res.glyf.end(), ins.begin(), ins.end());
      }
      res.xMin[g] = bbox[0];
    } else {
      endPts.clear();
      uint32_t total = 0;
      for (int c = 0; c < nc; ++c) {
        uint32_t n;
        if (!read255UShort(nPoints, n)) return false;
        total += n;
        if (total > 65535) return false;
        endPts.push_back(static_cast<uint16_t>(total - 1));
      }
      if (total > flagS.remaining()) return false;
      pts.clear();
      int32_t x = 0, y = 0;
      for (uint32_t p = 0; p < total; ++p) {
        uint8_t flag = flagS.u8();
        int32_t dx, dy;
        bool on;
        if (!decodeTriplet(flag, glyphS, dx, dy, on)) return false;
        x += dx;
        y += dy;
        if (x < -32768 || x > 32767 || y < -32768 || y > 32767) return false;
        pts.push_back({x, y, on});
      }
      uint32_t n;
      if (!read255UShort(glyphS, n)) return false;
      ByteSpan ins = instrS.bytes(n);
      if (instrS.failed() || n > 0xFFFF) return false;
      if (hasBbox) {
        for (int16_t& v : bbox) v = bboxS.i16be();
        if (bboxS.failed()) return false;
      } else if (!pts.empty()) {
        int32_t x0 = pts[0].x, y0 = pts[0].y, x1 = x0, y1 = y0;
        for (const Point& p : pts) {
          x0 = std::min(x0, p.x), x1 = std::max(x1, p.x);
          y0 = std::min(y0, p.y), y1 = std::max(y1, p.y);
        }
        bbox[0] = static_cast<int16_t>(x0), bbox[1] = static_cast<int16_t>(y0);
        bbox[2] = static_cast<int16_t>(x1), bbox[3] = static_cast<int16_t>(y1);
      }
      bool overlap = !overlapBitmap.empty() && (overlapBitmap[g >> 3] & (0x80 >> (g & 7))) != 0;
      writeSimpleGlyph(res.glyf, pts, endPts, bbox, ins, overlap);
      res.xMin[g] = bbox[0];
    }
    res.glyf.resize((res.glyf.size() + 3) & ~size_t{3}, 0);  // reference decoder pads every glyph to 4 bytes
    if (res.glyf.size() > kMaxDecodedFontSize) return false;
  }
  offsets.push_back(static_cast<uint32_t>(res.glyf.size()));
  for (uint32_t o : offsets) {
    if (indexFormat == 0) {
      if (o > 0x1FFFE) return false;
      put16(res.loca, static_cast<uint16_t>(o >> 1));
    } else {
      put16(res.loca, static_cast<uint16_t>(o >> 16));
      put16(res.loca, static_cast<uint16_t>(o));
    }
  }
  return true;
}

// Section 5.4 "Transformed hmtx table".
bool reconstructHmtx(ByteSpan t, uint32_t numGlyphs, uint32_t numHMetrics, const std::vector<int16_t>& xMin, Bytes& out) {
  ByteReader r(t);
  uint8_t flags = r.u8();
  bool proportionalLsb = !(flags & 1), monospaceLsb = !(flags & 2);
  if (r.failed() || (flags & 0xFC) || (proportionalLsb && monospaceLsb) || numHMetrics == 0 || numHMetrics > numGlyphs ||
      xMin.size() != numGlyphs)
    return false;
  std::vector<uint16_t> advance(numHMetrics);
  for (uint16_t& a : advance) a = r.u16be();
  std::vector<int16_t> lsb(numGlyphs);
  for (uint32_t i = 0; i < numHMetrics; ++i) lsb[i] = proportionalLsb ? r.i16be() : xMin[i];
  for (uint32_t i = numHMetrics; i < numGlyphs; ++i) lsb[i] = monospaceLsb ? r.i16be() : xMin[i];
  if (r.failed()) return false;
  for (uint32_t i = 0; i < numGlyphs; ++i) {
    if (i < numHMetrics) put16(out, advance[i]);
    put16(out, static_cast<uint16_t>(lsb[i]));
  }
  return true;
}

}  // namespace

bool isWoff2(ByteSpan b) { return b.size() >= 4 && ByteReader(b).u32be() == kWoff2Signature; }

int woff2FaceCount(ByteSpan woff2) {
  Container c;
  if (!parseContainer(woff2, c)) return 0;
  return static_cast<int>(c.faces.size());
}

namespace {

// The compressed stream holds every table back to back (section 5.3); decompress into exactly the declared size.
bool decompressTables(const Container& c, Bytes& raw) {
  raw.assign(c.decompressedSize, 0);
  size_t got = raw.size();
  return BrotliDecoderDecompress(c.compressed.size(), c.compressed.data(), &got, raw.data()) == BROTLI_DECODER_RESULT_SUCCESS &&
         got == raw.size();
}

// Tables of one face with glyf/loca/hmtx reconstructed to their untransformed layout.
bool faceTables(const Container& c, const Bytes& raw, const FaceEntry& face, std::vector<SfntTableData>& tables) {
  const TableEntry *glyfEntry = nullptr, *locaEntry = nullptr, *hheaEntry = nullptr, *maxpEntry = nullptr;
  for (uint32_t idx : face.tables) {
    const TableEntry& t = c.tables[idx];
    if (t.tag == kGlyf) glyfEntry = &t;
    else if (t.tag == kLoca) locaEntry = &t;
    else if (t.tag == kHhea) hheaEntry = &t;
    else if (t.tag == kMaxp) maxpEntry = &t;
  }
  auto stored = [&](const TableEntry& t) { return ByteSpan(raw).subspan(t.offset, t.storedLength()); };
  GlyfResult glyf;
  bool haveGlyf = false;
  if (glyfEntry && glyfEntry->transformed) {
    if (!locaEntry || !locaEntry->transformed || !reconstructGlyf(stored(*glyfEntry), glyf)) return false;
    haveGlyf = true;
  }
  size_t total = 12 + 16 * face.tables.size();
  for (uint32_t idx : face.tables) {
    const TableEntry& t = c.tables[idx];
    SfntTableData out;
    out.tag = t.tag;
    if (t.tag == kGlyf && t.transformed) {
      out.data = glyf.glyf;
    } else if (t.tag == kLoca && t.transformed) {
      out.data = glyf.loca;
    } else if (t.tag == kHmtx && t.transformed) {
      if (!haveGlyf || !hheaEntry || !maxpEntry) return false;
      ByteSpan hhea = stored(*hheaEntry), maxp = stored(*maxpEntry);
      if (hhea.size() < 36 || maxp.size() < 6) return false;
      uint32_t numHMetrics = ByteReader(hhea).u16beAt(34), numGlyphs = ByteReader(maxp).u16beAt(4);
      if (numGlyphs != glyf.numGlyphs || !reconstructHmtx(stored(t), numGlyphs, numHMetrics, glyf.xMin, out.data)) return false;
    } else {
      ByteSpan s = stored(t);
      out.data.assign(s.begin(), s.end());
    }
    total += out.data.size();
    if (total > kMaxDecodedFontSize) return false;
    tables.push_back(std::move(out));
  }
  // Tag duplicates inside one face would make the directory ambiguous.
  std::vector<uint32_t> seen;
  for (const SfntTableData& t : tables) seen.push_back(t.tag);
  std::sort(seen.begin(), seen.end());
  return std::adjacent_find(seen.begin(), seen.end()) == seen.end();
}

// A TrueType Collection (OpenType "TrueType Collections"): ttcf header, one offset table per face, table data shared
// between faces whenever two faces carry byte-identical tables.
std::optional<Bytes> assembleCollection(std::vector<std::pair<uint32_t, std::vector<SfntTableData>>> faces) {
  ByteWriter w;
  w.u32be(kTtcf);
  w.u32be(0x00010000);
  w.u32be(static_cast<uint32_t>(faces.size()));
  size_t pos = 12 + 4 * faces.size();
  std::vector<size_t> faceOffsets;
  for (auto& f : faces) {
    faceOffsets.push_back(pos);
    pos += 12 + 16 * f.second.size();
  }
  for (size_t o : faceOffsets) w.u32be(static_cast<uint32_t>(o));
  struct Placed {
    uint32_t tag;
    size_t offset;
    const Bytes* data;
  };
  std::vector<Placed> placed;
  size_t dataStart = pos;
  size_t dataPos = dataStart;
  std::vector<std::vector<std::pair<uint32_t, size_t>>> offsets(faces.size());  // per face: tag -> table offset
  for (size_t fi = 0; fi < faces.size(); ++fi) {
    std::stable_sort(faces[fi].second.begin(), faces[fi].second.end(), [](const auto& a, const auto& b) { return a.tag < b.tag; });
    for (const SfntTableData& t : faces[fi].second) {
      size_t at = SIZE_MAX;
      for (const Placed& p : placed)
        if (p.tag == t.tag && *p.data == t.data) {
          at = p.offset;
          break;
        }
      if (at == SIZE_MAX) {
        at = dataPos;
        placed.push_back({t.tag, at, &t.data});
        dataPos += (t.data.size() + 3) & ~size_t{3};
        if (dataPos > kMaxDecodedFontSize) return std::nullopt;
      }
      offsets[fi].emplace_back(t.tag, at);
    }
  }
  for (size_t fi = 0; fi < faces.size(); ++fi) {
    size_t n = faces[fi].second.size();
    uint16_t entrySelector = 0;
    while ((2u << entrySelector) <= n) ++entrySelector;
    uint16_t searchRange = static_cast<uint16_t>(16u << entrySelector);
    w.u32be(faces[fi].first);
    w.u16be(static_cast<uint16_t>(n));
    w.u16be(searchRange);
    w.u16be(entrySelector);
    w.u16be(static_cast<uint16_t>(n * 16 - searchRange));
    for (size_t k = 0; k < n; ++k) {
      const SfntTableData& t = faces[fi].second[k];
      w.u32be(t.tag);
      w.u32be(sfntChecksum(t.data));
      w.u32be(static_cast<uint32_t>(offsets[fi][k].second));
      w.u32be(static_cast<uint32_t>(t.data.size()));
    }
  }
  Bytes out = std::move(w.bytes());
  out.resize(dataPos, 0);
  for (const Placed& p : placed) std::copy(p.data->begin(), p.data->end(), out.begin() + static_cast<long>(p.offset));
  return out;
}

}  // namespace

std::optional<Bytes> decodeWoff2(ByteSpan woff2, int faceIndex) {
  Container c;
  Bytes raw;
  std::vector<SfntTableData> tables;
  if (!parseContainer(woff2, c) || faceIndex < 0 || static_cast<size_t>(faceIndex) >= c.faces.size() || !decompressTables(c, raw) ||
      !faceTables(c, raw, c.faces[static_cast<size_t>(faceIndex)], tables))
    return std::nullopt;
  return assembleSfnt(c.faces[static_cast<size_t>(faceIndex)].flavor, std::move(tables), true);
}

std::optional<Bytes> decodeWoff2Collection(ByteSpan woff2) {
  Container c;
  Bytes raw;
  if (!parseContainer(woff2, c) || c.flavor != kTtcf || c.faces.size() > 1024 || !decompressTables(c, raw)) return std::nullopt;
  std::vector<std::pair<uint32_t, std::vector<SfntTableData>>> faces;
  for (const FaceEntry& face : c.faces) {
    std::vector<SfntTableData> tables;
    if (!faceTables(c, raw, face, tables)) return std::nullopt;
    faces.emplace_back(face.flavor, std::move(tables));
  }
  return assembleCollection(std::move(faces));
}

std::optional<Bytes> decodeWebFont(ByteSpan bytes, int faceIndex) {
  if (isWoff(bytes)) return faceIndex == 0 ? decodeWoff(bytes) : std::nullopt;
  if (isWoff2(bytes)) return decodeWoff2(bytes, faceIndex);
  return std::nullopt;
}

bool woffContainerDecoder(ByteSpan input, Bytes& sfntOut) {
  auto sfnt = decodeWoff(input);
  if (!sfnt) return false;
  sfntOut = std::move(*sfnt);
  return true;
}

bool woff2ContainerDecoder(ByteSpan input, Bytes& sfntOut) {
  Container c;
  bool collection = parseContainer(input, c) && c.flavor == kTtcf;
  auto out = collection ? decodeWoff2Collection(input) : decodeWoff2(input, 0);
  if (!out) return false;
  sfntOut = std::move(*out);
  return true;
}

namespace {
// FontData::setContainerDecoders arrives with the fonts-outlines package; this compiles with or without it.
template <typename F>
void installInto() {
  if constexpr (requires { F::setContainerDecoders(&woffContainerDecoder, &woff2ContainerDecoder); })
    F::setContainerDecoders(&woffContainerDecoder, &woff2ContainerDecoder);
}
const bool kInstalledAtStartup = (installInto<FontData>(), true);
}  // namespace

void installContainerDecoders() { installInto<FontData>(); }

}  // namespace web::fonts::opentype
