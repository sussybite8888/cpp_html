// Owner: fonts-outlines. Tests for sfnt/cmap/metrics/glyf/CFF/CFF2/variations and FontData.
//
// Three kinds of test: (1) synthetic fonts built in this file (every cmap format, every composite flag, Type 2
// operators, CFF2 blend, gvar with IUP, HVAR/MVAR/avar/avar2) so behaviour is pinned without system fonts;
// (2) the machine's system fonts (all faces load, outlines and advances equal the values fontTools produced when
// the table below was generated); (3) corruption sweeps that must never crash (run under memcap.sh).
#include <dirent.h>
#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <array>
#include <map>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "fonts/font_data.h"
#include "fonts/opentype/woff2.h"
#include "fonts/opentype/cff.h"
#include "fonts/opentype/cmap.h"
#include "fonts/opentype/metrics.h"
#include "fonts/opentype/sfnt.h"
#include "fonts/opentype/variations.h"
#include "framework/test.h"

using namespace web;
using namespace web::fonts;
using namespace web::fonts::opentype;

namespace {

// --- binary writer and sfnt builder ---------------------------------------------------------------------

struct W {
  Bytes b;
  W& u8(int v) { b.push_back(static_cast<uint8_t>(v)); return *this; }
  W& u16(int v) { u8(v >> 8); return u8(v); }
  W& i16(int v) { return u16(v & 0xFFFF); }
  W& u32(uint32_t v) { u16(static_cast<int>(v >> 16)); return u16(static_cast<int>(v & 0xFFFF)); }
  W& fixed(double v) { return u32(static_cast<uint32_t>(static_cast<int32_t>(std::lround(v * 65536)))); }
  W& f2(double v) { return i16(static_cast<int>(std::lround(v * 16384))); }
  W& tag(const char* t) { for (int i = 0; i < 4; ++i) u8(t[i]); return *this; }
  W& bytes(const Bytes& o) { b.insert(b.end(), o.begin(), o.end()); return *this; }
  size_t size() const { return b.size(); }
};

using Table = std::pair<std::string, Bytes>;

Bytes buildSfnt(uint32_t version, std::vector<Table> tables, size_t base = 0) {
  std::sort(tables.begin(), tables.end(), [](const Table& a, const Table& b) { return a.first < b.first; });
  W w;
  w.u32(version).u16(static_cast<int>(tables.size())).u16(0).u16(0).u16(0);
  size_t offset = base + 12 + tables.size() * 16;
  std::vector<size_t> offsets;
  for (auto& t : tables) {
    offsets.push_back(offset);
    offset += (t.second.size() + 3) & ~size_t(3);
  }
  for (size_t i = 0; i < tables.size(); ++i) w.tag(tables[i].first.c_str()).u32(0).u32(static_cast<uint32_t>(offsets[i])).u32(static_cast<uint32_t>(tables[i].second.size()));
  for (auto& t : tables) {
    w.bytes(t.second);
    while (w.size() % 4) w.u8(0);
  }
  return w.b;
}

Bytes headTable(int upem, int locaFormat, int xMin = 0, int yMin = 0, int xMax = 1000, int yMax = 1000, int macStyle = 0) {
  W w;
  w.u32(0x00010000).u32(0).u32(0).u32(0x5F0F3CF5).u16(3).u16(upem);
  w.u32(0).u32(0).u32(0).u32(0);
  w.i16(xMin).i16(yMin).i16(xMax).i16(yMax).u16(macStyle).u16(8).i16(2).i16(locaFormat).i16(0);
  return w.b;
}
Bytes hheaTable(int asc, int desc, int gap, int numHMetrics, int advMax = 1000) {
  W w;
  w.u32(0x00010000).i16(asc).i16(desc).i16(gap).u16(advMax).i16(0).i16(0).i16(0).i16(1).i16(0).i16(0);
  for (int i = 0; i < 4; ++i) w.i16(0);
  w.i16(0).u16(numHMetrics);
  return w.b;
}
Bytes maxpTable(int n) {
  W w;
  w.u32(0x00010000).u16(n);
  for (int i = 0; i < 13; ++i) w.u16(0);
  return w.b;
}
Bytes hmtxTable(const std::vector<std::pair<int, int>>& m) {
  W w;
  for (auto& [adv, lsb] : m) w.u16(adv).i16(lsb);
  return w.b;
}
Bytes os2Table(int version, int weight, int width, int fsSelection, int typoAsc, int typoDesc, int typoGap, int winAsc, int winDesc, int xh = 0, int cap = 0, int avg = 500) {
  Bytes b(96, 0);
  auto put16 = [&](size_t at, int v) { b[at] = static_cast<uint8_t>(v >> 8); b[at + 1] = static_cast<uint8_t>(v); };
  put16(0, version); put16(2, avg); put16(4, weight); put16(6, width); put16(26, 50); put16(28, 300);
  b[32] = 2; b[35] = 9;  // panose bFamilyType = Latin Text, bProportion = Monospaced
  put16(62, fsSelection); put16(68, typoAsc); put16(70, typoDesc); put16(72, typoGap); put16(74, winAsc); put16(76, winDesc);
  put16(86, xh); put16(88, cap);
  return b;
}
Bytes postTable(double italicAngle, int upos, int uthick, bool fixed) {
  W w;
  w.u32(0x00030000).fixed(italicAngle).i16(upos).i16(uthick).u32(fixed ? 1 : 0);
  for (int i = 0; i < 4; ++i) w.u32(0);
  return w.b;
}
Bytes utf16be(const std::u16string& s) {
  W w;
  for (char16_t c : s) w.u16(c);
  return w.b;
}
struct NameRec { int platform, encoding, language, id; Bytes data; };
Bytes nameTable(std::vector<NameRec> recs) {
  W w, strings;
  w.u16(0).u16(static_cast<int>(recs.size())).u16(6 + static_cast<int>(recs.size()) * 12);
  for (auto& r : recs) {
    w.u16(r.platform).u16(r.encoding).u16(r.language).u16(r.id).u16(static_cast<int>(r.data.size())).u16(static_cast<int>(strings.size()));
    strings.bytes(r.data);
  }
  return w.bytes(strings.b).b;
}
NameRec win(int id, const std::u16string& s, int lang = 0x409) { return {3, 1, lang, id, utf16be(s)}; }
NameRec mac(int id, const std::string& s, int lang = 0) {
  Bytes d(s.begin(), s.end());
  return {1, 0, lang, id, d};
}

// --- TrueType glyph encoders ------------------------------------------------------------------------------

struct Pt { int x, y; bool on; };
using Contour = std::vector<Pt>;

Bytes simpleGlyph(const std::vector<Contour>& contours) {
  int xMin = 32767, yMin = 32767, xMax = -32768, yMax = -32768;
  for (auto& c : contours)
    for (auto& p : c) { xMin = std::min(xMin, p.x); yMin = std::min(yMin, p.y); xMax = std::max(xMax, p.x); yMax = std::max(yMax, p.y); }
  W w;
  w.i16(static_cast<int>(contours.size())).i16(xMin).i16(yMin).i16(xMax).i16(yMax);
  int end = -1;
  for (auto& c : contours) { end += static_cast<int>(c.size()); w.u16(end); }
  w.u16(2).u8(0xB0).u8(0xB1);  // two instruction bytes
  std::vector<uint8_t> flags;
  Bytes xs, ys;
  int px = 0, py = 0;
  for (auto& c : contours)
    for (auto& p : c) {
      uint8_t f = p.on ? 1 : 0;
      int dx = p.x - px, dy = p.y - py;
      if (dx == 0) f |= 0x10;
      else if (std::abs(dx) < 256) { f |= 2 | (dx > 0 ? 0x10 : 0); xs.push_back(static_cast<uint8_t>(std::abs(dx))); }
      else { xs.push_back(static_cast<uint8_t>(dx >> 8)); xs.push_back(static_cast<uint8_t>(dx)); }
      if (dy == 0) f |= 0x20;
      else if (std::abs(dy) < 256) { f |= 4 | (dy > 0 ? 0x20 : 0); ys.push_back(static_cast<uint8_t>(std::abs(dy))); }
      else { ys.push_back(static_cast<uint8_t>(dy >> 8)); ys.push_back(static_cast<uint8_t>(dy)); }
      flags.push_back(f);
      px = p.x; py = p.y;
    }
  for (size_t i = 0; i < flags.size();) {  // repeat-compress equal flags
    size_t run = 1;
    while (i + run < flags.size() && flags[i + run] == flags[i] && run < 255) ++run;
    if (run > 1) { w.u8(flags[i] | 8).u8(static_cast<int>(run - 1)); }
    else w.u8(flags[i]);
    i += run;
  }
  w.bytes(xs).bytes(ys);
  return w.b;
}

struct Comp {
  int flags;
  int glyph;
  int arg1, arg2;
  std::vector<double> m;  // 0, 1 (scale), 2 (x,y scale) or 4 (xx, yx, xy, yy) values
};
Bytes compositeGlyph(const std::vector<Comp>& comps, int xMin = 0, int yMin = 0, int xMax = 0, int yMax = 0) {
  W w;
  w.i16(-1).i16(xMin).i16(yMin).i16(xMax).i16(yMax);
  for (size_t i = 0; i < comps.size(); ++i) {
    const Comp& c = comps[i];
    int flags = c.flags;
    bool words = flags & 1;
    if (c.m.size() == 1) flags |= 0x8;
    if (c.m.size() == 2) flags |= 0x40;
    if (c.m.size() == 4) flags |= 0x80;
    if (i + 1 < comps.size()) flags |= 0x20;
    w.u16(flags).u16(c.glyph);
    if (words) w.i16(c.arg1).i16(c.arg2);
    else w.u8(c.arg1).u8(c.arg2);
    for (double v : c.m) w.f2(v);
  }
  return w.b;
}

struct GlyphSet {
  std::vector<Bytes> glyphs;
  std::vector<std::pair<int, int>> metrics;  // (advance, lsb)
};
void addGlyphTables(std::vector<Table>& t, const GlyphSet& gs, int locaFormat, int asc = 800, int desc = -200) {
  W glyf, loca;
  for (auto& g : gs.glyphs) {
    if (locaFormat == 0) loca.u16(static_cast<int>(glyf.size() / 2)); else loca.u32(static_cast<uint32_t>(glyf.size()));
    glyf.bytes(g);
    while (glyf.size() % 4) glyf.u8(0);
  }
  if (locaFormat == 0) loca.u16(static_cast<int>(glyf.size() / 2)); else loca.u32(static_cast<uint32_t>(glyf.size()));
  t.push_back({"glyf", glyf.b});
  t.push_back({"loca", loca.b});
  t.push_back({"head", headTable(1000, locaFormat)});
  t.push_back({"hhea", hheaTable(asc, desc, 90, static_cast<int>(gs.metrics.size()))});
  t.push_back({"maxp", maxpTable(static_cast<int>(gs.glyphs.size()))});
  t.push_back({"hmtx", hmtxTable(gs.metrics)});
}

const Contour kSquare = {{0, 0, true}, {100, 0, true}, {100, 100, true}, {0, 100, true}};

// --- cmap subtable builders ----------------------------------------------------------------------------------

Bytes cmapTable(const std::vector<std::tuple<int, int, Bytes>>& subtables) {  // (platform, encoding, subtable)
  W w;
  w.u16(0).u16(static_cast<int>(subtables.size()));
  size_t offset = 4 + subtables.size() * 8;
  for (auto& [p, e, s] : subtables) { w.u16(p).u16(e).u32(static_cast<uint32_t>(offset)); offset += s.size(); }
  for (auto& s : subtables) w.bytes(std::get<2>(s));
  return w.b;
}
Bytes cmapFormat0(const std::map<int, int>& m) {
  W w;
  w.u16(0).u16(262).u16(0);
  for (int i = 0; i < 256; ++i) w.u8(m.count(i) ? m.at(i) : 0);
  return w.b;
}
Bytes cmapFormat6(int first, const std::vector<int>& glyphs) {
  W w;
  w.u16(6).u16(static_cast<int>(10 + glyphs.size() * 2)).u16(0).u16(first).u16(static_cast<int>(glyphs.size()));
  for (int g : glyphs) w.u16(g);
  return w.b;
}
struct Seg { int start, end, delta; std::vector<int> glyphs; };  // glyphs non-empty: idRangeOffset segment
Bytes cmapFormat4(const std::vector<Seg>& in) {
  std::vector<Seg> segs = in;
  segs.push_back({0xFFFF, 0xFFFF, 1, {}});
  const int n = static_cast<int>(segs.size());
  W w, glyphArray;
  std::vector<int> rangeOffsets;
  for (int i = 0; i < n; ++i) {
    if (segs[i].glyphs.empty()) { rangeOffsets.push_back(0); continue; }
    rangeOffsets.push_back((n - i) * 2 + static_cast<int>(glyphArray.size()));
    for (int g : segs[i].glyphs) glyphArray.u16(g);
  }
  w.u16(4).u16(static_cast<int>(16 + n * 8 + glyphArray.size())).u16(0).u16(n * 2).u16(0).u16(0).u16(0);
  for (auto& s : segs) w.u16(s.end);
  w.u16(0);
  for (auto& s : segs) w.u16(s.start);
  for (auto& s : segs) w.i16(s.delta);
  for (int r : rangeOffsets) w.u16(r);
  return w.bytes(glyphArray.b).b;
}
Bytes cmapFormat10(uint32_t first, const std::vector<int>& glyphs) {
  W w;
  w.u16(10).u16(0).u32(static_cast<uint32_t>(20 + glyphs.size() * 2)).u32(0).u32(first).u32(static_cast<uint32_t>(glyphs.size()));
  for (int g : glyphs) w.u16(g);
  return w.b;
}
Bytes cmapFormat12(int format, const std::vector<std::array<uint32_t, 3>>& groups) {
  W w;
  w.u16(format).u16(0).u32(static_cast<uint32_t>(16 + groups.size() * 12)).u32(0).u32(static_cast<uint32_t>(groups.size()));
  for (auto& g : groups) w.u32(g[0]).u32(g[1]).u32(g[2]);
  return w.b;
}
Bytes cmapFormat2() {
  W w;
  w.u16(2).u16(0).u16(0);
  for (int i = 0; i < 256; ++i) w.u16(i == 0x81 ? 8 : 0);  // lead byte 0x81 uses subheader 1
  w.u16(0x41).u16(2).i16(0).u16(10);    // subheader 0: single bytes 0x41..0x42, array 10 bytes after this field
  w.u16(0x40).u16(3).i16(100).u16(6);   // subheader 1: second byte 0x40..0x42, +100 delta
  w.u16(10).u16(11).u16(20).u16(21).u16(0);
  return w.b;
}
Bytes cmapFormat14() {
  // One selector 0xFE00: default UVS covers U+4E00..U+4E01 (1 + 1 additional), non-default maps U+4E10 -> glyph 5.
  W w;
  const uint32_t header = 10 + 11, def = header, nondef = def + 4 + 4;
  w.u16(14).u32(nondef + 4 + 5).u32(1).u8(0).u16(0xFE00).u32(def).u32(nondef);
  w.u32(1).u8(0).u16(0x4E00).u8(1);
  w.u32(1).u8(0).u16(0x4E10).u16(5);
  return w.b;
}

// --- CFF builders ----------------------------------------------------------------------------------------------

struct Cs {
  Bytes b;
  Cs& n(int v) {
    if (v >= -107 && v <= 107) b.push_back(static_cast<uint8_t>(v + 139));
    else if (v >= 108 && v <= 1131) { v -= 108; b.push_back(static_cast<uint8_t>(247 + (v >> 8))); b.push_back(static_cast<uint8_t>(v)); }
    else if (v <= -108 && v >= -1131) { v = -v - 108; b.push_back(static_cast<uint8_t>(251 + (v >> 8))); b.push_back(static_cast<uint8_t>(v)); }
    else { b.push_back(28); b.push_back(static_cast<uint8_t>(v >> 8)); b.push_back(static_cast<uint8_t>(v)); }
    return *this;
  }
  Cs& op(int o) { b.push_back(static_cast<uint8_t>(o)); return *this; }
  Cs& esc(int o) { b.push_back(12); b.push_back(static_cast<uint8_t>(o)); return *this; }
  Cs& raw(std::initializer_list<int> v) { for (int x : v) b.push_back(static_cast<uint8_t>(x)); return *this; }
};
enum { HSTEM = 1, VSTEM = 3, VMOVETO = 4, RLINETO = 5, HLINETO = 6, VLINETO = 7, RRCURVETO = 8, CALLSUBR = 10, RETURN = 11, ENDCHAR = 14,
       HSTEMHM = 18, HINTMASK = 19, CNTRMASK = 20, RMOVETO = 21, HMOVETO = 22, VSTEMHM = 23, RCURVELINE = 24, RLINECURVE = 25,
       VVCURVETO = 26, HHCURVETO = 27, CALLGSUBR = 29, VHCURVETO = 30, HVCURVETO = 31, VSINDEX = 15, BLEND = 16 };

Bytes dictInt(int v) { W w; w.u8(29).u32(static_cast<uint32_t>(v)); return w.b; }
Bytes cffIndex(const std::vector<Bytes>& items, bool cff2 = false) {
  W w;
  if (cff2) w.u32(static_cast<uint32_t>(items.size())); else w.u16(static_cast<int>(items.size()));
  if (items.empty()) return w.b;
  w.u8(2);
  size_t off = 1;
  w.u16(static_cast<int>(off));
  for (auto& i : items) { off += i.size(); w.u16(static_cast<int>(off)); }
  for (auto& i : items) w.bytes(i);
  return w.b;
}

Bytes buildCff(const std::vector<Bytes>& charstrings, const std::vector<int>& sids, const std::vector<Bytes>& gsubrs, const std::vector<Bytes>& lsubrs) {
  W header;
  header.u8(1).u8(0).u8(4).u8(2);
  Bytes nameIdx = cffIndex({{'T', 'e', 's', 't'}});
  Bytes stringIdx = cffIndex({});
  Bytes gsubrIdx = cffIndex(gsubrs);
  const size_t topLen = 6 + 6 + 11;
  const size_t topIdxSize = 2 + 1 + 4 + topLen;
  size_t charsetAt = header.size() + nameIdx.size() + topIdxSize + stringIdx.size() + gsubrIdx.size();
  W charset;
  charset.u8(0);
  for (size_t i = 1; i < sids.size(); ++i) charset.u16(sids[i]);
  size_t csAt = charsetAt + charset.size();
  Bytes csIdx = cffIndex(charstrings);
  size_t privAt = csAt + csIdx.size();
  W priv;  // Private DICT: Subrs offset (relative to the private dict) = its own size
  size_t privSize = 6;
  priv.bytes(dictInt(static_cast<int>(privSize))).u8(19);
  W top;
  top.bytes(dictInt(static_cast<int>(charsetAt))).u8(15).bytes(dictInt(static_cast<int>(csAt))).u8(17);
  top.bytes(dictInt(static_cast<int>(privSize))).bytes(dictInt(static_cast<int>(privAt))).u8(18);
  Bytes topIdx = cffIndex({top.b});
  W out;
  out.bytes(header.b).bytes(nameIdx).bytes(topIdx).bytes(stringIdx).bytes(gsubrIdx).bytes(charset.b).bytes(csIdx).bytes(priv.b).bytes(cffIndex(lsubrs));
  return out.b;
}

// ItemVariationStore with `axes` axes: regions are lists of (start, peak, end) per axis; each data subtable lists region indexes
// and (optionally) its delta rows (int16 each).
struct IvsData { std::vector<int> regions; std::vector<std::vector<int>> rows; };
Bytes buildIvs(int axes, const std::vector<std::vector<std::array<double, 3>>>& regions, const std::vector<IvsData>& data) {
  W list;
  list.u16(axes).u16(static_cast<int>(regions.size()));
  for (auto& r : regions)
    for (auto& a : r) list.f2(a[0]).f2(a[1]).f2(a[2]);
  std::vector<Bytes> datas;
  for (auto& d : data) {
    W dw;
    dw.u16(static_cast<int>(d.rows.size())).u16(static_cast<int>(d.regions.size())).u16(static_cast<int>(d.regions.size()));
    for (int r : d.regions) dw.u16(r);
    for (auto& row : d.rows)
      for (int v : row) dw.i16(v);
    datas.push_back(dw.b);
  }
  W w;
  size_t offset = 8 + data.size() * 4;
  w.u16(1).u32(static_cast<uint32_t>(offset)).u16(static_cast<int>(data.size()));
  size_t at = offset + list.size();
  for (auto& d : datas) { w.u32(static_cast<uint32_t>(at)); at += d.size(); }
  w.bytes(list.b);
  for (auto& d : datas) w.bytes(d);
  return w.b;
}

Bytes buildCff2(const std::vector<Bytes>& charstrings, const Bytes& ivs) {
  Bytes gsubrIdx = cffIndex({}, true);
  // Top DICT: CharStrings(17) FDArray(12 36) vstore(24): 3 entries; sizes fixed (5-byte ints, 1- or 2-byte ops).
  const size_t topSize = 6 + 7 + 6;
  size_t gsubrAt = 5 + topSize;
  size_t csAt = gsubrAt + gsubrIdx.size();
  Bytes csIdx = cffIndex(charstrings, true);
  size_t vstoreAt = csAt + csIdx.size();
  Bytes vstoreBlob = W().u16(static_cast<int>(ivs.size())).bytes(ivs).b;
  size_t privAt = vstoreAt + vstoreBlob.size();
  W priv;
  priv.bytes(dictInt(0)).u8(22);  // vsindex 0 (Private DICT size 6)
  size_t fdArrayAt = privAt + priv.size();
  W fd;
  fd.bytes(dictInt(static_cast<int>(priv.size()))).bytes(dictInt(static_cast<int>(privAt))).u8(18);
  Bytes fdIdx = cffIndex({fd.b}, true);
  W top;
  top.bytes(dictInt(static_cast<int>(csAt))).u8(17).bytes(dictInt(static_cast<int>(fdArrayAt))).u8(12).u8(36).bytes(dictInt(static_cast<int>(vstoreAt))).u8(24);
  W out;
  out.u8(2).u8(0).u8(5).u16(static_cast<int>(top.size())).bytes(top.b).bytes(gsubrIdx).bytes(csIdx).bytes(vstoreBlob).bytes(priv.b).bytes(fdIdx);
  return out.b;
}

// --- variation tables ------------------------------------------------------------------------------------------------

Bytes fvarTable(const std::vector<std::tuple<const char*, double, double, double, int>>& axes, const std::vector<std::pair<int, std::vector<double>>>& instances) {
  W w;
  w.u16(1).u16(0).u16(16).u16(2).u16(static_cast<int>(axes.size())).u16(20).u16(static_cast<int>(instances.size())).u16(static_cast<int>(4 + axes.size() * 4));
  for (auto& [tag, mn, df, mx, nameId] : axes) w.tag(tag).fixed(mn).fixed(df).fixed(mx).u16(0).u16(nameId);
  for (auto& [nameId, coords] : instances) {
    w.u16(nameId).u16(0);
    for (double c : coords) w.fixed(c);
  }
  return w.b;
}
Bytes avarTable(int version, const std::vector<std::vector<std::pair<double, double>>>& maps, const Bytes& ivs = {}) {
  W w;
  w.u16(version).u16(0).u16(0).u16(static_cast<int>(maps.size()));
  for (auto& m : maps) {
    w.u16(static_cast<int>(m.size()));
    for (auto& [from, to] : m) w.f2(from).f2(to);
  }
  if (version == 2) {
    size_t at = w.size() + 8;
    w.u32(0).u32(static_cast<uint32_t>(at));
    w.bytes(ivs);
  }
  return w.b;
}

struct Tuple {
  int sharedIndex = -1;                 // >= 0: shared tuple, else embedded peak
  std::vector<double> peak, start, end;  // start/end non-empty = intermediate
  std::vector<int> points;               // empty = all points
  std::vector<int> dx, dy;
};
Bytes packedPoints(const std::vector<int>& pts) {
  W w;
  if (pts.empty()) return w.u8(0).b;
  w.u8(static_cast<int>(pts.size()));  // < 128 in tests
  size_t i = 0;
  int prev = 0;
  while (i < pts.size()) {
    size_t run = std::min<size_t>(pts.size() - i, 100);
    w.u8(static_cast<int>(run - 1) | 0x80);  // word-sized deltas
    for (size_t k = 0; k < run; ++k) { w.u16(pts[i + k] - prev); prev = pts[i + k]; }
    i += run;
  }
  return w.b;
}
Bytes packedDeltas(const std::vector<int>& d) {
  W w;
  size_t i = 0;
  while (i < d.size()) {
    size_t run = std::min<size_t>(d.size() - i, 64);
    bool zeros = true;
    for (size_t k = 0; k < run; ++k) zeros = zeros && d[i + k] == 0;
    if (zeros) { w.u8(0x80 | static_cast<int>(run - 1)); }
    else {
      w.u8(0x40 | static_cast<int>(run - 1));  // int16 run
      for (size_t k = 0; k < run; ++k) w.i16(d[i + k]);
    }
    i += run;
  }
  return w.b;
}
// glyphVariationData for one glyph. `sharedPoints` non-empty = tuples without private points share them.
Bytes glyphVariationData(const std::vector<Tuple>& tuples, bool sharedAllPoints, size_t axisCount) {
  W headers, data;
  if (sharedAllPoints) data.u8(0);
  for (auto& t : tuples) {
    W d;
    bool priv = !t.points.empty();
    if (priv) d.bytes(packedPoints(t.points));
    d.bytes(packedDeltas(t.dx)).bytes(packedDeltas(t.dy));
    int idx = t.sharedIndex >= 0 ? t.sharedIndex : 0x8000;
    if (!t.start.empty()) idx |= 0x4000;
    if (priv) idx |= 0x2000;
    headers.u16(static_cast<int>(d.size())).u16(idx);
    if (t.sharedIndex < 0) for (size_t a = 0; a < axisCount; ++a) headers.f2(t.peak[a]);
    if (!t.start.empty()) { for (size_t a = 0; a < axisCount; ++a) headers.f2(t.start[a]); for (size_t a = 0; a < axisCount; ++a) headers.f2(t.end[a]); }
    data.bytes(d.b);
  }
  W w;
  w.u16(static_cast<int>(tuples.size()) | (sharedAllPoints ? 0x8000 : 0)).u16(static_cast<int>(4 + headers.size()));
  return w.bytes(headers.b).bytes(data.b).b;
}
Bytes gvarTable(size_t axisCount, const std::vector<std::vector<double>>& sharedTuples, const std::vector<Bytes>& perGlyph) {
  W shared;
  for (auto& t : sharedTuples) for (double v : t) shared.f2(v);
  W data, offsets;
  for (auto& g : perGlyph) {
    offsets.u32(static_cast<uint32_t>(data.size()));
    data.bytes(g);
    while (data.size() % 2) data.u8(0);
  }
  offsets.u32(static_cast<uint32_t>(data.size()));
  size_t sharedAt = 20 + offsets.size();
  W w;
  w.u16(1).u16(0).u16(static_cast<int>(axisCount)).u16(static_cast<int>(sharedTuples.size())).u32(static_cast<uint32_t>(sharedAt)).u16(static_cast<int>(perGlyph.size())).u16(1);
  w.u32(static_cast<uint32_t>(sharedAt + shared.size()));
  return w.bytes(offsets.b).bytes(shared.b).bytes(data.b).b;
}
Bytes hvarTable(const Bytes& ivs) {
  W w;
  w.u16(1).u16(0).u32(20).u32(0).u32(0).u32(0);
  return w.bytes(ivs).b;
}
Bytes mvarTable(const Bytes& ivs, const std::vector<std::tuple<const char*, int, int>>& records) {
  W w;
  size_t storeAt = 12 + records.size() * 8;
  w.u16(1).u16(0).u16(0).u16(8).u16(static_cast<int>(records.size())).u16(static_cast<int>(storeAt));
  for (auto& [tag, outer, inner] : records) w.tag(tag).u16(outer).u16(inner);
  return w.bytes(ivs).b;
}

RefPtr<FontData> load(const Bytes& b, int face = 0) { return FontData::loadFromMemory(SharedBuffer::create(b), face); }

// --- fixture fonts --------------------------------------------------------------------------------------------------

constexpr uint32_t kWght = 0x77676874;  // 'wght'
constexpr uint32_t kWdth = 0x77647468;  // 'wdth'

Table cmapFor(const std::map<int, int>& chars) {
  std::vector<Seg> segs;
  for (auto& [cp, g] : chars) segs.push_back({cp, cp, g - cp, {}});
  return {"cmap", cmapTable({{3, 1, cmapFormat4(segs)}})};
}

// glyph 0 blank, 1 square, 2 all off-curve, 3 offset composite, 4 rotated composite, 5 scaled-offset composite, 6 point-matched
// composite, 7 unscaled-offset composite, 8 self-referencing composite, 9 uniform-scale composite, 10 off-curve start with
// on-curve end, 11 word-sized coordinates, 12 lsb != xMin
Bytes trueTypeFont(int locaFormat = 0) {
  GlyphSet gs;
  gs.glyphs.push_back({});
  gs.glyphs.push_back(simpleGlyph({kSquare}));
  gs.glyphs.push_back(simpleGlyph({{{0, 0, false}, {100, 0, false}, {100, 100, false}, {0, 100, false}}}));
  gs.glyphs.push_back(compositeGlyph({{3, 1, 50, 20, {}}}, 50, 20, 150, 120));                     // ARGS_ARE_WORDS | XY
  gs.glyphs.push_back(compositeGlyph({{2, 1, 0, 0, {0, 1, -1, 0}}}, -100, 0, 0, 100));               // 90 degree rotation
  gs.glyphs.push_back(compositeGlyph({{2 | 0x800, 1, 10, 10, {1.5}}}, 15, 15, 165, 165));            // SCALED_COMPONENT_OFFSET
  gs.glyphs.push_back(compositeGlyph({{2, 1, 0, 0, {}}, {0, 1, 2, 0, {}}}, 0, 0, 200, 200));         // point matching: parent 2, child 0
  gs.glyphs.push_back(compositeGlyph({{2 | 0x1000, 1, 10, 10, {1.5, 0.5}}}, 10, 10, 160, 60));       // UNSCALED_COMPONENT_OFFSET
  gs.glyphs.push_back(compositeGlyph({{2, 8, 0, 0, {}}}));                                           // refers to itself
  gs.glyphs.push_back(compositeGlyph({{2, 1, 0, 0, {0.5}}}, 0, 0, 50, 50));
  gs.glyphs.push_back(simpleGlyph({{{100, 100, false}, {0, 100, true}, {0, 0, true}, {100, 0, true}}}));
  gs.glyphs.push_back(simpleGlyph({{{0, 0, true}, {300, 0, true}, {300, 400, true}, {-300, 400, true}}}));
  gs.glyphs.push_back(simpleGlyph({{{50, 0, true}, {150, 0, true}, {150, 100, true}, {50, 100, true}}}));
  for (int i = 0; i < 13; ++i) gs.metrics.push_back({600 + i, i == 12 ? 20 : i == 11 ? -300 : 0});
  std::vector<Table> t;
  addGlyphTables(t, gs, locaFormat);
  std::map<int, int> chars;
  for (int g = 1; g < 13; ++g) chars[0x40 + g] = g;
  t.push_back(cmapFor(chars));
  return buildSfnt(0x00010000, t);
}

gfx::Rect boundsOf(const RefPtr<FontData>& f, int g) { return f->outline(static_cast<GlyphId>(g)).bounds(); }
#define EXPECT_BOUNDS(f, g, x0, y0, x1, y1)  \
  do {                                       \
    gfx::Rect r_ = boundsOf(f, g);           \
    EXPECT_NEAR(r_.left(), x0, 0.01);        \
    EXPECT_NEAR(r_.top(), y0, 0.01);         \
    EXPECT_NEAR(r_.right(), x1, 0.01);       \
    EXPECT_NEAR(r_.bottom(), y1, 0.01);      \
  } while (0)

int countVerb(const gfx::Path& p, gfx::Path::Verb v) {
  int n = 0;
  for (auto& e : p.elements()) n += e.verb == v;
  return n;
}
int contourCount(const gfx::Path& p) {
  int n = 0;
  bool pending = false;
  for (auto& e : p.elements()) {
    if (e.verb == gfx::Path::Verb::Move) pending = true;
    else if (e.verb != gfx::Path::Verb::Close && pending) { ++n; pending = false; }
  }
  return n;
}
gfx::Point lastPoint(const gfx::Path& p) {
  for (auto it = p.elements().rbegin(); it != p.elements().rend(); ++it) {
    if (it->verb == gfx::Path::Verb::Close) continue;
    int n = it->verb == gfx::Path::Verb::Cubic ? 2 : it->verb == gfx::Path::Verb::Quad ? 1 : 0;
    return it->points[n];
  }
  return {};
}

// CFF font: 0 .notdef, 1 'A' square (width arg), 2 acute, 3 seac (A + acute), 4 hint operators, 5 subrs, 6 flex, 7 hflex,
// 8 hflex1, 9 flex1, 10 arithmetic, 11 curve operators, 12 width only
Bytes cffFont() {
  std::vector<Bytes> cs;
  cs.push_back(Cs().op(ENDCHAR).b);
  cs.push_back(Cs().n(500).n(10).n(20).op(RMOVETO).n(100).op(HLINETO).n(100).op(VLINETO).n(-100).op(HLINETO).op(ENDCHAR).b);
  cs.push_back(Cs().n(50).n(200).op(RMOVETO).n(20).op(HLINETO).n(20).op(VLINETO).n(-20).op(HLINETO).op(ENDCHAR).b);
  cs.push_back(Cs().n(30).n(0).n(65).n(194).op(ENDCHAR).b);
  {
    Cs c;  // width + hstemhm, vstemhm, implicit vstem before hintmask, mask bytes, then cntrmask
    c.n(100).n(10).n(20).op(HSTEMHM).n(30).n(40).op(VSTEMHM).n(5).n(6).op(HINTMASK).raw({0xE0});
    c.n(0).n(0).op(RMOVETO).n(10).op(HLINETO).n(10).op(VLINETO).op(CNTRMASK).raw({0xC0}).n(-10).op(HLINETO).op(ENDCHAR);
    cs.push_back(c.b);
  }
  cs.push_back(Cs().n(5).n(5).op(RMOVETO).n(-107).op(CALLSUBR).n(-107).op(CALLGSUBR).n(-10).op(HLINETO).op(ENDCHAR).b);
  cs.push_back(Cs().n(0).n(0).op(RMOVETO).n(10).n(0).n(10).n(5).n(10).n(0).n(10).n(0).n(10).n(-5).n(10).n(0).n(50).esc(35).op(ENDCHAR).b);
  cs.push_back(Cs().n(0).n(0).op(RMOVETO).n(10).n(10).n(5).n(10).n(10).n(10).n(10).esc(34).op(ENDCHAR).b);
  cs.push_back(Cs().n(0).n(0).op(RMOVETO).n(10).n(2).n(10).n(3).n(10).n(10).n(10).n(-4).n(10).esc(36).op(ENDCHAR).b);
  cs.push_back(Cs().n(0).n(0).op(RMOVETO).n(10).n(2).n(10).n(3).n(10).n(0).n(10).n(-1).n(10).n(-2).n(10).esc(37).op(ENDCHAR).b);
  {
    Cs c;  // 3 4 add 5 mul -> 35; 5 6 exch sub -> 1; ifelse -> 11; put/get -> 7; div -> 5; roll -> 3
    c.n(0).n(0).op(RMOVETO);
    c.n(3).n(4).esc(10).n(5).esc(24).n(0).op(RLINETO);
    c.n(5).n(6).esc(28).esc(11).n(0).op(RLINETO);
    c.n(11).n(22).n(3).n(4).esc(22).n(0).op(RLINETO);
    c.n(7).n(0).esc(20).n(0).esc(21).n(0).op(RLINETO);
    c.n(20).n(4).esc(12).n(0).op(RLINETO);
    c.n(1).n(2).n(3).n(3).n(1).esc(30).esc(18).esc(18).n(0).op(RLINETO).op(ENDCHAR);
    cs.push_back(c.b);
  }
  {
    Cs c;  // every curve operator; the path ends at (32, 29)
    c.n(0).n(0).op(RMOVETO);
    c.n(1).n(1).n(2).n(2).n(3).n(3).op(RRCURVETO);
    c.n(1).n(0).n(1).n(1).n(1).n(0).n(5).n(5).op(RCURVELINE);
    c.n(5).n(5).n(1).n(0).n(1).n(1).n(1).n(0).op(RLINECURVE);
    c.n(2).n(1).n(1).n(1).n(1).op(VVCURVETO);
    c.n(2).n(1).n(1).n(1).n(1).op(HHCURVETO);
    c.n(1).n(1).n(1).n(1).n(1).op(VHCURVETO);
    c.n(1).n(1).n(1).n(1).op(HVCURVETO).op(ENDCHAR);
    cs.push_back(c.b);
  }
  cs.push_back(Cs().n(500).op(ENDCHAR).b);
  Bytes cff = buildCff(cs, {0, 34, 125, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45}, {Cs().n(10).op(VLINETO).op(RETURN).b}, {Cs().n(10).op(HLINETO).op(RETURN).b});
  return buildSfnt(kSfntOtto, {{"CFF ", cff}, {"head", headTable(1000, 0)}, {"hhea", hheaTable(800, -200, 0, 1)},
                                {"maxp", W().u32(0x00005000).u16(static_cast<int>(cs.size())).b}, {"hmtx", hmtxTable({{600, 0}})},
                                {"cmap", cmapTable({{3, 10, cmapFormat12(12, {{0x41, 0x4C, 1}})}})}});
}

// CFF2 variable font with one axis (wght 400..900). Glyph 0: blend in moveto/hlineto; glyph 1: vsindex 1 with two regions.
Bytes cff2Font() {
  std::vector<Bytes> cs;
  cs.push_back(Cs().n(10).n(20).n(5).n(-5).n(2).op(BLEND).op(RMOVETO).n(100).n(20).n(1).op(BLEND).op(HLINETO).n(50).op(VLINETO).b);
  cs.push_back(Cs().n(1).op(VSINDEX).n(0).n(0).op(RMOVETO).n(100).n(8).n(4).n(1).op(BLEND).op(HLINETO).n(50).op(VLINETO).b);
  Bytes ivs = buildIvs(1, {{{0, 1, 1}}, {{-1, -1, 0}}}, {{{0}, {}}, {{0, 1}, {}}});
  return buildSfnt(kSfntOtto, {{"CFF2", buildCff2(cs, ivs)}, {"head", headTable(1000, 0)}, {"hhea", hheaTable(800, -200, 0, 1)},
                                {"maxp", W().u32(0x00005000).u16(2).b}, {"hmtx", hmtxTable({{600, 0}})},
                                {"fvar", fvarTable({{"wght", 400, 400, 900, 256}}, {})}, {"name", nameTable({win(256, u"Weight")})}});
}

// Variable TrueType: glyph 0 blank, 1 'A' square, 2 'B' 8-point rectangle (IUP), 3 'C' composite of A at (10, 0).
Bytes variableFont(bool hvar, bool avar, bool mvar = true, int badRegion = 0) {
  GlyphSet gs;
  gs.glyphs.push_back({});
  gs.glyphs.push_back(simpleGlyph({kSquare}));
  gs.glyphs.push_back(simpleGlyph({{{0, 0, true}, {25, 0, true}, {50, 0, true}, {100, 0, true}, {100, 50, true}, {100, 100, true}, {50, 100, true}, {0, 100, true}}}));
  gs.glyphs.push_back(compositeGlyph({{3, 1, 10, 0, {}}}, 10, 0, 110, 100));
  gs.metrics = {{500, 0}, {500, 0}, {600, 0}, {500, 10}};
  std::vector<Table> t;
  addGlyphTables(t, gs, 1);
  std::vector<Bytes> per(4);
  const std::vector<int> zero8(8, 0);
  per[1] = glyphVariationData({{0, {}, {}, {}, {}, {0, 50, 50, 0, 0, 60, 0, 0}, zero8}, {-1, {-1.0}, {}, {}, {}, {0, -10, -10, 0, 0, 0, 0, 0}, zero8}}, true, 1);
  // badRegion 1: intermediate region with start > peak; 2: start < 0 < end. Both are invalid and the axis must be ignored.
  if (badRegion == 1) per[1] = glyphVariationData({{-1, {0.5}, {0.8}, {1.0}, {}, {0, 50, 50, 0, 0, 60, 0, 0}, zero8}}, true, 1);
  if (badRegion == 2) per[1] = glyphVariationData({{-1, {1.0}, {-0.5}, {1.0}, {}, {0, 50, 50, 0, 0, 60, 0, 0}, zero8}}, true, 1);
  per[2] = glyphVariationData({{0, {}, {}, {}, {0, 3}, {0, 60}, {0, 0}}}, false, 1);
  per[3] = glyphVariationData({{0, {}, {}, {}, {0, 2}, {20, 30}, {0, 0}}}, false, 1);
  t.push_back({"gvar", gvarTable(1, {{1.0}}, per)});
  t.push_back({"fvar", fvarTable({{"wght", 100, 400, 900, 256}}, {{257, {200}}, {258, {900}}})});
  t.push_back({"name", nameTable({win(256, u"Weight"), win(257, u"Light"), win(258, u"Bold"), win(1, u"Var Test"), win(2, u"Regular")})});
  Bytes ivs = buildIvs(1, {{{0, 1, 1}}}, {{{0}, {{0}, {40}, {10}, {25}}}});
  if (hvar) t.push_back({"HVAR", hvarTable(ivs)});
  if (avar) t.push_back({"avar", avarTable(1, {{{-1, -1}, {0, 0}, {0.5, 0.25}, {1, 1}}})});
  if (mvar) t.push_back({"MVAR", mvarTable(buildIvs(1, {{{0, 1, 1}}}, {{{0}, {{100}, {-30}}}}), {{"hasc", 0, 0}, {"hdsc", 0, 1}})});
  t.push_back(cmapFor({{0x41, 1}, {0x42, 2}, {0x43, 3}}));
  return buildSfnt(0x00010000, t);
}

Bytes rebase(Bytes sfnt, size_t base) {  // make a standalone sfnt usable inside a collection: offsets become file-absolute
  const Bytes original = sfnt;
  ByteReader r{ByteSpan(original)};
  int n = r.u16beAt(4);
  for (int i = 0; i < n; ++i) {
    size_t at = 12 + static_cast<size_t>(i) * 16 + 8;
    uint32_t off = r.u32beAt(at) + static_cast<uint32_t>(base);
    for (int k = 0; k < 4; ++k) sfnt[at + k] = static_cast<uint8_t>(off >> (24 - 8 * k));
  }
  return sfnt;
}

}  // namespace

