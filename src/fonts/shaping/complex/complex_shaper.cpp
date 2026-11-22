// Owner: shaping-complex. complexShaperFor(): the shaper of each script as HarfBuzz's hb_ot_shaper_categorize
// chooses it (hb-ot-shaper.hh), the shared syllable machinery (hb-ot-shaper-syllabic.cc), GSUB would-substitute
// tests (hb-ot-layout-gsubgpos.hh would_apply), vowel constraints and the character data lookups.
#include "fonts/shaping/complex/complex_shaper.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <mutex>

#include "fonts/shaping/complex/complex_data.h"
#include "fonts/shaping/complex/complex_internal.h"
#include "unicode/properties.h"

namespace web::fonts::complex {

namespace {

// Index of the last change point <= u in a table of `cp << shift | value` entries, or -1.
long changePoint(const uint32_t* table, size_t count, uint32_t u, unsigned shift) {
  size_t lo = 0, hi = count;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if ((table[mid] >> shift) <= u) lo = mid + 1;
    else hi = mid;
  }
  return static_cast<long>(lo) - 1;
}

}  // namespace

uint8_t joiningType(uint32_t u, uint8_t gc) {
  long i = changePoint(complex_data::kJoining, complex_data::kJoiningCount, u, 8);
  uint8_t t = i < 0 ? kJtX : static_cast<uint8_t>(complex_data::kJoining[i] & 0xFF);
  if (t != kJtX) return t;
  auto g = static_cast<unicode::GeneralCategory>(gc);
  return g == unicode::GeneralCategory::Mn || g == unicode::GeneralCategory::Me || g == unicode::GeneralCategory::Cf
             ? kJtT
             : kJtU;
}

bool hasArabicJoining(unicode::Script script) {
  // gen-arabic-joining-list.py: the scripts (other than Common and Inherited) of characters whose joining type
  // is neither T nor U.
  static const std::bitset<256> scripts = [] {
    std::bitset<256> s;
    for (size_t i = 0; i + 1 < complex_data::kJoiningCount; ++i) {
      uint32_t t = complex_data::kJoining[i] & 0xFF;
      if (t < kJtL || t > kJgDalathRish) continue;
      for (uint32_t u = complex_data::kJoining[i] >> 8; u < complex_data::kJoining[i + 1] >> 8; ++u) {
        unicode::Script sc = unicode::script(u);
        if (sc != unicode::Script::Common && sc != unicode::Script::Inherited) s.set(static_cast<size_t>(sc));
      }
    }
    return s;
  }();
  return scripts.test(static_cast<size_t>(script) & 0xFF);
}

uint16_t indicCategories(uint32_t u) {
  long i = changePoint(complex_data::kIndic, complex_data::kIndicCount, u, 10);
  if (i < 0) return static_cast<uint16_t>(kPosEnd << 8);
  uint32_t v = complex_data::kIndic[i];
  return static_cast<uint16_t>(((v >> 4) & 0x3F) | ((v & 0xF) << 8));
}

uint8_t useCategory(uint32_t u) {
  long i = changePoint(complex_data::kUse, complex_data::kUseCount, u, 8);
  return i < 0 ? kUseO : static_cast<uint8_t>(complex_data::kUse[i] & 0xFF);
}

// --- Syllable machine ---------------------------------------------------------------------------------

SyllableMachine::P SyllableMachine::sym(std::initializer_list<unsigned> categories) {
  Node n{Node::Sym, 0, {}};
  for (unsigned c : categories) n.mask |= flag(c);
  nodes_.push_back(n);
  return static_cast<P>(nodes_.size() - 1);
}

SyllableMachine::P SyllableMachine::any() {
  nodes_.push_back(Node{Node::Sym, ~0ull, {}});
  return static_cast<P>(nodes_.size() - 1);
}

SyllableMachine::P SyllableMachine::seq(std::initializer_list<P> parts) {
  nodes_.push_back(Node{Node::Seq, 0, parts});
  return static_cast<P>(nodes_.size() - 1);
}

SyllableMachine::P SyllableMachine::alt(std::initializer_list<P> parts) {
  nodes_.push_back(Node{Node::Alt, 0, parts});
  return static_cast<P>(nodes_.size() - 1);
}

