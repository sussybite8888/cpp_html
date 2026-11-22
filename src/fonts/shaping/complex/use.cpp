// Owner: shaping-complex. The Universal Shaping Engine: HarfBuzz hb-ot-shaper-use.cc with the cluster grammar of
// hb-ot-shaper-use-machine.rl.
//
// Spec: Microsoft "Creating and supporting OpenType fonts for the Universal Shaping Engine"
// (https://learn.microsoft.com/typography/script-development/use): character classes from the Unicode Indic
// properties (complex_data.cpp), cluster validation with dotted circles for broken clusters, the stages
// preprocessing (locl ccmp nukt akhn), reordering (rphf, then pref; repha and pre-base glyphs move),
// orthographic unit shaping (rkrf abvf blwf half pstf vatu cjct), topographical features (isol init medi
// fina, or Arabic-style joining for scripts with joining types) and standard typographic presentation
// (abvs blws haln pres psts).
#include <algorithm>

#include "fonts/shaping/complex/complex_internal.h"
#include "unicode/properties.h"

namespace web::fonts::complex {

namespace {

enum UseSyllable : uint8_t {
  kViramaTerminated, kSakotTerminated, kStandard, kNumberJoinerTerminated, kNumeral, kSymbol, kHieroglyph, kBroken,
  kNonCluster,
};

const SyllableMachine& useMachine() {
  static const SyllableMachine m = [] {
    SyllableMachine m;
    auto S = [&m](std::initializer_list<unsigned> c) { return m.sym(c); };
    auto star = [&m](std::initializer_list<unsigned> c) { return m.star(m.sym(c)); };
    auto opt = [&m](std::initializer_list<unsigned> c) { return m.opt(m.sym(c)); };
    auto h = S({kUseH, kUseHVM, kUseIS, kUseSk});
    auto consonantModifiers = m.seq({star({kUseCMAbv}), star({kUseCMBlw}),
                                     m.star(m.seq({m.alt({m.seq({h, S({kUseB})}), S({kUseSUB})}), star({kUseCMAbv}),
                                                   star({kUseCMBlw})}))});
    auto medialConsonants = m.seq({opt({kUseMPre}), opt({kUseMAbv}), opt({kUseMBlw}), opt({kUseMPst})});
    auto dependentVowels =
        m.alt({m.seq({star({kUseVPre}), star({kUseVAbv}), star({kUseVBlw}), star({kUseVPst})}), S({kUseH})});
    auto vowelModifiers = m.seq({opt({kUseHVM}), star({kUseVMPre}), star({kUseVMAbv}), star({kUseVMBlw}), star({kUseVMPst})});
    auto finalConsonants = m.seq({star({kUseFAbv}), star({kUseFBlw}), star({kUseFPst})});
    auto finalModifiers = m.alt({m.seq({star({kUseFMAbv}), star({kUseFMBlw})}), opt({kUseFMPst})});
    auto start = m.seq({opt({kUseR, kUseCS}), S({kUseB, kUseGB})});
    auto middle = m.seq({consonantModifiers, medialConsonants, dependentVowels, vowelModifiers,
                         m.star(m.seq({S({kUseSk}), S({kUseB})}))});
    auto complexTail = m.seq({middle, finalConsonants, finalModifiers});
    auto numberJoinerTail = m.seq({m.star(m.seq({S({kUseHN}), S({kUseN})})), S({kUseHN})});
    auto numeralTail = m.plus(m.seq({S({kUseHN}), S({kUseN})}));
    auto symbolTail = m.alt({m.seq({m.plus(S({kUseSMAbv})), star({kUseSMBlw})}), m.plus(S({kUseSMBlw}))});
    auto viramaTail = m.seq({consonantModifiers, S({kUseIS, kUseRK})});
    auto sakotTail = m.seq({middle, S({kUseSk})});
    auto tail = m.alt({complexTail, sakotTail, symbolTail, viramaTail});
    auto zwnj = opt({kUseZWNJ});
    auto hieroglyphPart = m.seq({S({kUseG}), opt({kUseHR}), opt({kUseHM}), star({kUseSE})});
    m.token(m.seq({start, viramaTail, zwnj}), kViramaTerminated);
    m.token(m.seq({start, sakotTail, zwnj}), kSakotTerminated);
    m.token(m.seq({start, complexTail, zwnj}), kStandard);
    m.token(m.seq({S({kUseN}), numberJoinerTail, zwnj}), kNumberJoinerTerminated);
    m.token(m.seq({S({kUseN}), m.opt(numeralTail), zwnj}), kNumeral);
    m.token(m.seq({S({kUseO, kUseGB, kUseSB}), m.opt(tail), zwnj}), kSymbol);
    m.token(m.seq({star({kUseSB}), hieroglyphPart, m.star(m.seq({S({kUseJ}), star({kUseSB}), m.opt(hieroglyphPart)})), zwnj}),
            kHieroglyph);
    m.token(S({kUseFMPst}), kNonCluster);
    m.token(m.seq({opt({kUseR}), m.alt({tail, numberJoinerTail, numeralTail}), zwnj}), kBroken);
    m.token(m.any(), kNonCluster);
    return m;
  }();
  return m;
}

// find_syllables_use: the machine runs over the glyphs that are not CGJ and not a ZWNJ before a mark; the
// skipped glyphs join the syllable before them.
void findUseSyllables(Buffer& b) {
  unsigned n = b.len();
  std::vector<unsigned> kept;
  std::vector<uint8_t> cats;
  for (unsigned i = 0; i < n; ++i) {
    const GlyphInfo& g = b.info[i];
    if (g.shaperCategory == kUseCGJ) continue;
    if (g.shaperCategory == kUseZWNJ) {
      bool beforeMark = false;
      for (unsigned j = i + 1; j < n; ++j)
        if (b.info[j].shaperCategory != kUseCGJ) {
          beforeMark = isUnicodeMark(b.info[j]);
          break;
        }
      if (beforeMark) continue;
    }
    kept.push_back(i);
    cats.push_back(g.shaperCategory);
  }
  unsigned serial = 1;
  useMachine().scan(cats.data(), static_cast<unsigned>(cats.size()), [&](unsigned s, unsigned e, uint8_t type) {
    unsigned from = kept[s], to = e < kept.size() ? kept[e] : n;
    for (unsigned i = from; i < to; ++i) b.info[i].syllable = static_cast<uint8_t>(serial << 4 | type);
    if (++serial == 16) serial = 1;
  });
}

constexpr uint32_t kTopographical[4] = {makeTag('i', 's', 'o', 'l'), makeTag('i', 'n', 'i', 't'),
                                        makeTag('m', 'e', 'd', 'i'), makeTag('f', 'i', 'n', 'a')};
enum JoiningForm : uint8_t { kFormIsol, kFormInit, kFormMedi, kFormFina, kFormNone };

struct UseData {
  uint32_t rphfMask = 0;
  std::shared_ptr<void> arabic;  // joining data for scripts with Arabic joining
};

// setup_topographical_masks: without joining data, clusters take isol/init/medi/fina by their neighbours.
void setupTopographicalMasks(const Plan& plan, const UseData& d, Buffer& b) {
  if (d.arabic) return;
  uint32_t masks[4], all = 0;
  for (unsigned i = 0; i < 4; ++i) {
    masks[i] = plan.map.oneMask(kTopographical[i]);
    if (masks[i] == plan.map.globalMask) masks[i] = 0;
    all |= masks[i];
  }
  if (!all) return;
  uint32_t other = ~all;
  unsigned lastStart = 0;
  uint8_t lastForm = kFormNone;
  forEachSyllable(b, [&](unsigned start, unsigned end) {
    uint8_t type = b.info[start].syllable & 0x0F;
    if (type == kHieroglyph || type == kNonCluster) {
      lastForm = kFormNone;
    } else {
      bool join = lastForm == kFormFina || lastForm == kFormIsol;
      if (join) {
        lastForm = lastForm == kFormFina ? kFormMedi : kFormInit;
        for (unsigned i = lastStart; i < start; ++i) b.info[i].mask = (b.info[i].mask & other) | masks[lastForm];
      }
      lastForm = join ? kFormFina : kFormIsol;
      for (unsigned i = start; i < end; ++i) b.info[i].mask = (b.info[i].mask & other) | masks[lastForm];
    }
    lastStart = start;
  });
}

bool setupUseSyllables(const Plan& plan, const FontScale&, Buffer& b) {
  const UseData* d = shaperData<UseData>(plan);
  if (!d || pausesAlreadyRun(b)) return false;
  findUseSyllables(b);
  forEachSyllable(b, [&](unsigned s, unsigned e) { b.unsafeToBreak(s, e); });
  // setup_rphf_mask: a repha, or the first three glyphs of a cluster, may form a reph.
  if (d->rphfMask)
    forEachSyllable(b, [&](unsigned s, unsigned e) {
      unsigned limit = b.info[s].shaperCategory == kUseR ? 1 : std::min(3u, e - s);
      for (unsigned i = s; i < s + limit; ++i) b.info[i].mask |= d->rphfMask;
    });
  setupTopographicalMasks(plan, *d, b);
  return false;
}

// record_rphf_use: the first substituted glyph under the rphf mask is a repha now.
bool recordRphf(const Plan& plan, const FontScale&, Buffer& b) {
  const UseData* d = shaperData<UseData>(plan);
  if (!d || !d->rphfMask || pausesAlreadyRun(b)) return false;
  forEachSyllable(b, [&](unsigned s, unsigned e) {
    for (unsigned i = s; i < e && (b.info[i].mask & d->rphfMask); ++i)
      if (isSubstituted(b.info[i])) {
        b.info[i].shaperCategory = kUseR;
        break;
      }
  });
  return false;
}

// record_pref_use: the first glyph pref substituted is a pre-base vowel-like glyph now.
bool recordPref(const Plan&, const FontScale&, Buffer& b) {
  if (pausesAlreadyRun(b)) return false;
  forEachSyllable(b, [&](unsigned s, unsigned e) {
    for (unsigned i = s; i < e; ++i)
      if (isSubstituted(b.info[i])) {
        b.info[i].shaperCategory = kUseVPre;
        break;
      }
  });
  return false;
}

bool isUseHalant(const GlyphInfo& g) {
  return (g.shaperCategory == kUseH || g.shaperCategory == kUseHVM || g.shaperCategory == kUseIS) && !isLigated(g);
}

constexpr uint64_t kPostBaseFlags = flag(kUseFAbv) | flag(kUseFBlw) | flag(kUseFPst) | flag(kUseFMAbv) | flag(kUseFMBlw) |
                                    flag(kUseFMPst) | flag(kUseMAbv) | flag(kUseMBlw) | flag(kUseMPst) | flag(kUseMPre) |
                                    flag(kUseVAbv) | flag(kUseVBlw) | flag(kUseVPst) | flag(kUseVPre) | flag(kUseVMAbv) |
                                    flag(kUseVMBlw) | flag(kUseVMPst) | flag(kUseVMPre);

// USE spec, "Reordering": a repha moves before the first post-base glyph (or to the end); pre-base glyphs
// (VPre, VMPre that are not ligature components) move to the cluster start or after the last halant.
void reorderUseSyllable(Buffer& b, unsigned start, unsigned end) {
  uint8_t type = b.info[start].syllable & 0x0F;
  if (!(flag(type) & (flag(kViramaTerminated) | flag(kSakotTerminated) | flag(kStandard) | flag(kSymbol) | flag(kBroken))))
    return;
  std::vector<GlyphInfo>& info = b.info;
  if (info[start].shaperCategory == kUseR && end - start > 1) {
    for (unsigned i = start + 1; i < end; ++i) {
      bool postBase = (flag(info[i].shaperCategory) & kPostBaseFlags) || isUseHalant(info[i]);
      if (postBase || i == end - 1) {
        if (postBase) --i;
        b.mergeClusters(start, i + 1);
        GlyphInfo t = info[start];
        std::move(info.begin() + start + 1, info.begin() + i + 1, info.begin() + start);
        info[i] = t;
        break;
      }
    }
  }
  unsigned j = start;
  for (unsigned i = start; i < end; ++i) {
    uint64_t f = flag(info[i].shaperCategory);
    if (isUseHalant(info[i])) {
      j = i + 1;  // a halant: later pre-base glyphs move after it
    } else if ((f & (flag(kUseVPre) | flag(kUseVMPre))) && ligComp(info[i]) == 0 && j < i) {
      b.mergeClusters(j, i + 1);
      GlyphInfo t = info[i];
      std::move_backward(info.begin() + j, info.begin() + i, info.begin() + i + 1);
      info[j] = t;
    }
  }
}

bool reorderUse(const Plan&, const FontScale& font, Buffer& b) {
  if (pausesAlreadyRun(b)) return false;
  bool ret = insertDottedCircles(font, b, kBroken, kUseB, kUseR);
  forEachSyllable(b, [&](unsigned s, unsigned e) { reorderUseSyllable(b, s, e); });
  return ret;
}

class UseShaper final : public ScriptShaper {
 public:
  const char* name() const override { return "use"; }
  std::vector<uint32_t> features() const override {
    std::vector<uint32_t> f;
    for (const char* t : {"locl", "ccmp", "nukt", "akhn", "rphf", "pref", "rkrf", "abvf", "blwf", "half", "pstf", "vatu",
                          "cjct", "isol", "init", "medi", "fina", "abvs", "blws", "haln", "pres", "psts"})
      f.push_back(makeTag(t[0], t[1], t[2], t[3]));
    return f;
  }
  void collectFeatures(MapBuilder& mb) const override {
    auto tag = [](const char* t) { return makeTag(t[0], t[1], t[2], t[3]); };
    mb.addGsubPause(setupUseSyllables);
    // Default glyph pre-processing group.
    mb.enableFeature(tag("locl"), kFeaturePerSyllable);
    mb.enableFeature(tag("ccmp"), kFeaturePerSyllable);
    mb.enableFeature(tag("nukt"), kFeaturePerSyllable);
    mb.enableFeature(tag("akhn"), kFeatureManualZwj | kFeaturePerSyllable);
    // Reordering group.
    mb.addGsubPause(clearSubstitutionFlags);
    mb.addFeature(tag("rphf"), kFeatureManualZwj | kFeaturePerSyllable);
    mb.addGsubPause(recordRphf);
    mb.addGsubPause(clearSubstitutionFlags);
    mb.enableFeature(tag("pref"), kFeatureManualZwj | kFeaturePerSyllable);
    mb.addGsubPause(recordPref);
    // Orthographic unit shaping group.
    for (const char* t : {"rkrf", "abvf", "blwf", "half", "pstf", "vatu", "cjct"})
      mb.enableFeature(tag(t), kFeatureManualZwj | kFeaturePerSyllable);
    mb.addGsubPause(reorderUse);
    mb.addGsubPause(clearSyllables);
    // Topographical features.
    for (uint32_t t : kTopographical) mb.addFeature(t);
    mb.addGsubPause(nullptr);
    // Standard typographic presentation.
    for (const char* t : {"abvs", "blws", "haln", "pres", "psts"}) mb.enableFeature(tag(t), kFeatureManualZwj);
  }
  std::shared_ptr<void> createData(const Plan& plan) const override {
    auto d = std::make_shared<UseData>();
    d->rphfMask = plan.map.oneMask(makeTag('r', 'p', 'h', 'f'));
    if (hasArabicJoining(plan.script)) d->arabic = createArabicData(plan);
    return d;
  }
  void preprocessText(const Plan&, Buffer& b, const FontScale&) const override { preprocessVowelConstraints(b); }
  bool compose(uint32_t a, uint32_t b, uint32_t& ab) const override {
    if (isMarkGc(static_cast<uint8_t>(unicode::generalCategory(a)))) return false;  // keep split matras split
    return ShaperHooks::compose(a, b, ab);
  }
  void setupMasks(const Plan& plan, Buffer& b, const FontScale&) const override {
    const UseData* d = shaperData<UseData>(plan);
    if (d && d->arabic) setupArabicMasks(d->arabic.get(), b, plan.script);
    for (GlyphInfo& g : b.info) g.shaperCategory = useCategory(g.codepoint);
  }
  NormalizationMode normalizationPreference() const override { return NormalizationMode::ComposedDiacriticsNoShortCircuit; }
  ZeroWidthMarks zeroWidthMarks() const override { return ZeroWidthMarks::ByGdefEarly; }
  bool fallbackPosition() const override { return false; }
};

}  // namespace

const ScriptShaper& useShaper() {
  static const UseShaper shaper;
  return shaper;
}

}  // namespace web::fonts::complex