// --- sfnt directory ----------------------------------------------------------------------------------------------

TEST(Outlines, DirectoryAndCollections) {
  Bytes a = trueTypeFont(), b = variableFont(true, true);
  const size_t base0 = 20, base1 = (base0 + a.size() + 3) & ~size_t(3);
  W ttc;
  ttc.tag("ttcf").u32(0x00010000).u32(2).u32(base0).u32(static_cast<uint32_t>(base1));
  ttc.bytes(rebase(a, base0));
  while (ttc.size() < base1) ttc.u8(0);
  ttc.bytes(rebase(b, base1));
  auto buf = SharedBuffer::create(ttc.b);
  EXPECT_EQ(FontData::faceCount(buf->span()), 2);
  EXPECT_EQ(FontData::faceCount(ByteSpan(a)), 1);
  Bytes junk = {1, 2, 3, 4, 5, 6, 7, 8};
  EXPECT_EQ(FontData::faceCount(ByteSpan(junk)), 0);
  EXPECT_EQ(FontData::faceCount(ByteSpan()), 0);
  EXPECT_TRUE(FontData::sniff(buf->span()));
  EXPECT_FALSE(FontData::sniff(ByteSpan(junk)));
  auto f0 = FontData::loadFromMemory(buf, 0), f1 = FontData::loadFromMemory(buf, 1);
  ASSERT_OR_RETURN(f0 && f1);
  EXPECT_EQ(f0->glyphCount(), 13);
  EXPECT_EQ(f1->glyphCount(), 4);
  EXPECT_TRUE(f1->styleInfo().isVariable);
  EXPECT_FALSE(f0->styleInfo().isVariable);
  EXPECT_FALSE(FontData::loadFromMemory(buf, 2));
  EXPECT_FALSE(FontData::loadFromMemory(buf, -1));
  EXPECT_FALSE(load(a, 1));  // a plain sfnt has only face 0
  // 'true' and 'typ1' signatures are sfnt wrappers too; a mangled version is not.
  Bytes t = a;
  t[0] = 't'; t[1] = 'r'; t[2] = 'u'; t[3] = 'e';
  EXPECT_TRUE(load(t));
  t[0] = 'x';
  EXPECT_FALSE(load(t));
  // Truncating inside the last table clamps its length; truncating the directory drops tables or fails.
  auto dir = SfntDirectory::parse(ByteSpan(a), 0);
  ASSERT_OR_RETURN(dir);
  EXPECT_TRUE(dir->hasTable(makeTag('g', 'l', 'y', 'f')));
  EXPECT_EQ(dir->table(makeTag('x', 'x', 'x', 'x')).size(), 0u);
  Bytes cut(a.begin(), a.begin() + 20);
  EXPECT_FALSE(SfntDirectory::parse(ByteSpan(cut), 0).has_value());
  // A table whose offset points past the end of the file is dropped, so the font loses its glyf table and fails.
  Bytes bad = a;
  for (int i = 0; i < 4; ++i) bad[12 + 8 + i] = 0xFF;  // first table record's offset
  auto dir2 = SfntDirectory::parse(ByteSpan(bad), 0);
  ASSERT_OR_RETURN(dir2);
  EXPECT_LT(dir2->entries().size(), dir->entries().size());
}

