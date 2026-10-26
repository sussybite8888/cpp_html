// Owner: shaping-aat. Positioning tables: extended kerning (`kerx` formats 0,
// 1, 2, 4, 6), the legacy `kern` table (OpenType version 0 and Apple version
// 1, formats 0-3, cross-stream), anchor points (`ankr`) and tracking (`trak`).
//
// Spec: Apple TrueType Reference Manual "The 'kerx' table", "The 'kern'
// table", "The 'ankr' table", "The 'trak' table"; OpenType 1.9 "kern". Value
// placement (half of a pair kern on each glyph, x offsets, cross-stream
// attachment chains) follows HarfBuzz's hb-kern.hh / hb-aat-layout-kerx-table.hh,
// which is what Chrome renders with.
#include <algorithm>
#include <cmath>

#include "fonts/shaping/aat/aat_internal.h"

namespace web::fonts::aat {

namespace {

using Entry = StateTable::Entry;

// Table flavours sharing the subtable formats (HarfBuzz KerxTable<T>).
enum class Flavor { Kerx, KernOT, KernApple };

struct SubtableHeader {
  size_t headerSize = 0;
  unsigned format = 0;
  bool horizontal = true, crossStream = false, variation = false, backwards = false;
  uint32_t tupleCount = 0;
};

SubtableHeader readHeader(Blob st, Flavor f) {
  SubtableHeader h;
  switch (f) {
    case Flavor::Kerx: {  // length32, coverage32, tupleCount32
      uint32_t c = st.u32(4);
      h = {12, c & 0xFF, !(c & 0x80000000u), (c & 0x40000000u) != 0, (c & 0x20000000u) != 0, (c & 0x10000000u) != 0,
           st.u32(8)};
      break;
    }
    case Flavor::KernOT: {  // version16, length16, format8, coverage8
      uint8_t c = st.u8(5);
      h = {6, st.u8(4), (c & 0x01) != 0, (c & 0x04) != 0, false, false, 0};
      break;
    }
    case Flavor::KernApple: {  // length32, coverage8, format8, tupleIndex16
      uint8_t c = st.u8(4);
      h = {8, st.u8(5), !(c & 0x80), (c & 0x40) != 0, (c & 0x20) != 0, false, 0};
      break;
    }
  }
  return h;
}

struct KernContext {
  Buffer& b;
  const KernParams& p;
  Blob ankr;
  bool reversed = false;
};

bool horizontal(const Buffer& b) { return !b.vertical; }

// kerxTupleKern: with tuples, the value is an offset to the FWORD to use.
int tupleKern(int value, uint32_t tupleCount, Blob base) {
  if (!tupleCount) return value;
  return base.i16(static_cast<uint16_t>(value));
}

// hb_kern_machine_t::kern: pair kerning between each glyph and the next
// non-mark glyph (default ignorables are skipped; kerning stops at glyphs
// that do not take part in kerning).
template <typename GetKern>
void kernPairs(Buffer& b, bool crossStream, GetKern getKerning) {
  b.unsafeToConcatAll();
  unsigned count = b.len();
  for (unsigned idx = 0; idx < count;) {
    if (!(b.info[idx].mask & kKernMask)) {
      ++idx;
      continue;
    }
    unsigned j = idx + 1;
    bool found = false;
    for (; j < count; ++j) {
      const GlyphInfo& g = b.info[j];
      if (g.flags & kIsMark) continue;
      bool ignorable = (g.flags & kIgnorable) != 0;
      bool matches = (g.mask & kKernMask) != 0;
      if (matches && !ignorable) {
        found = true;
        break;
      }
      if (!ignorable) break;
    }
    if (!found) {
      idx = std::min(j + 1, count);
      continue;
    }
    int kern = getKerning(b.info[idx].codepoint, b.info[j].codepoint);
    if (kern) {
      float k = static_cast<float>(kern);
      if (crossStream) {
        if (horizontal(b)) b.pos[j].yOffset = k;
        else b.pos[j].xOffset = k;
        b.hasAttachment = true;
      } else {
        float k1 = std::floor(k / 2), k2 = k - k1;  // kern >> 1 on the first glyph, the rest on the second
        if (horizontal(b)) {
          b.pos[idx].xAdvance += k1;
          b.pos[j].xAdvance += k2;
          b.pos[j].xOffset += k2;
        } else {
          b.pos[idx].yAdvance += k1;
          b.pos[j].yAdvance += k2;
          b.pos[j].yOffset += k2;
        }
      }
      b.unsafeToBreak(idx, j + 1);
    }
    idx = j;
  }
}

// Format 0: sorted pairs (left, right, value) after a binary-search header
// (32-bit fields in kerx, 16-bit in kern).
int format0Kerning(Blob st, const SubtableHeader& h, Flavor f, uint32_t left, uint32_t right) {
  bool wide = f == Flavor::Kerx;
  size_t pairsAt = h.headerSize + (wide ? 16 : 8);
  uint32_t n = wide ? st.u32(h.headerSize) : st.u16(h.headerSize);
  uint32_t key = (left << 16) | right;
  uint32_t lo = 0, hi = n;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    size_t at = pairsAt + static_cast<size_t>(mid) * 6;
    if (!st.has(at, 6)) return 0;
    uint32_t k = st.u32(at);
    if (key < k) hi = mid;
    else if (key > k) lo = mid + 1;
    else return tupleKern(st.i16(at + 4), h.tupleCount, st);
  }
  return 0;
}

// Format 2: two-dimensional class array. kerx class tables are lookups whose
// values index the array in FWORDs; kern class tables are trimmed arrays whose
// values are byte offsets from the subtable start (the left class includes
// the array offset).
int format2Kerning(Blob st, const SubtableHeader& h, Flavor f, uint32_t left, uint32_t right, unsigned numGlyphs) {
  size_t o = h.headerSize;
  // Glyphs outside either class table do not kern (HarfBuzz checks the
  // collected left/right glyph sets before looking up the value).
  if (f == Flavor::Kerx) {
    std::optional<uint32_t> lc = lookupValue(st.sub(st.u32(o + 4)), left, numGlyphs, 2);
    std::optional<uint32_t> rc = lookupValue(st.sub(st.u32(o + 8)), right, numGlyphs, 2);
    if (!lc || !rc) return 0;
    uint32_t l = *lc, r = *rc;
    Blob array = st.sub(st.u32(o + 12));
    size_t at = (static_cast<size_t>(l) + r) * 2;
    if (!array.has(at, 2)) return 0;
    return tupleKern(array.i16(at), h.tupleCount, st);
  }
  // Trimmed class arrays; class value 1 (out of bounds) is not in the glyph set.
  auto classOf = [&](size_t tableOffset, uint32_t g) -> std::optional<uint32_t> {
    Blob ct = st.sub(tableOffset);
    uint32_t first = ct.u16(0), count = ct.u16(2);
    if (g < first || g - first >= count || !ct.has(4 + 2 * static_cast<size_t>(g - first), 2)) return std::nullopt;
    uint32_t v = ct.u16(4 + 2 * static_cast<size_t>(g - first));
    return v == kClassOutOfBounds ? std::nullopt : std::optional<uint32_t>(v);
  };
  std::optional<uint32_t> lc = classOf(st.u16(o + 2), left), rc = classOf(st.u16(o + 4), right);
  if (!lc || !rc) return 0;
  uint32_t l = *lc, r = *rc;
  size_t arrayOffset = st.u16(o + 6), at = static_cast<size_t>(l) + r;
  if (at < arrayOffset || !st.has(arrayOffset + (at - arrayOffset) / 2 * 2, 2)) return 0;
  return st.i16(arrayOffset + (at - arrayOffset) / 2 * 2);
}

// kern format 3: class-based with 8-bit class and index arrays.
int format3Kerning(Blob st, const SubtableHeader& h, uint32_t left, uint32_t right) {
  size_t o = h.headerSize;
  unsigned glyphCount = st.u16(o), valueCount = st.u8(o + 2), leftCount = st.u8(o + 3), rightCount = st.u8(o + 4);
  size_t values = o + 6, leftClasses = values + valueCount * 2, rightClasses = leftClasses + glyphCount,
         indices = rightClasses + glyphCount;
  if (left >= glyphCount || right >= glyphCount) return 0;
  unsigned lc = st.u8(leftClasses + left), rc = st.u8(rightClasses + right);
  if (lc >= leftCount || rc >= rightCount) return 0;
  unsigned index = st.u8(indices + lc * rightCount + rc);
  if (index >= valueCount) return 0;
  return st.i16(values + index * 2);
}

// Format 6: row/column index lookups into a value array (kerx only).
int format6Kerning(Blob st, const SubtableHeader& h, uint32_t left, uint32_t right, unsigned numGlyphs) {
  size_t o = h.headerSize;
  bool isLong = st.u32(o) & 1;
  unsigned valueSize = isLong ? 4 : 2;
  std::optional<uint32_t> lc = lookupValue(st.sub(st.u32(o + 8)), left, numGlyphs, valueSize);
  std::optional<uint32_t> rc = lookupValue(st.sub(st.u32(o + 12)), right, numGlyphs, valueSize);
  if (!lc || !rc) return 0;
  uint32_t l = *lc, r = *rc;
  uint64_t index = static_cast<uint64_t>(l) + r;
  Blob array = st.sub(st.u32(o + 16));
  if (index > SIZE_MAX / 8 || !array.has(static_cast<size_t>(index) * valueSize, valueSize)) return 0;
  int v = isLong ? array.i32(static_cast<size_t>(index) * 4) : array.i16(static_cast<size_t>(index) * 2);
  return tupleKern(v, h.tupleCount, st.sub(st.u32(o + 20)));
}

// Format 1: state-table kerning. Glyphs are pushed on an 8-entry stack and a
// value list pops them (odd value = end of list). Cross-stream values move
// glyphs perpendicular to the line; -0x8000 resets the cross-stream offset.
struct StateKern {
  static constexpr bool kInPlace = true;
  static constexpr uint16_t kPush = 0x8000, kReset = 0x2000, kOffsetMask = 0x3FFF;
  KernContext& k;
  Blob values;  // extended: the kernAction array; original: the state table
  bool extended = true, crossStream = false;
  unsigned tupleCount = 1;
  size_t minOffset = 0;  // kern: offsets below the value table are invalid
  unsigned stack[8] = {};
  unsigned depth = 0;

