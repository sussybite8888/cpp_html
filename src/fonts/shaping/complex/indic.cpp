// Owner: shaping-complex. The Indic shaper (Devanagari, Bengali, Gurmukhi, Gujarati, Oriya, Tamil, Telugu, Kannada,
// Malayalam): HarfBuzz hb-ot-shaper-indic.cc with the syllable grammar of hb-ot-shaper-indic-machine.rl.
//
// Spec: Microsoft "Developing OpenType Fonts for Devanagari Script" and the sibling documents per script
// (https://learn.microsoft.com/typography/script-development/devanagari): syllable identification, initial
// reordering (base consonant, reph, matra and nukta positions, feature masks), the basic shaping features
// nukt akhn rphf rkrf pref blwf abvf half pstf vatu cjct applied one at a time per syllable, final reordering
// (pre-base matras, reph, pre-base-reordering consonants) and the presentation features init pres abvs blws
// psts haln. Old-spec script tags (deva, beng, ...) keep the pre-2005 halant and blwf behaviour.
#include <algorithm>
#include <atomic>

#include "fonts/shaping/complex/complex_internal.h"
#include "unicode/properties.h"

namespace web::fonts::complex {

namespace {

enum SyllableType : uint8_t { kConsonantSyllable, kVowelSyllable, kStandaloneCluster, kSymbolCluster, kBrokenCluster, kNonIndicCluster };

// hb-ot-shaper-indic-machine.rl.
const SyllableMachine& indicMachine() {
  static const SyllableMachine m = [] {
    SyllableMachine m;
    auto S = [&m](std::initializer_list<unsigned> c) { return m.sym(c); };
    auto c = S({kCatC, kCatRa});
    auto n = m.seq({m.opt(m.seq({m.opt(S({kCatZWNJ})), S({kCatRS})})), m.opt(m.seq({S({kCatN}), m.opt(S({kCatN}))}))});
    auto z = S({kCatZWJ, kCatZWNJ});
    auto reph = m.alt({m.seq({S({kCatRa}), S({kCatH})}), S({kCatRepha})});
    auto sm = S({kCatSM, kCatSMPst});
    auto cn = m.seq({c, m.opt(S({kCatZWJ})), m.opt(n)});
    auto symbol = m.seq({S({kCatSymbol}), m.opt(S({kCatN}))});
    auto matraGroup = m.seq({m.star(z), m.alt({S({kCatM}), m.seq({m.opt(sm), S({kCatMPst})})}), m.opt(S({kCatN})), m.opt(S({kCatH}))});
    auto syllableTail = m.seq({m.opt(m.seq({m.opt(z), sm, m.opt(sm), m.opt(S({kCatZWNJ}))})), m.star(S({kCatA}))});
    auto halantGroup = m.seq({m.opt(z), S({kCatH}), m.opt(m.seq({S({kCatZWJ}), m.opt(S({kCatN}))}))});
    auto finalHalantGroup = m.alt({halantGroup, m.seq({S({kCatH}), S({kCatZWNJ})})});
    auto medialGroup = m.opt(S({kCatCM}));
    auto halantOrMatraGroup = m.alt({finalHalantGroup, m.star(matraGroup)});
    auto complexTail = m.seq({m.star(m.seq({halantGroup, cn})), medialGroup, halantOrMatraGroup, syllableTail});
    auto rephaOrCs = S({kCatRepha, kCatCS});
    m.token(m.seq({m.opt(rephaOrCs), cn, complexTail}), kConsonantSyllable);
    m.token(m.seq({m.opt(reph), S({kCatV}), m.opt(n), m.alt({S({kCatZWJ}), complexTail})}), kVowelSyllable);
    m.token(m.seq({m.alt({m.seq({m.opt(rephaOrCs), S({kCatPlaceholder})}), m.seq({m.opt(reph), S({kCatDottedCircle})})}),
                   m.opt(n), complexTail}),
            kStandaloneCluster);
    m.token(m.seq({symbol, syllableTail}), kSymbolCluster);
    m.token(S({kCatSMPst}), kNonIndicCluster);
    m.token(m.seq({m.opt(reph), m.opt(n), complexTail}), kBrokenCluster);
    m.token(m.any(), kNonIndicCluster);
    return m;
  }();
  return m;
}

enum RephPosition : uint8_t {
  kRephAfterMain = kPosAfterMain, kRephBeforeSub = kPosBeforeSub, kRephAfterSub = kPosAfterSub,
  kRephBeforePost = kPosBeforePost, kRephAfterPost = kPosAfterPost,
};
enum RephMode : uint8_t { kRephImplicit, kRephExplicit, kRephLogRepha };
enum BlwfMode : uint8_t { kBlwfPreAndPost, kBlwfPostOnly };

struct IndicConfig {
  const char* iso;
  bool hasOldSpec;
  uint32_t virama;
  RephPosition rephPos;
  RephMode rephMode;
  BlwfMode blwfMode;
};

// indic_configs: the per-script reph position and mode (each script's spec, "Reph" and "Below-base forms").
constexpr IndicConfig kConfigs[] = {
    {"", false, 0, kRephBeforePost, kRephImplicit, kBlwfPreAndPost},
    {"Deva", true, 0x094D, kRephBeforePost, kRephImplicit, kBlwfPreAndPost},
    {"Beng", true, 0x09CD, kRephAfterSub, kRephImplicit, kBlwfPreAndPost},
    {"Guru", true, 0x0A4D, kRephBeforeSub, kRephImplicit, kBlwfPreAndPost},
    {"Gujr", true, 0x0ACD, kRephBeforePost, kRephImplicit, kBlwfPreAndPost},
    {"Orya", true, 0x0B4D, kRephAfterMain, kRephImplicit, kBlwfPreAndPost},
    {"Taml", true, 0x0BCD, kRephAfterPost, kRephImplicit, kBlwfPreAndPost},
    {"Telu", true, 0x0C4D, kRephAfterPost, kRephExplicit, kBlwfPostOnly},
    {"Knda", true, 0x0CCD, kRephAfterPost, kRephImplicit, kBlwfPostOnly},
    {"Mlym", true, 0x0D4D, kRephAfterMain, kRephLogRepha, kBlwfPreAndPost},
};

struct FeatureSpec {
  uint32_t tag;
  unsigned flags;
};
constexpr unsigned kGlobalManualJoiners = kFeatureGlobal | kFeatureManualJoiners;
constexpr FeatureSpec kFeatures[] = {
    // Basic features: applied one at a time after initial reordering, per syllable.
    {makeTag('n', 'u', 'k', 't'), kGlobalManualJoiners | kFeaturePerSyllable},
    {makeTag('a', 'k', 'h', 'n'), kGlobalManualJoiners | kFeaturePerSyllable},
    {makeTag('r', 'p', 'h', 'f'), kFeatureManualJoiners | kFeaturePerSyllable},
    {makeTag('r', 'k', 'r', 'f'), kGlobalManualJoiners | kFeaturePerSyllable},
    {makeTag('p', 'r', 'e', 'f'), kFeatureManualJoiners | kFeaturePerSyllable},
    {makeTag('b', 'l', 'w', 'f'), kFeatureManualJoiners | kFeaturePerSyllable},
    {makeTag('a', 'b', 'v', 'f'), kFeatureManualJoiners | kFeaturePerSyllable},
    {makeTag('h', 'a', 'l', 'f'), kFeatureManualJoiners | kFeaturePerSyllable},
    {makeTag('p', 's', 't', 'f'), kFeatureManualJoiners | kFeaturePerSyllable},
    {makeTag('v', 'a', 't', 'u'), kGlobalManualJoiners | kFeaturePerSyllable},
    {makeTag('c', 'j', 'c', 't'), kGlobalManualJoiners | kFeaturePerSyllable},
    // Other features: applied all at once after final reordering, per syllable.
    {makeTag('i', 'n', 'i', 't'), kFeatureManualJoiners | kFeaturePerSyllable},
    {makeTag('p', 'r', 'e', 's'), kGlobalManualJoiners | kFeaturePerSyllable},
    {makeTag('a', 'b', 'v', 's'), kGlobalManualJoiners | kFeaturePerSyllable},
    {makeTag('b', 'l', 'w', 's'), kGlobalManualJoiners | kFeaturePerSyllable},
    {makeTag('p', 's', 't', 's'), kGlobalManualJoiners | kFeaturePerSyllable},
    {makeTag('h', 'a', 'l', 'n'), kGlobalManualJoiners | kFeaturePerSyllable},
};
enum FeatureIndex { kNukt, kAkhn, kRphf, kRkrf, kPref, kBlwf, kAbvf, kHalf, kPstf, kVatu, kCjct, kInit, kFeatureCount = 17,
                    kBasicFeatures = kInit };

struct IndicData {
  const IndicConfig* config = &kConfigs[0];
  bool oldSpec = false;
  mutable std::atomic<int64_t> viramaGlyph{-1};
  WouldSubstitute rphf, pref, blwf, pstf, vatu;
  uint32_t masks[kFeatureCount] = {};