// --- cmap -------------------------------------------------------------------------------------------------------------

TEST(Outlines, CmapFormats) {
  std::deque<Bytes> keepAlive;  // Cmap refers to its table's bytes
  auto lookup = [&](Bytes table) {
    keepAlive.push_back(std::move(table));
    return Cmap::parse(ByteSpan(keepAlive.back()));
  };
  {  // format 0
    auto c = lookup(cmapTable({{1, 0, cmapFormat0({{65, 3}, {255, 9}})}, {0, 3, cmapFormat0({{65, 3}, {255, 9}})}}));
    ASSERT_OR_RETURN(c);
    EXPECT_EQ(c->lookup(65), 3);
    EXPECT_EQ(c->lookup(66), 0);
    EXPECT_EQ(c->lookup(0x100), 0);
  }
  {  // format 6
    auto c = lookup(cmapTable({{3, 1, cmapFormat6(0x30, {5, 6, 7})}}));
    ASSERT_OR_RETURN(c);
    EXPECT_EQ(c->lookup(0x30), 5);
    EXPECT_EQ(c->lookup(0x32), 7);
    EXPECT_EQ(c->lookup(0x33), 0);
    EXPECT_EQ(c->lookup(0x2F), 0);
  }
  {  // format 4: delta segment and glyphIdArray segment with a hole
    auto c = lookup(cmapTable({{3, 1, cmapFormat4({{0x41, 0x43, 0x10 - 0x41, {}}, {0x61, 0x63, 0, {7, 0, 9}}})}}));
    ASSERT_OR_RETURN(c);
    EXPECT_EQ(c->lookup(0x41), 0x10);
    EXPECT_EQ(c->lookup(0x43), 0x12);
    EXPECT_EQ(c->lookup(0x44), 0);
    EXPECT_EQ(c->lookup(0x61), 7);
    EXPECT_EQ(c->lookup(0x62), 0);
    EXPECT_EQ(c->lookup(0x63), 9);
    EXPECT_EQ(c->lookup(0xFFFF), 0);
    EXPECT_EQ(c->lookup(0x10041), 0);
    auto r = c->ranges();
    ASSERT_OR_RETURN(r.size() == 3u);
    EXPECT_EQ(r[0].first, 0x41u);
    EXPECT_EQ(r[1].second, 0x61u);  // 0x62 maps to glyph 0
    EXPECT_EQ(r[2].first, 0x63u);
  }
  {  // format 10 and 12 / 13
    auto c = lookup(cmapTable({{3, 10, cmapFormat10(0x1F600, {4, 5, 6})}}));
    ASSERT_OR_RETURN(c);
    EXPECT_EQ(c->lookup(0x1F601), 5);
    EXPECT_EQ(c->lookup(0x1F603), 0);
    auto c12 = lookup(cmapTable({{3, 10, cmapFormat12(12, {{0x41, 0x5A, 10}, {0x1F600, 0x1F64F, 100}})}}));
    ASSERT_OR_RETURN(c12);
    EXPECT_EQ(c12->lookup(0x41), 10);
    EXPECT_EQ(c12->lookup(0x5A), 35);
    EXPECT_EQ(c12->lookup(0x1F64F), 100 + 0x4F);
    EXPECT_EQ(c12->lookup(0x5B), 0);
    EXPECT_EQ(c12->lookup(0x110000), 0);
    auto rr = c12->ranges();
    EXPECT_EQ(rr.size(), 2u);
    auto c13 = lookup(cmapTable({{0, 6, cmapFormat12(13, {{0x4E00, 0x9FFF, 3}})}}));
    ASSERT_OR_RETURN(c13);
    EXPECT_EQ(c13->lookup(0x5000), 3);  // many-to-one: every code point of the group maps to the same glyph
    EXPECT_EQ(c13->lookup(0xA000), 0);
  }
  {  // format 2: single-byte and 0x81xx double-byte characters
    auto c = lookup(cmapTable({{0, 3, cmapFormat2()}}));
    ASSERT_OR_RETURN(c);
    EXPECT_EQ(c->lookup(0x41), 10);
    EXPECT_EQ(c->lookup(0x42), 11);
    EXPECT_EQ(c->lookup(0x43), 0);
    EXPECT_EQ(c->lookup(0x8140), 120);
    EXPECT_EQ(c->lookup(0x8141), 121);
    EXPECT_EQ(c->lookup(0x8142), 0);
    EXPECT_EQ(c->lookup(0x8143), 0);
    EXPECT_EQ(c->lookup(0x81), 0);  // a lead byte alone is not a character
    EXPECT_EQ(c->lookup(0x8240), 0);
  }
  {  // subtable preference: (3,10) over (3,1) over (1,0); Symbol and Mac Roman fallbacks
    auto c = lookup(cmapTable({{1, 0, cmapFormat0({{65, 1}})}, {3, 1, cmapFormat4({{0x41, 0x41, 2 - 0x41, {}}})},
                               {3, 10, cmapFormat12(12, {{0x41, 0x41, 3}, {0x1F600, 0x1F600, 4}})}}));
    ASSERT_OR_RETURN(c);
    EXPECT_EQ(c->lookup(0x41), 3);
    EXPECT_EQ(c->lookup(0x1F600), 4);
    auto sym = lookup(cmapTable({{3, 0, cmapFormat4({{0xF041, 0xF041, 7 - 0xF041, {}}})}}));
    ASSERT_OR_RETURN(sym);
    EXPECT_EQ(sym->lookup(0x41), 7);  // probed at U+F000 + c
    auto macroman = lookup(cmapTable({{1, 0, cmapFormat0({{0x8E, 5}, {0x41, 6}})}}));
    ASSERT_OR_RETURN(macroman);
    EXPECT_EQ(macroman->lookup(0xE9), 5);  // e-acute is Mac Roman 0x8E
    EXPECT_EQ(macroman->lookup(0x41), 6);
    EXPECT_EQ(macroman->lookup(0x2022), 0);
    EXPECT_FALSE(lookup(cmapTable({{3, 1, cmapFormat14()}})).has_value());  // variation subtable alone maps nothing
    EXPECT_FALSE(lookup(Bytes{0, 0}).has_value());
  }
  {  // format 14
    auto c = lookup(cmapTable({{3, 10, cmapFormat12(12, {{0x4E00, 0x4E20, 10}})}, {0, 5, cmapFormat14()}}));
    ASSERT_OR_RETURN(c);
    GlyphId g = 99;
    EXPECT_EQ(static_cast<int>(c->lookupVariation(0x4E00, 0xFE00, g)), static_cast<int>(Cmap::VariationResult::UseDefault));
    EXPECT_EQ(static_cast<int>(c->lookupVariation(0x4E01, 0xFE00, g)), static_cast<int>(Cmap::VariationResult::UseDefault));
    EXPECT_EQ(static_cast<int>(c->lookupVariation(0x4E02, 0xFE00, g)), static_cast<int>(Cmap::VariationResult::NotInSequence));
    EXPECT_EQ(static_cast<int>(c->lookupVariation(0x4E10, 0xFE00, g)), static_cast<int>(Cmap::VariationResult::NonDefault));
    EXPECT_EQ(g, 5);
    EXPECT_EQ(static_cast<int>(c->lookupVariation(0x4E10, 0xFE01, g)), static_cast<int>(Cmap::VariationResult::NotInSequence));
  }
  {  // through FontData: variant glyph for the non-default sequence, nominal glyph otherwise
    Bytes cm = cmapTable({{3, 10, cmapFormat12(12, {{0x4E00, 0x4E01, 3}, {0x4E10, 0x4E10, 6}})}, {0, 5, cmapFormat14()}});
    GlyphSet gs;
    for (int i = 0; i < 8; ++i) { gs.glyphs.push_back(simpleGlyph({kSquare})); gs.metrics.push_back({500, 0}); }
    std::vector<Table> t;
    addGlyphTables(t, gs, 0);
    t.push_back({"cmap", cm});
    auto f = load(buildSfnt(0x00010000, t));
    ASSERT_OR_RETURN(f);
    EXPECT_EQ(f->glyphForCodePoint(0x4E10), 6);
    GlyphId v;
    EXPECT_EQ(static_cast<int>(f->variationSequence(0x4E10, 0xFE00, v)), static_cast<int>(FontData::VariationSequence::VariantGlyph));
    EXPECT_EQ(v, 5);
    EXPECT_EQ(f->glyphForCodePointWithVariation(0x4E10, 0xFE00), 5);
    // HarfBuzz hb_ot_cmap get_variation_glyph: format 14 decides. A default UVS is the nominal glyph; a sequence the
    // font does not list has no glyph (the shaper then keeps the selector as its own zero-width glyph).
    EXPECT_EQ(f->glyphForCodePointWithVariation(0x4E00, 0xFE00), 3);
    EXPECT_EQ(f->glyphForCodePointWithVariation(0x4E10, 0xFE01), kMissingGlyph);
    EXPECT_EQ(f->glyphForCodePointWithVariation(0x4E00, 0xFE01), kMissingGlyph);
    EXPECT_EQ(f->glyphForCodePointWithVariation(0x4E10, 0xFE00 + 2), kMissingGlyph);
    EXPECT_EQ(f->glyphForCodePointWithVariation(0x41, 0xFE00), kMissingGlyph);
  }
  // Hostile tables: every prefix parses without crashing.
  Bytes whole = cmapTable({{3, 1, cmapFormat4({{0x41, 0x43, 1, {}}, {0x61, 0x63, 0, {7, 0, 9}}})}, {0, 5, cmapFormat14()}, {3, 10, cmapFormat12(12, {{0, 0x10FFFF, 1}})},
                           {1, 0, cmapFormat0({{1, 1}})}, {0, 3, cmapFormat2()}});
  for (size_t n = 0; n <= whole.size(); ++n) {
    auto c = Cmap::parse(ByteSpan(whole.data(), n));
    if (!c) continue;
    for (uint32_t cp : {0u, 0x41u, 0x8140u, 0x4E10u, 0x10FFFFu}) {
      c->lookup(cp);
      GlyphId g;
      c->lookupVariation(cp, 0xFE00, g);
    }
    c->ranges();
  }
}

