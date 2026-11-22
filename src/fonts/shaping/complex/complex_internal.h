// Owner: shaping-complex. Internals shared by the complex shapers: character data lookups, the syllable
// scanner (Ragel `|* ... *|` longest-match semantics, as HarfBuzz's *-machine.rl files), dotted-circle
// insertion for broken clusters (hb-ot-shaper-syllabic.cc), GSUB would-substitute tests
// (hb_ot_layout_lookup_would_substitute), vowel constraints (hb-ot-shaper-vowel-constraints.cc) and the
// per-plan data plumbing between the dispatching router (complex_shaper.cpp) and each script's shaper.
//
// Reference behaviour is HarfBuzz as vendored in Chrome (hb-ot-shaper-*.cc); the specifications are
// Microsoft's OpenType script development documents ("Developing OpenType Fonts for <script>",
// https://learn.microsoft.com/typography/script-development/) and the Universal Shaping Engine spec.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "fonts/shaping/ot_layout.h"

namespace web::fonts::complex {

using namespace web::fonts::ot;

// --- Character data (complex_data.cpp) ------------------------------------------------------------

enum JoiningType : uint8_t { kJtU = 0, kJtL, kJtR, kJtD, kJgAlaph, kJgDalathRish, kJtT, kJtX };
// The joining type of `u`, with X resolved by general category (T for Mn, Me and Cf; else U).
uint8_t joiningType(uint32_t u, uint8_t generalCategory);
// The script has characters of joining type L, R, D or C (HarfBuzz has_arabic_joining).
bool hasArabicJoining(unicode::Script script);
// Indic/Khmer/Myanmar category (low byte) and position (high byte) of `u` (hb_indic_get_categories).
uint16_t indicCategories(uint32_t u);
uint8_t useCategory(uint32_t u);

// Categories shared by the Indic, Khmer and Myanmar machines (hb-ot-shaper-indic-machine.rl exports).
enum IndicCategory : uint8_t {
  kCatX = 0, kCatC = 1, kCatV = 2, kCatN = 3, kCatH = 4, kCatZWNJ = 5, kCatZWJ = 6, kCatM = 7, kCatSM = 8,
  kCatA = 9, kCatPlaceholder = 10, kCatDottedCircle = 11, kCatRS = 12, kCatMPst = 13, kCatRepha = 14, kCatRa = 15,
  kCatCM = 16, kCatSymbol = 17, kCatCS = 18, kCatVAbv = 20, kCatVBlw = 21, kCatVPre = 22, kCatVPst = 23,
  kCatRobatic = 25, kCatXgroup = 26, kCatYgroup = 27, kCatAs = 32, kCatMH = 35, kCatMR = 36, kCatMW = 37,
  kCatMY = 38, kCatPT = 39, kCatVS = 40, kCatML = 41, kCatSMPst = 57,
};
// Visual positions in a syllable (hb-ot-shaper-indic.hh ot_position_t).
enum IndicPosition : uint8_t {
  kPosStart = 0, kPosRaToBecomeReph, kPosPreM, kPosPreC, kPosBaseC, kPosAfterMain, kPosAboveC, kPosBeforeSub,
  kPosBelowC, kPosAfterSub, kPosBeforePost, kPosPostC, kPosAfterPost, kPosSmvd, kPosEnd,
};
// USE categories (hb-ot-shaper-use-machine.rl exports).
enum UseCategory : uint8_t {
  kUseO = 0, kUseB = 1, kUseN = 4, kUseGB = 5, kUseCGJ = 6, kUseSUB = 11, kUseH = 12, kUseHN = 13, kUseZWNJ = 14,
  kUseWJ = 16, kUseR = 18, kUseVPre = 22, kUseVMPre = 23, kUseFAbv = 24, kUseFBlw = 25, kUseFPst = 26,
  kUseMAbv = 27, kUseMBlw = 28, kUseMPst = 29, kUseMPre = 30, kUseCMAbv = 31, kUseCMBlw = 32, kUseVAbv = 33,
  kUseVBlw = 34, kUseVPst = 35, kUseVMAbv = 37, kUseVMBlw = 38, kUseVMPst = 39, kUseSMAbv = 41, kUseSMBlw = 42,
  kUseCS = 43, kUseIS = 44, kUseFMAbv = 45, kUseFMBlw = 46, kUseFMPst = 47, kUseSk = 48, kUseG = 49, kUseJ = 50,
  kUseSB = 51, kUseSE = 52, kUseHVM = 53, kUseHM = 54, kUseHR = 55, kUseRK = 56,
};

constexpr uint64_t flag(unsigned x) { return x < 64 ? 1ull << x : 0; }

// --- Syllable scanner -------------------------------------------------------------------------------

// A regular language over categories (< 64), compiled to a Thompson NFA and run as a Ragel scanner: at each
// position the longest match of any token wins, ties going to the token listed first; a position no token
// matches is not possible because every machine ends with `any`. Matches are capped at kMaxSyllable symbols
// (HarfBuzz's Ragel DFA has no cap; real syllables are far shorter, and the cap bounds hostile input).
class SyllableMachine {
 public:
  static constexpr unsigned kMaxSyllable = 512;
  using P = int;
  P sym(std::initializer_list<unsigned> categories);
  P any();
  P seq(std::initializer_list<P> parts);
  P alt(std::initializer_list<P> parts);
  P opt(P p);
  P star(P p);
  P plus(P p) { return seq({p, star(p)}); }
  // Adds a scanner alternative; `type` is the syllable type it produces.
  void token(P pattern, uint8_t type);
  // Longest match at `start` of `cats[start, n)`: its length (0 when nothing matches) and token type.
  unsigned match(const uint8_t* cats, unsigned n, unsigned start, uint8_t& type) const;
  // Runs the scanner over the whole sequence and calls found(start, end, type) per syllable.
  template <typename F>
  void scan(const uint8_t* cats, unsigned n, F found) const {
    for (unsigned p = 0; p < n;) {
      uint8_t type = 0;
      unsigned len = match(cats, n, p, type);
      if (!len) len = 1;  // unreachable with a trailing `any`; keeps hostile tables from looping
      found(p, p + len, type);
      p += len;
    }
  }