  bool isActionable(const Entry& e) const { return extended ? e.data0 != 0xFFFF : (e.flags & kOffsetMask) != 0; }
  bool isInitiable(const Entry& e) const { return (e.flags & kPush) != 0; }
  void transition(Buffer& b, const Entry& e) {
    if (extended && (e.flags & kReset)) depth = 0;
    if (e.flags & kPush) {
      if (depth < 8) stack[depth++] = b.idx;
      else depth = 0;
    }
    if (!isActionable(e) || !depth) return;
    // kerx: the action index is halved (HarfBuzz byteOffsetToIndex for the
    // extended types); kern: a byte offset from the state table start.
    size_t at = extended ? static_cast<size_t>(e.data0 / 2) * 2 : (e.flags & kOffsetMask);
    if (at < minOffset || !values.has(at, static_cast<size_t>(depth) * tupleCount * 2)) {
      depth = 0;
      return;
    }
    bool last = false;
    while (!last && depth) {
      unsigned i = stack[--depth];
      int v = values.i16(at);
      at += static_cast<size_t>(tupleCount) * 2;
      if (i >= b.len()) continue;
      last = v & 1;
      v &= ~1;
      GlyphPos& o = b.pos[i];
      bool h = horizontal(b);
      if (crossStream) {
        float& off = h ? o.yOffset : o.xOffset;
        if (v == -0x8000) {
          o.attachType = kAttachNone;
          o.attachChain = 0;
          off = 0;
        } else if (o.attachType) {
          off += static_cast<float>(v);
          b.hasAttachment = true;
        }
      } else if (b.info[i].mask & kKernMask) {
        float& adv = h ? o.xAdvance : o.yAdvance;
        float& off = h ? o.xOffset : o.yOffset;
        adv += static_cast<float>(v);
        off += static_cast<float>(v);
      }
    }
  }
};

// Format 4: attachment of the current glyph to the marked one through
// control points (unavailable in Chrome, skipped), `ankr` anchors or explicit
// coordinates.
struct AnchorKern {
  static constexpr bool kInPlace = true;
  static constexpr uint16_t kMark = 0x8000;
  KernContext& k;
  unsigned actionType = 0;
  Blob actions;
  bool markSet = false;
  unsigned mark = 0;

