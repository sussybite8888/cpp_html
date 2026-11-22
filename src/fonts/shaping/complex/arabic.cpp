// Owner: shaping-complex. The Arabic shaper (Arabic and Syriac; the joining is shared with the USE scripts that
// join: N'Ko, Mongolian, Phags-pa, Adlam, Manichaean, ...): HarfBuzz hb-ot-shaper-arabic.cc and
// hb-ot-shaper-arabic-fallback.hh.
//
// Specs: Microsoft "Developing OpenType Fonts for Arabic Script" (feature order: ccmp, locl, isol, fina, medi,
// init, rlig, calt, liga, mset; the joining state machine over Unicode joining types, The Unicode Standard
// §9.2 "Arabic Cursive Joining" and ArabicShaping.txt), "Developing OpenType Fonts for Syriac Script"
// (fin2, fin3, med2 for Alaph and Dalath/Rish; stch), UAX #53 (Arabic mark rendering: modifier combining
// marks reordered first).
#include <algorithm>
#include <mutex>

#include "fonts/shaping/complex/complex_data.h"
#include "fonts/shaping/complex/complex_internal.h"
#include "fonts/shaping/ot_apply.h"
#include "unicode/properties.h"

namespace web::fonts::complex {

namespace {

// Joining actions, in the order of kArabicFeatures; the auxiliary byte also records stch tiles.
enum Action : uint8_t { kIsol, kFina, kFin2, kFin3, kMedi, kMed2, kInit, kNone, kStchFixed, kStchRepeating };
constexpr unsigned kArabicFeatureCount = kNone;
constexpr uint32_t kArabicFeatures[kArabicFeatureCount] = {
    makeTag('i', 's', 'o', 'l'), makeTag('f', 'i', 'n', 'a'), makeTag('f', 'i', 'n', '2'), makeTag('f', 'i', 'n', '3'),
    makeTag('m', 'e', 'd', 'i'), makeTag('m', 'e', 'd', '2'), makeTag('i', 'n', 'i', 't')};
bool isSyriacFeature(uint32_t tag) {
  uint8_t last = static_cast<uint8_t>(tag);
  return last == '2' || last == '3';
}

// The joining state machine (hb-ot-shaper-arabic.cc arabic_state_table): {prev action, current action, next}.
struct Entry {
  uint8_t prev, cur, next;
};
// Columns: joining type U, L, R, D, group ALAPH, group DALATH RISH.
constexpr Entry kStates[7][6] = {
    // 0: prev was U, not willing to join.
    {{kNone, kNone, 0}, {kNone, kIsol, 2}, {kNone, kIsol, 1}, {kNone, kIsol, 2}, {kNone, kIsol, 1}, {kNone, kIsol, 6}},
    // 1: prev was R or ISOL/ALAPH, not willing to join.
    {{kNone, kNone, 0}, {kNone, kIsol, 2}, {kNone, kIsol, 1}, {kNone, kIsol, 2}, {kNone, kFin2, 5}, {kNone, kIsol, 6}},
    // 2: prev was D/L in ISOL form, willing to join.
    {{kNone, kNone, 0}, {kNone, kIsol, 2}, {kInit, kFina, 1}, {kInit, kFina, 3}, {kInit, kFina, 4}, {kInit, kFina, 6}},
    // 3: prev was D in FINA form, willing to join.
    {{kNone, kNone, 0}, {kNone, kIsol, 2}, {kMedi, kFina, 1}, {kMedi, kFina, 3}, {kMedi, kFina, 4}, {kMedi, kFina, 6}},
    // 4: prev was FINA ALAPH, not willing to join.
    {{kNone, kNone, 0}, {kNone, kIsol, 2}, {kMed2, kIsol, 1}, {kMed2, kIsol, 2}, {kMed2, kFin2, 5}, {kMed2, kIsol, 6}},
    // 5: prev was FIN2/FIN3 ALAPH, not willing to join.
    {{kNone, kNone, 0}, {kNone, kIsol, 2}, {kIsol, kIsol, 1}, {kIsol, kIsol, 2}, {kIsol, kFin2, 5}, {kIsol, kIsol, 6}},
    // 6: prev was DALATH/RISH, not willing to join.
    {{kNone, kNone, 0}, {kNone, kIsol, 2}, {kNone, kIsol, 1}, {kNone, kIsol, 2}, {kNone, kFin3, 5}, {kNone, kIsol, 6}},
};

uint8_t gcOf(uint32_t u) { return static_cast<uint8_t>(unicode::generalCategory(u)); }

// The fallback plan: GSUB lookups synthesized from the presentation forms the font maps (Arabic script fonts
// without the OpenType features, hb-ot-shaper-arabic-fallback.hh).
struct FallbackLookup {
  uint32_t mask = 0;
  unsigned type = 0;  // 1 single, 4 ligature
  unsigned flags = 0;
  std::vector<uint8_t> bytes;
};

struct ArabicData {
  uint32_t masks[kArabicFeatureCount + 1] = {};
  bool doFallback = false, hasStch = false;
  mutable std::once_flag fallbackOnce;
  mutable std::vector<FallbackLookup> fallback;
};

void put16(std::vector<uint8_t>& v, size_t at, uint32_t x) {
  if (v.size() < at + 2) v.resize(at + 2);
  v[at] = static_cast<uint8_t>(x >> 8);
  v[at + 1] = static_cast<uint8_t>(x);
}

// Coverage format 1 over sorted glyphs, appended at the end of `v`; returns its offset.
size_t appendCoverage(std::vector<uint8_t>& v, const std::vector<uint32_t>& glyphs) {
  size_t at = v.size();
  put16(v, at, 1);
  put16(v, at + 2, static_cast<uint32_t>(glyphs.size()));
  for (size_t i = 0; i < glyphs.size(); ++i) put16(v, at + 4 + 2 * i, glyphs[i]);
  return at;
}

// SingleSubstFormat2 for presentation-form column `column` (init, medi, fina, isol) of the shaping table.
bool synthesizeSingle(const FontScale& font, unsigned column, FallbackLookup& out) {
  std::vector<std::pair<uint32_t, uint32_t>> pairs;
  for (uint32_t u = complex_data::kShapingTableFirst; u <= complex_data::kShapingTableLast; ++u) {
    uint32_t s = complex_data::kShapingTable[4 * (u - complex_data::kShapingTableFirst) + column], ug = 0, sg = 0;
    if (!s || !font.nominalGlyph(u, ug) || !font.nominalGlyph(s, sg) || ug == sg || ug > 0xFFFF || sg > 0xFFFF) continue;
    pairs.push_back({ug, sg});
  }
  std::stable_sort(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  pairs.erase(std::unique(pairs.begin(), pairs.end(), [](const auto& a, const auto& b) { return a.first == b.first; }), pairs.end());
  if (pairs.empty()) return false;
  std::vector<uint8_t>& v = out.bytes;
  size_t n = pairs.size();
  put16(v, 0, 2);
  put16(v, 4, static_cast<uint32_t>(n));
  for (size_t i = 0; i < n; ++i) put16(v, 6 + 2 * i, pairs[i].second);
  std::vector<uint32_t> glyphs;
  for (const auto& p : pairs) glyphs.push_back(p.first);
  put16(v, 2, static_cast<uint32_t>(appendCoverage(v, glyphs)));
  out.type = 1;
  out.flags = kIgnoreMarks;
  return true;
}

// LigatureSubstFormat1 from a flat table of `width`-wide rows {first, components..., ligature}.
bool synthesizeLigature(const FontScale& font, const uint16_t* table, size_t count, unsigned width, unsigned flags,
                        FallbackLookup& out) {
  struct Lig {
    uint32_t glyph;
    std::vector<uint32_t> components;
  };
  struct Set {
    uint32_t key, first;
    std::vector<Lig> ligs;
  };
  std::vector<Set> sets;  // rows are sorted by their first character
  for (size_t r = 0; r + width <= count; r += width) {
    uint32_t first = 0, lig = 0;
    if (!font.nominalGlyph(table[r], first)) continue;
    if (sets.empty() || sets.back().key != table[r]) sets.push_back({table[r], first, {}});
    if (!font.nominalGlyph(table[r + width - 1], lig)) continue;
    Lig l{lig, {}};
    bool ok = true;
    for (unsigned c = 1; c + 1 < width && ok; ++c) {
      uint32_t g = 0;
      ok = table[r + c] && font.nominalGlyph(table[r + c], g);
      l.components.push_back(g);
    }
    if (ok) sets.back().ligs.push_back(l);
  }
  sets.erase(std::remove_if(sets.begin(), sets.end(), [](const Set& s) { return s.ligs.empty(); }), sets.end());
  if (sets.empty()) return false;
  std::stable_sort(sets.begin(), sets.end(), [](const Set& a, const Set& b) { return a.first < b.first; });
  sets.erase(std::unique(sets.begin(), sets.end(), [](const Set& a, const Set& b) { return a.first == b.first; }), sets.end());
  std::vector<uint8_t>& v = out.bytes;
  size_t n = sets.size();
  put16(v, 0, 1);
  put16(v, 4, static_cast<uint32_t>(n));
  v.resize(6 + 2 * n);
  for (size_t i = 0; i < n; ++i) {
    size_t setAt = v.size();
    put16(v, 6 + 2 * i, static_cast<uint32_t>(setAt));
    const auto& ligs = sets[i].ligs;
    put16(v, setAt, static_cast<uint32_t>(ligs.size()));
    v.resize(setAt + 2 + 2 * ligs.size());
    for (size_t k = 0; k < ligs.size(); ++k) {
      size_t ligAt = v.size();
      put16(v, setAt + 2 + 2 * k, static_cast<uint32_t>(ligAt - setAt));
      put16(v, ligAt, ligs[k].glyph);
      put16(v, ligAt + 2, static_cast<uint32_t>(ligs[k].components.size() + 1));
      for (size_t c = 0; c < ligs[k].components.size(); ++c) put16(v, ligAt + 4 + 2 * c, ligs[k].components[c]);
    }
  }
  std::vector<uint32_t> firsts;
  for (const auto& s : sets) firsts.push_back(s.first);
  put16(v, 2, static_cast<uint32_t>(appendCoverage(v, firsts)));
  if (v.size() > 0xFFFF) return false;  // offsets are 16-bit
  out.type = 4;
  out.flags = flags;
  return true;
}

// arabic_fallback_plan_init_unicode: one lookup per fallback feature the map has a mask for.
void buildFallback(const Plan& plan, const FontScale& font, std::vector<FallbackLookup>& out) {
  static const char* const kFeatures[] = {"init", "medi", "fina", "isol", "rlig", "rlig", "rlig"};
  for (unsigned i = 0; i < 7; ++i) {
    FallbackLookup l;
    const char* t = kFeatures[i];
    l.mask = plan.map.oneMask(makeTag(t[0], t[1], t[2], t[3]));
    if (!l.mask) continue;
    bool ok = i < 4 ? synthesizeSingle(font, i, l)
              : i == 4 ? synthesizeLigature(font, complex_data::kLigatures3, complex_data::kLigatures3Count, 4, kIgnoreMarks, l)
              : i == 5 ? synthesizeLigature(font, complex_data::kLigatures2, complex_data::kLigatures2Count, 3, kIgnoreMarks, l)
                       : synthesizeLigature(font, complex_data::kMarkLigatures, complex_data::kMarkLigaturesCount, 3, 0, l);
    if (ok) out.push_back(std::move(l));
  }
}

// hb_ot_layout_substitute_lookup with an empty GDEF (the fallback apply context).
void applyFallback(const Plan& plan, const FontScale& font, Buffer& b, const FallbackLookup& l) {
  ApplyContext c(0, *plan.face, font, b);
  c.hasGlyphClasses = false;
  c.setLookupMask(l.mask);
  c.setLookupProps(l.flags);
  Table st(l.bytes.data(), l.bytes.size());
  b.clearOutput();
  b.idx = 0;
  while (b.idx < b.len() && b.successful) {
    unsigned before = b.idx;
    size_t outBefore = b.out.size();
    bool applied = (b.cur().mask & c.lookupMask) && c.checkGlyphProperty(b.cur(), c.lookupProps) &&
                   applyGsubSubtable(c, l.type, st);
    if (applied && b.idx == before && b.out.size() == outBefore) applied = false;
    if (!applied) b.nextGlyph();
  }
  b.sync();
}

bool fallbackShape(const Plan& plan, const FontScale& font, Buffer& b) {
  const ArabicData* d = shaperData<ArabicData>(plan);
  if (!d || !d->doFallback || pausesAlreadyRun(b)) return false;
  std::call_once(d->fallbackOnce, [&] { buildFallback(plan, font, d->fallback); });
  for (const FallbackLookup& l : d->fallback) applyFallback(plan, font, b, l);
  return true;
}

// record_stch: glyphs `stch` multiplied become fixed or repeating tiles (Syriac spec, "stch").
bool recordStch(const Plan& plan, const FontScale&, Buffer& b) {
  const ArabicData* d = shaperData<ArabicData>(plan);
  if (!d || !d->hasStch || pausesAlreadyRun(b)) return false;
  for (GlyphInfo& g : b.info)
    if (isMultiplied(g)) g.shaperAux = ligComp(g) % 2 ? kStchRepeating : kStchFixed;
  return false;
}

bool isStch(const GlyphInfo& g) { return g.shaperAux == kStchFixed || g.shaperAux == kStchRepeating; }

// HB_ARABIC_GENERAL_CATEGORY_IS_WORD: the categories a stretched word extends over.
bool isWordCategory(uint8_t gc) {
  using G = unicode::GeneralCategory;
  switch (static_cast<G>(gc)) {
    case G::Cn: case G::Co: case G::Lm: case G::Lo: case G::Mc: case G::Me: case G::Mn: case G::Nd: case G::Nl:
    case G::No: case G::Sc: case G::Sk: case G::Sm: case G::So: return true;
    default: return false;
  }
}

// apply_stch: repeats the repeating tiles to fill the width of the rest of the word, in two passes (measure,
// then cut) over the buffer in right-to-left visual order.
void applyStch(const FontScale& font, Buffer& b) {
  bool hasStch = false;
  for (const GlyphInfo& g : b.info) hasStch |= isStch(g);
  if (!hasStch) return;
  bool rtl = b.direction == Direction::Rtl;
  if (!rtl) b.reverse();
  constexpr unsigned kMaxGlyphs = 256;  // STCH_MAX_GLYPHS
  size_t extra = 0;
  for (int step = 0; step < 2; ++step) {
    bool cut = step == 1;
    size_t count = b.len();
    std::vector<GlyphInfo> info;
    std::vector<GlyphPos> pos;
    if (cut) {
      info.resize(count + extra);
      pos.resize(count + extra);
    }
    size_t j = count + extra;
    for (size_t i = count; i;) {
      if (!isStch(b.info[i - 1])) {
        if (cut) {
          --j;
          info[j] = b.info[i - 1];
          pos[j] = b.pos[i - 1];
        }
        --i;
        continue;
      }
      int64_t wTotal = 0, wFixed = 0, wRepeating = 0;
      int nFixed = 0, nRepeating = 0;
      size_t end = i;
      while (i && isStch(b.info[i - 1])) {
        --i;
        int64_t w = font.hAdvance(b.info[i].codepoint);
        if (b.info[i].shaperAux == kStchFixed) wFixed += w, ++nFixed;
        else wRepeating += w, ++nRepeating;
      }
      size_t start = i, context = i;
      while (context && !isStch(b.info[context - 1]) &&
             (isDefaultIgnorable(b.info[context - 1]) || isWordCategory(b.info[context - 1].generalCategory))) {
        --context;
        wTotal += b.pos[context].xAdvance;
      }
      int sign = font.xScale < 0 ? -1 : 1;
      int64_t remainingSigned = (wTotal - wFixed) * sign, repeatingSigned = wRepeating * sign;
      int64_t wRemaining = wTotal - wFixed;
      int64_t copies = 0;
      if (remainingSigned > repeatingSigned && repeatingSigned > 0) copies = remainingSigned / repeatingSigned - 1;
      int64_t overlap = 0;
      int64_t shortfall = remainingSigned - repeatingSigned * (copies + 1);
      if (shortfall > 0 && nRepeating > 0) {
        ++copies;
        int64_t excess = (copies + 1) * repeatingSigned - remainingSigned;
        if (excess > 0) {
          overlap = excess / (copies * nRepeating);
          wRemaining = 0;
        }
      }
      unsigned maxCopies = 0;
      unsigned baseGlyphs = static_cast<unsigned>(nFixed + nRepeating);
      if (nRepeating > 0 && baseGlyphs < kMaxGlyphs) maxCopies = (kMaxGlyphs - baseGlyphs) / static_cast<unsigned>(nRepeating);
      copies = std::min<int64_t>(copies, maxCopies);
      if (!cut) {
        extra += static_cast<size_t>(copies) * static_cast<size_t>(nRepeating);
        continue;
      }
      b.unsafeToBreak(static_cast<unsigned>(context), static_cast<unsigned>(end));
      int64_t x = wRemaining / 2;
      for (size_t k = end; k > start; --k) {
        int64_t w = font.hAdvance(b.info[k - 1].codepoint);
        unsigned repeat = 1 + (b.info[k - 1].shaperAux == kStchRepeating ? static_cast<unsigned>(copies) : 0);
        b.pos[k - 1].xAdvance = 0;
        for (unsigned n = 0; n < repeat; ++n) {
          if (rtl) {
            x -= w;
            if (n > 0) x += overlap;
          }
          b.pos[k - 1].xOffset = x;
          --j;
          info[j] = b.info[k - 1];
          pos[j] = b.pos[k - 1];
          if (!rtl) {
            x += w;
            if (n > 0) x -= overlap;
          }
        }
      }
    }
    if (cut) {
      b.info.swap(info);
      b.pos.swap(pos);
    } else if (count + extra > b.maxLen) {
      break;  // ensure() failed: leave the glyphs unstretched
    }
  }
  if (!rtl) b.reverse();
}

// UAX #53 modifier combining marks (hb-ot-shaper-arabic.cc modifier_combining_marks).
bool isModifierCombiningMark(uint32_t u) {
  static constexpr uint32_t kMcm[] = {0x0654, 0x0655, 0x0658, 0x06DC, 0x06E3, 0x06E7, 0x06E8,
                                      0x08CA, 0x08CB, 0x08CD, 0x08CE, 0x08CF, 0x08D3, 0x08F3};
  return std::find(std::begin(kMcm), std::end(kMcm), u) != std::end(kMcm);
}

uint8_t cc(const GlyphInfo& g) { return isUnicodeMark(g) ? g.combiningClass : 0; }

class ArabicShaper final : public ScriptShaper {
 public:
  const char* name() const override { return "arabic"; }
  std::vector<uint32_t> features() const override {
    std::vector<uint32_t> f = {makeTag('s', 't', 'c', 'h'), makeTag('c', 'c', 'm', 'p'), makeTag('l', 'o', 'c', 'l')};
    f.insert(f.end(), std::begin(kArabicFeatures), std::end(kArabicFeatures));
    for (const char* t : {"rlig", "calt", "liga", "clig", "mset"}) f.push_back(makeTag(t[0], t[1], t[2], t[3]));
    return f;
  }

  // collect_features_arabic: the spec's order with pauses between the joining features and before rlig
  // (Mozilla bug 644184); ZWJ does not break the ligating features (manual ZWJ).
  void collectFeatures(MapBuilder& mb) const override {
    bool arabic = isoScriptTag(currentScript()) == makeTag('A', 'r', 'a', 'b');
    mb.enableFeature(makeTag('s', 't', 'c', 'h'));
    mb.addGsubPause(recordStch);
    mb.enableFeature(makeTag('c', 'c', 'm', 'p'), kFeatureManualZwj);
    mb.enableFeature(makeTag('l', 'o', 'c', 'l'), kFeatureManualZwj);
    mb.addGsubPause(nullptr);
    for (uint32_t tag : kArabicFeatures) {
      bool fallback = arabic && !isSyriacFeature(tag);
      mb.addFeature(tag, kFeatureManualZwj | (fallback ? kFeatureHasFallback : 0));
      mb.addGsubPause(nullptr);
    }
    mb.addGsubPause(nullptr);  // deallocate_buffer_var
    mb.enableFeature(makeTag('r', 'l', 'i', 'g'), kFeatureManualZwj | kFeatureHasFallback);
    if (arabic) mb.addGsubPause(fallbackShape);
    mb.enableFeature(makeTag('c', 'a', 'l', 't'), kFeatureManualZwj);
    if (!mb.hasFeature(makeTag('r', 'c', 'l', 't'))) mb.addGsubPause(nullptr);  // HarfBuzz #1573
    mb.enableFeature(makeTag('l', 'i', 'g', 'a'), kFeatureManualZwj);
    mb.enableFeature(makeTag('c', 'l', 'i', 'g'), kFeatureManualZwj);
    mb.enableFeature(makeTag('m', 's', 'e', 't'), kFeatureManualZwj);
  }
  std::shared_ptr<void> createData(const Plan& plan) const override { return createArabicData(plan); }
  void setupMasks(const Plan& plan, Buffer& b, const FontScale&) const override {
    // Arabic shaping applies to horizontal text only (hb_ot_shaper_categorize sends vertical runs to the
    // default shaper): vertical runs get no joining forms.
    if (!isHorizontal(plan.direction)) return;
    setupArabicMasks(shaperData<ArabicData>(plan), b, plan.script);
  }
  void postprocessGlyphs(const Plan&, Buffer& b, const FontScale& font) const override { applyStch(font, b); }

  // reorder_marks_arabic (UAX #53 §5): modifier combining marks of class 220 or 230 move to the start of the
  // mark sequence, renumbered to classes 22 / 26 so the sequence stays sorted.
  void reorderMarks(const Plan& plan, Buffer& b, unsigned start, unsigned end) const override {
    if (!isHorizontal(plan.direction)) return;
    unsigned i = start;
    for (unsigned klass = 220; klass <= 230; klass += 10) {
      while (i < end && cc(b.info[i]) < klass) ++i;
      if (i == end) break;
      if (cc(b.info[i]) > klass) continue;
      unsigned j = i;
      while (j < end && cc(b.info[j]) == klass && isModifierCombiningMark(b.info[j].codepoint)) ++j;
      if (i == j) continue;
      b.mergeClusters(start, j);
      std::vector<GlyphInfo> moved(b.info.begin() + i, b.info.begin() + j);
      std::move_backward(b.info.begin() + start, b.info.begin() + i, b.info.begin() + j);
      std::copy(moved.begin(), moved.end(), b.info.begin() + start);
      unsigned newStart = start + j - i;
      uint8_t newClass = klass == 220 ? 25 : 26;  // HB_MODIFIED_COMBINING_CLASS_CCC22 / CCC26
      for (; start < newStart; ++start) b.info[start].combiningClass = newClass;
      i = j;
    }
  }
};

}  // namespace

std::shared_ptr<void> createArabicData(const Plan& plan) {
  auto d = std::make_shared<ArabicData>();
  d->doFallback = isoScriptTag(plan.script) == makeTag('A', 'r', 'a', 'b');
  d->hasStch = plan.map.oneMask(makeTag('s', 't', 'c', 'h')) != 0;
  for (unsigned i = 0; i < kArabicFeatureCount; ++i) {
    d->masks[i] = plan.map.oneMask(kArabicFeatures[i]);
    d->doFallback = d->doFallback && (isSyriacFeature(kArabicFeatures[i]) || plan.map.needsFallback(kArabicFeatures[i]));
  }
  return d;
}

// arabic_joining + mongolian_variation_selectors + the feature masks (setup_masks_arabic_plan).
void setupArabicMasks(const void* data, Buffer& b, unicode::Script script) {
  const auto* d = static_cast<const ArabicData*>(data);
  if (!d) return;
  unsigned count = b.len(), prev = ~0u, state = 0;
  for (uint32_t u : b.preContext) {  // the nearest non-transparent character of the pre-context
    uint8_t t = joiningType(u, gcOf(u));
    if (t == kJtT) continue;
    state = kStates[state][t].next;
    break;
  }
  for (unsigned i = 0; i < count; ++i) {
    GlyphInfo& g = b.info[i];
    uint8_t t = joiningType(g.codepoint, g.generalCategory);
    if (t == kJtT) {
      g.shaperAux = kNone;
      continue;
    }
    const Entry& e = kStates[state][t];
    if (e.prev != kNone && prev != ~0u) {
      b.info[prev].shaperAux = e.prev;
      b.unsafeToBreak(prev, i + 1);  // safe_to_insert_tatweel without HB_BUFFER_FLAG_PRODUCE_SAFE_TO_INSERT_TATWEEL
    } else if (prev == ~0u) {
      if (t >= kJtR) b.unsafeToConcatFromOutbuffer(0, i + 1);
    } else if (t >= kJtR || (state >= 2 && state <= 5)) {
      b.unsafeToConcat(prev, i + 1);
    }
    g.shaperAux = e.cur;
    prev = i;
    state = e.next;
  }
  for (uint32_t u : b.postContext) {
    uint8_t t = joiningType(u, gcOf(u));
    if (t == kJtT) continue;
    const Entry& e = kStates[state][t];
    if (e.prev != kNone && prev != ~0u) {
      b.info[prev].shaperAux = e.prev;
      b.unsafeToBreak(prev, b.len());
    } else if (state >= 2 && state <= 5) {
      b.unsafeToConcat(prev, b.len());
    }
    break;
  }
  // Mongolian free variation selectors take the action of their base.
  if (isoScriptTag(script) == makeTag('M', 'o', 'n', 'g'))
    for (unsigned i = 1; i < count; ++i) {
      uint32_t u = b.info[i].codepoint;
      if ((u >= 0x180B && u <= 0x180D) || u == 0x180F) b.info[i].shaperAux = b.info[i - 1].shaperAux;
    }
  for (GlyphInfo& g : b.info) g.mask |= d->masks[std::min<unsigned>(g.shaperAux, kNone)];
}

const ScriptShaper& arabicShaper() {
  static const ArabicShaper shaper;
  return shaper;
}

}  // namespace web::fonts::complex