 private:
  struct Node {
    enum Kind : uint8_t { Sym, Seq, Alt, Opt, Star } kind;
    uint64_t mask = 0;
    std::vector<P> children;
  };
  struct State {
    uint64_t mask = 0;  // symbol transition to `next`
    int next = -1;
    int eps[2] = {-1, -1};
    int token = -1;  // accepting state of token alternative `token`
  };
  int build(P node, int out);
  int newState();
  std::vector<Node> nodes_;
  std::vector<State> states_;
  std::vector<int> starts_;
  std::vector<uint8_t> types_;
};

// Assigns syllable serials (1..15, wrapping) and types to info[] from a machine scan of shaperCategory.
// `broken` is the machine's broken-cluster type; returns true when one was found.
bool findSyllables(const SyllableMachine& m, Buffer& b, uint8_t broken);

// _hb_next_syllable / foreach_syllable.
inline unsigned nextSyllable(const Buffer& b, unsigned start) {
  unsigned n = b.len();
  uint8_t s = b.info[start].syllable;
  while (++start < n && b.info[start].syllable == s) {}
  return start;
}
template <typename F>
void forEachSyllable(Buffer& b, F f) {
  for (unsigned start = 0, end; start < b.len(); start = end) {
    end = nextSyllable(b, start);
    f(start, end);
  }
}

// hb_syllabic_insert_dotted_circles: inserts U+25CC at the start of every broken cluster (after a leading
// repha when `rephaCategory` >= 0), when the font has the glyph. `position` < 0 leaves the position unset.
bool insertDottedCircles(const FontScale& font, Buffer& b, uint8_t brokenType, uint8_t dottedCircleCategory,
                         int rephaCategory = -1, int position = -1);

// hb_ot_layout_lookup_would_substitute over the lookups of the GSUB stage holding `feature`
// (hb_indic_would_substitute_feature_t): would any of them substitute exactly `glyphs`?
struct WouldSubstitute {
  void init(const Map& map, uint32_t feature, bool zeroContext);
  bool operator()(const Face& face, const uint32_t* glyphs, unsigned count) const;
  std::vector<unsigned> lookups;
  bool zeroContext = false;
};

// GSUB pause helpers (hb-ot-shape.cc _hb_clear_substitution_flags, hb_syllabic_clear_var).
bool clearSubstitutionFlags(const Plan&, const FontScale&, Buffer& b);
bool clearSyllables(const Plan&, const FontScale&, Buffer& b);

// _hb_preprocess_text_vowel_constraints: a dotted circle before vowel signs that would form a sequence
// looking like an independent vowel (Microsoft's USE spec, "Invalid vowel sequences").
void preprocessVowelConstraints(Buffer& b);

// The ligated / multiplied glyph-property helpers of hb-ot-layout.hh.
inline bool ligatedAndDidntMultiply(const GlyphInfo& g) { return isLigated(g) && !isMultiplied(g); }
inline void clearLigatedAndMultiplied(GlyphInfo& g) { g.glyphProps &= static_cast<uint16_t>(~(kPropsLigated | kPropsMultiplied)); }

// --- Shapers and their per-plan data ----------------------------------------------------------------

// A script shaper: HarfBuzz's hb_ot_shaper_t. `features` lists its default features in application order
// (ComplexShaper::collectFeatures); hooks get their own data back with shaperData().
class ScriptShaper : public ShaperHooks {
 public:
  virtual const char* name() const = 0;
  virtual std::vector<uint32_t> features() const = 0;
};

// The data a plan keeps for the router: the chosen shaper and that shaper's own data.
struct RouterData {
  const ShaperHooks* shaper = nullptr;
  std::shared_ptr<void> data;
};
template <typename T>
const T* shaperData(const Plan& plan) {
  const auto* r = static_cast<const RouterData*>(plan.shaperData.get());
  return r ? static_cast<const T*>(r->data.get()) : nullptr;
}

// Runs the GSUB pauses now when the face has no GSUB: HarfBuzz runs every stage's pause even without the
// table (hb_ot_map_t::apply), shaping-ot's applyLayout does not (see the contract request in the report).
// Called at the end of setupMasks; glyph ids are swapped into `codepoint` while the pauses run.
void runPausesWithoutGsub(const Plan& plan, const FontScale& font, Buffer& b);
// True while runPausesWithoutGsub has already run this buffer's pauses (they must not run twice).
bool pausesAlreadyRun(const Buffer& b);

// The plan whose text is being shaped on this thread (set by the router's preprocessText), and the script of
// the plan being built or shaped (set by the router before each hook; MapBuilder does not carry it).
const Plan* currentPlan();
unicode::Script currentScript();

const ScriptShaper& arabicShaper();
const ScriptShaper& hebrewShaper();
const ScriptShaper& thaiShaper();
const ScriptShaper& hangulShaper();
const ScriptShaper& indicShaper();
const ScriptShaper& khmerShaper();
const ScriptShaper& myanmarShaper();
const ScriptShaper& useShaper();

// Arabic joining for USE scripts with joining data (data_create_arabic / setup_masks_arabic_plan).
std::shared_ptr<void> createArabicData(const Plan& plan);
void setupArabicMasks(const void* arabicData, Buffer& b, unicode::Script script);

}  // namespace web::fonts::complex