  bool isActionable(const Entry& e) const { return e.data0 != 0xFFFF; }
  bool isInitiable(const Entry& e) const { return (e.flags & kMark) != 0; }
  // ankr: lookup glyph -> offset into the anchor data of a count + points list.
  bool anchor(uint32_t glyph, unsigned index, int& x, int& y) const {
    Blob ankr = k.ankr;
    x = y = 0;
    if (ankr.u16(0) != 0) return true;
    std::optional<uint32_t> off = lookupValue(ankr.sub(ankr.u32(4)), glyph, k.p.numGlyphs, 2);
    if (!off) return true;
    Blob anchors = ankr.sub(ankr.u32(8)).sub(*off);
    if (index >= anchors.u32(0)) return true;
    x = anchors.i16(4 + static_cast<size_t>(index) * 4);
    y = anchors.i16(6 + static_cast<size_t>(index) * 4);
    return true;
  }
  void transition(Buffer& b, const Entry& e) {
    if (markSet && e.data0 != 0xFFFF && b.idx < b.len() && mark < b.len()) {
      GlyphPos& o = b.pos[b.idx];
      switch (actionType) {
        case 0:  // control point indices: no contour points in Chrome's HarfBuzz font
          return;
        case 1: {
          size_t at = static_cast<size_t>(e.data0) * 4;
          if (!actions.has(at, 4)) return;
          int mx, my, cx, cy;
          anchor(b.info[mark].codepoint, actions.u16(at), mx, my);
          anchor(b.cur().codepoint, actions.u16(at + 2), cx, cy);
          o.xOffset = static_cast<float>(mx - cx);
          o.yOffset = static_cast<float>(my - cy);
          break;
        }
        case 2: {
          size_t at = static_cast<size_t>(e.data0) * 8;
          if (!actions.has(at, 8)) return;
          o.xOffset = static_cast<float>(actions.i16(at) - actions.i16(at + 4));
          o.yOffset = static_cast<float>(actions.i16(at + 2) - actions.i16(at + 6));
          break;
        }
        default:
          return;
      }
      o.attachType = kAttachMark;
      o.attachChain = static_cast<int32_t>(mark) - static_cast<int32_t>(b.idx);
      if (k.reversed) o.attachChain = -o.attachChain;
      b.hasAttachment = true;
    }
    if (e.flags & kMark) {
      markSet = true;
      mark = b.idx;
    }
  }
};

void applySubtable(Blob st, const SubtableHeader& h, Flavor f, KernContext& k) {
  Buffer& b = k.b;
  const KernParams& p = k.p;
  switch (h.format) {
    case 0:
    case 2:
    case 3:
    case 6: {
      if (!p.kerningRequested || h.backwards) return;
      if ((h.format == 3 && f == Flavor::Kerx) || (h.format == 6 && f != Flavor::Kerx)) return;
      kernPairs(b, h.crossStream, [&](uint32_t l, uint32_t r) {
        switch (h.format) {
          case 0: return format0Kerning(st, h, f, l, r);
          case 2: return format2Kerning(st, h, f, l, r, p.numGlyphs);
          case 3: return format3Kerning(st, h, l, r);
          default: return format6Kerning(st, h, l, r, p.numGlyphs);
        }
      });
      return;
    }
    case 1: {
      if (!p.kerningRequested && !h.crossStream) return;
      bool extended = f == Flavor::Kerx;
      StateTable machine;
      Blob body = st.sub(h.headerSize);
      if (!machine.init(body, extended, extended ? 1 : 0, p.numGlyphs)) return;
      StateKern ctx{k};
      ctx.extended = extended;
      ctx.crossStream = h.crossStream;
      ctx.tupleCount = std::max<uint32_t>(1, h.tupleCount);
      // kerx: kernAction is an offset from the state table; kern: offsets are
      // byte offsets from the state table start.
      ctx.values = extended ? body.sub(body.u32(16)) : body;
      if (!extended) ctx.minOffset = body.u16(8);
      if (bufferIntersectsMachine(machine, ctx, b)) drive(machine, ctx, b);
      return;
    }
    case 4: {
      if (f != Flavor::Kerx) return;
      StateTable machine;
      Blob body = st.sub(h.headerSize);
      if (!machine.init(body, true, 1, p.numGlyphs)) return;
      uint32_t flags = body.u32(16);
      AnchorKern ctx{k};
      ctx.actionType = flags >> 30;
      ctx.actions = body.sub(flags & 0x00FFFFFF);
      if (bufferIntersectsMachine(machine, ctx, b)) drive(machine, ctx, b);
      return;
    }
    default:
      return;
  }
}

// KerxTable::apply for all three flavours.
void applyKernTable(Blob table, Flavor f, Buffer& b, const KernParams& p, Blob ankr) {
  b.unsafeToConcatAll();
  b.setupGlyphSet();
  size_t at, count;
  if (f == Flavor::Kerx) {
    if (table.u16(0) < 2) return;
    at = 8;
    count = table.u32(4);
  } else if (f == Flavor::KernOT) {
    at = 4;
    count = table.u16(2);
  } else {
    at = 8;
    count = table.u32(4);
  }
  KernContext k{b, p, ankr};
  bool seenCrossStream = false;
  for (size_t i = 0; i < count && table.has(at, 4); ++i) {
    size_t length = f == Flavor::KernOT ? table.u16(at + 2) : table.u32(at);
    // The OpenType kern table has 16-bit lengths that overflow in practice,
    // so the last subtable runs to the end of the table (HarfBuzz).
    Blob st = i + 1 < count ? table.sub(at, length) : table.sub(at);
    SubtableHeader h = readHeader(st, f);
    if (length < h.headerSize) break;
    at += length;
    if (f != Flavor::Kerx && h.variation) continue;
    if (horizontal(b) != h.horizontal) continue;
    bool reverse = h.backwards != b.backward;
    if (!seenCrossStream && h.crossStream) {
      // Attach every glyph to the previous one so cross-stream shifts accumulate.
      seenCrossStream = true;
      for (GlyphPos& pos : b.pos) {
        pos.attachType = kAttachCursive;
        pos.attachChain = b.backward ? 1 : -1;
      }
    }
    if (reverse != k.reversed) {
      b.reverse();
      k.reversed = !k.reversed;
    }
    applySubtable(st, h, f, k);
  }
  if (k.reversed) b.reverse();
}

}  // namespace

