// Owner: shaping-ot. GSUB lookup types 1-8, the contextual matching machinery shared with GPOS, and the
// lookup driver that applies a plan's GSUB/GPOS lookups stage by stage.
//
// Specs: OpenType 1.9.1 "GSUB — Glyph Substitution Table" (LookupType 1 single, 2 multiple, 3 alternate,
// 4 ligature, 5 context, 6 chained context, 7 extension, 8 reverse chaining single) and "Common Table Formats"
// §Sequence Context Format 1-3, §Chained Sequence Context Format 1-3. Matching, skipping, ligature-component
// bookkeeping and nested lookup application follow HarfBuzz hb-ot-layout-gsubgpos.hh (match_input, ligate_input,
// match_backtrack, match_lookahead, apply_lookup) and hb-ot-layout.cc (apply_forward/apply_backward).
#include <algorithm>

#include "fonts/shaping/ot_apply.h"

namespace web::fonts::ot {

// --- Matching ---------------------------------------------------------------------------------------------

bool matchGlyph(const GlyphInfo& g, unsigned value, Table) { return g.codepoint == value; }
bool matchClass(const GlyphInfo& g, unsigned value, Table classDef) { return classOf(classDef, g.codepoint) == value; }
bool matchCoverage(const GlyphInfo& g, unsigned offset, Table base) {
  return offset && coverageIndex(base.sub(offset), g.codepoint) != kNotCovered;
}

void SkippingIterator::init(ApplyContext* ctx, bool contextMatch) {
  c = ctx;
  end = c->buffer.len();
  matchFunc = nullptr;
  values = Table();
  valueAt = 0;
  lookupProps = c->lookupProps;
  // Ignore ZWNJ when matching GPOS, or matching GSUB context and asked to; ZWJ when matching context or asked to.
  ignoreZwnj = c->tableIndex == 1 || (contextMatch && c->autoZwnj);
  ignoreZwj = contextMatch || c->autoZwj;
  ignoreHidden = c->tableIndex == 1;  // hidden glyphs (CGJ) are skipped in GPOS only
  mask = contextMatch ? ~0u : c->lookupMask;
  perSyllable = c->tableIndex == 0 && c->perSyllable;
  syllable = 0;
}

void SkippingIterator::reset(unsigned start) {
  idx = start;
  end = c->buffer.len();
  uint8_t s = start == c->buffer.idx && c->buffer.idx < c->buffer.len() ? c->buffer.cur().syllable : 0;
  syllable = perSyllable ? s : 0;
}

SkippingIterator::Skip SkippingIterator::maySkip(const GlyphInfo& g) const {
  if (!c->checkGlyphProperty(g, lookupProps)) return kSkipYes;
  if (isDefaultIgnorable(g) && (ignoreZwnj || !isZwnj(g)) && (ignoreZwj || !isZwj(g)) && (ignoreHidden || !isHidden(g)))
    return kSkipMaybe;
  return kSkipNo;
}

SkippingIterator::Result SkippingIterator::match(const GlyphInfo& g) const {
  Skip skip = maySkip(g);
  if (skip == kSkipYes) return kSkip;
  // matcher_t::may_match: MATCH_NO, MATCH_YES or MATCH_MAYBE (no match function).
  int may;
  if (!(g.mask & mask) || (syllable && syllable != g.syllable)) may = 0;
  else if (matchFunc) may = matchFunc(g, values.u16(valueAt), matchData) ? 1 : 0;
  else may = 2;
  if (may == 1 || (may == 2 && skip == kSkipNo)) return kMatch;
  if (skip == kSkipNo) return kNotMatch;
  return kSkip;
}

bool SkippingIterator::next(unsigned* unsafeTo) {
  while (idx + 1 < end) {
    ++idx;
    switch (match(c->buffer.info[idx])) {
      case kMatch:
        valueAt += 2;
        return true;
      case kNotMatch:
        if (unsafeTo) *unsafeTo = idx + 1;
        return false;
      case kSkip:
        continue;
    }
  }
  if (unsafeTo) *unsafeTo = end;
  return false;
}

bool SkippingIterator::prev(unsigned* unsafeFrom) {
  while (idx > 0) {
    --idx;
    switch (match(c->buffer.backtrack(idx))) {
      case kMatch:
        valueAt += 2;
        return true;
      case kNotMatch:
        if (unsafeFrom) *unsafeFrom = std::max(1u, idx) - 1u;
        return false;
      case kSkip:
        continue;
    }
  }
  if (unsafeFrom) *unsafeFrom = 0;
  return false;
}

// --- Apply context ----------------------------------------------------------------------------------------

ApplyContext::ApplyContext(unsigned t, const Face& f, const FontScale& fs, Buffer& b)
    : tableIndex(t), face(f), font(fs), buffer(b), table(t ? f.gpos : f.gsub), direction(b.direction) {
  hasGlyphClasses = f.gdef.hasGlyphClasses();
  initIters();
}

bool ApplyContext::checkGlyphProperty(const GlyphInfo& g, unsigned matchProps) const {
  unsigned props = g.glyphProps;
  // Not covered when, for example, the glyph is a ligature and the lookup ignores ligatures.
  if (props & matchProps & kIgnoreFlags) return false;
  if (props & kPropsMark) {
    // The high half of matchProps holds the mark filtering set; the second byte the mark attachment type.
    if (matchProps & kUseMarkFilteringSet) return face.gdef.markSetCovers(matchProps >> 16, g.codepoint);
    if (matchProps & kMarkAttachmentType) return (matchProps & kMarkAttachmentType) == (props & kMarkAttachmentType);
  }
  return true;
}

bool ApplyContext::recurse(unsigned subLookupIndex) {
  if (nestingLevelLeft == 0 || buffer.maxOps-- <= 0) return false;
  --nestingLevelLeft;
  // SubstLookup/PosLookup::dispatch_recurse_func: the nested lookup runs with its own props, the outer mask.
  unsigned savedProps = lookupProps, savedIndex = lookupIndex;
  lookupIndex = subLookupIndex;
  setLookupProps(lookupPropsOf(table.lookup(subLookupIndex)));
  bool ret = applyLookupAt(*this, subLookupIndex);
  lookupIndex = savedIndex;
  setLookupProps(savedProps);
  ++nestingLevelLeft;
  return ret;
}

uint32_t ApplyContext::randomNumber() {
  // minstd_rand, with HarfBuzz's 32-bit arithmetic.
  randomState = randomState * 48271u % 2147483647u;
  return randomState;
}

void ApplyContext::setGlyphClass(uint32_t glyph, unsigned classGuess, bool ligature, bool component) {
  GlyphInfo& cur = buffer.cur();
  unsigned props = cur.glyphProps | kPropsSubstituted;
  if (ligature) {
    // Uniscribe forgives a multiplication followed by ligation: only the last of the two counts.
    props |= kPropsLigated;
    props &= ~kPropsMultiplied;
  }
  if (component) props |= kPropsMultiplied;
  if (hasGlyphClasses) props = (props & kPropsPreserve) | face.gdef.glyphProps(glyph);
  else if (classGuess) props = (props & kPropsPreserve) | classGuess;
  cur.glyphProps = static_cast<uint16_t>(props);
}

unsigned lookupPropsOf(Table lookup) {
  unsigned flag = lookup.u16(2);
  if (flag & kUseMarkFilteringSet) flag |= static_cast<unsigned>(lookup.u16(6 + 2 * static_cast<size_t>(lookup.u16(4)))) << 16;
  return flag;
}

bool applyLookupAt(ApplyContext& c, unsigned index) {
  Table l = c.table.lookup(index);
  unsigned type = l.u16(0), count = l.u16(4);
  for (unsigned i = 0; i < count; ++i) {
    Table st = l.at16(6 + 2 * static_cast<size_t>(i));
    if (st.empty()) continue;
    if (c.tableIndex == 0 ? applyGsubSubtable(c, type, st) : applyGposSubtable(c, type, st)) return true;
  }
  return false;
}

// --- Input matching and ligation (hb-ot-layout-gsubgpos.hh) -----------------------------------------------

bool matchInput(ApplyContext& c, unsigned count, Table input, MatchFunc f, Table data, unsigned& endPosition,
                unsigned* positions, unsigned* totalComponentCount) {
  if (count > kMaxContextLength) return false;
  Buffer& b = c.buffer;
  SkippingIterator& it = c.iterInput;
  it.reset(b.idx);
  it.setMatch(f, data, input);
  // Ligatures cannot be formed across glyphs attached to different components of previous ligatures, unless
  // the marks belong to the ligature itself or the base ligature is skipped by mark filtering (HarfBuzz #545).
  unsigned total = 0;
  unsigned firstLigId = ligId(b.cur()), firstLigComp = ligComp(b.cur());
  enum { kNotChecked, kMayNotSkip, kMaySkip } ligbase = kNotChecked;
  for (unsigned i = 1; i < count; ++i) {
    unsigned unsafeTo;
    if (!it.next(&unsafeTo)) {
      endPosition = unsafeTo;
      return false;
    }
    positions[i] = it.idx;
    const GlyphInfo& g = b.info[it.idx];
    unsigned thisLigId = ligId(g), thisLigComp = ligComp(g);
    if (firstLigId && firstLigComp) {
      if (firstLigId != thisLigId || firstLigComp != thisLigComp) {
        if (ligbase == kNotChecked) {
          bool found = false;
          unsigned j = b.backtrackLen();
          while (j && ligId(b.backtrack(j - 1)) == firstLigId) {
            if (ligComp(b.backtrack(j - 1)) == 0) {
              --j;
              found = true;
              break;
            }
            --j;
          }
          ligbase = found && it.maySkip(b.backtrack(j)) == SkippingIterator::kSkipYes ? kMaySkip : kMayNotSkip;
        }
        if (ligbase == kMayNotSkip) return false;
      }
    } else if (thisLigId && thisLigComp && thisLigId != firstLigId) {
      // Not attached to a previous component: later components may only be attached to the first one.
      return false;
    }
    total += ligNumComps(g);
  }
  endPosition = it.idx + 1;
  if (totalComponentCount) *totalComponentCount = total + ligNumComps(b.cur());
  positions[0] = b.idx;
  return true;
}

void ligateInput(ApplyContext& c, unsigned count, const unsigned* positions, unsigned matchEnd, uint32_t ligGlyph,
                 unsigned totalComponentCount) {
  Buffer& b = c.buffer;
  b.mergeClusters(b.idx, matchEnd);
  // A base and marks ligating stay a base; all-mark ligatures keep their ligature id; anything else is a new
  // ligature whose marks are renumbered onto the new components.
  bool isBaseLigature = isBaseGlyph(b.info[positions[0]]);
  bool isMarkLigature = isMark(b.info[positions[0]]);
  for (unsigned i = 1; i < count; ++i)
    if (!isMark(b.info[positions[i]])) {
      isBaseLigature = isMarkLigature = false;
      break;
    }
  bool isLig = !isBaseLigature && !isMarkLigature;
  unsigned klass = isLig ? kPropsLigature : 0;
  unsigned id = isLig ? b.allocateLigId() : 0;
  unsigned lastLigId = ligId(b.cur());
  unsigned lastNumComponents = ligNumComps(b.cur());
  unsigned componentsSoFar = lastNumComponents;
  if (isLig) {
    setLigPropsForLigature(b.cur(), id, totalComponentCount);
    if (b.cur().generalCategory == static_cast<uint8_t>(unicode::GeneralCategory::Mn))
      b.cur().generalCategory = static_cast<uint8_t>(unicode::GeneralCategory::Lo);
  }
  c.replaceGlyphWithLigature(ligGlyph, klass);
  for (unsigned i = 1; i < count; ++i) {
    while (b.idx < positions[i] && b.successful && b.idx < b.len()) {
      if (isLig) {
        unsigned thisComp = ligComp(b.cur());
        if (!thisComp) thisComp = lastNumComponents;
        unsigned newComp = componentsSoFar - lastNumComponents + std::min(thisComp, lastNumComponents);
        setLigPropsForMark(b.cur(), id, newComp);
      }
      b.nextGlyph();
    }
    if (b.idx >= b.len()) break;
    lastLigId = ligId(b.cur());
    lastNumComponents = ligNumComps(b.cur());
    componentsSoFar += lastNumComponents;
    b.skipGlyph();  // the component itself is consumed by the ligature
  }
  if (!isMarkLigature && lastLigId) {
    // Re-adjust components of marks following the ligature.
    for (unsigned i = b.idx; i < b.len(); ++i) {
      if (lastLigId != ligId(b.info[i])) break;
      unsigned thisComp = ligComp(b.info[i]);
      if (!thisComp) break;
      setLigPropsForMark(b.info[i], id, componentsSoFar - lastNumComponents + std::min(thisComp, lastNumComponents));
    }
  }
}

bool matchBacktrack(ApplyContext& c, unsigned count, Table backtrack, MatchFunc f, Table data, unsigned& matchStart) {
  SkippingIterator& it = c.iterContext;
  it.reset(c.buffer.backtrackLen());
  it.setMatch(f, data, backtrack);
  for (unsigned i = 0; i < count; ++i) {
    unsigned unsafeFrom;
    if (!it.prev(&unsafeFrom)) {
      matchStart = unsafeFrom;
      return false;
    }
  }
  matchStart = it.idx;
  return true;
}

bool matchLookahead(ApplyContext& c, unsigned count, Table lookahead, MatchFunc f, Table data, unsigned start,
                    unsigned& endIndex) {
  SkippingIterator& it = c.iterContext;
  it.reset(start - 1);
  it.setMatch(f, data, lookahead);
  for (unsigned i = 0; i < count; ++i) {
    unsigned unsafeTo;
    if (!it.next(&unsafeTo)) {
      endIndex = unsafeTo;
      return false;
    }
  }
  endIndex = it.idx + 1;
  return true;
}

namespace {

// apply_lookup: runs the SequenceLookupRecords at their matched positions, tracking how nested lookups change
// the buffer length (positions are output-buffer indices while GSUB has an output buffer).
void applyNestedLookups(ApplyContext& c, std::vector<unsigned>& positions, Table records, unsigned recordCount,
                        unsigned matchEnd) {
  Buffer& b = c.buffer;
  unsigned count = static_cast<unsigned>(positions.size());
  int end;
  {
    unsigned bl = b.backtrackLen();
    end = static_cast<int>(bl + matchEnd - b.idx);
    int delta = static_cast<int>(bl) - static_cast<int>(b.idx);
    for (unsigned& p : positions) p = static_cast<unsigned>(static_cast<int>(p) + delta);
  }
  for (unsigned r = 0; r < recordCount && b.successful; ++r) {
    unsigned idx = records.u16(4 * static_cast<size_t>(r));
    unsigned lookup = records.u16(4 * static_cast<size_t>(r) + 2);
    if (idx >= count) continue;
    unsigned origLen = b.backtrackLen() + b.lookaheadLen();
    // Earlier nested lookups may have deleted many entries.
    if (positions[idx] >= origLen) continue;
    if (!b.moveTo(positions[idx])) break;
    if (b.maxOps <= 0) break;
    if (!c.recurse(lookup)) continue;
    unsigned newLen = b.backtrackLen() + b.lookaheadLen();
    int delta = static_cast<int>(newLen) - static_cast<int>(origLen);
    if (!delta) continue;
    // Assume growth happened right after the current position and shrinkage removed the following positions.
    end += delta;
    if (end < static_cast<int>(positions[idx])) {
      // Never rewind end before the current position (crbug.com/659496).
      delta += static_cast<int>(positions[idx]) - end;
      end = static_cast<int>(positions[idx]);
    }
    unsigned next = idx + 1;
    if (delta > 0) {
      if (delta + count > kMaxContextLength) break;
    } else {
      delta = std::max(delta, static_cast<int>(next) - static_cast<int>(count));
      next = static_cast<unsigned>(static_cast<int>(next) - delta);
    }
    // Shift the positions after `next` by delta, filling the gap with consecutive positions.
    std::vector<unsigned> shifted(static_cast<size_t>(static_cast<int>(count) + delta));
    for (unsigned j = 0; j < std::min(next, count) && j < shifted.size(); ++j) shifted[j] = positions[j];
    for (unsigned j = next; j < count; ++j) {
      int to = static_cast<int>(j) + delta;
      if (to >= 0 && static_cast<size_t>(to) < shifted.size()) shifted[static_cast<size_t>(to)] = positions[j];
    }
    next = static_cast<unsigned>(static_cast<int>(next) + delta);
    count = static_cast<unsigned>(static_cast<int>(count) + delta);
    positions.swap(shifted);
    for (unsigned j = idx + 1; j < next && j < count; ++j) positions[j] = positions[j - 1] + 1;
    for (; next < count; ++next) positions[next] = static_cast<unsigned>(static_cast<int>(positions[next]) + delta);
  }
  b.moveTo(static_cast<unsigned>(std::max(end, 0)));
}

bool contextApply(ApplyContext& c, unsigned inputCount, Table input, unsigned lookupCount, Table records, MatchFunc f,
                  Table data) {
  if (inputCount > kMaxContextLength || inputCount == 0) return false;
  Buffer& b = c.buffer;
  std::vector<unsigned> positions(inputCount);
  unsigned matchEnd = 0;
  if (matchInput(c, inputCount, input, f, data, matchEnd, positions.data())) {
    b.unsafeToBreak(b.idx, matchEnd);
    applyNestedLookups(c, positions, records, lookupCount, matchEnd);
    return true;
  }
  b.unsafeToConcat(b.idx, matchEnd);
  return false;
}

bool chainContextApply(ApplyContext& c, unsigned backtrackCount, Table backtrack, unsigned inputCount, Table input,
                       unsigned lookaheadCount, Table lookahead, unsigned lookupCount, Table records,
                       const MatchFunc f[3], const Table data[3]) {
  if (inputCount > kMaxContextLength || inputCount == 0) return false;
  Buffer& b = c.buffer;
  std::vector<unsigned> positions(inputCount);
  unsigned startIndex = b.backtrackLen(), endIndex = b.idx, matchEnd = 0;
  if (!matchInput(c, inputCount, input, f[1], data[1], matchEnd, positions.data())) {
    b.unsafeToConcat(b.idx, matchEnd);
    return false;
  }
  endIndex = matchEnd;
  if (!matchLookahead(c, lookaheadCount, lookahead, f[2], data[2], matchEnd, endIndex)) {
    b.unsafeToConcat(b.idx, endIndex);
    return false;
  }
  if (!matchBacktrack(c, backtrackCount, backtrack, f[0], data[0], startIndex)) {
    b.unsafeToConcatFromOutbuffer(startIndex, endIndex);
    return false;
  }
  b.unsafeToBreakFromOutbuffer(startIndex, endIndex);
  applyNestedLookups(c, positions, records, lookupCount, matchEnd);
  return true;
}

// A Rule / ClassSeqRule: glyphCount, seqLookupCount, inputSequence[glyphCount - 1], seqLookupRecords.
bool applyRule(ApplyContext& c, Table rule, MatchFunc f, Table data) {
  unsigned inputCount = rule.u16(0), lookupCount = rule.u16(2);
  if (!inputCount) return false;
  return contextApply(c, inputCount, rule.sub(4), lookupCount, rule.sub(4 + 2 * static_cast<size_t>(inputCount - 1)), f, data);
}

bool applyRuleSet(ApplyContext& c, Table set, MatchFunc f, Table data) {
  unsigned n = set.u16(0);
  for (unsigned i = 0; i < n; ++i)
    if (applyRule(c, set.at16(2 + 2 * static_cast<size_t>(i)), f, data)) return true;
  return false;
}

// A ChainRule: backtrackCount, backtrack[], inputCount, input[inputCount - 1], lookaheadCount, lookahead[],
// seqLookupCount, seqLookupRecords.
bool applyChainRule(ApplyContext& c, Table rule, const MatchFunc f[3], const Table data[3]) {
  size_t at = 0;
  unsigned backtrackCount = rule.u16(at);
  Table backtrack = rule.sub(at + 2);
  at += 2 + 2 * static_cast<size_t>(backtrackCount);
  unsigned inputCount = rule.u16(at);
  if (!inputCount) return false;
  Table input = rule.sub(at + 2);
  at += 2 + 2 * static_cast<size_t>(inputCount - 1);
  unsigned lookaheadCount = rule.u16(at);
  Table lookahead = rule.sub(at + 2);
  at += 2 + 2 * static_cast<size_t>(lookaheadCount);
  unsigned lookupCount = rule.u16(at);
  return chainContextApply(c, backtrackCount, backtrack, inputCount, input, lookaheadCount, lookahead, lookupCount,
                           rule.sub(at + 2), f, data);
}

bool applyChainRuleSet(ApplyContext& c, Table set, const MatchFunc f[3], const Table data[3]) {
  unsigned n = set.u16(0);
  for (unsigned i = 0; i < n; ++i)
    if (applyChainRule(c, set.at16(2 + 2 * static_cast<size_t>(i)), f, data)) return true;
  return false;
}

}  // namespace

bool applyContextSubtable(ApplyContext& c, Table st) {
  uint32_t glyph = c.buffer.cur().codepoint;
  switch (st.u16(0)) {
    case 1: {  // glyph-based: coverage, seqRuleSetCount, seqRuleSetOffsets
      unsigned index = coverageIndex(st.at16(2), glyph);
      if (index == kNotCovered) return false;
      Table set = index < st.u16(4) ? st.at16(6 + 2 * static_cast<size_t>(index)) : Table();
      return applyRuleSet(c, set, matchGlyph, Table());
    }
    case 2: {  // class-based: coverage, classDef, classSeqRuleSetCount, offsets
      if (coverageIndex(st.at16(2), glyph) == kNotCovered) return false;
      Table classDef = st.at16(4);
      unsigned klass = classOf(classDef, glyph);
      Table set = klass < st.u16(6) ? st.at16(8 + 2 * static_cast<size_t>(klass)) : Table();
      return applyRuleSet(c, set, matchClass, classDef);
    }
    case 3: {  // coverage-based: glyphCount, seqLookupCount, coverageOffsets[glyphCount], records
      unsigned count = st.u16(2), lookups = st.u16(4);
      if (!count || coverageIndex(st.at16(6), glyph) == kNotCovered) return false;
      return contextApply(c, count, st.sub(8), lookups, st.sub(6 + 2 * static_cast<size_t>(count)), matchCoverage, st);
    }
    default:
      return false;
  }
}

bool applyChainContextSubtable(ApplyContext& c, Table st) {
  uint32_t glyph = c.buffer.cur().codepoint;
  switch (st.u16(0)) {
    case 1: {
      unsigned index = coverageIndex(st.at16(2), glyph);
      if (index == kNotCovered) return false;
      Table set = index < st.u16(4) ? st.at16(6 + 2 * static_cast<size_t>(index)) : Table();
      const MatchFunc f[3] = {matchGlyph, matchGlyph, matchGlyph};
      const Table d[3];
      return applyChainRuleSet(c, set, f, d);
    }
    case 2: {  // coverage, backtrackClassDef, inputClassDef, lookaheadClassDef, setCount, offsets
      if (coverageIndex(st.at16(2), glyph) == kNotCovered) return false;
      Table input = st.at16(6);
      unsigned klass = classOf(input, glyph);
      Table set = klass < st.u16(10) ? st.at16(12 + 2 * static_cast<size_t>(klass)) : Table();
      const MatchFunc f[3] = {matchClass, matchClass, matchClass};
      const Table d[3] = {st.at16(4), input, st.at16(8)};
      return applyChainRuleSet(c, set, f, d);
    }
    case 3: {  // backtrack coverages, input coverages, lookahead coverages, records
      size_t at = 2;
      unsigned backtrackCount = st.u16(at);
      Table backtrack = st.sub(at + 2);
      at += 2 + 2 * static_cast<size_t>(backtrackCount);
      unsigned inputCount = st.u16(at);
      Table input = st.sub(at + 2);
      if (!inputCount || coverageIndex(st.sub(0).at16(at + 2), glyph) == kNotCovered) return false;
      at += 2 + 2 * static_cast<size_t>(inputCount);
      unsigned lookaheadCount = st.u16(at);
      Table lookahead = st.sub(at + 2);
      at += 2 + 2 * static_cast<size_t>(lookaheadCount);
      const MatchFunc f[3] = {matchCoverage, matchCoverage, matchCoverage};
      const Table d[3] = {st, st, st};
      return chainContextApply(c, backtrackCount, backtrack, inputCount, input.sub(2), lookaheadCount, lookahead,
                               st.u16(at), st.sub(at + 2), f, d);
    }
    default:
      return false;
  }
}

// --- GSUB subtables -----------------------------------------------------------------------------------------

namespace {

bool applySingle(ApplyContext& c, Table st) {
  uint32_t glyph = c.buffer.cur().codepoint;
  unsigned index = coverageIndex(st.at16(2), glyph);
  if (index == kNotCovered) return false;
  switch (st.u16(0)) {
    case 1:  // deltaGlyphID, modulo 65536
      c.replaceGlyph((glyph + static_cast<uint32_t>(st.i16(4))) & 0xFFFFu);
      return true;
    case 2:
      if (index >= st.u16(4)) return false;
      c.replaceGlyph(st.u16(6 + 2 * static_cast<size_t>(index)));
      return true;
    default:
      return false;
  }
}

bool applyMultiple(ApplyContext& c, Table st) {
  if (st.u16(0) != 1) return false;
  unsigned index = coverageIndex(st.at16(2), c.buffer.cur().codepoint);
  if (index == kNotCovered) return false;
  // An out-of-range Sequence reads as empty, like HarfBuzz's Null(Sequence).
  Table seq = index < st.u16(4) ? st.at16(6 + 2 * static_cast<size_t>(index)) : Table();
  unsigned count = seq.u16(0);
  if (count == 1) {  // in place, not a "multiplied" substitution
    c.replaceGlyph(seq.u16(2));
    return true;
  }
  if (count == 0) {  // disallowed by the spec, allowed by Uniscribe (HarfBuzz #253)
    c.buffer.deleteGlyph();
    return true;
  }
  Buffer& b = c.buffer;
  unsigned klass = isLigature(b.cur()) ? kPropsBaseGlyph : 0;
  unsigned id = ligId(b.cur());
  for (unsigned i = 0; i < count; ++i) {
    // Components of a glyph attached to a ligature keep that attachment (HarfBuzz #3069).
    if (!id) setLigPropsForMark(b.cur(), 0, i);
    c.outputGlyphForComponent(seq.u16(2 + 2 * static_cast<size_t>(i)), klass);
    if (!b.successful) return true;
  }
  b.skipGlyph();
  return true;
}

bool applyAlternate(ApplyContext& c, Table st) {
  if (st.u16(0) != 1) return false;
  unsigned index = coverageIndex(st.at16(2), c.buffer.cur().codepoint);
  if (index == kNotCovered) return false;
  Table set = index < st.u16(4) ? st.at16(6 + 2 * static_cast<size_t>(index)) : Table();
  unsigned count = set.u16(0);
  if (!count) return false;
  // The feature value selects the alternate (1-based); `rand` at its maximum value picks one at random.
  uint32_t lookupMask = c.lookupMask;
  unsigned shift = lookupMask ? static_cast<unsigned>(__builtin_ctz(lookupMask)) : 0;
  unsigned alt = (lookupMask & c.buffer.cur().mask) >> shift;
  if (alt == kMapMaxValue && c.random) {
    c.buffer.unsafeToBreakAll();
    alt = c.randomNumber() % count + 1;
  }
  if (alt > count || alt == 0) return false;
  c.replaceGlyph(set.u16(2 + 2 * static_cast<size_t>(alt - 1)));
  return true;
}

bool applyLigature(ApplyContext& c, Table st) {
  if (st.u16(0) != 1) return false;
  Buffer& b = c.buffer;
  unsigned index = coverageIndex(st.at16(2), b.cur().codepoint);
  if (index == kNotCovered) return false;
  Table set = index < st.u16(4) ? st.at16(6 + 2 * static_cast<size_t>(index)) : Table();
  unsigned n = set.u16(0);
  for (unsigned i = 0; i < n; ++i) {
    Table lig = set.at16(2 + 2 * static_cast<size_t>(i));
    unsigned count = lig.u16(2);  // componentCount, including the first glyph
    if (!count) continue;
    if (count == 1) {  // in place, not a "ligated" substitution
      c.replaceGlyph(lig.u16(0));
      return true;
    }
    if (count > kMaxContextLength) continue;
    unsigned positions[kMaxContextLength];
    unsigned matchEnd = 0, total = 0;
    if (!matchInput(c, count, lig.sub(4), matchGlyph, Table(), matchEnd, positions, &total)) {
      b.unsafeToConcat(b.idx, matchEnd);
      continue;
    }
    ligateInput(c, count, positions, matchEnd, lig.u16(0), total);
    return true;
  }
  return false;
}

bool applyReverseChainSingle(ApplyContext& c, Table st) {
  if (st.u16(0) != 1) return false;
  Buffer& b = c.buffer;
  unsigned index = coverageIndex(st.at16(2), b.cur().codepoint);
  if (index == kNotCovered) return false;
  if (c.nestingLevelLeft != kMaxNestingLevel) return false;  // no chaining to this type
  size_t at = 4;
  unsigned backtrackCount = st.u16(at);
  Table backtrack = st.sub(at + 2);
  at += 2 + 2 * static_cast<size_t>(backtrackCount);
  unsigned lookaheadCount = st.u16(at);
  Table lookahead = st.sub(at + 2);
  at += 2 + 2 * static_cast<size_t>(lookaheadCount);
  if (index >= st.u16(at)) return false;
  uint32_t substitute = st.u16(at + 2 + 2 * static_cast<size_t>(index));
  unsigned start = 0, end = 0;
  if (matchBacktrack(c, backtrackCount, backtrack, matchCoverage, st, start) &&
      matchLookahead(c, lookaheadCount, lookahead, matchCoverage, st, b.idx + 1, end)) {
    b.unsafeToBreakFromOutbuffer(start, end);
    c.replaceGlyphInplace(substitute);
    // buffer.idx is not decremented here: the reverse driver does it.
    return true;
  }
  b.unsafeToConcatFromOutbuffer(start, end);
  return false;
}

}  // namespace

bool applyGsubSubtable(ApplyContext& c, unsigned type, Table st) {
  switch (type) {
    case 1: return applySingle(c, st);
    case 2: return applyMultiple(c, st);
    case 3: return applyAlternate(c, st);
    case 4: return applyLigature(c, st);
    case 5: return applyContextSubtable(c, st);
    case 6: return applyChainContextSubtable(c, st);
    case 7: {  // extension: format 1, extensionLookupType, Offset32 extension
      unsigned ext = st.u16(2);
      if (st.u16(0) != 1 || ext == 7) return false;
      return applyGsubSubtable(c, ext, st.at32(4));
    }
    case 8: return applyReverseChainSingle(c, st);
    default: return false;
  }
}

// --- Driver (hb-ot-layout.cc apply_string, hb-ot-map.cc hb_ot_map_t::apply) --------------------------------

namespace {

bool isReverseLookup(unsigned table, Table lookup) {
  if (table != 0) return false;
  unsigned type = lookup.u16(0);
  if (type == 7) {
    Table st = lookup.at16(6);
    if (st.u16(0) == 1) type = st.u16(2);
  }
  return type == 8;
}

void applyString(ApplyContext& c, unsigned lookupIndex) {
  Buffer& b = c.buffer;
  Table lookup = c.table.lookup(lookupIndex);
  if (!b.len() || !c.lookupMask || lookup.empty()) return;
  c.setLookupProps(lookupPropsOf(lookup));
  auto applicable = [&](const GlyphInfo& g) { return (g.mask & c.lookupMask) && c.checkGlyphProperty(g, c.lookupProps); };
  if (!isReverseLookup(c.tableIndex, lookup)) {
    if (c.tableIndex == 0) b.clearOutput();
    b.idx = 0;
    while (b.idx < b.len() && b.successful) {
      unsigned before = b.idx;
      size_t outBefore = b.out.size();
      bool applied = applicable(b.cur()) && applyLookupAt(c, lookupIndex);
      // A subtable that claims success without consuming anything would loop forever on hostile data.
      if (applied && b.idx == before && b.out.size() == outBefore) applied = false;
      if (!applied) b.nextGlyph();
    }
    if (c.tableIndex == 0) b.sync();
  } else {
    // In-place backward substitution; the reverse lookup does not advance the cursor itself.
    for (int i = static_cast<int>(b.len()) - 1; i >= 0; --i) {
      b.idx = static_cast<unsigned>(i);
      if (applicable(b.cur())) applyLookupAt(c, lookupIndex);
    }
    b.idx = 0;
  }
}

}  // namespace

void applyLayout(unsigned table, const Plan& plan, const FontScale& font, Buffer& buffer) {
  ApplyContext c(table, *plan.face, font, buffer);
  if (!c.table.valid()) return;
  size_t i = 0;
  const std::vector<Map::LookupMap>& lookups = plan.map.lookups[table];
  for (const Map::StageMap& stage : plan.map.stages[table]) {
    for (; i < stage.lastLookup && i < lookups.size(); ++i) {
      const Map::LookupMap& l = lookups[i];
      c.lookupIndex = l.index;
      c.autoZwj = l.autoZwj;
      c.autoZwnj = l.autoZwnj;
      c.random = l.random;
      c.perSyllable = l.perSyllable;
      c.setLookupMask(l.mask);
      applyString(c, l.index);
    }
    if (stage.pause) stage.pause(plan, font, buffer);
  }
}

void applyLookupForTesting(unsigned table, const Face& face, const FontScale& font, Buffer& buffer, unsigned lookupIndex,
                           uint32_t mask) {
  ApplyContext c(table, face, font, buffer);
  c.lookupIndex = lookupIndex;
  c.setLookupMask(mask);
  applyString(c, lookupIndex);
}

}  // namespace web::fonts::ot
