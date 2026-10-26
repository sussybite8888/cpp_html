// Owner: shaping-aat. AAT lookup tables, state tables and the shaping buffer.
//
// Lookup tables and state tables: Apple TrueType Reference Manual, "AAT
// Special Tables". The buffer reproduces the hb_buffer_t operations HarfBuzz's
// AAT code relies on (hb-buffer.cc, hb-buffer.hh) so cluster values and
// unsafe-to-break flags come out as in Chrome.
#include <algorithm>

#include "fonts/shaping/aat/aat_internal.h"

namespace web::fonts::aat {

// --- Lookup tables -----------------------------------------------------------------

namespace {

// BinSrchHeader: unitSize, nUnits, searchRange, entrySelector, rangeShift.
// nUnits may count a trailing 0xFFFF terminator unit, which is not searched
// (HarfBuzz VarSizedBinSearchArrayOf::get_length).
struct BinSearch {
  Blob units;
  unsigned unitSize = 0, count = 0;
};

BinSearch binSearchHeader(Blob table, unsigned minUnitSize, unsigned terminatorWords) {
  BinSearch s;
  s.unitSize = table.u16(2);
  unsigned n = table.u16(4);
  if (s.unitSize < minUnitSize) return s;
  s.units = table.sub(12);
  n = std::min<unsigned>(n, static_cast<unsigned>(s.units.size / s.unitSize));
  if (n) {
    bool terminator = true;
    for (unsigned w = 0; w < terminatorWords; ++w) terminator &= s.units.u16((n - 1) * s.unitSize + w * 2) == 0xFFFF;
    if (terminator) --n;
  }
  s.count = n;
  return s;
}

// Binary search over units whose first word is the last glyph of the range and
// second word the first glyph (segment formats), or whose first word is the
// glyph (format 6). Returns the unit offset or SIZE_MAX.
size_t findUnit(const BinSearch& s, uint32_t glyph, bool segments) {
  unsigned lo = 0, hi = s.count;
  while (lo < hi) {
    unsigned mid = (lo + hi) / 2;
    size_t at = static_cast<size_t>(mid) * s.unitSize;
    uint32_t last = s.units.u16(at);
    uint32_t first = segments ? s.units.u16(at + 2) : last;
    if (glyph < first) hi = mid;
    else if (glyph > last) lo = mid + 1;
    else return at;
  }
  return SIZE_MAX;
}

uint32_t readValue(Blob b, size_t at, unsigned size) {
  if (!b.has(at, size)) return 0;
  uint32_t v = 0;
  for (unsigned i = 0; i < size && i < 4; ++i) v = (v << 8) | b.data[at + i];
  return v;
}

}  // namespace

std::optional<uint32_t> lookupValue(Blob t, uint32_t glyph, unsigned numGlyphs, unsigned valueSize) {
  if (t.size < 2) return std::nullopt;
  switch (t.u16(0)) {
    case 0: {  // Simple array indexed by glyph.
      size_t at = 2 + static_cast<size_t>(glyph) * valueSize;
      if (glyph >= numGlyphs || !t.has(at, valueSize)) return std::nullopt;
      return readValue(t, at, valueSize);
    }
    case 2: {  // Segment single: last, first, value.
      BinSearch s = binSearchHeader(t, 4 + valueSize, 2);
      size_t at = findUnit(s, glyph, true);
      if (at == SIZE_MAX || !s.units.has(at, 4 + valueSize)) return std::nullopt;
      return readValue(s.units, at + 4, valueSize);
    }
    case 4: {  // Segment array: last, first, offset (from the lookup table start) to a value array.
      BinSearch s = binSearchHeader(t, 6, 2);
      size_t at = findUnit(s, glyph, true);
      if (at == SIZE_MAX) return std::nullopt;
      uint32_t first = s.units.u16(at + 2);
      size_t valueAt = s.units.u16(at + 4) + static_cast<size_t>(glyph - first) * valueSize;
      if (!t.has(valueAt, valueSize)) return std::nullopt;
      return readValue(t, valueAt, valueSize);
    }
    case 6: {  // Single table: glyph, value.
      BinSearch s = binSearchHeader(t, 2 + valueSize, 1);
      size_t at = findUnit(s, glyph, false);
      if (at == SIZE_MAX || !s.units.has(at, 2 + valueSize)) return std::nullopt;
      return readValue(s.units, at + 2, valueSize);
    }
    case 8: {  // Trimmed array: firstGlyph, glyphCount, values.
      uint32_t first = t.u16(2), count = t.u16(4);
      if (glyph < first || glyph - first >= count) return std::nullopt;
      size_t at = 6 + static_cast<size_t>(glyph - first) * valueSize;
      if (!t.has(at, valueSize)) return std::nullopt;
      return readValue(t, at, valueSize);
    }
    case 10: {  // Extended trimmed array: valueSize, firstGlyph, glyphCount, values of valueSize bytes.
      unsigned size = t.u16(2);
      uint32_t first = t.u16(4), count = t.u16(6);
      if (size == 0 || size > 4 || glyph < first || glyph - first >= count) return std::nullopt;
      size_t at = 8 + static_cast<size_t>(glyph - first) * size;
      if (!t.has(at, size)) return std::nullopt;
      return readValue(t, at, size);
    }
    default:
      return std::nullopt;
  }
}

// --- State tables ----------------------------------------------------------------------

bool StateTable::init(Blob table, bool extended, unsigned entryDataWords, unsigned numGlyphs) {
  table_ = table;
  extended_ = extended;
  entryDataWords_ = entryDataWords;
  numGlyphs_ = numGlyphs;
  if (extended) {
    nClasses_ = table.u32(0);
    classTable_ = table.u32(4);
    stateArray_ = table.u32(8);
    entryTable_ = table.u32(12);
  } else {
    nClasses_ = table.u16(0);
    classTable_ = table.u16(2);
    stateArray_ = table.u16(4);
    entryTable_ = table.u16(6);
  }
  // The four predefined classes must fit; HarfBuzz's StateTable::sanitize.
  return table.size >= headerSize() && nClasses_ >= 4 && nClasses_ < 0x10000;
}

unsigned StateTable::classOf(uint32_t glyph) const {
  if (glyph == kDeletedGlyph) return kClassDeletedGlyph;
  if (extended_) {
    std::optional<uint32_t> v = lookupValue(table_.sub(classTable_), glyph, numGlyphs_, 2);
    return v ? *v : kClassOutOfBounds;
  }
  // Original class table: firstGlyph, nGlyphs, uint8 classes.
  Blob ct = table_.sub(classTable_);
  uint32_t first = ct.u16(0), count = ct.u16(2);
  if (glyph < first || glyph - first >= count || !ct.has(4 + (glyph - first), 1)) return kClassOutOfBounds;
  return ct.u8(4 + (glyph - first));
}

std::optional<unsigned> StateTable::listedClass(uint32_t glyph) const {
  if (extended_) {
    std::optional<uint32_t> v = lookupValue(table_.sub(classTable_), glyph, numGlyphs_, 2);
    return v ? std::optional<unsigned>(*v) : std::nullopt;
  }
  Blob ct = table_.sub(classTable_);
  uint32_t first = ct.u16(0), count = ct.u16(2);
  if (glyph < first || glyph - first >= count || !ct.has(4 + (glyph - first), 1)) return std::nullopt;
  unsigned k = ct.u8(4 + (glyph - first));
  return k == kClassOutOfBounds ? std::nullopt : std::optional<unsigned>(k);
}

bool StateTable::entry(int state, unsigned klass, Entry& out) const {
  if (klass >= nClasses_) klass = kClassOutOfBounds;
  // Original state tables may refer to rows before the state array (negative
  // states), which the `kern` table uses for a non-zero initial state.
  int64_t cell = static_cast<int64_t>(state) * nClasses_ + klass;
  unsigned cellSize = extended_ ? 2 : 1;
  int64_t at = static_cast<int64_t>(stateArray_) + cell * cellSize;
  if (at < 0 || !table_.has(static_cast<size_t>(at), cellSize)) return false;
  unsigned index = extended_ ? table_.u16(static_cast<size_t>(at)) : table_.u8(static_cast<size_t>(at));
  size_t entrySize = 4 + 2 * entryDataWords_;
  size_t e = entryTable_ + index * entrySize;
  if (!table_.has(e, entrySize)) return false;
  uint16_t newState = table_.u16(e);
  // morx/kerx address states by number; the original format by byte offset
  // from the start of the state table to the row.
  out.newState = extended_ ? newState
                           : static_cast<int>((static_cast<int64_t>(newState) - static_cast<int64_t>(stateArray_)) /
                                              static_cast<int64_t>(nClasses_));
  out.flags = table_.u16(e + 2);
  out.data0 = entryDataWords_ >= 1 ? table_.u16(e + 4) : 0xFFFF;
  out.data1 = entryDataWords_ >= 2 ? table_.u16(e + 6) : 0xFFFF;
  return true;
}

// --- Buffer ----------------------------------------------------------------------------

void Buffer::resetLimits() {
  // HB_BUFFER_MAX_OPS_FACTOR 64 / MIN 16384, HB_BUFFER_MAX_LEN_FACTOR 32 / MIN 16384 (hb-buffer.hh).
  maxOps = std::max<int64_t>(static_cast<int64_t>(len()) * 64, 16384);
  maxLen = std::max<size_t>(static_cast<size_t>(len()) * 32, 16384);
}

bool Buffer::ensure(size_t size) {
  if (size > maxLen) successful = false;
  return successful;
}

void Buffer::clearOutput() {
  haveOutput = true;
  out.clear();
}

void Buffer::clearPositions() {
  haveOutput = false;
  out.clear();
  pos.assign(info.size(), GlyphPos());
}

bool Buffer::sync() {
  bool ok = successful;
  if (ok) {
    for (; idx < len(); ++idx) out.push_back(info[idx]);
    info.swap(out);
  }
  haveOutput = false;
  out.clear();
  idx = 0;
  return ok;
}

bool Buffer::nextGlyph() {
  if (haveOutput) {
    if (!ensure(out.size() + 1)) return false;
    out.push_back(info[idx]);
  }
  ++idx;
  return true;
}

bool Buffer::outputInfo(const GlyphInfo& g) {
  if (!ensure(out.size() + 1)) return false;
  out.push_back(g);
  return true;
}

bool Buffer::copyGlyph() {
  GlyphInfo copy = info[idx];
  return outputInfo(copy);
}

bool Buffer::replaceGlyphs(unsigned numIn, unsigned numOut, const uint32_t* glyphs) {
  if (!ensure(out.size() + numOut) || idx + numIn > len()) return false;
  if (idx >= len() && out.empty()) return false;
  mergeClusters(idx, idx + numIn);
  GlyphInfo orig = idx < len() ? info[idx] : out.back();
  for (unsigned i = 0; i < numOut; ++i) {
    GlyphInfo g = orig;
    g.codepoint = glyphs[i];
    out.push_back(g);
  }
  idx += numIn;
  return true;
}

bool Buffer::shiftForward(unsigned count) {
  if (!ensure(info.size() + count)) return false;
  maxOps -= len() - idx;
  if (maxOps < 0) return successful = false;
  info.insert(info.begin() + idx, count, GlyphInfo());
  idx += count;
  return true;
}

bool Buffer::moveTo(unsigned i) {
  if (!haveOutput) {
    idx = std::min(i, len());
    return true;
  }
  if (!successful) return false;
  if (i > outLen() + (len() - idx)) return successful = false;
  if (outLen() < i) {
    unsigned count = i - outLen();
    if (!ensure(out.size() + count)) return false;
    maxOps -= count;
    if (maxOps < 0) return successful = false;
    out.insert(out.end(), info.begin() + idx, info.begin() + idx + count);
    idx += count;
  } else if (outLen() > i) {
    // Rewinding: move glyphs from the end of the output back before idx.
    unsigned count = outLen() - i;
    if (idx < count && !shiftForward(count - idx)) return false;
    maxOps -= count;
    if (maxOps < 0) return successful = false;
    idx -= count;
    std::copy(out.end() - count, out.end(), info.begin() + idx);
    out.resize(out.size() - count);
  }
  return true;
}

void Buffer::mergeClustersImpl(unsigned start, unsigned end) {
  maxOps -= end - start;
  if (maxOps < 0) successful = false;
  uint32_t cluster = info[start].cluster;
  for (unsigned i = start + 1; i < end; ++i) cluster = std::min(cluster, info[i].cluster);
  // Extend end, then start, over glyphs sharing the boundary clusters.
  if (cluster != info[end - 1].cluster)
    while (end < len() && info[end - 1].cluster == info[end].cluster) ++end;
  if (cluster != info[start].cluster)
    while (idx < start && info[start - 1].cluster == info[start].cluster) --start;
  // At the start of the input, continue into the output buffer.
  if (idx == start && info[start].cluster != cluster)
    for (unsigned i = outLen(); i && out[i - 1].cluster == info[start].cluster; --i) setCluster(out[i - 1], cluster);
  for (unsigned i = start; i < end; ++i) setCluster(info[i], cluster);
}

void Buffer::mergeClusters(unsigned start, unsigned end) {
  end = std::min(end, len());
  if (end <= start || end - start < 2) return;
  mergeClustersImpl(start, end);
}

void Buffer::mergeOutClusters(unsigned start, unsigned end) {
  end = std::min(end, outLen());
  if (end <= start || end - start < 2) return;
  maxOps -= end - start;
  if (maxOps < 0) successful = false;
  uint32_t cluster = out[start].cluster;
  for (unsigned i = start + 1; i < end; ++i) cluster = std::min(cluster, out[i].cluster);
  while (start && out[start - 1].cluster == out[start].cluster) --start;
  while (end < outLen() && out[end - 1].cluster == out[end].cluster) ++end;
  // At the end of the output, continue into the input buffer.
  if (end == outLen())
    for (unsigned i = idx; i < len() && info[i].cluster == out[end - 1].cluster; ++i) setCluster(info[i], cluster);
  for (unsigned i = start; i < end; ++i) setCluster(out[i], cluster);
}

void Buffer::setGlyphFlagsRange(std::vector<GlyphInfo>& infos, unsigned start, unsigned end, uint32_t cluster, uint32_t mask) {
  // hb_buffer_t::_infos_set_glyph_flags for monotone cluster levels: flag the
  // glyphs whose cluster differs from the minimum one.
  if (start >= end) return;
  maxOps -= end - start;
  if (maxOps < 0) successful = false;
  uint32_t first = infos[start].cluster, last = infos[end - 1].cluster;
  if (cluster != first && cluster != last) {
    for (unsigned i = start; i < end; ++i)
      if (infos[i].cluster != cluster) infos[i].mask |= mask;
    return;
  }
  if (cluster == first) {
    for (unsigned i = end; start < i && infos[i - 1].cluster != first; --i) infos[i - 1].mask |= mask;
  } else {
    for (unsigned i = start; i < end && infos[i].cluster != last; ++i) infos[i].mask |= mask;
  }
}

void Buffer::setGlyphFlags(uint32_t mask, unsigned start, unsigned end, bool interior, bool fromOutBuffer) {
  if (end != UINT32_MAX && end - start > 255) return;
  end = std::min(end, len());
  if (interior && !fromOutBuffer && (end < start || end - start < 2)) return;
  if (!fromOutBuffer || !haveOutput) {
    if (start >= end) return;
    if (!interior) {
      for (unsigned i = start; i < end; ++i) info[i].mask |= mask;
      return;
    }
    uint32_t cluster = std::min(info[start].cluster, info[end - 1].cluster);
    setGlyphFlagsRange(info, start, end, cluster, mask);
    return;
  }
  if (start > outLen() || idx > end) return;
  uint32_t cluster = UINT32_MAX;
  if (idx < end) cluster = std::min({cluster, info[idx].cluster, info[end - 1].cluster});
  if (start < outLen()) cluster = std::min({cluster, out[start].cluster, out[outLen() - 1].cluster});
  setGlyphFlagsRange(out, start, outLen(), cluster, mask);
  setGlyphFlagsRange(info, idx, end, cluster, mask);
}

unsigned glyphClass(Blob classDef, uint32_t glyph) {
  // OpenType ClassDef formats 1 and 2 (OpenType 1.9 "Class definition table").
  switch (classDef.u16(0)) {
    case 1: {
      uint32_t start = classDef.u16(2), count = classDef.u16(4);
      return glyph >= start && glyph - start < count ? classDef.u16(6 + 2 * (glyph - start)) : 0;
    }
    case 2: {
      unsigned lo = 0, hi = classDef.u16(2);
      while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        size_t at = 4 + static_cast<size_t>(mid) * 6;
        if (!classDef.has(at, 6)) return 0;
        if (glyph < classDef.u16(at)) hi = mid;
        else if (glyph > classDef.u16(at + 2)) lo = mid + 1;
        else return classDef.u16(at + 4);
      }
      return 0;
    }
    default:
      return 0;
  }
}