SyllableMachine::P SyllableMachine::opt(P p) {
  nodes_.push_back(Node{Node::Opt, 0, {p}});
  return static_cast<P>(nodes_.size() - 1);
}

SyllableMachine::P SyllableMachine::star(P p) {
  nodes_.push_back(Node{Node::Star, 0, {p}});
  return static_cast<P>(nodes_.size() - 1);
}

int SyllableMachine::newState() {
  states_.emplace_back();
  return static_cast<int>(states_.size() - 1);
}

// Thompson construction with a continuation: the fragment for `node` leads to state `out`.
int SyllableMachine::build(P node, int out) {
  const Node n = nodes_[static_cast<size_t>(node)];
  switch (n.kind) {
    case Node::Sym: {
      int s = newState();
      states_[static_cast<size_t>(s)].mask = n.mask;
      states_[static_cast<size_t>(s)].next = out;
      return s;
    }
    case Node::Seq:
      for (size_t i = n.children.size(); i-- > 0;) out = build(n.children[i], out);
      return out;
    case Node::Alt: {
      // A chain of binary epsilon splits.
      int head = out;
      for (size_t i = n.children.size(); i-- > 0;) {
        int branch = build(n.children[i], out);
        if (i + 1 == n.children.size()) {
          head = branch;
          continue;
        }
        int s = newState();
        states_[static_cast<size_t>(s)].eps[0] = branch;
        states_[static_cast<size_t>(s)].eps[1] = head;
        head = s;
      }
      return head;
    }
    case Node::Opt: {
      int s = newState();
      int inner = build(n.children[0], out);
      states_[static_cast<size_t>(s)].eps[0] = inner;
      states_[static_cast<size_t>(s)].eps[1] = out;
      return s;
    }
    case Node::Star: {
      int loop = newState();
      int inner = build(n.children[0], loop);
      states_[static_cast<size_t>(loop)].eps[0] = inner;
      states_[static_cast<size_t>(loop)].eps[1] = out;
      return loop;
    }
  }
  return out;
}

void SyllableMachine::token(P pattern, uint8_t type) {
  int accept = newState();
  states_[static_cast<size_t>(accept)].token = static_cast<int>(types_.size());
  starts_.push_back(build(pattern, accept));
  types_.push_back(type);
}

namespace {
// Scratch state of match(), reused across calls on a thread: `mark` holds the stamp of the step that last
// added each state, so no per-call clearing is needed.
struct MatchScratch {
  std::vector<unsigned> mark;
  std::vector<int> cur, next, stack;
  unsigned stamp = 0;
};
}  // namespace

unsigned SyllableMachine::match(const uint8_t* cats, unsigned n, unsigned start, uint8_t& type) const {
  thread_local MatchScratch scratch;
  std::vector<unsigned>& mark = scratch.mark;
  if (mark.size() < states_.size()) mark.resize(states_.size(), 0);
  if (scratch.stamp > 0xF0000000u) {
    std::fill(mark.begin(), mark.end(), 0);
    scratch.stamp = 0;
  }
  std::vector<int>& cur = scratch.cur;
  std::vector<int>& next = scratch.next;
  std::vector<int>& stack = scratch.stack;
  cur.clear();
  stack.clear();
  unsigned& stamp = scratch.stamp;
  ++stamp;
  auto addClosure = [&](std::vector<int>& set, int s) {
    stack.push_back(s);
    while (!stack.empty()) {
      int t = stack.back();
      stack.pop_back();
      if (t < 0 || mark[static_cast<size_t>(t)] == stamp) continue;
      mark[static_cast<size_t>(t)] = stamp;
      const State& st = states_[static_cast<size_t>(t)];
      if (st.eps[0] >= 0 || st.eps[1] >= 0) {
        stack.push_back(st.eps[1]);
        stack.push_back(st.eps[0]);
      } else {
        set.push_back(t);
      }
    }
  };
  for (int s : starts_) addClosure(cur, s);
  unsigned best = 0;
  int bestToken = -1;
  for (unsigned i = start; !cur.empty(); ++i) {
    if (i > start) {
      int tok = -1;
      for (int s : cur) {
        int t = states_[static_cast<size_t>(s)].token;
        if (t >= 0 && (tok < 0 || t < tok)) tok = t;
      }
      if (tok >= 0) best = i - start, bestToken = tok;
    }
    if (i >= n || i - start >= kMaxSyllable) break;
    uint64_t bit = flag(cats[i]);
    ++stamp;
    next.clear();
    for (int s : cur) {
      const State& st = states_[static_cast<size_t>(s)];
      if (st.mask & bit) addClosure(next, st.next);
    }
    cur.swap(next);
  }
  type = bestToken >= 0 ? types_[static_cast<size_t>(bestToken)] : 0;
  return best;
}