void applyKerx(Blob kerx, Blob ankr, Buffer& b, const KernParams& p) { applyKernTable(kerx, Flavor::Kerx, b, p, ankr); }

void applyKern(Blob kern, Buffer& b, const KernParams& p) {
  if (kern.u32(0) == 0 || kern.u16(0) > 1) return;
  applyKernTable(kern, kern.u16(0) == 1 ? Flavor::KernApple : Flavor::KernOT, b, p, Blob());
}

namespace {
template <typename Fn>
bool anyKernSubtable(Blob kern, Fn fn) {
  if (kern.u32(0) == 0 || kern.u16(0) > 1) return false;
  Flavor f = kern.u16(0) == 1 ? Flavor::KernApple : Flavor::KernOT;
  size_t at = f == Flavor::KernOT ? 4 : 8, count = f == Flavor::KernOT ? kern.u16(2) : kern.u32(4);
  for (size_t i = 0; i < count && kern.has(at, 4); ++i) {
    size_t length = f == Flavor::KernOT ? kern.u16(at + 2) : kern.u32(at);
    SubtableHeader h = readHeader(kern.sub(at), f);
    if (fn(h)) return true;
    if (length < h.headerSize) break;
    at += length;
  }
  return false;
}
}  // namespace

bool kernHasStateMachine(Blob kern) {
  return anyKernSubtable(kern, [](const SubtableHeader& h) { return h.format == 1; });
}
bool kernHasCrossStream(Blob kern) {
  return anyKernSubtable(kern, [](const SubtableHeader& h) { return h.crossStream; });
}

