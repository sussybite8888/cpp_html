// Owner: shaping-complex. The Khmer and Myanmar shapers: HarfBuzz hb-ot-shaper-khmer.cc and
// hb-ot-shaper-myanmar.cc with the grammars of their *-machine.rl files.
//
// Specs: Microsoft "Developing OpenType Fonts for Khmer Script" (syllables; coeng + Ro becomes a pre-base form
// moved to the syllable start; pre-base vowels move to the start; features pref blwf abvf pstf cfar, then pres
// abvs blws psts; clig on) and "Developing OpenType Fonts for Myanmar Script" (kinzi = Ra + asat + halant moved
// after the base; medial Ra and left vowels before the base; features rphf pref blwf pstf, then pres abvs blws
// psts).
#include <algorithm>

#include "fonts/shaping/complex/complex_internal.h"
#include "unicode/properties.h"

namespace web::fonts::complex {

namespace {

// --- Khmer -------------------------------------------------------------------------------------------------

enum KhmerSyllable : uint8_t { kKhmerConsonant, kKhmerBroken, kKhmerNonKhmer };

const SyllableMachine& khmerMachine() {
  static const SyllableMachine m = [] {
    SyllableMachine m;
    auto S = [&m](std::initializer_list<unsigned> c) { return m.sym(c); };
    auto c = S({kCatC, kCatRa, kCatV});
    auto joiner = S({kCatZWJ, kCatZWNJ});
    auto cn = m.seq({c, m.opt(m.seq({m.opt(joiner), S({kCatRobatic})}))});
    auto xgroup = m.star(m.seq({m.star(joiner), S({kCatXgroup})}));
    auto ygroup = m.star(S({kCatYgroup}));
    auto matraGroup = m.seq({m.opt(S({kCatVPre})), xgroup, m.opt(S({kCatVBlw})), xgroup,
                             m.opt(m.seq({m.opt(joiner), S({kCatVAbv})})), xgroup, m.opt(S({kCatVPst}))});
    auto syllableTail = m.seq({xgroup, matraGroup, xgroup, m.opt(m.seq({S({kCatH}), c})), ygroup});
    auto broken = m.seq({m.opt(S({kCatRobatic})), m.star(m.seq({S({kCatH}), cn})), m.alt({S({kCatH}), syllableTail})});
    m.token(m.seq({m.alt({cn, S({kCatPlaceholder, kCatDottedCircle})}), broken}), kKhmerConsonant);
    m.token(broken, kKhmerBroken);
    m.token(m.any(), kKhmerNonKhmer);
    return m;
  }();
  return m;
}

enum KhmerFeature { kKhmerPref, kKhmerBlwf, kKhmerAbvf, kKhmerPstf, kKhmerCfar, kKhmerBasic = 5, kKhmerCount = 9 };
constexpr uint32_t kKhmerFeatures[kKhmerCount] = {
    makeTag('p', 'r', 'e', 'f'), makeTag('b', 'l', 'w', 'f'), makeTag('a', 'b', 'v', 'f'), makeTag('p', 's', 't', 'f'),
    makeTag('c', 'f', 'a', 'r'), makeTag('p', 'r', 'e', 's'), makeTag('a', 'b', 'v', 's'), makeTag('b', 'l', 'w', 's'),
    makeTag('p', 's', 't', 's')};

struct KhmerData {
  uint32_t masks[kKhmerCount] = {};
};

bool setupKhmerSyllables(const Plan&, const FontScale&, Buffer& b) {
  if (pausesAlreadyRun(b)) return false;
  findSyllables(khmerMachine(), b, kKhmerBroken);
  forEachSyllable(b, [&](unsigned s, unsigned e) { b.unsafeToBreak(s, e); });
  return false;
}

// Khmer spec, "Reorder characters": coeng + Ro (at most the first two coengs) moves to the start and gets
// pref; everything after it gets cfar. A pre-base vowel moves to the start.
void reorderKhmerSyllable(const KhmerData& d, Buffer& b, unsigned start, unsigned end) {
  std::vector<GlyphInfo>& info = b.info;
  uint32_t mask = d.masks[kKhmerBlwf] | d.masks[kKhmerAbvf] | d.masks[kKhmerPstf];
  for (unsigned i = start + 1; i < end; ++i) info[i].mask |= mask;
  unsigned coengs = 0;
  for (unsigned i = start + 1; i < end; ++i) {
    if (info[i].shaperCategory == kCatH && coengs <= 2 && i + 1 < end) {
      ++coengs;
      if (info[i + 1].shaperCategory == kCatRa) {
        for (unsigned j = 0; j < 2; ++j) info[i + j].mask |= d.masks[kKhmerPref];
        b.mergeClusters(start, i + 2);
        GlyphInfo t0 = info[i], t1 = info[i + 1];
        std::move_backward(info.begin() + start, info.begin() + i, info.begin() + i + 2);
        info[start] = t0;
        info[start + 1] = t1;
        if (d.masks[kKhmerCfar])
          for (unsigned j = i + 2; j < end; ++j) info[j].mask |= d.masks[kKhmerCfar];
        coengs = 2;  // done
      }
    } else if (info[i].shaperCategory == kCatVPre) {
      b.mergeClusters(start, i + 1);
      GlyphInfo t = info[i];
      std::move_backward(info.begin() + start, info.begin() + i, info.begin() + i + 1);
      info[start] = t;
    }
  }
}

bool reorderKhmer(const Plan& plan, const FontScale& font, Buffer& b) {
  const KhmerData* d = shaperData<KhmerData>(plan);
  if (!d || pausesAlreadyRun(b)) return false;
  bool ret = insertDottedCircles(font, b, kKhmerBroken, kCatDottedCircle);
  forEachSyllable(b, [&](unsigned s, unsigned e) {
    uint8_t type = b.info[s].syllable & 0x0F;
    if (type == kKhmerConsonant || type == kKhmerBroken) reorderKhmerSyllable(*d, b, s, e);
  });
  return ret;
}

class KhmerShaper final : public ScriptShaper {
 public:
  const char* name() const override { return "khmer"; }
  std::vector<uint32_t> features() const override {
    std::vector<uint32_t> f = {makeTag('l', 'o', 'c', 'l'), makeTag('c', 'c', 'm', 'p')};
    f.insert(f.end(), std::begin(kKhmerFeatures), std::end(kKhmerFeatures));
    f.push_back(makeTag('c', 'l', 'i', 'g'));
    return f;
  }
  void collectFeatures(MapBuilder& mb) const override {
    mb.addGsubPause(setupKhmerSyllables);
    mb.addGsubPause(reorderKhmer);
    // Uniscribe does not pause between the basic features (Khmer spec).
    mb.enableFeature(makeTag('l', 'o', 'c', 'l'), kFeaturePerSyllable);
    mb.enableFeature(makeTag('c', 'c', 'm', 'p'), kFeaturePerSyllable);
    unsigned i = 0;
    for (; i < kKhmerBasic; ++i) mb.addFeature(kKhmerFeatures[i], kFeatureManualJoiners | kFeaturePerSyllable);
    mb.addGsubPause(clearSyllables);
    for (; i < kKhmerCount; ++i) mb.enableFeature(kKhmerFeatures[i], kFeatureManualJoiners);
  }
  void overrideFeatures(MapBuilder& mb) const override {
    mb.enableFeature(makeTag('c', 'l', 'i', 'g'));  // a required shaping feature in the Khmer spec
    mb.disableFeature(makeTag('l', 'i', 'g', 'a'));
  }
  std::shared_ptr<void> createData(const Plan& plan) const override {
    auto d = std::make_shared<KhmerData>();
    for (unsigned i = 0; i < kKhmerBasic; ++i) d->masks[i] = plan.map.oneMask(kKhmerFeatures[i]);
    return d;
  }
  bool decompose(uint32_t ab, uint32_t& a, uint32_t& b) const override {
    // Split vowels decompose into the pre-base E (U+17C1) and the vowel itself.
    if (ab == 0x17BE || ab == 0x17BF || ab == 0x17C0 || ab == 0x17C4 || ab == 0x17C5) {
      a = 0x17C1;
      b = ab;
      return true;
    }
    return ShaperHooks::decompose(ab, a, b);
  }
  bool compose(uint32_t a, uint32_t b, uint32_t& ab) const override {
    if (isMarkGc(static_cast<uint8_t>(unicode::generalCategory(a)))) return false;  // keep split vowels split
    return ShaperHooks::compose(a, b, ab);
  }
  void setupMasks(const Plan&, Buffer& b, const FontScale&) const override {
    for (GlyphInfo& g : b.info) g.shaperCategory = static_cast<uint8_t>(indicCategories(g.codepoint) & 0xFF);
  }
  NormalizationMode normalizationPreference() const override { return NormalizationMode::ComposedDiacriticsNoShortCircuit; }
  ZeroWidthMarks zeroWidthMarks() const override { return ZeroWidthMarks::None; }
  bool fallbackPosition() const override { return false; }
};

// --- Myanmar -----------------------------------------------------------------------------------------------

enum MyanmarSyllable : uint8_t { kMyanmarConsonant, kMyanmarBroken, kMyanmarNon };
// Myanmar machine aliases of the shared categories.
constexpr unsigned kCatIV = kCatV, kCatDB = kCatN, kCatGB = kCatPlaceholder;

const SyllableMachine& myanmarMachine() {
  static const SyllableMachine m = [] {
    SyllableMachine m;
    auto S = [&m](std::initializer_list<unsigned> c) { return m.sym(c); };
    auto j = S({kCatZWJ, kCatZWNJ});
    auto k = m.seq({S({kCatRa}), S({kCatAs}), S({kCatH})});
    auto sm = S({kCatSM, kCatSMPst});
    auto as = S({kCatAs});
    auto dbAs = m.opt(m.seq({S({kCatDB}), m.opt(as)}));
    auto medialGroup = m.seq({m.opt(S({kCatMY})), m.opt(as), m.opt(S({kCatMR})),
                              m.opt(m.seq({m.alt({m.seq({S({kCatMW}), m.opt(S({kCatMH})), m.opt(S({kCatML}))}),
                                                  m.seq({S({kCatMH}), m.opt(S({kCatML}))}), S({kCatML})}),
                                           m.opt(as)}))});
    auto mainVowelGroup = m.seq({m.star(m.seq({S({kCatVPre}), m.opt(S({kCatVS}))})), m.star(S({kCatVAbv})),
                                 m.star(S({kCatVBlw})), m.star(S({kCatA})), dbAs});
    auto postVowelGroup = m.seq({S({kCatVPst}), m.opt(S({kCatMH})), m.opt(S({kCatML})), m.star(as), m.star(S({kCatVAbv})),
                                 m.star(S({kCatA})), dbAs});
    auto toneGroup = m.alt({sm, m.seq({S({kCatPT}), m.star(S({kCatA})), m.opt(S({kCatDB})), m.opt(as)})});
    auto complexTail = m.seq({m.star(as), medialGroup, mainVowelGroup, m.star(postVowelGroup), m.star(toneGroup), m.opt(j)});
    auto syllableTail = m.seq({m.star(m.seq({S({kCatH}), S({kCatC, kCatRa, kCatIV}), m.opt(S({kCatVS}))})),
                               m.alt({S({kCatH}), complexTail})});
    m.token(m.seq({m.opt(m.alt({k, S({kCatCS})})), S({kCatC, kCatRa, kCatIV, kCatGB, kCatDottedCircle}), m.opt(S({kCatVS})),
                   syllableTail}),
            kMyanmarConsonant);
    m.token(S({kCatZWJ, kCatZWNJ, kCatSMPst}), kMyanmarNon);
    m.token(m.seq({m.opt(k), m.opt(S({kCatVS})), syllableTail}), kMyanmarBroken);
    m.token(m.any(), kMyanmarNon);
    return m;
  }();
  return m;
}

constexpr uint64_t kMyanmarConsonantFlags = flag(kCatC) | flag(kCatCS) | flag(kCatRa) | flag(kCatIV) | flag(kCatGB) |
                                            flag(kCatDottedCircle);
bool isMyanmarConsonant(const GlyphInfo& g) { return !isLigated(g) && (flag(g.shaperCategory) & kMyanmarConsonantFlags); }

bool setupMyanmarSyllables(const Plan&, const FontScale&, Buffer& b) {
  if (pausesAlreadyRun(b)) return false;
  findSyllables(myanmarMachine(), b, kMyanmarBroken);
  forEachSyllable(b, [&](unsigned s, unsigned e) { b.unsafeToBreak(s, e); });
  return false;
}

// Myanmar spec, "Reordering": kinzi after the base, medial Ra and pre-base vowels before it, below-base
// vowels and their anusvara after the medials, then a stable sort by position.
void reorderMyanmarSyllable(Buffer& b, unsigned start, unsigned end) {
  std::vector<GlyphInfo>& info = b.info;
  unsigned base = end;
  bool hasReph = false;
  unsigned limit = start;
  if (start + 3 <= end && info[start].shaperCategory == kCatRa && info[start + 1].shaperCategory == kCatAs &&
      info[start + 2].shaperCategory == kCatH) {
    limit += 3;
    base = start;
    hasReph = true;
  }
  if (!hasReph) base = limit;
  for (unsigned i = limit; i < end; ++i)
    if (isMyanmarConsonant(info[i])) {
      base = i;
      break;
    }
  unsigned i = start;
  for (; i < start + (hasReph ? 3 : 0); ++i) info[i].shaperPosition = kPosAfterMain;
  for (; i < base; ++i) info[i].shaperPosition = kPosPreC;
  if (i < end) info[i++].shaperPosition = kPosBaseC;
  uint8_t pos = kPosAfterMain;
  for (; i < end; ++i) {
    uint8_t cat = info[i].shaperCategory;
    if (cat == kCatMR) {
      info[i].shaperPosition = kPosPreC;  // pre-base reordering
    } else if (cat == kCatVPre) {
      info[i].shaperPosition = kPosPreM;  // left matra
    } else if (cat == kCatVS) {
      info[i].shaperPosition = info[i - 1].shaperPosition;
    } else if (pos == kPosAfterMain && cat == kCatVBlw) {
      info[i].shaperPosition = pos = kPosBelowC;
    } else if (pos == kPosBelowC && cat == kCatA) {
      info[i].shaperPosition = kPosBeforeSub;
    } else if (pos == kPosBelowC && cat == kCatVBlw) {
      info[i].shaperPosition = pos;
    } else if (pos == kPosBelowC && cat != kCatA) {
      info[i].shaperPosition = pos = kPosAfterSub;
    } else {
      info[i].shaperPosition = pos;
    }
  }
  b.sort(start, end, [](const GlyphInfo& x, const GlyphInfo& y) { return int(x.shaperPosition) - int(y.shaperPosition); });
  // Several left matras stay in logical order.
  unsigned firstLeft = end, lastLeft = end;
  for (unsigned k = start; k < end; ++k)
    if (info[k].shaperPosition == kPosPreM) {
      if (firstLeft == end) firstLeft = k;
      lastLeft = k;
    }
  if (firstLeft < lastLeft) {
    b.reverseRange(firstLeft, lastLeft + 1);
    unsigned k = firstLeft;
    for (unsigned j = k; j <= lastLeft; ++j)
      if (info[j].shaperCategory == kCatVPre) {
        b.reverseRange(k, j + 1);
        k = j + 1;
      }
  }
}

bool reorderMyanmar(const Plan&, const FontScale& font, Buffer& b) {
  if (pausesAlreadyRun(b)) return false;
  bool ret = insertDottedCircles(font, b, kMyanmarBroken, kCatDottedCircle);
  forEachSyllable(b, [&](unsigned s, unsigned e) {
    uint8_t type = b.info[s].syllable & 0x0F;
    if (type == kMyanmarConsonant || type == kMyanmarBroken) reorderMyanmarSyllable(b, s, e);
  });
  return ret;
}

class MyanmarShaper final : public ScriptShaper {
 public:
  const char* name() const override { return "myanmar"; }
  std::vector<uint32_t> features() const override {
    std::vector<uint32_t> f = {makeTag('l', 'o', 'c', 'l'), makeTag('c', 'c', 'm', 'p')};
    for (const char* t : {"rphf", "pref", "blwf", "pstf", "pres", "abvs", "blws", "psts"}) f.push_back(makeTag(t[0], t[1], t[2], t[3]));
    return f;
  }
  void collectFeatures(MapBuilder& mb) const override {
    mb.addGsubPause(setupMyanmarSyllables);
    mb.enableFeature(makeTag('l', 'o', 'c', 'l'), kFeaturePerSyllable);
    mb.enableFeature(makeTag('c', 'c', 'm', 'p'), kFeaturePerSyllable);
    mb.addGsubPause(reorderMyanmar);
    for (const char* t : {"rphf", "pref", "blwf", "pstf"}) {
      mb.enableFeature(makeTag(t[0], t[1], t[2], t[3]), kFeatureManualZwj | kFeaturePerSyllable);
      mb.addGsubPause(nullptr);
    }
    mb.addGsubPause(clearSyllables);
    for (const char* t : {"pres", "abvs", "blws", "psts"}) mb.enableFeature(makeTag(t[0], t[1], t[2], t[3]), kFeatureManualZwj);
  }
  void setupMasks(const Plan&, Buffer& b, const FontScale&) const override {
    for (GlyphInfo& g : b.info) g.shaperCategory = static_cast<uint8_t>(indicCategories(g.codepoint) & 0xFF);
  }
  NormalizationMode normalizationPreference() const override { return NormalizationMode::ComposedDiacriticsNoShortCircuit; }
  ZeroWidthMarks zeroWidthMarks() const override { return ZeroWidthMarks::ByGdefEarly; }
  bool fallbackPosition() const override { return false; }
};

}  // namespace

const ScriptShaper& khmerShaper() {
  static const KhmerShaper shaper;
  return shaper;
}

const ScriptShaper& myanmarShaper() {
  static const MyanmarShaper shaper;
  return shaper;
}

}  // namespace web::fonts::complex