bool findSyllables(const SyllableMachine& m, Buffer& b, uint8_t broken) {
  std::vector<uint8_t> cats(b.len());
  for (unsigned i = 0; i < b.len(); ++i) cats[i] = b.info[i].shaperCategory;
  unsigned serial = 1;
  bool hasBroken = false;
  m.scan(cats.data(), b.len(), [&](unsigned s, unsigned e, uint8_t type) {
    for (unsigned i = s; i < e; ++i) b.info[i].syllable = static_cast<uint8_t>(serial << 4 | type);
    hasBroken |= type == broken;
    if (++serial == 16) serial = 1;
  });
  return hasBroken;
}

bool insertDottedCircles(const FontScale& font, Buffer& b, uint8_t brokenType, uint8_t dottedCircleCategory,
                         int rephaCategory, int position) {
  bool any = false;
  for (const GlyphInfo& g : b.info) any |= (g.syllable & 0x0F) == brokenType;
  uint32_t glyph = 0;
  if (!any || !font.nominalGlyph(0x25CC, glyph)) return false;
  GlyphInfo dc;  // HarfBuzz zero-initializes it: general category 0 is CONTROL there
  dc.generalCategory = static_cast<uint8_t>(unicode::GeneralCategory::Cc);
  dc.codepoint = glyph;
  dc.glyphIndex = glyph;
  dc.shaperCategory = dottedCircleCategory;
  if (position >= 0) dc.shaperPosition = static_cast<uint8_t>(position);
  b.clearOutput();
  b.idx = 0;
  unsigned last = 0;
  while (b.idx < b.len() && b.successful) {
    unsigned syllable = b.cur().syllable;
    if (last != syllable && (syllable & 0x0F) == brokenType) {
      last = syllable;
      GlyphInfo g = dc;
      g.cluster = b.cur().cluster;
      g.mask = b.cur().mask;
      g.syllable = b.cur().syllable;
      if (rephaCategory >= 0)  // after a leading repha
        while (b.idx < b.len() && b.successful && last == b.cur().syllable &&
               b.cur().shaperCategory == static_cast<unsigned>(rephaCategory))
          b.nextGlyph();
      b.outputInfo(g);
    } else {
      b.nextGlyph();
    }
  }
  b.sync();
  return true;
}

bool clearSubstitutionFlags(const Plan&, const FontScale&, Buffer& b) {
  if (pausesAlreadyRun(b)) return false;
  for (GlyphInfo& g : b.info) g.glyphProps &= static_cast<uint16_t>(~kPropsSubstituted);
  return false;
}

bool clearSyllables(const Plan&, const FontScale&, Buffer&) {
  // hb_syllabic_clear_var only releases the buffer variable; the syllable values stay, as in HarfBuzz.
  return false;
}

// --- Would-substitute (OpenType GSUB would_apply of each lookup type) ---------------------------------