// --- trak ---------------------------------------------------------------------------------

namespace {

// TrackTableEntry::get_value: the per-size value, interpolated between sizes.
float trackValue(Blob trak, size_t entry, unsigned nSizes, Blob sizes, float ptem) {
  size_t values = trak.u16(entry + 6);
  auto size = [&](unsigned i) { return sizes.i32(static_cast<size_t>(i) * 4) / 65536.f; };
  auto value = [&](unsigned i) { return static_cast<float>(trak.i16(values + static_cast<size_t>(i) * 2)); };
  if (!nSizes) return 0;
  if (nSizes == 1) return value(0);
  unsigned i = 0;
  while (i < nSizes && size(i) < ptem) ++i;
  if (i == 0) return value(0);
  if (i == nSizes) return value(nSizes - 1);
  if (size(i) == ptem) return value(i);
  float s0 = size(i - 1), s1 = size(i), v0 = value(i - 1), v1 = value(i);
  if (s1 < s0) {  // font bugs
    std::swap(s0, s1);
    std::swap(v0, v1);
  }
  if (ptem < s0) return v0;
  if (ptem > s1) return v1;
  if (s0 == s1) return (v0 + v1) * 0.5f;
  return v0 + (ptem - s0) / (s1 - s0) * (v1 - v0);
}

}  // namespace