// --- metrics, names ------------------------------------------------------------------------------------------------------

TEST(Outlines, StyleAndMetricsTables) {
  GlyphSet gs;
  for (int i = 0; i < 3; ++i) { gs.glyphs.push_back(simpleGlyph({kSquare})); gs.metrics.push_back({500, 0}); }
  std::vector<Table> t;
  addGlyphTables(t, gs, 0);
  t.push_back(cmapFor({{'x', 1}, {'H', 2}}));
  t.push_back({"OS/2", os2Table(4, 700, 3, 0x81, 750, -250, 50, 900, 300, 480, 700, 530)});
  t.push_back({"post", postTable(-12.5, -120, 40, true)});
  t.push_back({"name", nameTable({win(1, u"Plain"), mac(1, "Mac Plain"), win(16, u"Typographic Family"), win(17, u"Bold Italic"), win(4, u"Full Name"), win(6, u"PS-Name"),
                                  win(1, u"Famille", 0x40C), {3, 1, 0x411, 1, utf16be(u"日本")}, {0, 3, 0, 1, utf16be(u"Uni")}})});
  auto f = load(buildSfnt(0x00010000, t));
  ASSERT_OR_RETURN(f);
  const FontMetrics& m = f->metrics();
  const FontStyleInfo& s = f->styleInfo();
  EXPECT_EQ(m.unitsPerEm, 1000);
  EXPECT_EQ(m.ascent, 800);
  EXPECT_EQ(m.descent, 200);
  EXPECT_EQ(m.lineGap, 90);
  EXPECT_EQ(m.typoAscent, 750);
  EXPECT_EQ(m.typoDescent, -250);
  EXPECT_EQ(m.typoLineGap, 50);
  EXPECT_EQ(m.winAscent, 900);
  EXPECT_EQ(m.winDescent, 300);
  EXPECT_TRUE(m.useTypoMetrics);
  EXPECT_EQ(m.xHeight, 480);
  EXPECT_EQ(m.capHeight, 700);
  EXPECT_EQ(m.avgCharWidth, 530);
  EXPECT_EQ(m.maxCharWidth, 1000);
  EXPECT_EQ(m.strikeoutThickness, 50);
  EXPECT_EQ(m.strikeoutPosition, 300);
  EXPECT_EQ(m.underlinePosition, -120);
  EXPECT_EQ(m.underlineThickness, 40);
  EXPECT_EQ(s.weight, 700);
  EXPECT_EQ(s.width, 3);
  EXPECT_TRUE(s.italic);
  EXPECT_FALSE(s.oblique);
  EXPECT_TRUE(s.isMonospace);
  EXPECT_FALSE(s.isVariable);
  EXPECT_FALSE(s.isColor);
  EXPECT_NEAR(s.slantDegrees, -12.5, 1e-4);
  EXPECT_EQ(s.family.toUtf8(), "Typographic Family");
  EXPECT_EQ(s.subfamily.toUtf8(), "Bold Italic");
  EXPECT_EQ(s.fullName.toUtf8(), "Full Name");
  EXPECT_EQ(s.postScriptName.toUtf8(), "PS-Name");
  auto names = f->localizedNames(1);
  EXPECT_EQ(names.size(), 5u);
  bool sawJapanese = false;
  for (auto& n : names) sawJapanese = sawJapanese || (n.platformId == 3 && n.languageId == 0x411 && n.value.length() == 2);
  EXPECT_TRUE(sawJapanese);
  EXPECT_TRUE(f->localizedNames(99).empty());
  // English wins over other languages: Windows en-US > Mac English > Unicode platform > other Windows languages.
  auto g = load(buildSfnt(0x00010000, [&] { auto tt = t; for (auto& tb : tt) if (tb.first == "name") tb.second = nameTable({{3, 1, 0x411, 1, utf16be(u"JP")}, mac(1, "Mac English"), {0, 3, 0, 1, utf16be(u"Uni")}, mac(2, "Fr", 1)}); return tt; }()));
  ASSERT_OR_RETURN(g);
  EXPECT_EQ(g->styleInfo().family.toUtf8(), "Mac English");
  EXPECT_EQ(g->styleInfo().subfamily.toUtf8(), "Fr");

  // No OS/2: weight and italic from head.macStyle, x height and cap height from the glyph bounds of 'x' and 'H',
  // ascent/descent from hhea.
  std::vector<Table> t2;
  addGlyphTables(t2, gs, 0);
  for (auto& tb : t2) if (tb.first == "head") tb.second = headTable(1000, 0, 0, 0, 100, 100, 3);
  t2.push_back(cmapFor({{'x', 1}, {'H', 2}}));
  auto h = load(buildSfnt(0x00010000, t2));
  ASSERT_OR_RETURN(h);
  EXPECT_EQ(h->styleInfo().weight, 700);
  EXPECT_TRUE(h->styleInfo().italic);
  EXPECT_EQ(h->metrics().xHeight, 100);
  EXPECT_EQ(h->metrics().capHeight, 100);
  EXPECT_EQ(h->styleInfo().width, 5);
  // hhea ascent/descent of zero fall back to the OS/2 typo values.
  std::vector<Table> t3;
  addGlyphTables(t3, gs, 0);
  for (auto& tb : t3) if (tb.first == "hhea") tb.second = hheaTable(0, 0, 0, 3);
  t3.push_back({"OS/2", os2Table(1, 400, 5, 0, 750, -250, 50, 900, 300)});
  auto k = load(buildSfnt(0x00010000, t3));
  ASSERT_OR_RETURN(k);
  EXPECT_EQ(k->metrics().ascent, 750);
  EXPECT_EQ(k->metrics().descent, 250);
  EXPECT_EQ(k->metrics().lineGap, 50);
  EXPECT_FALSE(k->metrics().useTypoMetrics);
}

