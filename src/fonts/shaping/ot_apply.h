// Owner: shaping-ot. The lookup application context shared by GSUB (ot_gsub.cpp) and GPOS (ot_gpos.cpp):
// HarfBuzz's hb_ot_apply_context_t with its matcher and skipping iterators (hb-ot-layout-gsubgpos.hh), the
// (chained) contextual matching and nested-lookup machinery (OpenType "GSUB" §LookupType 5/6 and "GPOS"
// §LookupType 7/8, shared Common Table Formats §Sequence Context / Chained Sequence Context).
#pragma once

#include "fonts/shaping/ot_layout.h"

namespace web::fonts::ot {

struct ApplyContext;
// Matches a glyph against one element of a context array: a glyph id, a class value or a Coverage offset.
using MatchFunc = bool (*)(const GlyphInfo& g, unsigned value, Table data);
bool matchGlyph(const GlyphInfo& g, unsigned value, Table data);
bool matchClass(const GlyphInfo& g, unsigned value, Table classDef);
bool matchCoverage(const GlyphInfo& g, unsigned offset, Table base);

// hb_ot_apply_context_t::skipping_iterator_t with its matcher_t.
struct SkippingIterator {
  ApplyContext* c = nullptr;
  unsigned idx = 0, end = 0;
  bool ignoreZwnj = false, ignoreZwj = false, ignoreHidden = false, perSyllable = false;
  unsigned lookupProps = 0;
  uint32_t mask = 0;
  uint8_t syllable = 0;
  MatchFunc matchFunc = nullptr;
  Table matchData;
  Table values;  // HBUINT16 values matched in turn (glyph ids, classes or coverage offsets)
  size_t valueAt = 0;

  enum Skip { kSkipNo, kSkipYes, kSkipMaybe };
  enum Result { kMatch, kNotMatch, kSkip };

  void init(ApplyContext* ctx, bool contextMatch);
  void setMatch(MatchFunc f, Table data, Table v) {
    matchFunc = f;
    matchData = data;
    values = v;
    valueAt = 0;
  }
  void reset(unsigned start);
  void resetFast(unsigned start) { idx = start; }
  Skip maySkip(const GlyphInfo& g) const;
  Result match(const GlyphInfo& g) const;
  bool next(unsigned* unsafeTo = nullptr);
  bool prev(unsigned* unsafeFrom = nullptr);
};

struct ApplyContext {
  ApplyContext(unsigned tableIndex, const Face& face, const FontScale& font, Buffer& buffer);

  unsigned tableIndex;  // 0 GSUB, 1 GPOS
  const Face& face;
  const FontScale& font;
  Buffer& buffer;
  const LayoutTable& table;
  Direction direction;
  uint32_t lookupMask = 1;
  unsigned lookupProps = 0, lookupIndex = 0;
  bool autoZwnj = true, autoZwj = true, perSyllable = false, random = false;
  uint32_t randomState = 1;
  unsigned nestingLevelLeft = kMaxNestingLevel;
  int lastBase = -1;
  unsigned lastBaseUntil = 0;
  bool hasGlyphClasses = false;
  SkippingIterator iterInput, iterContext;

  void initIters() {
    iterInput.init(this, false);
    iterContext.init(this, true);
  }
  void setLookupMask(uint32_t m) {
    lookupMask = m;
    lastBase = -1;
    lastBaseUntil = 0;
    initIters();
  }
  void setLookupProps(unsigned p) {
    lookupProps = p;
    initIters();
  }
  bool checkGlyphProperty(const GlyphInfo& g, unsigned matchProps) const;
  bool recurse(unsigned subLookupIndex);
  uint32_t randomNumber();

  // Glyph class bookkeeping of substitutions (_set_glyph_class and friends).
  void setGlyphClass(uint32_t glyph, unsigned classGuess = 0, bool ligature = false, bool component = false);
  void replaceGlyph(uint32_t g) {
    setGlyphClass(g);
    buffer.replaceGlyph(g);
  }
  void replaceGlyphInplace(uint32_t g) {
    setGlyphClass(g);
    buffer.cur().codepoint = g;
  }
  void replaceGlyphWithLigature(uint32_t g, unsigned classGuess) {
    setGlyphClass(g, classGuess, true);
    buffer.replaceGlyph(g);
  }
  void outputGlyphForComponent(uint32_t g, unsigned classGuess) {
    setGlyphClass(g, classGuess, false, true);
    buffer.outputGlyph(g);
  }
};

// The props a lookup applies with: LookupFlag, plus the mark filtering set in the high half.
unsigned lookupPropsOf(Table lookup);
// Applies the subtables of lookup `index` of the context's table at the current position: the first that
// applies wins (SubstLookup/PosLookup dispatch).
bool applyLookupAt(ApplyContext& c, unsigned index);
bool applyGsubSubtable(ApplyContext& c, unsigned type, Table subtable);
bool applyGposSubtable(ApplyContext& c, unsigned type, Table subtable);
// Sequence context (GSUB 5 / GPOS 7) and chained sequence context (GSUB 6 / GPOS 8), formats 1-3.
bool applyContextSubtable(ApplyContext& c, Table subtable);
bool applyChainContextSubtable(ApplyContext& c, Table subtable);

// match_input: matches `count` - 1 further input values after the current glyph; fills `positions` (count
// entries, the first is buffer.idx) and the end of the match.
bool matchInput(ApplyContext& c, unsigned count, Table input, MatchFunc f, Table data, unsigned& endPosition,
                unsigned* positions, unsigned* totalComponentCount = nullptr);
// ligate_input: replaces the matched glyphs by `ligGlyph`, maintaining ligature ids and mark components.
void ligateInput(ApplyContext& c, unsigned count, const unsigned* positions, unsigned matchEnd, uint32_t ligGlyph,
                 unsigned totalComponentCount);
bool matchBacktrack(ApplyContext& c, unsigned count, Table backtrack, MatchFunc f, Table data, unsigned& matchStart);
bool matchLookahead(ApplyContext& c, unsigned count, Table lookahead, MatchFunc f, Table data, unsigned start,
                    unsigned& endIndex);

}  // namespace web::fonts::ot