void Buffer::setGlyphProps(GlyphInfo& g) const {
  // HarfBuzz sets glyph props from GDEF on every AAT replacement when the font
  // has glyph classes (hb_aat_apply_context_t::replace_glyph); class 3 = mark.
  if (glyphClassDef.empty() || g.codepoint == kDeletedGlyph) return;
  if (glyphClass(glyphClassDef, g.codepoint) == 3) g.flags |= kIsMark;
  else g.flags &= ~kIsMark;
}

void Buffer::setupGlyphSet() {
  // hb_aat_apply_context_t::setup_buffer_glyph_set: only for 4+ glyphs.
  useGlyphSet = len() >= 4;
  glyphSet.assign(useGlyphSet ? 0x10000 : 0, false);
  glyphList.clear();
  for (const GlyphInfo& g : info) noteGlyph(g.codepoint);
}

void Buffer::unsafeToConcatAll() {
  for (GlyphInfo& g : info) g.mask |= kUnsafeToConcat;
}

void Buffer::reverseRange(unsigned start, unsigned end) {
  end = std::min(end, len());
  if (start >= end) return;
  std::reverse(info.begin() + start, info.begin() + end);
  if (pos.size() >= end) std::reverse(pos.begin() + start, pos.begin() + end);
}

void Buffer::reverseGraphemes() {
  // hb_buffer_t::reverse_groups with the grapheme group function (a glyph
  // joins the previous group when it is a continuation).
  if (info.empty()) return;
  unsigned start = 0, i = 1;
  for (; i < len(); ++i) {
    if (!(info[i].flags & kContinuation)) {
      reverseRange(start, i);
      start = i;
    }
  }
  reverseRange(start, i);
  reverse();
}

}  // namespace web::fonts::aat