TEST(Outlines, VerticalMetrics) {
  GlyphSet gs;
  for (int i = 0; i < 3; ++i) { gs.glyphs.push_back(simpleGlyph({kSquare})); gs.metrics.push_back({500, 0}); }
  std::vector<Table> t;
  addGlyphTables(t, gs, 0);
  auto plain = load(buildSfnt(0x00010000, t));
  ASSERT_OR_RETURN(plain);
  EXPECT_FALSE(plain->metrics().hasVerticalMetrics);
  EXPECT_EQ(plain->verticalAdvance(1), 1000);  // ascent + descent
  EXPECT_EQ(plain->verticalOriginY(1), 800);   // ascent
  t.push_back({"vhea", hheaTable(500, -500, 0, 2)});
  t.push_back({"vmtx", hmtxTable({{1000, 300}, {900, 200}})});
  auto vm = load(buildSfnt(0x00010000, t));
  ASSERT_OR_RETURN(vm);
  EXPECT_TRUE(vm->metrics().hasVerticalMetrics);
  EXPECT_EQ(vm->metrics().verticalAscent, 500);
  EXPECT_EQ(vm->metrics().verticalDescent, 500);
  EXPECT_EQ(vm->verticalAdvance(0), 1000);
  EXPECT_EQ(vm->verticalAdvance(1), 900);
  EXPECT_EQ(vm->verticalAdvance(2), 900);                     // the last advance repeats
  EXPECT_EQ(vm->verticalOriginY(1), 100 + 200);               // glyph top + top side bearing
  t.push_back({"VORG", W().u16(1).u16(0).i16(880).u16(1).u16(1).i16(700).b});
  auto vo = load(buildSfnt(0x00010000, t));
  ASSERT_OR_RETURN(vo);
  EXPECT_EQ(vo->verticalOriginY(0), 880);
  EXPECT_EQ(vo->verticalOriginY(1), 700);
  EXPECT_EQ(vo->verticalOriginY(2), 880);
}

// --- glyf ----------------------------------------------------------------------------------------------------------------------

TEST(Outlines, GlyfSimpleAndComposite) {
  for (int locaFormat = 0; locaFormat < 2; ++locaFormat) {
    auto f = load(trueTypeFont(locaFormat));
    ASSERT_OR_RETURN(f);
    EXPECT_FALSE(f->isCff());
    EXPECT_EQ(f->glyphCount(), 13);
    EXPECT_EQ(f->glyphForCodePoint('A'), 1);
    EXPECT_EQ(f->glyphForCodePoint('L'), 12);
    EXPECT_EQ(f->glyphForCodePoint('Z'), 0);
    EXPECT_TRUE(f->outline(0).isEmpty());
    const gfx::Path& sq = f->outline(1);
    EXPECT_EQ(sq.elements().size(), 5u);  // move, 3 lines, close
    EXPECT_BOUNDS(f, 1, 0, 0, 100, 100);
    const gfx::Path& circle = f->outline(2);  // four off-curve points: implied midpoints, starting between last and first
    EXPECT_EQ(countVerb(circle, gfx::Path::Verb::Quad), 4);
    EXPECT_EQ(countVerb(circle, gfx::Path::Verb::Line), 0);
    EXPECT_BOUNDS(f, 2, 0, 0, 100, 100);
    EXPECT_BOUNDS(f, 3, 50, 20, 150, 120);        // ARGS_ARE_WORDS | ARGS_ARE_XY_VALUES offset
    EXPECT_BOUNDS(f, 4, -100, 0, 0, 100);         // 2x2 [0 1; -1 0]: x' = -y, y' = x
    EXPECT_BOUNDS(f, 5, 15, 15, 165, 165);        // SCALED_COMPONENT_OFFSET: offset (10,10) scaled by 1.5
    EXPECT_BOUNDS(f, 6, 0, 0, 200, 200);          // point matching: child point 0 on parent point 2
    EXPECT_EQ(contourCount(f->outline(6)), 2);
    EXPECT_BOUNDS(f, 7, 10, 10, 160, 60);         // UNSCALED_COMPONENT_OFFSET with an x/y scale of (1.5, 0.5)
    EXPECT_TRUE(f->outline(8).isEmpty());         // recursive composite
    EXPECT_BOUNDS(f, 9, 0, 0, 50, 50);
    EXPECT_EQ(f->outline(10).elements().size(), 4u);  // off-curve first point, on-curve last point: starts at the last point
    EXPECT_EQ(countVerb(f->outline(10), gfx::Path::Verb::Quad), 1);
    EXPECT_BOUNDS(f, 10, 0, 0, 100, 100);
    EXPECT_BOUNDS(f, 11, -300, 0, 300, 400);      // word-sized coordinates
    EXPECT_BOUNDS(f, 12, 20, 0, 120, 100);        // lsb 20 vs xMin 50: the glyph moves left by xMin - lsb
    EXPECT_EQ(f->advance(5), 605);
    EXPECT_EQ(f->advance(12), 612);
    EXPECT_EQ(f->advance(500), 612);              // beyond numberOfHMetrics: the last advance
    EXPECT_TRUE(f->outline(500).isEmpty());
    EXPECT_EQ(f->leftSideBearing(12), 20);
    EXPECT_NEAR(f->glyphBounds(3).width, 100, 0.01);
  }
}

// --- CFF ----------------------------------------------------------------------------------------------------------------------------

TEST(Outlines, CffType2Charstrings) {
  auto f = load(cffFont());
  ASSERT_OR_RETURN(f);
  EXPECT_TRUE(f->isCff());
  EXPECT_EQ(f->glyphCount(), 13);
  EXPECT_EQ(f->glyphForCodePoint('A'), 1);
  EXPECT_EQ(f->glyphForCodePoint('L'), 12);
  EXPECT_EQ(f->advance(1), 600);
  EXPECT_TRUE(f->outline(0).isEmpty());
  EXPECT_BOUNDS(f, 1, 10, 20, 110, 120);          // width argument skipped by rmoveto
  EXPECT_EQ(f->outline(1).elements().size(), 5u);  // move, 3 lines, implicit close at endchar
  EXPECT_BOUNDS(f, 2, 50, 200, 70, 220);
  EXPECT_BOUNDS(f, 3, 10, 20, 110, 220);          // seac: base A plus the acute accent moved by (30, 0)
  EXPECT_EQ(contourCount(f->outline(3)), 2);
  EXPECT_BOUNDS(f, 4, 0, 0, 10, 10);              // hstemhm, vstemhm, implicit vstem + hintmask + cntrmask bytes skipped
  EXPECT_BOUNDS(f, 5, 5, 5, 15, 15);              // local and global subroutines (bias 107)
  for (int g = 6; g <= 9; ++g) {                  // flex, hflex, hflex1, flex1: two curves ending at (60, 0)
    EXPECT_EQ(countVerb(f->outline(static_cast<GlyphId>(g)), gfx::Path::Verb::Cubic), 2);
    EXPECT_NEAR(lastPoint(f->outline(static_cast<GlyphId>(g))).x, 60, 1e-3);
    EXPECT_NEAR(lastPoint(f->outline(static_cast<GlyphId>(g))).y, 0, 1e-3);
  }
  EXPECT_EQ(countVerb(f->outline(10), gfx::Path::Verb::Line), 6);  // add mul exch sub ifelse put get div roll drop
  EXPECT_NEAR(lastPoint(f->outline(10)).x, 62, 1e-3);
  EXPECT_EQ(countVerb(f->outline(11), gfx::Path::Verb::Cubic), 7);
  EXPECT_EQ(countVerb(f->outline(11), gfx::Path::Verb::Line), 2);
  EXPECT_NEAR(lastPoint(f->outline(11)).x, 32, 1e-3);
  EXPECT_NEAR(lastPoint(f->outline(11)).y, 29, 1e-3);
  EXPECT_TRUE(f->outline(12).isEmpty());          // width only
  EXPECT_TRUE(f->outline(99).isEmpty());
  // Hostile charstrings: an infinite subr loop and a stack overflow terminate with an error, keeping what was drawn.
  Cs loop;
  loop.n(-107).op(CALLSUBR);
  Bytes cff = buildCff({loop.b, Cs().n(1).n(1).op(RMOVETO).op(ENDCHAR).b}, {0, 34}, {}, {Cs().n(-107).op(CALLSUBR).b});
  auto cffFont2 = CffFont::parse(ByteSpan(cff));
  ASSERT_OR_RETURN(cffFont2);
  gfx::Path p;
  EXPECT_FALSE(cffFont2->outline(0, p));
  Cs flood;
  for (int i = 0; i < 100; ++i) flood.n(1);
  flood.op(RLINETO);
  Bytes cff3 = buildCff({flood.b}, {0}, {}, {});
  auto fl = CffFont::parse(ByteSpan(cff3));
  ASSERT_OR_RETURN(fl);
  EXPECT_FALSE(fl->outline(0, p));
}