namespace {

bool matchesSequence(Table data, unsigned count, const uint32_t* glyphs, unsigned (*value)(Table, uint32_t, Table), Table aux,
                     size_t at) {
  for (unsigned i = 1; i < count; ++i)
    if (value(aux, glyphs[i], data.sub(at + 2 * static_cast<size_t>(i - 1))) != data.u16(at + 2 * static_cast<size_t>(i - 1)))
      return false;
  return true;
}

unsigned glyphValue(Table, uint32_t glyph, Table) { return glyph; }
unsigned classValue(Table classDef, uint32_t glyph, Table) { return classOf(classDef, glyph); }

// Context rule (format 1/2): inputCount, lookupCount, input[inputCount - 1].
bool contextRuleSet(Table set, const uint32_t* glyphs, unsigned count, unsigned (*value)(Table, uint32_t, Table), Table aux) {
  for (unsigned r = 0, n = set.u16(0); r < n; ++r) {
    Table rule = set.at16(2 + 2 * static_cast<size_t>(r));
    if (rule.u16(0) == count && matchesSequence(rule, count, glyphs, value, aux, 4)) return true;
  }
  return false;
}

// Chained rule: backtrack[], input[], lookahead[]; zero context requires empty backtrack and lookahead.
bool chainRuleSet(Table set, const uint32_t* glyphs, unsigned count, bool zeroContext, unsigned (*value)(Table, uint32_t, Table),
                  Table aux) {
  for (unsigned r = 0, n = set.u16(0); r < n; ++r) {
    Table rule = set.at16(2 + 2 * static_cast<size_t>(r));
    size_t backtrack = rule.u16(0);
    size_t inputAt = 2 + 2 * backtrack;
    unsigned input = rule.u16(inputAt);
    size_t lookaheadAt = inputAt + 2 + 2 * static_cast<size_t>(input ? input - 1 : 0);
    unsigned lookahead = rule.u16(lookaheadAt);
    if (zeroContext && (backtrack || lookahead)) continue;
    if (input == count && matchesSequence(rule, count, glyphs, value, aux, inputAt + 2)) return true;
  }
  return false;
}

bool subtableWouldApply(unsigned type, Table st, const uint32_t* glyphs, unsigned count, bool zeroContext, int depth) {
  if (depth > 2) return false;
  unsigned format = st.u16(0);
  switch (type) {
    case 1: case 2: case 3: case 8:  // single, multiple, alternate, reverse chaining single
      return count == 1 && coverageIndex(st.at16(2), glyphs[0]) != kNotCovered;
    case 4: {
      unsigned ci = coverageIndex(st.at16(2), glyphs[0]);
      if (ci == kNotCovered || ci >= st.u16(4)) return false;
      Table set = st.at16(6 + 2 * static_cast<size_t>(ci));
      for (unsigned l = 0, n = set.u16(0); l < n; ++l) {
        Table lig = set.at16(2 + 2 * static_cast<size_t>(l));
        if (lig.u16(2) != count) continue;
        bool ok = true;
        for (unsigned i = 1; i < count && ok; ++i) ok = lig.u16(4 + 2 * static_cast<size_t>(i - 1)) == glyphs[i];
        if (ok) return true;
      }
      return false;
    }
    case 5:
      if (coverageIndex(st.at16(2), glyphs[0]) == kNotCovered && format != 3) return false;
      if (format == 1) {
        unsigned ci = coverageIndex(st.at16(2), glyphs[0]);
        return ci < st.u16(4) && contextRuleSet(st.at16(6 + 2 * static_cast<size_t>(ci)), glyphs, count, glyphValue, Table());
      }
      if (format == 2) {
        Table classDef = st.at16(4);
        unsigned k = classOf(classDef, glyphs[0]);
        return k < st.u16(6) && contextRuleSet(st.at16(8 + 2 * static_cast<size_t>(k)), glyphs, count, classValue, classDef);
      }
      if (format == 3) {  // glyphCount, seqLookupCount, coverage offsets
        if (st.u16(2) != count || coverageIndex(st.at16(6), glyphs[0]) == kNotCovered) return false;
        for (unsigned i = 1; i < count; ++i)
          if (coverageIndex(st.at16(6 + 2 * static_cast<size_t>(i)), glyphs[i]) == kNotCovered) return false;
        return true;
      }
      return false;
    case 6:
      if (format == 1) {
        unsigned ci = coverageIndex(st.at16(2), glyphs[0]);
        return ci != kNotCovered && ci < st.u16(4) &&
               chainRuleSet(st.at16(6 + 2 * static_cast<size_t>(ci)), glyphs, count, zeroContext, glyphValue, Table());
      }
      if (format == 2) {
        if (coverageIndex(st.at16(2), glyphs[0]) == kNotCovered) return false;
        Table inputClassDef = st.at16(6);
        unsigned k = classOf(inputClassDef, glyphs[0]);
        return k < st.u16(10) &&
               chainRuleSet(st.at16(12 + 2 * static_cast<size_t>(k)), glyphs, count, zeroContext, classValue, inputClassDef);
      }
      if (format == 3) {
        size_t backtrack = st.u16(2);
        size_t inputAt = 4 + 2 * backtrack;
        unsigned input = st.u16(inputAt);
        unsigned lookahead = st.u16(inputAt + 2 + 2 * static_cast<size_t>(input));
        if ((zeroContext && (backtrack || lookahead)) || input != count) return false;
        for (unsigned i = 0; i < count; ++i)
          if (coverageIndex(st.at16(inputAt + 2 + 2 * static_cast<size_t>(i)), glyphs[i]) == kNotCovered) return false;
        return true;
      }
      return false;
    case 7:
      return format == 1 && st.u16(2) != 7 && subtableWouldApply(st.u16(2), st.at32(4), glyphs, count, zeroContext, depth + 1);
    default:
      return false;
  }
}

}  // namespace