  bool loadViramaGlyph(const FontScale& font, uint32_t& glyph) const {
    int64_t g = viramaGlyph.load(std::memory_order_relaxed);
    if (g < 0) {
      uint32_t found = 0;
      if (!config->virama || !font.nominalGlyph(config->virama, found)) found = 0;
      g = found;
      viramaGlyph.store(g, std::memory_order_relaxed);
    }
    glyph = static_cast<uint32_t>(g);
    return glyph != 0;
  }
};

bool scriptIs(unicode::Script s, const char* iso) { return isoScriptTag(s) == makeTag(iso[0], iso[1], iso[2], iso[3]); }

// is_one_of: never true for a glyph that ligated ("if it ligated, all bets are off").
bool isOneOf(const GlyphInfo& g, uint64_t flags) { return !isLigated(g) && (flag(g.shaperCategory) & flags); }
constexpr uint64_t kConsonantFlags = flag(kCatC) | flag(kCatCS) | flag(kCatRa) | flag(kCatCM) | flag(kCatV) |
                                     flag(kCatPlaceholder) | flag(kCatDottedCircle);
constexpr uint64_t kJoinerFlags = flag(kCatZWJ) | flag(kCatZWNJ);
bool isConsonant(const GlyphInfo& g) { return isOneOf(g, kConsonantFlags); }
bool isJoiner(const GlyphInfo& g) { return isOneOf(g, kJoinerFlags); }
bool isHalant(const GlyphInfo& g) { return isOneOf(g, flag(kCatH)); }

// consonant_position_from_face: a consonant the font gives a below-base, post-base or pre-base-reordering form
// (with the virama on either side, as old- and new-spec lookups differ) is not a base candidate.
uint8_t consonantPositionFromFace(const IndicData& d, const Face& face, uint32_t consonant, uint32_t virama) {
  uint32_t glyphs[3] = {virama, consonant, virama};
  if (d.blwf(face, glyphs, 2) || d.blwf(face, glyphs + 1, 2) || d.vatu(face, glyphs, 2) || d.vatu(face, glyphs + 1, 2))
    return kPosBelowC;
  if (d.pstf(face, glyphs, 2) || d.pstf(face, glyphs + 1, 2)) return kPosPostC;
  if (d.pref(face, glyphs, 2) || d.pref(face, glyphs + 1, 2)) return kPosPostC;
  return kPosBaseC;
}

void moveGlyph(std::vector<GlyphInfo>& info, unsigned from, unsigned to) {
  // Moves info[from] to index `to`, shifting the glyphs in between (the memmove pairs of the reference).
  GlyphInfo t = info[from];
  if (from < to) std::move(info.begin() + from + 1, info.begin() + to + 1, info.begin() + from);
  else std::move_backward(info.begin() + to, info.begin() + from, info.begin() + from + 1);
  info[to] = t;
}

// Initial reordering of a consonant syllable (Devanagari spec, "Initial reordering", steps 1-6).
void initialReorderConsonantSyllable(const Plan& plan, const Face& face, Buffer& b, unsigned start, unsigned end) {
  const IndicData& d = *shaperData<IndicData>(plan);
  std::vector<GlyphInfo>& info = b.info;
  // HarfBuzz #435: for compatibility with legacy Kannada, Ra+H+ZWJ behaves like Ra+ZWJ+H.
  if (scriptIs(b.script, "Knda") && start + 3 <= end && isOneOf(info[start], flag(kCatRa)) &&
      isOneOf(info[start + 1], flag(kCatH)) && isOneOf(info[start + 2], flag(kCatZWJ))) {
    b.mergeClusters(start + 1, start + 3);
    std::swap(info[start + 1], info[start + 2]);
  }

  // 1. Find the base consonant: from the end, move back until a consonant without a below-base or post-base
  // form (post-base forms must follow below-base forms), or the first consonant. An initial Ra+Halant that
  // forms a reph is excluded when the syllable has another consonant.
  unsigned base = end;
  bool hasReph = false;
  unsigned limit = start;
  if (d.masks[kRphf] && start + 3 <= end &&
      ((d.config->rephMode == kRephImplicit && !isJoiner(info[start + 2])) ||
       (d.config->rephMode == kRephExplicit && info[start + 2].shaperCategory == kCatZWJ))) {
    uint32_t glyphs[3] = {info[start].codepoint, info[start + 1].codepoint,
                          d.config->rephMode == kRephExplicit ? info[start + 2].codepoint : 0};
    if (d.rphf(face, glyphs, 2) || (d.config->rephMode == kRephExplicit && d.rphf(face, glyphs, 3))) {
      limit += 2;
      while (limit < end && isJoiner(info[limit])) ++limit;
      base = start;
      hasReph = true;
    }
  } else if (d.config->rephMode == kRephLogRepha && info[start].shaperCategory == kCatRepha) {
    limit += 1;
    while (limit < end && isJoiner(info[limit])) ++limit;
    base = start;
    hasReph = true;
  }
  {
    unsigned i = end;
    bool seenBelow = false;
    do {
      --i;
      if (isConsonant(info[i])) {
        if (info[i].shaperPosition != kPosBelowC && (info[i].shaperPosition != kPosPostC || seenBelow)) {
          base = i;
          break;
        }
        if (info[i].shaperPosition == kPosBelowC) seenBelow = true;
        base = i;  // pre-base-reordering Ra are POS_POST_C and skipped above
      } else if (start < i && info[i].shaperCategory == kCatZWJ && info[i - 1].shaperCategory == kCatH) {
        break;  // ZWJ after a halant stops the search and asks for an explicit half form
      }
    } while (i > limit);
  }
  if (hasReph && base == start && limit - base <= 2) hasReph = false;  // no other consonant: Ra is the base

  // 2-3. Matras were decomposed and nukta/halant canonically ordered by normalization. Reorder characters:
  for (unsigned i = start; i < base; ++i) info[i].shaperPosition = std::min<uint8_t>(kPosPreC, info[i].shaperPosition);
  if (base < end) info[base].shaperPosition = kPosBaseC;
  if (hasReph) info[start].shaperPosition = kPosRaToBecomeReph;

  // Old-spec tags move the first post-base halant after the last consonant (not in Kannada when a halant
  // already follows the last consonant; HarfBuzz #1071, #1073).
  if (d.oldSpec) {
    bool disallowDoubleHalants = scriptIs(b.script, "Knda");
    for (unsigned i = base + 1; i < end; ++i)
      if (info[i].shaperCategory == kCatH) {
        unsigned j;
        for (j = end - 1; j > i; --j)
          if (isConsonant(info[j]) || (disallowDoubleHalants && info[j].shaperCategory == kCatH)) break;
        if (info[j].shaperCategory != kCatH && j > i) moveGlyph(info, i, j);
        break;
      }
  }

  // Attach misc marks to the previous character so they move with it.
  {
    uint8_t lastPos = kPosStart;
    for (unsigned i = start; i < end; ++i) {
      if (flag(info[i].shaperCategory) & (kJoinerFlags | flag(kCatN) | flag(kCatRS) | flag(kCatCM) | flag(kCatH))) {
        info[i].shaperPosition = lastPos;
        if (info[i].shaperCategory == kCatH && info[i].shaperPosition == kPosPreM) {
          // Uniscribe does not move a halant with a left matra (U+092B,U+093F,U+094D).
          for (unsigned j = i; j > start; --j)
            if (info[j - 1].shaperPosition != kPosPreM) {
              info[i].shaperPosition = info[j - 1].shaperPosition;
              break;
            }
        }
      } else if (info[i].shaperPosition != kPosSmvd) {
        if (info[i].shaperCategory == kCatMPst && i > start && info[i - 1].shaperCategory == kCatSM)
          info[i - 1].shaperPosition = info[i].shaperPosition;
        lastPos = info[i].shaperPosition;
      }
    }
  }
  // Post-base consonants own everything before them up to the previous consonant or matra.
  {
    unsigned last = base;
    for (unsigned i = base + 1; i < end; ++i)
      if (isConsonant(info[i])) {
        for (unsigned j = last + 1; j < i; ++j)
          if (info[j].shaperPosition < kPosSmvd) info[j].shaperPosition = info[i].shaperPosition;
        last = i;
      } else if (flag(info[i].shaperCategory) & (flag(kCatM) | flag(kCatMPst))) {
        last = i;
      }
  }

  {
    // Sort by position, remembering the original order in the syllable byte for cluster merging.
    uint8_t syllable = info[start].syllable;
    for (unsigned i = start; i < end; ++i) info[i].syllable = static_cast<uint8_t>(i - start);
    std::stable_sort(info.begin() + start, info.begin() + end,
                     [](const GlyphInfo& x, const GlyphInfo& y) { return x.shaperPosition < y.shaperPosition; });
    // Several left matras (Tamil, Malayalam two-part vowels) are kept in logical order.
    unsigned firstLeftMatra = end, lastLeftMatra = end;
    base = end;
    for (unsigned i = start; i < end; ++i) {
      if (info[i].shaperPosition == kPosBaseC) {
        base = i;
        break;
      }
      if (info[i].shaperPosition == kPosPreM) {
        if (firstLeftMatra == end) firstLeftMatra = i;
        lastLeftMatra = i;
      }
    }
    if (firstLeftMatra < lastLeftMatra) {
      b.reverseRange(firstLeftMatra, lastLeftMatra + 1);
      unsigned i = firstLeftMatra;
      for (unsigned j = i; j <= lastLeftMatra; ++j)
        if (flag(info[j].shaperCategory) & (flag(kCatM) | flag(kCatMPst))) {
          b.reverseRange(i, j + 1);
          i = j + 1;
        }
    }
    // Merge clusters of moved post-base glyphs: each cycle of the permutation is one cluster.
    if (d.oldSpec || end - start > 127) {
      b.mergeClusters(base, end);
    } else {
      for (unsigned i = base; i < end; ++i)
        if (info[i].syllable != 255) {
          unsigned lo = i, hi = i, j = start + info[i].syllable;
          while (j != i && j < end) {
            lo = std::min(lo, j);
            hi = std::max(hi, j);
            unsigned next = start + info[j].syllable;
            info[j].syllable = 255;
            j = next;
          }
          b.mergeClusters(std::max(base, lo), hi + 1);
        }
    }
    for (unsigned i = start; i < end; ++i) info[i].syllable = syllable;
  }

  // Feature masks: rphf on the reph, half (and blwf for new-spec pre-base forms) before the base, blwf abvf
  // pstf after it.
  for (unsigned i = start; i < end && info[i].shaperPosition == kPosRaToBecomeReph; ++i) info[i].mask |= d.masks[kRphf];
  uint32_t mask = d.masks[kHalf];
  if (!d.oldSpec && d.config->blwfMode == kBlwfPreAndPost) mask |= d.masks[kBlwf];
  for (unsigned i = start; i < base; ++i) info[i].mask |= mask;
  mask = d.masks[kBlwf] | d.masks[kAbvf] | d.masks[kPstf];
  for (unsigned i = base + 1; i < end; ++i) info[i].mask |= mask;

  // Old-spec Devanagari eyelash Ra (Ra,H not followed by ZWJ before the base) takes blwf.
  if (d.oldSpec && scriptIs(b.script, "Deva"))
    for (unsigned i = start; i + 1 < base; ++i)
      if (info[i].shaperCategory == kCatRa && info[i + 1].shaperCategory == kCatH &&
          (i + 2 == base || info[i + 2].shaperCategory != kCatZWJ)) {
        info[i].mask |= d.masks[kBlwf];
        info[i + 1].mask |= d.masks[kBlwf];
      }

  // The first post-base pair the font's pref lookups substitute gets pref.
  constexpr unsigned kPrefLen = 2;
  if (d.masks[kPref] && base + kPrefLen < end)
    for (unsigned i = base + 1; i + kPrefLen - 1 < end; ++i) {
      uint32_t glyphs[kPrefLen] = {info[i].codepoint, info[i + 1].codepoint};
      if (d.pref(face, glyphs, kPrefLen)) {
        for (unsigned j = 0; j < kPrefLen; ++j) info[i++].mask |= d.masks[kPref];
        break;
      }
    }

  // A ZWNJ disables half forms of the consonant before it (ZWJ and ZWNJ also stop cjct by context).
  for (unsigned i = start + 1; i < end; ++i)
    if (isJoiner(info[i])) {
      bool nonJoiner = info[i].shaperCategory == kCatZWNJ;
      unsigned j = i;
      do {
        --j;
        if (nonJoiner) info[j].mask &= ~d.masks[kHalf];
      } while (j > start && !isConsonant(info[j]));
    }
}

bool setupSyllables(const Plan&, const FontScale&, Buffer& b) {
  if (pausesAlreadyRun(b)) return false;
  findSyllables(indicMachine(), b, kBrokenCluster);
  forEachSyllable(b, [&](unsigned s, unsigned e) { b.unsafeToBreak(s, e); });
  return false;
}

bool initialReordering(const Plan& plan, const FontScale& font, Buffer& b) {
  const IndicData* d = shaperData<IndicData>(plan);
  if (!d || pausesAlreadyRun(b)) return false;
  // update_consonant_positions_indic.
  uint32_t virama = 0;
  if (d->loadViramaGlyph(font, virama))
    for (GlyphInfo& g : b.info)
      if (g.shaperPosition == kPosBaseC) g.shaperPosition = consonantPositionFromFace(*d, *plan.face, g.codepoint, virama);
  bool ret = insertDottedCircles(font, b, kBrokenCluster, kCatDottedCircle, kCatRepha, kPosEnd);
  forEachSyllable(b, [&](unsigned s, unsigned e) {
    switch (b.info[s].syllable & 0x0F) {
      case kVowelSyllable: case kConsonantSyllable: case kBrokenCluster: case kStandaloneCluster:
        // Vowels and placeholders behave as consonants; broken clusters have their dotted circle by now.
        initialReorderConsonantSyllable(plan, *plan.face, b, s, e);
        break;
      default: break;
    }
  });
  return ret;
}

// Final reordering of one syllable (Devanagari spec, "Final reordering", steps 1-5).
void finalReorderSyllable(const IndicData& d, Buffer& b, unsigned start, unsigned end) {
  std::vector<GlyphInfo>& info = b.info;
  // A virama that ligated and multiplied (decomposed out of a ligature) is a halant again.
  if (uint32_t virama = static_cast<uint32_t>(std::max<int64_t>(d.viramaGlyph.load(std::memory_order_relaxed), 0)))
    for (unsigned i = start; i < end; ++i)
      if (info[i].codepoint == virama && isLigated(info[i]) && isMultiplied(info[i])) {
        info[i].shaperCategory = kCatH;
        clearLigatedAndMultiplied(info[i]);
      }

  // Find the base again: the first glyph at or after POS_BASE_C, adjusted for pref candidates that did not
  // form, Malayalam below-base consonants after halants, and trailing joiners / nukta / halant.
  bool tryPref = d.masks[kPref] != 0;
  unsigned base;
  for (base = start; base < end; ++base)
    if (info[base].shaperPosition >= kPosBaseC) {
      if (tryPref && base + 1 < end) {
        for (unsigned i = base + 1; i < end; ++i)
          if (info[i].mask & d.masks[kPref]) {
            if (!(isSubstituted(info[i]) && ligatedAndDidntMultiply(info[i]))) {
              // A pref candidate that formed nothing: the base is after it (Uniscribe).
              base = i;
              while (base < end && isHalant(info[base])) ++base;
              if (base < end) info[base].shaperPosition = kPosBaseC;
              tryPref = false;
            }
            break;
          }
        if (base == end) break;
      }
      if (scriptIs(b.script, "Mlym"))  // Malayalam: a below-base consonant after a halant becomes the base
        for (unsigned i = base + 1; i < end; ++i) {
          while (i < end && isJoiner(info[i])) ++i;
          if (i == end || !isHalant(info[i])) break;
          ++i;
          while (i < end && isJoiner(info[i])) ++i;
          if (i < end && isConsonant(info[i]) && info[i].shaperPosition == kPosBelowC) {
            base = i;
            info[base].shaperPosition = kPosBaseC;
          }
        }
      if (start < base && info[base].shaperPosition > kPosBaseC) --base;
      break;
    }
  if (base == end && start < base && isOneOf(info[base - 1], flag(kCatZWJ))) --base;
  if (base < end)
    while (start < base && isOneOf(info[base], flag(kCatN) | flag(kCatH))) --base;

  // Reorder matras: pre-base matras move after the last half form (the last halant before the base that is
  // not followed by ZWJ); Malayalam and Tamil have no half forms.
  if (start + 1 < end && start < base) {
    unsigned newPos = base == end ? base - 2 : base - 1;
    if (!scriptIs(b.script, "Mlym") && !scriptIs(b.script, "Taml")) {
      for (;;) {
        while (newPos > start && !isOneOf(info[newPos], flag(kCatM) | flag(kCatMPst) | flag(kCatH))) --newPos;
        if (isHalant(info[newPos]) && info[newPos].shaperPosition != kPosPreM) {
          if (newPos + 1 < end && info[newPos + 1].shaperCategory == kCatZWJ && newPos > start) {
            --newPos;  // a ZWJ after the halant: keep searching before it
            continue;
          }
        } else {
          newPos = start;  // no halant: no move
        }
        break;
      }
    }
    if (start < newPos && info[newPos].shaperPosition != kPosPreM) {
      for (unsigned i = newPos; i > start; --i)
        if (info[i - 1].shaperPosition == kPosPreM) {
          unsigned oldPos = i - 1;
          if (oldPos < base && base <= newPos) --base;
          moveGlyph(info, oldPos, newPos);
          b.mergeClusters(newPos, std::min(end, base + 1));  // after moving, as the reference does
          --newPos;
        }
    } else {
      for (unsigned i = start; i < base; ++i)
        if (info[i].shaperPosition == kPosPreM) {
          b.mergeClusters(i, std::min(end, base + 1));
          break;
        }
    }
  }

  // Reorder reph: an explicit repha that did not ligate, or a Ra+H that formed a reph ligature.
  if (start + 1 < end && info[start].shaperPosition == kPosRaToBecomeReph &&
      ((info[start].shaperCategory == kCatRepha) ^ ligatedAndDidntMultiply(info[start]))) {
    RephPosition rephPos = d.config->rephPos;
    unsigned newRephPos = start;
    bool found = false;
    auto beforeFirstHalant = [&]() {
      // Steps 2 and 5: after the first halant before the base (and a joiner after it).
      newRephPos = start + 1;
      while (newRephPos < base && !isHalant(info[newRephPos])) ++newRephPos;
      if (newRephPos < base && isHalant(info[newRephPos])) {
        if (newRephPos + 1 < base && isJoiner(info[newRephPos + 1])) ++newRephPos;
        return true;
      }
      return false;
    };
    if (rephPos != kRephAfterPost) {
      found = beforeFirstHalant();  // 2.
      if (!found && rephPos == kRephAfterMain) {  // 3. after the main consonant and its above-base forms
        newRephPos = base;
        while (newRephPos + 1 < end && info[newRephPos + 1].shaperPosition <= kPosAfterMain) ++newRephPos;
        found = newRephPos < end;
      }
      if (!found && rephPos == kRephAfterSub) {  // 4. before the first post-base consonant
        newRephPos = base;
        while (newRephPos + 1 < end &&
               !(flag(info[newRephPos + 1].shaperPosition) & (flag(kPosPostC) | flag(kPosAfterPost) | flag(kPosSmvd))))
          ++newRephPos;
        found = newRephPos < end;
      }
    }
    if (!found) found = beforeFirstHalant();  // 5.
    if (!found) {  // 6. the end of the syllable, before syllable modifiers
      newRephPos = end - 1;
      while (newRephPos > start && info[newRephPos].shaperPosition == kPosSmvd) --newRephPos;
      // A trailing halant (U+0930,U+094D,U+0915,U+094B,U+094D): Uniscribe moves before it per matra.
      if (isHalant(info[newRephPos]))
        for (unsigned i = base + 1; i < newRephPos; ++i)
          if (flag(info[i].shaperCategory) & (flag(kCatM) | flag(kCatMPst))) --newRephPos;
    }
    b.mergeClusters(start, newRephPos + 1);
    moveGlyph(info, start, newRephPos);
    if (start < base && base <= newRephPos) --base;
  }

  // Reorder pre-base-reordering consonants: a pref glyph that formed moves before the base, after the last
  // half form (or halant + joiner).
  if (tryPref && base + 1 < end)
    for (unsigned i = base + 1; i < end; ++i)
      if (info[i].mask & d.masks[kPref]) {
        if (ligatedAndDidntMultiply(info[i])) {
          unsigned newPos = base;
          if (!scriptIs(b.script, "Mlym") && !scriptIs(b.script, "Taml"))
            while (newPos > start && !isOneOf(info[newPos - 1], flag(kCatM) | flag(kCatMPst) | flag(kCatH))) --newPos;
          if (newPos > start && isHalant(info[newPos - 1]) && newPos < end && isJoiner(info[newPos])) ++newPos;
          unsigned oldPos = i;
          b.mergeClusters(newPos, oldPos + 1);
          moveGlyph(info, oldPos, newPos);
          if (newPos <= base && base < oldPos) ++base;
        }
        break;
      }

  // Apply init to a word-initial left matra.
  if (info[start].shaperPosition == kPosPreM) {
    // FLAG_RANGE (FORMAT, NON_SPACING_MARK) in HarfBuzz's category order: Cf Cn Co Cs Ll Lm Lo Lt Lu Mc Me Mn.
    using G = unicode::GeneralCategory;
    bool afterLetterOrMark = false;
    if (start) {
      switch (static_cast<G>(info[start - 1].generalCategory)) {
        case G::Cf: case G::Cn: case G::Co: case G::Cs: case G::Ll: case G::Lm: case G::Lo: case G::Lt: case G::Lu:
        case G::Mc: case G::Me: case G::Mn: afterLetterOrMark = true; break;
        default: break;
      }
    }
    if (!afterLetterOrMark) info[start].mask |= d.masks[kInit];
    else b.unsafeToBreak(start - 1, start + 1);
  }
}

bool finalReordering(const Plan& plan, const FontScale&, Buffer& b) {
  const IndicData* d = shaperData<IndicData>(plan);
  if (!d || !b.len() || pausesAlreadyRun(b)) return false;
  forEachSyllable(b, [&](unsigned s, unsigned e) { finalReorderSyllable(*d, b, s, e); });
  return false;
}

class IndicShaper final : public ScriptShaper {
 public:
  const char* name() const override { return "indic"; }
  std::vector<uint32_t> features() const override {
    std::vector<uint32_t> f = {makeTag('l', 'o', 'c', 'l'), makeTag('c', 'c', 'm', 'p')};
    for (const FeatureSpec& s : kFeatures) f.push_back(s.tag);
    return f;
  }
  void collectFeatures(MapBuilder& mb) const override {
    mb.addGsubPause(setupSyllables);
    mb.enableFeature(makeTag('l', 'o', 'c', 'l'), kFeaturePerSyllable);
    mb.enableFeature(makeTag('c', 'c', 'm', 'p'), kFeaturePerSyllable);
    mb.addGsubPause(initialReordering);
    unsigned i = 0;
    for (; i < kBasicFeatures; ++i) {
      mb.addFeature(kFeatures[i].tag, kFeatures[i].flags);
      mb.addGsubPause(nullptr);
    }
    mb.addGsubPause(finalReordering);
    for (; i < kFeatureCount; ++i) mb.addFeature(kFeatures[i].tag, kFeatures[i].flags);
  }
  void overrideFeatures(MapBuilder& mb) const override {
    mb.disableFeature(makeTag('l', 'i', 'g', 'a'));
    mb.addGsubPause(clearSyllables);
  }
  std::shared_ptr<void> createData(const Plan& plan) const override {
    auto d = std::make_shared<IndicData>();
    for (const IndicConfig& c : kConfigs)
      if (*c.iso && scriptIs(plan.script, c.iso)) d->config = &c;
    d->oldSpec = d->config->hasOldSpec && (plan.map.chosenScript[0] & 0xFF) != '2';
    // Zero-context would-substitute for new-spec tags (Bengali new-spec testing) but not for old-spec ones
    // or Malayalam (both old and new allow context there).
    bool zeroContext = !d->oldSpec && !scriptIs(plan.script, "Mlym");
    d->rphf.init(plan.map, makeTag('r', 'p', 'h', 'f'), zeroContext);
    d->pref.init(plan.map, makeTag('p', 'r', 'e', 'f'), zeroContext);
    d->blwf.init(plan.map, makeTag('b', 'l', 'w', 'f'), zeroContext);
    d->pstf.init(plan.map, makeTag('p', 's', 't', 'f'), zeroContext);
    d->vatu.init(plan.map, makeTag('v', 'a', 't', 'u'), zeroContext);
    for (unsigned i = 0; i < kFeatureCount; ++i)
      d->masks[i] = (kFeatures[i].flags & kFeatureGlobal) ? 0 : plan.map.oneMask(kFeatures[i].tag);
    return d;
  }
  void preprocessText(const Plan&, Buffer& b, const FontScale&) const override { preprocessVowelConstraints(b); }
  bool decompose(uint32_t ab, uint32_t& a, uint32_t& b) const override {
    // Kept precomposed: DEVANAGARI RRA, BENGALI RRA and RHA (HarfBuzz #779), TAMIL AU.
    if (ab == 0x0931 || ab == 0x09DC || ab == 0x09DD || ab == 0x0B94) return false;
    return ShaperHooks::decompose(ab, a, b);
  }
  bool compose(uint32_t a, uint32_t b, uint32_t& ab) const override {
    if (isMarkGc(static_cast<uint8_t>(unicode::generalCategory(a)))) return false;  // keep split matras split
    if (a == 0x09AF && b == 0x09BC) {  // BENGALI YYA, composition-excluded
      ab = 0x09DF;
      return true;
    }
    return ShaperHooks::compose(a, b, ab);
  }
  void setupMasks(const Plan&, Buffer& b, const FontScale&) const override {
    for (GlyphInfo& g : b.info) {
      uint16_t c = indicCategories(g.codepoint);
      g.shaperCategory = static_cast<uint8_t>(c & 0xFF);
      g.shaperPosition = static_cast<uint8_t>(c >> 8);
    }
  }
  NormalizationMode normalizationPreference() const override { return NormalizationMode::ComposedDiacriticsNoShortCircuit; }
  ZeroWidthMarks zeroWidthMarks() const override { return ZeroWidthMarks::None; }
  bool fallbackPosition() const override { return false; }
};

}  // namespace

const ScriptShaper& indicShaper() {
  static const IndicShaper shaper;
  return shaper;
}

}  // namespace web::fonts::complex