TEST(Outlines, Cff2BlendAndVsindex) {
  auto f = load(cff2Font());
  ASSERT_OR_RETURN(f);
  EXPECT_TRUE(f->isCff());
  EXPECT_EQ(f->glyphCount(), 2);
  EXPECT_TRUE(f->styleInfo().isVariable);
  auto pointAt = [](const gfx::Path& p, size_t i) { return p.elements()[i].points[0]; };
  const gfx::Path& d = f->outline(0);  // default master: blend deltas scale by 0
  ASSERT_OR_RETURN(d.elements().size() == 4u);
  EXPECT_NEAR(pointAt(d, 0).x, 10, 1e-4);
  EXPECT_NEAR(pointAt(d, 0).y, 20, 1e-4);
  EXPECT_NEAR(pointAt(d, 1).x, 110, 1e-4);
  EXPECT_NEAR(pointAt(d, 2).y, 70, 1e-4);
  auto bold = f->instance({{kWght, 900}});  // normalized +1: all deltas apply
  ASSERT_OR_RETURN(bold);
  const gfx::Path& b = bold->outline(0);
  EXPECT_NEAR(pointAt(b, 0).x, 15, 1e-4);
  EXPECT_NEAR(pointAt(b, 0).y, 15, 1e-4);
  EXPECT_NEAR(pointAt(b, 1).x, 135, 1e-4);
  EXPECT_NEAR(pointAt(b, 2).y, 65, 1e-4);
  auto mid = f->instance({{kWght, 650}});  // normalized +0.5
  ASSERT_OR_RETURN(mid);
  EXPECT_NEAR(pointAt(mid->outline(0), 0).x, 12.5, 1e-4);
  EXPECT_NEAR(pointAt(mid->outline(0), 1).x, 122.5, 1e-4);
  // vsindex 1 selects the second ItemVariationData (two regions); only region 0 is non-zero for positive coordinates.
  EXPECT_NEAR(pointAt(bold->outline(1), 1).x, 108, 1e-4);
  EXPECT_NEAR(pointAt(f->outline(1), 1).x, 100, 1e-4);
  // Instances are independent: the default font's cached outline is untouched.
  EXPECT_NEAR(pointAt(f->outline(0), 1).x, 110, 1e-4);
}

// --- variations ----------------------------------------------------------------------------------------------------------------------------

TEST(Outlines, ItemVariationStoreAndIndexMaps) {
  Bytes ivs = buildIvs(2, {{{0, 1, 1}, {0, 0, 0}}, {{-1, -1, 0}, {0, 0, 0}}, {{0, 0.5, 1}, {0, 1, 1}}}, {{{0, 1}, {{100, 50}}}, {{2}, {{80}}}});
  ItemVariationStore store;
  ASSERT_OR_RETURN(store.init(ByteSpan(ivs)));
  EXPECT_EQ(store.regionIndexCount(0), 2u);
  EXPECT_EQ(store.regionIndexCount(1), 1u);
  EXPECT_EQ(store.regionIndexCount(2), 0u);
  EXPECT_NEAR(store.delta(0, 0, {0.5f, 0}), 50, 1e-3);        // region 0 scalar .5 * 100; region 1 spans negative coordinates only
  EXPECT_NEAR(store.delta(0, 0, {-1, 0}), 50, 1e-3);
  EXPECT_NEAR(store.delta(0, 0, {0, 0}), 0, 1e-3);
  EXPECT_NEAR(store.delta(1, 0, {0.5f, 1}), 80, 1e-3);
  EXPECT_NEAR(store.delta(1, 0, {0.75f, 1}), 40, 1e-3);
  EXPECT_NEAR(store.delta(1, 0, {0.75f, 0.5f}), 20, 1e-3);
  EXPECT_NEAR(store.delta(1, 0, {0.25f, 1}), 40, 1e-3);  // below the peak: (c - start) / (peak - start)
  EXPECT_NEAR(store.delta(1, 5, {0.5f, 1}), 0, 1e-3);    // inner index out of range
  EXPECT_NEAR(store.delta(7, 0, {0.5f, 1}), 0, 1e-3);    // outer index out of range
  std::vector<float> scalars;
  ASSERT_OR_RETURN(store.regionScalars(0, {0.5f, 0}, scalars));
  ASSERT_OR_RETURN(scalars.size() == 2u);
  EXPECT_NEAR(scalars[0], 0.5, 1e-6);
  EXPECT_NEAR(scalars[1], 0, 1e-6);
  EXPECT_FALSE(store.regionScalars(9, {}, scalars));
  for (size_t n = 0; n < ivs.size(); ++n) {  // truncated stores never crash
    ItemVariationStore s;
    if (s.init(ByteSpan(ivs.data(), n))) s.delta(0, 0, {0.5f, 1});
  }

  W map0;  // format 0, entryFormat 0x11: two-byte entries with 2 inner bits
  map0.u8(0).u8(0x11).u16(3).u16(1 << 2 | 2).u16(3).u16(2 << 2 | 0);
  DeltaSetIndexMap m;
  ASSERT_OR_RETURN(m.init(ByteSpan(map0.b)));
  uint16_t outer = 9, inner = 9;
  ASSERT_OR_RETURN(m.map(0, outer, inner));
  EXPECT_EQ(outer, 1);
  EXPECT_EQ(inner, 2);
  ASSERT_OR_RETURN(m.map(1, outer, inner));
  EXPECT_EQ(outer, 0);
  EXPECT_EQ(inner, 3);
  ASSERT_OR_RETURN(m.map(40, outer, inner));  // past the end: last entry
  EXPECT_EQ(outer, 2);
  EXPECT_EQ(inner, 0);
  W map1;  // format 1: u32 count, one-byte entries with 4 inner bits
  map1.u8(1).u8(0x03).u32(2).u8(0x21).u8(0x15);
  DeltaSetIndexMap m1;
  ASSERT_OR_RETURN(m1.init(ByteSpan(map1.b)));
  ASSERT_OR_RETURN(m1.map(1, outer, inner));
  EXPECT_EQ(outer, 1);
  EXPECT_EQ(inner, 5);
  EXPECT_FALSE(DeltaSetIndexMap().init(ByteSpan(map1.b.data(), 3)));
}

TEST(Outlines, FvarAvarNormalization) {
  Bytes fv = fvarTable({{"wght", 100, 400, 900, 256}, {"wdth", 50, 100, 200, 257}}, {{258, {700, 75}}});
  Fvar fvar;
  ASSERT_OR_RETURN(fvar.init(ByteSpan(fv)));
  ASSERT_EQ(fvar.axes().size(), 2u);
  ASSERT_EQ(fvar.instances().size(), 1u);
  EXPECT_EQ(fvar.instances()[0].coordinates[0], 700);
  EXPECT_EQ(fvar.instances()[0].postScriptNameId, 0xFFFF);
  EXPECT_NEAR(fvar.normalize(0, 100), -1, 1e-6);
  EXPECT_NEAR(fvar.normalize(0, 250), -0.5, 1e-6);
  EXPECT_NEAR(fvar.normalize(0, 400), 0, 1e-6);
  EXPECT_NEAR(fvar.normalize(0, 650), 0.5, 1e-6);
  EXPECT_NEAR(fvar.normalize(0, 5000), 1, 1e-6);   // clamped
  EXPECT_NEAR(fvar.normalize(1, 75), -0.5, 1e-6);
  EXPECT_NEAR(fvar.normalize(0, NAN), 0, 1e-6);
  EXPECT_NEAR(fvar.normalize(9, 1), 0, 1e-6);

  Bytes av1 = avarTable(1, {{{-1, -1}, {0, 0}, {0.25, 0.5}, {1, 1}}, {}});
  Avar avar1;
  ASSERT_OR_RETURN(avar1.init(ByteSpan(av1)));
  auto c = normalizeCoordinates(fvar, &avar1, {{kWght, 525}, {kWdth, 150}});  // wght normalizes to .25 -> .5; wdth has an empty map
  EXPECT_NEAR(c[0], 0.5, 1e-4);
  EXPECT_NEAR(c[1], 0.5, 1e-4);
  EXPECT_TRUE(allZero(normalizeCoordinates(fvar, &avar1, {})));
  EXPECT_TRUE(allZero(normalizeCoordinates(fvar, &avar1, {{0x61626364, 3}})));  // unknown axis tag

  // avar version 2: variation-store deltas (in 2.14 units) move axis 1 (wdth) by +0.5 when wght is at +1.
  Bytes store = buildIvs(2, {{{0, 1, 1}, {0, 0, 0}}}, {{{0}, {{0}, {8192}}}});
  Bytes av2 = avarTable(2, {{}, {}}, store);
  Avar avar2;
  ASSERT_OR_RETURN(avar2.init(ByteSpan(av2)));
  auto c2 = normalizeCoordinates(fvar, &avar2, {{kWght, 900}});
  EXPECT_NEAR(c2[0], 1, 1e-4);
  EXPECT_NEAR(c2[1], 0.5, 1e-4);
  auto c3 = normalizeCoordinates(fvar, &avar2, {{kWght, 650}});
  EXPECT_NEAR(c3[1], 0.25, 1e-4);
  EXPECT_TRUE(allZero(normalizeCoordinates(fvar, &avar2, {})));
  for (size_t n = 0; n < av2.size(); ++n) {
    Avar a;
    if (a.init(ByteSpan(av2.data(), n))) normalizeCoordinates(fvar, &a, {{kWght, 900}});
  }
}

