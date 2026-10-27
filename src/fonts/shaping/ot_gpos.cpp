// Owner: shaping-ot. GPOS lookup types 1-9 and attachment resolution.
//
// Spec: OpenType 1.9.1 "GPOS — Glyph Positioning Table": LookupType 1 single adjustment, 2 pair adjustment
// (formats 1 and 2), 3 cursive attachment, 4 mark-to-base, 5 mark-to-ligature, 6 mark-to-mark, 7 context,
// 8 chained context, 9 extension; ValueRecord, Anchor formats 1-3, Device and VariationIndex tables (Common
// Table Formats). Behaviour follows HarfBuzz hb-ot-layout-gpos-table.hh and OT/Layout/GPOS/*.hh: device tables
// are ignored because Chrome sets no ppem (hinting deltas need it), VariationIndex deltas come from the GDEF
// ItemVariationStore at the font's normalized coordinates; anchor contour points are unavailable (Blink installs
// no contour-point callback), so AnchorFormat2 reads as format 1.
#include <algorithm>
#include <cmath>

#include "fonts/shaping/ot_apply.h"

namespace web::fonts::ot {

namespace {

// ValueFormat bits.
enum : unsigned {
  kXPlacement = 0x01, kYPlacement = 0x02, kXAdvance = 0x04, kYAdvance = 0x08,
  kXPlaDevice = 0x10, kYPlaDevice = 0x20, kXAdvDevice = 0x40, kYAdvDevice = 0x80,
};

size_t valueSize(unsigned format) { return 2 * static_cast<size_t>(__builtin_popcount(format & 0xFF)); }

// Device / VariationIndex table delta in font units (Common Table Formats §Device and VariationIndex Tables).
float deviceDelta(const ApplyContext& c, Table device) {
  if (device.u16(4) != 0x8000 || !c.font.hasNonzeroCoords()) return 0;  // hinting devices need ppem
  return c.face.gdef.varStore().delta(device.u16(0), device.u16(2), c.face.normalized);
}

// ValueFormat::apply_value; true when any value was non-zero (PairPos uses it for unsafe-to-break).
bool applyValue(const ApplyContext& c, unsigned format, Table base, Table v, GlyphPos& pos) {
  bool worked = false;
  if (!format) return false;
  bool horizontal = isHorizontal(c.direction);
  size_t at = 0;
  auto next = [&]() {
    int16_t x = v.i16(at);
    at += 2;
    worked |= x != 0;
    return x;
  };
  if (format & kXPlacement) pos.xOffset += c.font.emScaleX(next());
  if (format & kYPlacement) pos.yOffset += c.font.emScaleY(next());
  if (format & kXAdvance) {
    int16_t x = next();
    if (horizontal) pos.xAdvance += c.font.emScaleX(x);
  }
  // y_advance grows downward in HarfBuzz but upward in font space.
  if (format & kYAdvance) {
    int16_t y = next();
    if (!horizontal) pos.yAdvance -= c.font.emScaleY(y);
  }
  if (!(format & 0xF0) || !c.font.hasNonzeroCoords()) return worked;
  auto device = [&]() {
    uint16_t off = v.u16(at);
    at += 2;
    worked |= off != 0;
    return off ? base.sub(off) : Table();
  };
  if (format & kXPlaDevice) pos.xOffset += c.font.emScalefX(deviceDelta(c, device()));
  if (format & kYPlaDevice) pos.yOffset += c.font.emScalefY(deviceDelta(c, device()));
  if (format & kXAdvDevice) {
    Table d = device();
    if (horizontal) pos.xAdvance += c.font.emScalefX(deviceDelta(c, d));
  }
  if (format & kYAdvDevice) {
    Table d = device();
    if (!horizontal) pos.yAdvance -= c.font.emScalefY(deviceDelta(c, d));
  }
  return worked;
}

// Anchor formats 1-3, in font-scale units (floats, as HarfBuzz's em_fscale).
void anchorPoint(const ApplyContext& c, Table a, float& x, float& y) {
  x = c.font.emFscaleX(a.i16(2));
  y = c.font.emFscaleY(a.i16(4));
  if (a.u16(0) == 3 && c.font.hasNonzeroCoords()) {
    Table xd = a.at16(6), yd = a.at16(8);
    if (!xd.empty()) x += static_cast<float>(c.font.emScalefX(deviceDelta(c, xd)));
    if (!yd.empty()) y += static_cast<float>(c.font.emScalefY(deviceDelta(c, yd)));
  }
}

int64_t roundPos(float v) { return static_cast<int64_t>(std::llround(static_cast<double>(v))); }

bool applySinglePos(ApplyContext& c, Table st) {
  Buffer& b = c.buffer;
  unsigned index = coverageIndex(st.at16(2), b.cur().codepoint);
  if (index == kNotCovered) return false;
  unsigned format = st.u16(4);
  switch (st.u16(0)) {
    case 1: applyValue(c, format, st, st.sub(6), b.curPos()); break;
    case 2:
      if (index >= st.u16(6)) return false;
      applyValue(c, format, st, st.sub(8 + valueSize(format) * index), b.curPos());
      break;
    default: return false;
  }
  ++b.idx;
  return true;
}

bool applyPairSet(ApplyContext& c, Table set, unsigned format1, unsigned format2, unsigned pos) {
  Buffer& b = c.buffer;
  size_t len1 = valueSize(format1), len2 = valueSize(format2), recordSize = 2 + len1 + len2;
  unsigned lo = 0, hi = set.u16(0);
  uint32_t second = b.info[pos].codepoint;
  while (lo < hi) {
    unsigned mid = (lo + hi) / 2;
    size_t r = 2 + recordSize * mid;
    uint16_t g = set.u16(r);
    if (second < g) hi = mid;
    else if (second > g) lo = mid + 1;
    else {
      bool first = applyValue(c, format1, set, set.sub(r + 2), b.curPos());
      bool other = applyValue(c, format2, set, set.sub(r + 2 + len1), b.pos[pos]);
      if (first || other) b.unsafeToBreak(b.idx, pos + 1);
      if (len2) {
        ++pos;
        b.unsafeToBreak(b.idx, pos + 1);  // HarfBuzz #3824
      }
      b.idx = pos;
      return true;
    }
  }
  b.unsafeToConcat(b.idx, pos + 1);
  return false;
}

bool applyPairPos(ApplyContext& c, Table st) {
  Buffer& b = c.buffer;
  if (coverageIndex(st.at16(2), b.cur().codepoint) == kNotCovered) return false;
  unsigned index = coverageIndex(st.at16(2), b.cur().codepoint);
  SkippingIterator& it = c.iterInput;
  it.resetFast(b.idx);
  unsigned unsafeTo;
  if (!it.next(&unsafeTo)) {
    b.unsafeToConcat(b.idx, unsafeTo);
    return false;
  }
  unsigned format1 = st.u16(4), format2 = st.u16(6);
  switch (st.u16(0)) {
    case 1: {
      Table set = index < st.u16(8) ? st.at16(10 + 2 * static_cast<size_t>(index)) : Table();
      return applyPairSet(c, set, format1, format2, it.idx);
    }
    case 2: {
      size_t len1 = valueSize(format1), len2 = valueSize(format2);
      unsigned class1Count = st.u16(12), class2Count = st.u16(14);
      unsigned klass1 = classOf(st.at16(8), b.cur().codepoint);
      unsigned klass2 = classOf(st.at16(10), b.info[it.idx].codepoint);
      if (klass1 >= class1Count || klass2 >= class2Count) {
        b.unsafeToConcat(b.idx, it.idx + 1);
        return false;
      }
      size_t r = 16 + (len1 + len2) * (static_cast<size_t>(klass1) * class2Count + klass2);
      bool first = applyValue(c, format1, st, st.sub(r), b.curPos());
      bool other = applyValue(c, format2, st, st.sub(r + len1), b.pos[it.idx]);
      if (first || other) b.unsafeToBreak(b.idx, it.idx + 1);
      else b.unsafeToConcat(b.idx, it.idx + 1);
      if (len2) {
        ++it.idx;
        b.unsafeToBreak(b.idx, it.idx + 1);
      }
      b.idx = it.idx;
      return true;
    }
    default:
      return false;
  }
}

// reverse_cursive_minor_offset: reverses an earlier cursive chain so the whole tree hangs off the new parent.
void reverseCursiveMinorOffset(std::vector<GlyphPos>& pos, unsigned i, Direction d, unsigned newParent) {
  std::vector<unsigned> path;
  for (unsigned k = i; path.size() < pos.size();) {
    int chain = pos[k].attachChain;
    if (!chain || !(pos[k].attachType & kAttachCursive)) break;
    int64_t j = static_cast<int64_t>(k) + chain;
    if (j < 0 || static_cast<size_t>(j) >= pos.size()) break;
    path.push_back(k);
    if (static_cast<unsigned>(j) == newParent) break;
    k = static_cast<unsigned>(j);
  }
  // Process from the far end of the chain back to `i`, as the recursion does.
  for (size_t n = path.size(); n-- > 0;) {
    unsigned k = path[n];
    int chain = pos[k].attachChain;
    uint8_t type = pos[k].attachType;
    pos[k].attachChain = 0;
    unsigned j = static_cast<unsigned>(static_cast<int64_t>(k) + chain);
    if (j == newParent) continue;
    if (isHorizontal(d)) pos[j].yOffset = -pos[k].yOffset;
    else pos[j].xOffset = -pos[k].xOffset;
    pos[j].attachChain = -chain;
    pos[j].attachType = type;
  }
}

bool applyCursive(ApplyContext& c, Table st) {
  if (st.u16(0) != 1) return false;
  Buffer& b = c.buffer;
  Table cov = st.at16(2);
  unsigned count = st.u16(4);
  auto record = [&](uint32_t glyph, size_t field) {
    unsigned index = coverageIndex(cov, glyph);
    return index < count ? st.at16(6 + 4 * static_cast<size_t>(index) + field) : Table();
  };
  Table entry = record(b.cur().codepoint, 0);
  if (entry.empty()) return false;
  SkippingIterator& it = c.iterInput;
  it.resetFast(b.idx);
  unsigned unsafeFrom;
  if (!it.prev(&unsafeFrom)) {
    b.unsafeToConcatFromOutbuffer(unsafeFrom, b.idx + 1);
    return false;
  }
  Table exit = record(b.info[it.idx].codepoint, 2);
  if (exit.empty()) {
    b.unsafeToConcatFromOutbuffer(it.idx, b.idx + 1);
    return false;
  }
  unsigned i = it.idx, j = b.idx;
  b.unsafeToBreak(i, j + 1);
  float entryX, entryY, exitX, exitY;
  anchorPoint(c, exit, exitX, exitY);
  anchorPoint(c, entry, entryX, entryY);
  std::vector<GlyphPos>& pos = b.pos;
  int64_t d;
  // Main-direction adjustment.
  switch (c.direction) {
    case Direction::Ltr:
      pos[i].xAdvance = roundPos(exitX) + pos[i].xOffset;
      d = roundPos(entryX) + pos[j].xOffset;
      pos[j].xAdvance -= d;
      pos[j].xOffset -= d;
      break;
    case Direction::Rtl:
      d = roundPos(exitX) + pos[i].xOffset;
      pos[i].xAdvance -= d;
      pos[i].xOffset -= d;
      pos[j].xAdvance = roundPos(entryX) + pos[j].xOffset;
      break;
    case Direction::Ttb:
      pos[i].yAdvance = roundPos(exitY) + pos[i].yOffset;
      d = roundPos(entryY) + pos[j].yOffset;
      pos[j].yAdvance -= d;
      pos[j].yOffset -= d;
      break;
    case Direction::Btt:
      d = roundPos(exitY) + pos[i].yOffset;
      pos[i].yAdvance -= d;
      pos[i].yOffset -= d;
      pos[j].yAdvance = roundPos(entryY);
      break;
  }
  // Cross-direction adjustment: the child is attached to the parent (RightToLeft makes the earlier glyph the
  // child, the common Arabic case).
  unsigned child = i, parent = j;
  int64_t xOffset = roundPos(entryX - exitX), yOffset = roundPos(entryY - exitY);
  if (!(c.lookupProps & kRightToLeft)) {
    std::swap(child, parent);
    xOffset = -xOffset;
    yOffset = -yOffset;
  }
  reverseCursiveMinorOffset(pos, child, c.direction, parent);
  pos[child].attachType = kAttachCursive;
  pos[child].attachChain = static_cast<int32_t>(parent) - static_cast<int32_t>(child);
  b.hasGposAttachment = true;
  if (isHorizontal(c.direction)) pos[child].yOffset = yOffset;
  else pos[child].xOffset = xOffset;
  // If the parent was attached to the child, separate them (HarfBuzz #2469).
  if (pos[parent].attachChain == -pos[child].attachChain) {
    pos[parent].attachChain = 0;
    if (isHorizontal(c.direction)) pos[parent].yOffset = 0;
    else pos[parent].xOffset = 0;
  }
  ++b.idx;
  return true;
}

// MarkArray::apply: attaches the current mark to glyph `glyphPos` using anchor (row, mark class) of `anchors`
// (an AnchorMatrix: row count, then rows of classCount anchor offsets from the matrix start).
bool applyMarkArray(ApplyContext& c, Table markArray, unsigned markIndex, unsigned row, Table anchors, unsigned classCount,
                    unsigned glyphPos, bool componentRecords) {
  Buffer& b = c.buffer;
  if (markIndex >= markArray.u16(0)) return false;
  size_t rec = 2 + 4 * static_cast<size_t>(markIndex);
  unsigned markClass = markArray.u16(rec);
  Table markAnchor = markArray.at16(rec + 2);
  unsigned rows = anchors.u16(0);
  (void)componentRecords;
  if (row >= rows || markClass >= classCount) return false;
  uint16_t off = anchors.u16(2 + 2 * (static_cast<size_t>(row) * classCount + markClass));
  // No anchor for this base and class: let a later subtable have a go.
  if (!off) return false;
  Table glyphAnchor = anchors.sub(off);
  b.unsafeToBreak(glyphPos, b.idx + 1);
  float markX, markY, baseX, baseY;
  anchorPoint(c, markAnchor, markX, markY);
  anchorPoint(c, glyphAnchor, baseX, baseY);
  GlyphPos& o = b.curPos();
  o.xOffset = roundPos(baseX - markX);
  o.yOffset = roundPos(baseY - markY);
  o.attachType = kAttachMark;
  o.attachChain = static_cast<int32_t>(glyphPos) - static_cast<int32_t>(b.idx);
  b.hasGposAttachment = true;
  ++b.idx;
  return true;
}

// MarkBasePos::accept: attach only to the first of a MultipleSubst sequence, unless a mark interrupts it.
bool acceptBase(const Buffer& b, unsigned i) {
  const GlyphInfo& g = b.info[i];
  if (!isMultiplied(g) || ligComp(g) == 0 || i == 0) return true;
  const GlyphInfo& p = b.info[i - 1];
  return isMark(p) || !isMultiplied(p) || ligId(g) != ligId(p) || ligComp(g) != ligComp(p) + 1;
}

// Searches backward for the base of the current mark, caching the result per lookup (last_base).
int findBase(ApplyContext& c, Table baseCoverage, bool checkAccept) {
  Buffer& b = c.buffer;
  SkippingIterator& it = c.iterInput;
  it.lookupProps = kIgnoreMarks;
  it.matchFunc = nullptr;
  if (c.lastBaseUntil > b.idx) {
    c.lastBaseUntil = 0;
    c.lastBase = -1;
  }
  for (unsigned j = b.idx; j > c.lastBaseUntil; --j) {
    SkippingIterator::Result m = it.match(b.info[j - 1]);
    // HarfBuzz #4124: a rejected component of a multiple substitution is skipped unless it is a covered base.
    if (m == SkippingIterator::kMatch && checkAccept && !acceptBase(b, j - 1) &&
        coverageIndex(baseCoverage, b.info[j - 1].codepoint) == kNotCovered)
      m = SkippingIterator::kSkip;
    if (m == SkippingIterator::kMatch) {
      c.lastBase = static_cast<int>(j) - 1;
      break;
    }
  }
  c.lastBaseUntil = b.idx;
  return c.lastBase;
}

bool applyMarkBase(ApplyContext& c, Table st) {
  if (st.u16(0) != 1) return false;
  Buffer& b = c.buffer;
  unsigned markIndex = coverageIndex(st.at16(2), b.cur().codepoint);
  if (markIndex == kNotCovered) return false;
  Table baseCoverage = st.at16(4);
  int base = findBase(c, baseCoverage, true);
  if (base < 0) {
    b.unsafeToConcatFromOutbuffer(0, b.idx + 1);
    return false;
  }
  unsigned idx = static_cast<unsigned>(base);
  unsigned baseIndex = coverageIndex(baseCoverage, b.info[idx].codepoint);
  if (baseIndex == kNotCovered) {
    b.unsafeToConcatFromOutbuffer(idx, b.idx + 1);
    return false;
  }
  return applyMarkArray(c, st.at16(8), markIndex, baseIndex, st.at16(10), st.u16(6), idx, false);
}

bool applyMarkLig(ApplyContext& c, Table st) {
  if (st.u16(0) != 1) return false;
  Buffer& b = c.buffer;
  unsigned markIndex = coverageIndex(st.at16(2), b.cur().codepoint);
  if (markIndex == kNotCovered) return false;
  int base = findBase(c, Table(), false);
  if (base < 0) {
    b.unsafeToConcatFromOutbuffer(0, b.idx + 1);
    return false;
  }
  unsigned idx = static_cast<unsigned>(base);
  unsigned ligIndex = coverageIndex(st.at16(4), b.info[idx].codepoint);
  Table ligArray = st.at16(10);
  if (ligIndex == kNotCovered || ligIndex >= ligArray.u16(0)) {
    b.unsafeToConcatFromOutbuffer(idx, b.idx + 1);
    return false;
  }
  Table attach = ligArray.at16(2 + 2 * static_cast<size_t>(ligIndex));
  unsigned compCount = attach.u16(0);
  if (!compCount) {
    b.unsafeToConcatFromOutbuffer(idx, b.idx + 1);
    return false;
  }
  // A mark from the ligature itself attaches to its own component; anything else to the last component.
  unsigned id = ligId(b.info[idx]), markId = ligId(b.cur()), markComp = ligComp(b.cur());
  unsigned compIndex = id && id == markId && markComp > 0 ? std::min(compCount, markComp) - 1 : compCount - 1;
  return applyMarkArray(c, st.at16(8), markIndex, compIndex, attach, st.u16(6), idx, true);
}

bool applyMarkMark(ApplyContext& c, Table st) {
  if (st.u16(0) != 1) return false;
  Buffer& b = c.buffer;
  unsigned mark1Index = coverageIndex(st.at16(2), b.cur().codepoint);
  if (mark1Index == kNotCovered) return false;
  // Search backward for a suitable mark glyph until a non-mark glyph.
  SkippingIterator& it = c.iterInput;
  it.resetFast(b.idx);
  it.lookupProps = c.lookupProps & ~static_cast<unsigned>(kIgnoreFlags);
  unsigned unsafeFrom;
  if (!it.prev(&unsafeFrom)) {
    b.unsafeToConcatFromOutbuffer(unsafeFrom, b.idx + 1);
    return false;
  }
  if (!isMark(b.info[it.idx])) {
    b.unsafeToConcatFromOutbuffer(it.idx, b.idx + 1);
    return false;
  }
  unsigned j = it.idx;
  unsigned id1 = ligId(b.cur()), id2 = ligId(b.info[j]), comp1 = ligComp(b.cur()), comp2 = ligComp(b.info[j]);
  bool good;
  if (id1 == id2) good = id1 == 0 || comp1 == comp2;  // same base, or the same ligature component
  else good = (id1 > 0 && !comp1) || (id2 > 0 && !comp2);  // one of the marks is itself a ligature
  if (!good) {
    b.unsafeToConcat(j, b.idx + 1);
    return false;
  }
  unsigned mark2Index = coverageIndex(st.at16(4), b.info[j].codepoint);
  if (mark2Index == kNotCovered) {
    b.unsafeToConcat(j, b.idx + 1);
    return false;
  }
  return applyMarkArray(c, st.at16(8), mark1Index, mark2Index, st.at16(10), st.u16(6), j, false);
}

}  // namespace

bool applyGposSubtable(ApplyContext& c, unsigned type, Table st) {
  switch (type) {
    case 1: return applySinglePos(c, st);
    case 2: return applyPairPos(c, st);
    case 3: return applyCursive(c, st);
    case 4: return applyMarkBase(c, st);
    case 5: return applyMarkLig(c, st);
    case 6: return applyMarkMark(c, st);
    case 7: return applyContextSubtable(c, st);
    case 8: return applyChainContextSubtable(c, st);
    case 9: {
      unsigned ext = st.u16(2);
      if (st.u16(0) != 1 || ext == 9) return false;
      return applyGposSubtable(c, ext, st.at32(4));
    }
    default: return false;
  }
}

// GPOS::position_finish_offsets / propagate_attachment_offsets: an attached glyph accumulates the offset of the
// glyph it hangs off; marks also subtract the advances between them and their base.
namespace {
void propagate(std::vector<GlyphPos>& pos, unsigned i, Direction d, unsigned nesting) {
  int chain = pos[i].attachChain;
  uint8_t type = pos[i].attachType;
  if (!chain) return;
  pos[i].attachChain = 0;
  int64_t jj = static_cast<int64_t>(i) + chain;
  if (jj < 0 || static_cast<size_t>(jj) >= pos.size() || !nesting) return;
  unsigned j = static_cast<unsigned>(jj);
  propagate(pos, j, d, nesting - 1);
  if (type & kAttachCursive) {
    if (isHorizontal(d)) pos[i].yOffset += pos[j].yOffset;
    else pos[i].xOffset += pos[j].xOffset;
  } else {
    pos[i].xOffset += pos[j].xOffset;
    pos[i].yOffset += pos[j].yOffset;
    if (j >= i) return;
    if (isForward(d)) {
      for (unsigned k = j; k < i; ++k) {
        pos[i].xOffset -= pos[k].xAdvance;
        pos[i].yOffset -= pos[k].yAdvance;
      }
    } else {
      for (unsigned k = j + 1; k < i + 1; ++k) {
        pos[i].xOffset += pos[k].xAdvance;
        pos[i].yOffset += pos[k].yAdvance;
      }
    }
  }
}
}  // namespace

void propagateAttachmentOffsets(Buffer& b) {
  if (!b.hasGposAttachment) return;
  unsigned n = static_cast<unsigned>(b.pos.size());
  for (unsigned i = 0; i < n; ++i) propagate(b.pos, i, b.direction, kMaxNestingLevel);
}

}  // namespace web::fonts::ot