void WouldSubstitute::init(const Map& map, uint32_t feature, bool zero) {
  zeroContext = zero;
  lookups.clear();
  const Map::FeatureMap* f = map.find(feature);
  if (!f) return;  // get_feature_stage: UINT_MAX, no lookups
  unsigned stage = f->stage[0];
  const auto& stages = map.stages[0];
  if (stage > stages.size()) return;
  size_t start = stage ? stages[stage - 1].lastLookup : 0;
  size_t end = stage < stages.size() ? stages[stage].lastLookup : map.lookups[0].size();
  for (size_t i = start; i < end && i < map.lookups[0].size(); ++i) lookups.push_back(map.lookups[0][i].index);
}

bool WouldSubstitute::operator()(const Face& face, const uint32_t* glyphs, unsigned count) const {
  if (!count) return false;
  for (unsigned index : lookups) {
    Table lookup = face.gsub.lookup(index);
    unsigned type = lookup.u16(0);
    for (unsigned s = 0, n = lookup.u16(4); s < n; ++s)
      if (subtableWouldApply(type, lookup.at16(6 + 2 * static_cast<size_t>(s)), glyphs, count, zeroContext, 0)) return true;
  }
  return false;
}

// --- Vowel constraints (hb-ot-shaper-vowel-constraints.cc, from ms-use/IndicShapingInvalidCluster.txt) ---

void preprocessVowelConstraints(Buffer& b) {
  using complex_data::kVowelConstraints;
  const size_t n = complex_data::kVowelConstraintsCount / 3;
  // The sequences of this run's script: those whose first character belongs to it.
  auto first = [&](size_t k) { return kVowelConstraints[3 * k]; };
  bool any = false;
  for (size_t k = 0; k < n && !any; ++k) any = unicode::script(first(k)) == b.script;
  if (!any) return;
  b.clearOutput();
  unsigned count = b.len();
  for (b.idx = 0; b.idx + 1 < count && b.successful;) {
    bool matched = false;
    uint32_t u = b.cur().codepoint, v = b.cur(1).codepoint;
    for (size_t k = 0; k < n && !matched; ++k) {
      if (first(k) != u || kVowelConstraints[3 * k + 1] != v || unicode::script(u) != b.script) continue;
      uint32_t w = kVowelConstraints[3 * k + 2];
      if (!w) {
        matched = true;
      } else if (b.idx + 2 < count && b.cur(2).codepoint == w) {
        b.nextGlyph();
        matched = true;
      }
    }
    b.nextGlyph();
    if (matched) {  // _output_with_dotted_circle
      if (GlyphInfo* dc = b.outputGlyph(0x25CC)) dc->uflags &= static_cast<uint16_t>(~kContinuation);
      b.nextGlyph();
    }
  }
  b.sync();
}

// --- GSUB-less faces --------------------------------------------------------------------------------------

namespace {
thread_local const Buffer* tPausesDone = nullptr;
thread_local bool tRunningPauses = false;
}  // namespace