TEST(Outlines, TrueTypeVariations) {
  auto f = load(variableFont(true, false));
  ASSERT_OR_RETURN(f);
  ASSERT_EQ(f->variationAxes().size(), 1u);
  EXPECT_EQ(f->variationAxes()[0].tag, kWght);
  EXPECT_EQ(f->variationAxes()[0].minValue, 100);
  EXPECT_EQ(f->variationAxes()[0].defaultValue, 400);
  EXPECT_EQ(f->variationAxes()[0].maxValue, 900);
  EXPECT_EQ(f->variationAxes()[0].name.toUtf8(), "Weight");
  ASSERT_EQ(f->namedInstances().size(), 2u);
  EXPECT_EQ(f->namedInstances()[0].name.toUtf8(), "Light");
  EXPECT_EQ(f->namedInstances()[1].name.toUtf8(), "Bold");
  EXPECT_EQ(f->namedInstances()[1].coordinates[0].second, 900);
  EXPECT_TRUE(f->normalizedCoordinates().empty());
  EXPECT_BOUNDS(f, 1, 0, 0, 100, 100);
  EXPECT_EQ(f->advance(1), 500);
  EXPECT_EQ(f->metrics().ascent, 800);

  auto bold = f->instance({{kWght, 900}});
  ASSERT_OR_RETURN(bold && bold.get() != f.get());
  EXPECT_BOUNDS(bold, 1, 0, 0, 150, 100);       // shared tuple +1, all points
  EXPECT_EQ(bold->advance(1), 540);             // HVAR delta 40 (gvar's phantom delta is ignored when HVAR exists)
  EXPECT_EQ(bold->advance(2), 610);
  EXPECT_EQ(bold->advance(0), 500);
  ASSERT_EQ(bold->coordinates().size(), 1u);
  EXPECT_EQ(bold->coordinates()[0].second, 900);
  ASSERT_EQ(bold->normalizedCoordinates().size(), 1u);
  EXPECT_NEAR(bold->normalizedCoordinates()[0], 1, 1e-6);
  EXPECT_EQ(bold->styleInfo().weight, 900);
  EXPECT_EQ(bold->metrics().ascent, 900);       // MVAR 'hasc' +100
  EXPECT_EQ(bold->metrics().descent, 230);      // MVAR 'hdsc' -30 on the descender
  EXPECT_NE(bold->uniqueId(), f->uniqueId());
  EXPECT_EQ(bold->glyphCount(), f->glyphCount());
  EXPECT_BOUNDS(f, 1, 0, 0, 100, 100);          // the default font is unchanged
  EXPECT_EQ(f->glyphForCodePoint('A'), 1);
  EXPECT_EQ(bold->glyphForCodePoint('A'), 1);

  auto light = f->instance({{kWght, 100}});     // normalized -1: the embedded negative-peak tuple
  ASSERT_OR_RETURN(light);
  EXPECT_BOUNDS(light, 1, 0, 0, 90, 100);
  EXPECT_EQ(light->advance(1), 500);
  auto semi = f->instance({{kWght, 250}});      // -0.5
  EXPECT_BOUNDS(semi, 1, 0, 0, 95, 100);
  EXPECT_EQ(f->instance({{kWght, 100}, {kWght, 900}})->coordinates()[0].second, 900);  // later entries win
  EXPECT_EQ(f->instance({{kWght, 5000}})->coordinates()[0].second, 900);               // clamped to the axis range

  // IUP: only points 0 and 3 are in the tuple; the others are interpolated along x.
  const gfx::Path& b = bold->outline(2);
  ASSERT_OR_RETURN(b.elements().size() == 9u);  // move, 7 lines, close
  const float expectedX[8] = {0, 40, 80, 160, 160, 160, 80, 0};
  for (int i = 0; i < 8; ++i) {
    EXPECT_NEAR(b.elements()[i].points[0].x, expectedX[i], 1e-3);
    EXPECT_NEAR(b.elements()[i].points[0].y, i < 4 ? 0 : (i < 6 ? (i == 4 ? 50 : 100) : 100), 1e-3);
  }
  // Composite: component offset +20 from the glyph's own tuple on top of the varied component glyph.
  EXPECT_BOUNDS(bold, 3, 30, 0, 180, 100);
  EXPECT_BOUNDS(f, 3, 10, 0, 110, 100);
  EXPECT_EQ(bold->advance(3), 525);

  // Instance of an instance starts from the default master again; unknown axes change nothing.
  auto back = bold->instance({});
  ASSERT_OR_RETURN(back);
  EXPECT_BOUNDS(back, 1, 0, 0, 100, 100);
  EXPECT_TRUE(back->normalizedCoordinates().empty());
  EXPECT_TRUE(back->coordinates().empty());
  EXPECT_EQ(back->uniqueId(), f->uniqueId());  // identity is a function of the face and the coordinates only
  EXPECT_EQ(bold->instance({{kWght, 700}})->uniqueId(), f->instance({{kWght, 700}})->uniqueId());
  EXPECT_NE(f->instance({{kWght, 700}})->uniqueId(), f->instance({{kWght, 701}})->uniqueId());
  EXPECT_TRUE(f->instance({{0x61626364, 3.0f}}).get() == f.get());
  EXPECT_TRUE(f->instance({{kWght, 400}}).get() == f.get());
  EXPECT_TRUE(f->instance({}).get() == f.get());

  // Without HVAR the advance comes from the gvar phantom points: A +60 (shared tuple), B untouched, C +30.
  auto noHvar = load(variableFont(false, false));
  ASSERT_OR_RETURN(noHvar);
  auto nb = noHvar->instance({{kWght, 900}});
  EXPECT_EQ(nb->advance(1), 560);
  EXPECT_EQ(nb->advance(2), 600);
  EXPECT_EQ(nb->advance(3), 530);
  EXPECT_EQ(nb->advance(0), 500);

  // avar maps normalized +0.5 to +0.25.
  auto withAvar = load(variableFont(true, true));
  ASSERT_OR_RETURN(withAvar);
  EXPECT_BOUNDS(withAvar->instance({{kWght, 650}}), 1, 0, 0, 112.5, 100);
  EXPECT_BOUNDS(f->instance({{kWght, 650}}), 1, 0, 0, 125, 100);
  EXPECT_NEAR(withAvar->instance({{kWght, 650}})->normalizedCoordinates()[0], 0.25, 1e-4);
  EXPECT_NEAR(withAvar->instance({{kWght, 250}})->normalizedCoordinates()[0], -0.5, 1e-4);
  // A font without MVAR keeps its metrics.
  auto noMvar = load(variableFont(true, false, false));
  EXPECT_EQ(noMvar->instance({{kWght, 900}})->metrics().ascent, 800);
}

// --- WOFF hook ---------------------------------------------------------------------------------------------------------------

TEST(Outlines, ContainerDecoderHook) {
  Bytes inner = trueTypeFont();
  W wrapped;
  wrapped.tag("wOFF").u32(0).bytes(inner);
  auto buf = SharedBuffer::create(wrapped.b);
  EXPECT_TRUE(FontData::sniff(buf->span()));
  EXPECT_FALSE(FontData::loadFromMemory(buf));  // the built-in WOFF decoder rejects this fake container
  FontData::setContainerDecoders(
      [](ByteSpan in, Bytes& out) {
        if (in.size() < 8) return false;
        out.assign(in.begin() + 8, in.end());
        return true;
      },
      nullptr);
  auto f = FontData::loadFromMemory(buf);
  ASSERT_OR_RETURN(f);
  EXPECT_EQ(f->glyphCount(), 13);
  EXPECT_FALSE(FontData::loadFromMemory(SharedBuffer::create(W().tag("wOF2").u32(0).bytes(inner).b)));  // no WOFF2 decoder
  W nested;  // a decoder that returns another WOFF is rejected
  nested.tag("wOFF").u32(0).bytes(wrapped.b);
  EXPECT_FALSE(FontData::loadFromMemory(SharedBuffer::create(nested.b)));
  FontData::setContainerDecoders(nullptr, nullptr);
  EXPECT_FALSE(FontData::loadFromMemory(buf));
  opentype::installContainerDecoders();  // later tests in this binary load real WOFF files
}

// --- system fonts ------------------------------------------------------------------------------------------------------------------------

namespace {
void listFonts(const std::string& dir, std::vector<std::string>& out, int depth = 0) {
  DIR* d = opendir(dir.c_str());
  if (!d) return;
  while (dirent* e = readdir(d)) {
    std::string name = e->d_name;
    if (name == "." || name == "..") continue;
    std::string path = dir + "/" + name;
    struct stat st;
    if (stat(path.c_str(), &st) != 0) continue;
    if (S_ISDIR(st.st_mode)) {
      if (depth < 2) listFonts(path, out, depth + 1);
    } else if (name.size() > 4) {
      std::string ext = name.substr(name.size() - 4);
      for (char& c : ext) c = static_cast<char>(tolower(c));
      if (ext == ".ttf" || ext == ".otf" || ext == ".ttc" || ext == ".otc") out.push_back(path);
    }
  }
  closedir(d);
  std::sort(out.begin(), out.end());
}

RefPtr<SharedBuffer> readBuffer(const std::string& path) {
  auto bytes = readFile(path);
  return bytes ? SharedBuffer::create(std::move(*bytes)) : nullptr;
}

// Expectations produced once with fontTools 4.67 (glyph set at the given location): advance, tight outline bounds
// and the number of non-degenerate contours. Variable instances are compared with 1.5 units of slack because
// fontTools rounds interpolated coordinates.
const char* kExpectations = R"JSON([{"f":"Times.ttc","face":0,"loc":{},"cp":65,"adv":1479,"b":[30,0,1445,1379],"n":2},{"f":"Times.ttc","face":0,"loc":{},"cp":103,"adv":1024,"b":[54,-446,962,943],"n":3},{"f":"Times.ttc","face":0,"loc":{},"cp":201,"adv":1251,"b":[23,0,1223,1808],"n":2},{"f":"Times.ttc","face":0,"loc":{},"cp":8364,"adv":1524,"b":[26,0,1340,1320],"n":3},{"f":"Times.ttc","face":0,"loc":{},"cp":7847,"adv":1028,"b":[-208,-15,1024,1398],"n":4},{"f":"Supplemental/STIXGeneral.otf","face":0,"loc":{},"cp":65,"adv":722,"b":[15,0,707,674],"n":2},{"f":"Supplemental/STIXGeneral.otf","face":0,"loc":{},"cp":103,"adv":500,"b":[28,-218,470,460],"n":3},{"f":"Supplemental/STIXGeneral.otf","face":0,"loc":{},"cp":233,"adv":444,"b":[25,-10,424,678],"n":3},{"f":"Supplemental/STIXGeneral.otf","face":0,"loc":{},"cp":8721,"adv":914,"b":[58,-259,856,763],"n":1},{"f":"Hiragino Sans GB.ttc","face":0,"loc":{},"cp":20013,"adv":1000,"b":[105,-72,895,834],"n":3},{"f":"Hiragino Sans GB.ttc","face":0,"loc":{},"cp":65,"adv":750,"b":[14,6,736,766],"n":2},{"f":"SFNS.ttf","face":0,"loc":{},"cp":97,"adv":1028,"b":[71,-20,920,1060],"n":1},{"f":"SFNS.ttf","face":0,"loc":{},"cp":87,"adv":1892,"b":[45,0,1847,1443],"n":1},{"f":"SFNS.ttf","face":0,"loc":{},"cp":103,"adv":1124,"b":[62,-370,1012,1060],"n":2},{"f":"SFNS.ttf","face":0,"loc":{"wght":100},"cp":97,"adv":994.9172932330827,"b":[84.5,-17.0,886.2,1057.0],"n":1},{"f":"SFNS.ttf","face":0,"loc":{"wght":100},"cp":87,"adv":1798.766917293233,"b":[41.2,0,1757.5,1443],"n":1},{"f":"SFNS.ttf","face":0,"loc":{"wght":700,"wdth":75},"cp":97,"adv":973.3080080568865,"b":[48.2,-17.3,894.2,1089.3],"n":1},{"f":"SFNS.ttf","face":0,"loc":{"wght":700,"wdth":75},"cp":87,"adv":1685.1160924100466,"b":[39.7,0,1645.4,1443],"n":1},{"f":"SFNS.ttf","face":0,"loc":{"wght":700,"wdth":75},"cp":103,"adv":1051.3700216681418,"b":[52.7,-369.5,968.4,1087.4],"n":2},{"f":"SFNS.ttf","face":0,"loc":{"wght":1000,"opsz":96},"cp":97,"adv":1213.0,"b":[36,-14,1136,1128],"n":1},{"f":"SFNS.ttf","face":0,"loc":{"wght":1000,"opsz":96},"cp":87,"adv":2062.0,"b":[40,0,2022,1443],"n":1},{"f":"NewYork.ttf","face":0,"loc":{"wght":800,"opsz":30},"cp":97,"adv":1261.1074438637895,"b":[67.1,-22.3,1233.1,1045.3],"n":1},{"f":"NewYork.ttf","face":0,"loc":{"wght":800,"opsz":30},"cp":82,"adv":1530.6472934754604,"b":[55.5,0,1515.9,1444],"n":2},{"f":"Supplemental/Skia.ttf","face":0,"loc":{"wght":2,"wdth":1.2},"cp":65,"adv":1658,"b":[-26.6,-33.8,1687.7,1348.9],"n":2},{"f":"Supplemental/Skia.ttf","face":0,"loc":{"wght":2,"wdth":1.2},"cp":196,"adv":1615,"b":[-26.6,-33.8,1687.7,1701.9],"n":4},{"f":"ZitherIndia.otf","face":0,"loc":{},"cp":2309,"adv":714,"b":[43,0,742,629],"n":3},{"f":"ZitherIndia.otf","face":0,"loc":{},"cp":2325,"adv":802,"b":[-29,0,831,617],"n":4},{"f":"ZitherIndia.otf","face":0,"loc":{"wght":1000,"opsz":12},"cp":2309,"adv":830.0,"b":[23.0,0.0,859.0,662.0],"n":3},{"f":"ZitherIndia.otf","face":0,"loc":{"wght":1000,"opsz":12},"cp":2325,"adv":896.0,"b":[-29.0,0.0,925.0,652.0],"n":4}])JSON";
}  // namespace

TEST(Outlines, SystemFontsLoad) {
  std::vector<std::string> files;
  listFonts("/System/Library/Fonts", files);
  listFonts("/Library/Fonts", files);
  if (files.size() < 20) return;  // not a macOS machine
  int faces = 0, failed = 0, cff = 0, cff2 = 0, variable = 0, withOutline = 0;
  for (const std::string& path : files) {
    auto buf = readBuffer(path);
    if (!buf) continue;
    int n = FontData::faceCount(buf->span());
    for (int i = 0; i < n; ++i) {
      auto font = FontData::loadFromMemory(buf, i);
      if (!font) {
        ++failed;
        ADD_FAILURE() << "does not load: " << path << " #" << i;
        continue;
      }
      ++faces;
      cff += font->hasTable(makeTag('C', 'F', 'F', ' '));
      cff2 += font->hasTable(makeTag('C', 'F', 'F', '2'));
      variable += font->styleInfo().isVariable;
      EXPECT_GT(font->glyphCount(), 0);
      EXPECT_GT(font->unitsPerEm(), 0);
      GlyphId g = font->glyphForCodePoint('A');
      if (g) {
        withOutline += !font->outline(g).isEmpty();
        EXPECT_GE(font->advance(g), 0);
      }
    }
  }
  fprintf(stderr, "[fonts_unit] system faces=%d failed=%d cff=%d cff2=%d variable=%d with-A-outline=%d\n", faces, failed, cff, cff2, variable, withOutline);
  EXPECT_EQ(failed, 0);
  EXPECT_GE(faces, 372);  // the number of faces Chrome loads on a stock macOS
  EXPECT_GT(cff, 50);
  EXPECT_GE(cff2, 3);
  EXPECT_GE(variable, 30);
  EXPECT_GT(withOutline, faces / 2);
}