float trackingFor(Blob trak, float ptem, bool vertical) {
  if (trak.u32(0) == 0) return 0;
  if (ptem <= 0) ptem = 12;  // HB_CORETEXT_DEFAULT_FONT_SIZE
  size_t data = trak.u16(vertical ? 8 : 6);
  if (!data) return 0;
  unsigned nTracks = trak.u16(data), nSizes = trak.u16(data + 2);
  Blob sizes = trak.sub(trak.u32(data + 4));
  if (!nTracks || !sizes.has(0, static_cast<size_t>(nSizes) * 4)) return 0;
  size_t entries = data + 8;
  auto trackOf = [&](unsigned i) { return trak.i32(entries + static_cast<size_t>(i) * 8) / 65536.f; };
  auto entry = [&](unsigned i) { return entries + static_cast<size_t>(i) * 8; };
  if (!trak.has(entries, static_cast<size_t>(nTracks) * 8)) return 0;
  if (nTracks == 1) return trackValue(trak, entry(0), nSizes, sizes, ptem);
  // TrackData::get_tracking for track 0: the entries around it, interpolated.
  const float track = 0;
  unsigned i = 0, j = nTracks - 1;
  while (i + 1 < nTracks && trackOf(i + 1) <= track) ++i;
  while (j > 0 && trackOf(j - 1) >= track) --j;
  if (i == j) return trackValue(trak, entry(i), nSizes, sizes, ptem);
  float t0 = trackOf(i), t1 = trackOf(j);
  float a = trackValue(trak, entry(i), nSizes, sizes, ptem), bv = trackValue(trak, entry(j), nSizes, sizes, ptem);
  return t1 == t0 ? a : a + (track - t0) / (t1 - t0) * (bv - a);
}

void applyTracking(Blob trak, float ptem, Buffer& b) {
  float advance = trackingFor(trak, ptem, b.vertical);
  if (advance == 0) return;
  for (unsigned i = 0; i < b.len(); ++i) {
    if (i && (b.info[i].flags & kContinuation)) continue;  // first glyph of each grapheme
    // HarfBuzz adds the value to y_advance as is in vertical text.
    if (b.vertical) b.pos[i].yAdvance += advance;
    else b.pos[i].xAdvance += advance;
  }
}

// --- Attachments ----------------------------------------------------------------------------

namespace {
void propagate(Buffer& b, unsigned i, unsigned nesting) {
  GlyphPos& p = b.pos[i];
  int chain = p.attachChain;
  uint8_t type = p.attachType;
  p.attachChain = 0;
  int64_t j64 = static_cast<int64_t>(i) + chain;
  if (j64 < 0 || j64 >= b.len() || !nesting) return;
  unsigned j = static_cast<unsigned>(j64);
  if (b.pos[j].attachChain) propagate(b, j, nesting - 1);
  bool h = horizontal(b);
  GlyphPos& q = b.pos[j];
  if (type & kAttachCursive) {
    if (h) p.yOffset += q.yOffset;
    else p.xOffset += q.xOffset;
    return;
  }
  if (h) p.xOffset += q.xOffset;
  else p.yOffset += q.yOffset;
  // Mark offsets are relative to the base: undo the advances in between.
  bool forward = !b.backward;
  if (j < i) {
    if (forward)
      for (unsigned k = j; k < i; ++k) p.xOffset -= b.pos[k].xAdvance, p.yOffset -= b.pos[k].yAdvance;
    else
      for (unsigned k = j + 1; k < i + 1; ++k) p.xOffset += b.pos[k].xAdvance, p.yOffset += b.pos[k].yAdvance;
  } else {
    if (forward)
      for (unsigned k = i; k < j; ++k) p.xOffset += b.pos[k].xAdvance, p.yOffset += b.pos[k].yAdvance;
    else
      for (unsigned k = i + 1; k < j + 1; ++k) p.xOffset -= b.pos[k].xAdvance, p.yOffset -= b.pos[k].yAdvance;
  }
}
}  // namespace

void propagateAttachments(Buffer& b) {
  if (!b.hasAttachment) return;
  const unsigned kMaxNesting = 64;  // HB_MAX_NESTING_LEVEL
  if (!b.backward) {
    for (unsigned i = 0; i < b.len(); ++i)
      if (b.pos[i].attachChain) propagate(b, i, kMaxNesting);
  } else {
    for (unsigned i = b.len(); i-- > 0;)
      if (b.pos[i].attachChain) propagate(b, i, kMaxNesting);
  }
}

}  // namespace web::fonts::aat