bool pausesAlreadyRun(const Buffer& b) { return tPausesDone == &b && !tRunningPauses; }

void runPausesWithoutGsub(const Plan& plan, const FontScale& font, Buffer& b) {
  if (plan.face->gsub.valid()) {
    tPausesDone = nullptr;
    return;
  }
  for (GlyphInfo& g : b.info) std::swap(g.codepoint, g.glyphIndex);
  tRunningPauses = true;
  for (const Map::StageMap& stage : plan.map.stages[0])
    if (stage.pause) stage.pause(plan, font, b);
  tRunningPauses = false;
  tPausesDone = &b;
  for (GlyphInfo& g : b.info) std::swap(g.codepoint, g.glyphIndex);
}

// --- Router ----------------------------------------------------------------------------------------------

namespace {

constexpr uint32_t tag4(const char* t) { return makeTag(t[0], t[1], t[2], t[3]); }

enum class Family : uint8_t { None, Arabic, Thai, Hangul, Hebrew, Indic, Khmer, Myanmar, Use };

// hb_ot_shaper_categorize's script lists, by ISO 15924 code.
Family familyOf(unicode::Script script) {
  uint32_t iso = isoScriptTag(script);
  static const char kIndic[] = "BengDevaGujrGuruKndaMlymOryaTamlTelu";
  static const char kUse[] =
      "TibtMongSinhBuhdHanoTglgTagbLimbTaleBugiKharSyloTfngBaliNkooPhagChamKaliLepcRjngSaurSundEgypJavaKthiMtei"
      "LanaTavtBatkBrahMandCakmPlrdShrdTakrDuplGranKhojSindMahjManiModiHmngPhlpSiddTirhAhomMultAdlmBhksMarcNewa"
      "GonmSoyoZanbDogrGongRohgMakaMedfSogoSogdElymNandHmnpWchoChrsDiakKitsYeziCpmnOugrTnsaTotoVithKawiNagmGara"
      "GukhKraiOnaoSunuTodrTutgBerfSidtTayoTols";
  auto in = [iso](const char* list) {
    for (const char* p = list; *p; p += 4)
      if (tag4(p) == iso) return true;
    return false;
  };
  if (iso == tag4("Arab") || iso == tag4("Syrc")) return Family::Arabic;
  if (iso == tag4("Thai") || iso == tag4("Laoo")) return Family::Thai;
  if (iso == tag4("Hang")) return Family::Hangul;
  if (iso == tag4("Hebr")) return Family::Hebrew;
  if (iso == tag4("Khmr")) return Family::Khmer;
  if (iso == tag4("Mymr")) return Family::Myanmar;
  if (in(kIndic)) return Family::Indic;
  if (in(kUse)) return Family::Use;
  return Family::None;
}

thread_local const ShaperHooks* tCurrent = nullptr;
thread_local const Plan* tPlan = nullptr;
thread_local unicode::Script tScript = unicode::Script::Common;

class Router final : public ComplexShaper, public ShaperHooks {
 public:
  Router(unicode::Script s, Family f) : script_(s), family_(f) {}

  // hb_ot_shaper_categorize with the GSUB script the map chose. Arabic stays Arabic in vertical text (the
  // direction is not known when features are collected; the Arabic shaper does no joining there).
  const ShaperHooks& select(uint32_t gsubScript) const {
    bool dfltOrLatn = gsubScript == tag4("DFLT") || gsubScript == tag4("latn");
    switch (family_) {
      case Family::Arabic:
        return gsubScript != tag4("DFLT") || isoScriptTag(script_) == tag4("Arab") ? arabicShaper() : defaultShaperHooks();
      case Family::Thai: return thaiShaper();
      case Family::Hangul: return hangulShaper();
      case Family::Hebrew: return hebrewShaper();
      case Family::Khmer: return khmerShaper();
      case Family::Indic:
        if (dfltOrLatn) return defaultShaperHooks();
        return (gsubScript & 0xFF) == '3' ? useShaper() : indicShaper();
      case Family::Myanmar:
        return dfltOrLatn || gsubScript == tag4("mymr") ? defaultShaperHooks() : myanmarShaper();
      case Family::Use: return dfltOrLatn ? defaultShaperHooks() : useShaper();
      case Family::None: break;
    }
    return defaultShaperHooks();
  }
  const ShaperHooks& current() const { return tCurrent ? *tCurrent : defaultShaperHooks(); }
  static const ShaperHooks& of(const Plan& plan) {
    const auto* r = static_cast<const RouterData*>(plan.shaperData.get());
    return r && r->shaper ? *r->shaper : defaultShaperHooks();
  }