TEST(Outlines, SystemFontsMatchFontTools) {
  auto parsed = JsonValue::parse(kExpectations);
  ASSERT_OR_RETURN(parsed && parsed->isArray());
  int checked = 0;
  for (const JsonValue& e : parsed->asArray()) {
    std::string path = "/System/Library/Fonts/" + e["f"].asString();
    auto buf = readBuffer(path);
    if (!buf) continue;
    auto font = FontData::loadFromMemory(buf, e["face"].asInt());
    ASSERT_OR_RETURN(font);
    std::vector<std::pair<uint32_t, float>> coords;
    for (auto& [tag, v] : e["loc"].asObject()) coords.emplace_back(makeTag(tag[0], tag[1], tag[2], tag[3]), static_cast<float>(v.asNumber()));
    const bool varied = !coords.empty();
    if (varied) font = font->instance(coords);
    GlyphId g = font->glyphForCodePoint(static_cast<uint32_t>(e["cp"].asInt()));
    std::string what = path + " U+" + std::to_string(e["cp"].asInt());
    ASSERT_TRUE(g != 0) << what;
    EXPECT_NEAR(font->advance(g), e["adv"].asInt(), varied ? 1.01 : 0.01) << what;
    gfx::Rect b = font->outline(g).bounds();
    const double tol = varied ? 1.5 : 0.6;
    ASSERT_EQ(e["b"].size(), 4u);
    EXPECT_NEAR(b.left(), e["b"][0].asNumber(), tol) << what;
    EXPECT_NEAR(b.top(), e["b"][1].asNumber(), tol) << what;
    EXPECT_NEAR(b.right(), e["b"][2].asNumber(), tol) << what;
    EXPECT_NEAR(b.bottom(), e["b"][3].asNumber(), tol) << what;
    EXPECT_EQ(contourCount(font->outline(g)), e["n"].asInt()) << what;
    ++checked;
  }
  if (checked) {
    EXPECT_GE(checked, 25);
  }
}

// --- corruption sweeps ------------------------------------------------------------------------------------------------------------------------

namespace {
// Touches everything a hostile font could break; results are ignored, only crashes and hangs matter.
void exercise(const RefPtr<FontData>& font) {
  if (!font) return;
  const int n = std::min(font->glyphCount(), 300);
  for (int g = 0; g < n; ++g) {
    GlyphId id = static_cast<GlyphId>(g);
    font->outline(id);
    font->advance(id);
    font->verticalAdvance(id);
    font->verticalOriginY(id);
    font->leftSideBearing(id);
  }
  font->outline(65535);
  for (uint32_t cp : {0x20u, 0x41u, 0x61u, 0xE9u, 0x3042u, 0x4E00u, 0x4E10u, 0x1F600u, 0xF041u, 0x10FFFFu}) {
    font->glyphForCodePoint(cp);
    GlyphId v;
    font->variationSequence(cp, 0xFE00, v);
  }
  font->codePointRanges();
  font->localizedNames(1);
  font->localizedNames(4);
  if (!font->variationAxes().empty()) {
    for (float t : {0.0f, 0.5f, 1.0f}) {
      std::vector<std::pair<uint32_t, float>> c;
      for (const VariationAxis& a : font->variationAxes()) c.emplace_back(a.tag, a.minValue + (a.maxValue - a.minValue) * t);
      RefPtr<FontData> inst = font->instance(c);
      for (int g = 0; g < std::min(n, 120); ++g) {
        inst->outline(static_cast<GlyphId>(g));
        inst->advance(static_cast<GlyphId>(g));
      }
    }
  }
}

struct Lcg {
  uint64_t s;
  uint32_t next() { s = s * 6364136223846793005ULL + 1442695040888963407ULL; return static_cast<uint32_t>(s >> 33); }
};

void sweep(const Bytes& original, uint64_t seed, int iterations, int flips) {
  Lcg rng{seed};
  for (int it = 0; it < iterations; ++it) {
    Bytes b = original;
    for (int k = 0; k < flips; ++k) {
      size_t pos = it % 3 == 0 && b.size() > 600 ? rng.next() % 600 : rng.next() % b.size();  // a third of the rounds hit the directory/head
      b[pos] = static_cast<uint8_t>(rng.next());
    }
    exercise(load(b));
  }
  for (size_t cut = 0; cut < original.size(); cut += std::max<size_t>(1, original.size() / 97)) {  // truncations
    Bytes b(original.begin(), original.begin() + cut);
    exercise(load(b));
  }
}
}  // namespace

// --- hostile CFF / CFF2 / gvar input (sanitizer regressions) ----------------------------------------------------------------

// Replaces the first 5-byte DICT integer (0x1D + 4 bytes) that is followed by `op`, within the first 96 bytes of table `tag`,
// with `replacement` (5 bytes).
Bytes patchDictOperand(Bytes font, const char* tag, const std::vector<uint8_t>& op, const std::vector<uint8_t>& replacement) {
  ByteReader r{ByteSpan(font)};
  int n = r.u16beAt(4);
  for (int i = 0; i < n; ++i) {
    size_t rec = 12 + static_cast<size_t>(i) * 16;
    if (std::memcmp(&font[rec], tag, 4) != 0) continue;
    size_t off = r.u32beAt(rec + 8);
    for (size_t k = off; k < off + 96 && k + 5 + op.size() <= font.size(); ++k) {
      if (font[k] != 0x1D || !std::equal(op.begin(), op.end(), font.begin() + k + 5)) continue;
      std::copy(replacement.begin(), replacement.end(), font.begin() + k);
      return font;
    }
  }
  ADD_FAILURE() << "operand not found";
  return font;
}

const std::vector<uint8_t> kReal1e300 = {0x1E, 0x1B, 0x30, 0x0F, 0x8B};  // real 1E300, then integer 0: five bytes
const std::vector<uint8_t> kRealInf = {0x1E, 0x1B, 0x99, 0x9F, 0x8B};    // real 1E999 = +inf, then integer 0
const std::vector<uint8_t> kRealNeg = {0x1E, 0xE1, 0xB3, 0x00, 0xFF};    // real -1E300
const std::vector<uint8_t> kIntMax = {0x1D, 0xFF, 0xFF, 0xFF, 0xFF};      // -1 as an offset

TEST(Outlines, HostileDictOperands) {
  // CFF1: CharStrings (17), Private (18, size then offset: patch the offset operand's neighbour via the whole entry) and Top DICT offsets.
  Bytes cff = cffFont();
  EXPECT_TRUE(load(cff));
  for (const auto& rep : {kReal1e300, kRealInf, kRealNeg, kIntMax}) {
    EXPECT_FALSE(load(patchDictOperand(cff, "CFF ", {17}, rep)));  // CharStrings offset is unusable: the font is rejected
    exercise(load(patchDictOperand(cff, "CFF ", {18}, rep)));       // Private offset: no Subrs, still loads
    exercise(load(patchDictOperand(cff, "CFF ", {15}, rep)));       // charset offset
  }
  // CFF2: CharStrings (17), vstore (24), FDArray (12 36), FDSelect (12 37 is absent in this font) and the Private DICT.
  Bytes cff2 = cff2Font();
  EXPECT_TRUE(load(cff2));
  for (const auto& rep : {kReal1e300, kRealInf, kRealNeg, kIntMax}) {
    EXPECT_FALSE(load(patchDictOperand(cff2, "CFF2", {17}, rep)));
    EXPECT_FALSE(load(patchDictOperand(cff2, "CFF2", {12, 36}, rep)));
    auto noStore = load(patchDictOperand(cff2, "CFF2", {24}, rep));  // the variation store is optional: static outlines survive
    exercise(noStore);
  }
}

// Charstring arithmetic can push 1e18, +-inf and NaN; every operator that turns a stack value into an index must clamp first.
void hugeOperand(Cs& c, int muls) {
  c.n(32767);
  for (int i = 0; i < muls; ++i) c.n(32767).esc(24);
}

TEST(Outlines, HostileCharstringArithmetic) {
  std::vector<Bytes> cs;
  cs.push_back(Cs().op(ENDCHAR).b);
  for (int muls : {4, 9}) {
    { Cs c; hugeOperand(c, muls); c.op(CALLSUBR).op(ENDCHAR); cs.push_back(c.b); }
    { Cs c; hugeOperand(c, muls); c.op(CALLGSUBR).op(ENDCHAR); cs.push_back(c.b); }
    { Cs c; c.n(1).n(2).n(3); hugeOperand(c, muls); hugeOperand(c, muls); c.esc(30).op(ENDCHAR); cs.push_back(c.b); }  // roll
    { Cs c; hugeOperand(c, muls); c.esc(21).op(ENDCHAR); cs.push_back(c.b); }                                         // get
    { Cs c; c.n(7); hugeOperand(c, muls); c.esc(20).op(ENDCHAR); cs.push_back(c.b); }                                 // put
    { Cs c; hugeOperand(c, muls); c.esc(29).op(ENDCHAR); cs.push_back(c.b); }                                         // index
    { Cs c; for (int i = 0; i < 4; ++i) hugeOperand(c, muls); c.op(ENDCHAR); cs.push_back(c.b); }                       // seac
    { Cs c; hugeOperand(c, muls); hugeOperand(c, muls); c.esc(11).op(CALLSUBR).op(ENDCHAR); cs.push_back(c.b); }       // inf - inf = NaN
    { Cs c; hugeOperand(c, muls); hugeOperand(c, muls); c.esc(11).esc(30).op(ENDCHAR); cs.push_back(c.b); }
  }
  std::vector<int> sids(cs.size(), 0);
  Bytes cff = buildCff(cs, sids, {Cs().n(10).op(VLINETO).op(RETURN).b}, {Cs().n(10).op(HLINETO).op(RETURN).b});
  Bytes font = buildSfnt(kSfntOtto, {{"CFF ", cff}, {"head", headTable(1000, 0)}, {"hhea", hheaTable(800, -200, 0, 1)},
                                     {"maxp", W().u32(0x00005000).u16(static_cast<int>(cs.size())).b}, {"hmtx", hmtxTable({{600, 0}})},
                                     {"cmap", cmapTable({{3, 10, cmapFormat12(12, {{0x41, 0x41, 1}})}})}});
  auto f = load(font);
  ASSERT_OR_RETURN(f);
  exercise(f);

  std::vector<Bytes> cs2;
  for (int muls : {4, 9}) {
    { Cs c; hugeOperand(c, muls); c.op(VSINDEX).n(0).n(0).op(RMOVETO); cs2.push_back(c.b); }
    { Cs c; hugeOperand(c, muls); c.op(BLEND).n(0).n(0).op(RMOVETO); cs2.push_back(c.b); }
    { Cs c; hugeOperand(c, muls); hugeOperand(c, muls); c.esc(11).op(BLEND); cs2.push_back(c.b); }
    { Cs c; hugeOperand(c, muls); c.op(CALLSUBR); cs2.push_back(c.b); }
  }
  cs2.push_back(Cs().n(5).op(VSINDEX).n(0).n(0).op(RMOVETO).n(10).op(HLINETO).b);   // vsindex past the store: the glyph fails
  cs2.push_back(Cs().n(-1).op(VSINDEX).n(0).n(0).op(RMOVETO).n(10).op(HLINETO).b);
  Bytes ivs = buildIvs(1, {{{0, 1, 1}}, {{-1, -1, 0}}}, {{{0}, {}}, {{0, 1}, {}}});
  Bytes font2 = buildSfnt(kSfntOtto, {{"CFF2", buildCff2(cs2, ivs)}, {"head", headTable(1000, 0)}, {"hhea", hheaTable(800, -200, 0, 1)},
                                      {"maxp", W().u32(0x00005000).u16(static_cast<int>(cs2.size())).b}, {"hmtx", hmtxTable({{600, 0}})},
                                      {"fvar", fvarTable({{"wght", 400, 400, 900, 256}}, {})}, {"name", nameTable({win(256, u"Weight")})}});
  auto f2 = load(font2);
  ASSERT_OR_RETURN(f2);
  exercise(f2);
  EXPECT_TRUE(f2->outline(static_cast<GlyphId>(cs2.size() - 2)).elements().empty());  // vsindex 5 of 2: rejected, nothing drawn
}

TEST(Outlines, GvarInvalidIntermediateRegions) {
  // An intermediate region whose start > peak, or that spans zero, is invalid: the axis is skipped (scalar 1), as in HarfBuzz.
  auto valid = load(variableFont(false, false));
  ASSERT_OR_RETURN(valid);
  auto bad1 = load(variableFont(false, false, true, 1));
  auto bad2 = load(variableFont(false, false, true, 2));
  ASSERT_OR_RETURN(bad1 && bad2);
  EXPECT_BOUNDS(bad1->instance({{kWght, 850}}), 1, 0, 0, 150, 100);  // normalized 0.9, region (0.8, 0.5, 1.0): ignored axis, full delta
  EXPECT_BOUNDS(bad2->instance({{kWght, 525}}), 1, 0, 0, 150, 100);  // normalized 0.25, region (-0.5, 1.0, 1.0): ignored axis, full delta
  EXPECT_BOUNDS(bad1->instance({{kWght, 400}}), 1, 0, 0, 100, 100);  // the default master is never varied
}

TEST(Outlines, CorruptionSweepSyntheticFonts) {
  sweep(trueTypeFont(0), 1, 300, 6);
  sweep(trueTypeFont(1), 2, 150, 6);
  sweep(variableFont(true, true), 3, 400, 8);
  sweep(variableFont(false, false), 4, 200, 8);
  sweep(cffFont(), 5, 400, 6);
  sweep(cff2Font(), 6, 400, 6);
}

TEST(Outlines, CorruptionSweepSystemFonts) {
  for (const char* path : {"/System/Library/Fonts/LastResort.otf", "/System/Library/Fonts/Keyboard.ttf", "/System/Library/Fonts/Supplemental/Skia.ttf",
                           "/System/Library/Fonts/Apple Braille.ttf"}) {
    auto buf = readBuffer(path);
    if (!buf) continue;
    sweep(buf->bytes(), 7, 40, 24);
  }
  // CFF2 + gvar-heavy fonts are large: corrupt only their table directory and the first tables.
  for (const char* path : {"/System/Library/Fonts/ZitherIndia.otf", "/System/Library/Fonts/SFNS.ttf"}) {
    auto buf = readBuffer(path);
    if (!buf) continue;
    Lcg rng{9};
    for (int it = 0; it < 12; ++it) {
      Bytes b(buf->bytes().begin(), buf->bytes().begin() + std::min<size_t>(buf->size(), 1 << 20));  // 1 MB prefix: truncated tables too
      for (int k = 0; k < 30; ++k) b[rng.next() % 400] = static_cast<uint8_t>(rng.next());
      exercise(load(b));
    }
  }
}