  // ComplexShaper.
  const char* name() const override {
    const ShaperHooks& s = select(0);
    return &s == &defaultShaperHooks() ? "default" : static_cast<const ScriptShaper&>(s).name();
  }
  void collectFeatures(std::vector<Feature>& out) const override {
    const ShaperHooks& s = select(0);
    if (&s == &defaultShaperHooks()) return;
    for (uint32_t t : static_cast<const ScriptShaper&>(s).features()) out.push_back({t, 1});
  }

  // ShaperHooks.
  void collectFeatures(MapBuilder& mb) const override {
    tScript = script_;
    tCurrent = &select(mb.chosenScript[0]);
    tCurrent->collectFeatures(mb);
  }
  void overrideFeatures(MapBuilder& mb) const override {
    tScript = script_;
    tCurrent = &select(mb.chosenScript[0]);
    tCurrent->overrideFeatures(mb);
  }
  std::shared_ptr<void> createData(const Plan& plan) const override {
    auto data = std::make_shared<RouterData>();
    data->shaper = &select(plan.map.chosenScript[0]);
    tCurrent = data->shaper;
    tScript = script_;
    data->data = data->shaper->createData(plan);
    return data;
  }
  void preprocessText(const Plan& plan, Buffer& b, const FontScale& font) const override {
    tCurrent = &of(plan);
    tPlan = &plan;
    tScript = script_;
    tPausesDone = nullptr;
    tCurrent->preprocessText(plan, b, font);
  }
  void postprocessGlyphs(const Plan& plan, Buffer& b, const FontScale& font) const override {
    of(plan).postprocessGlyphs(plan, b, font);
    tPausesDone = nullptr;
  }
  bool decompose(uint32_t ab, uint32_t& a, uint32_t& b) const override { return current().decompose(ab, a, b); }
  bool compose(uint32_t a, uint32_t b, uint32_t& ab) const override { return current().compose(a, b, ab); }
  void setupMasks(const Plan& plan, Buffer& b, const FontScale& font) const override {
    const ShaperHooks& s = of(plan);
    s.setupMasks(plan, b, font);
    if (&s != &defaultShaperHooks()) runPausesWithoutGsub(plan, font, b);
  }
  void reorderMarks(const Plan& plan, Buffer& b, unsigned start, unsigned end) const override {
    of(plan).reorderMarks(plan, b, start, end);
  }
  uint32_t gposTag() const override { return current().gposTag(); }
  NormalizationMode normalizationPreference() const override { return current().normalizationPreference(); }
  ZeroWidthMarks zeroWidthMarks() const override { return current().zeroWidthMarks(); }
  bool fallbackPosition() const override { return current().fallbackPosition(); }

 private:
  unicode::Script script_;
  Family family_;
};

}  // namespace

const Plan* currentPlan() { return tPlan; }
unicode::Script currentScript() { return tScript; }

}  // namespace web::fonts::complex

namespace web::fonts {

const ComplexShaper* complexShaperFor(unicode::Script script) {
  using namespace complex;
  static const std::array<std::unique_ptr<Router>, 256> routers = [] {
    std::array<std::unique_ptr<Router>, 256> r;
    for (size_t i = 0; i < static_cast<size_t>(unicode::Script::kCount) && i < r.size(); ++i) {
      auto s = static_cast<unicode::Script>(i);
      Family f = familyOf(s);
      if (f != Family::None) r[i] = std::make_unique<Router>(s, f);
    }
    return r;
  }();
  size_t i = static_cast<size_t>(script);
  return i < routers.size() ? routers[i].get() : nullptr;
}

}  // namespace web::fonts
