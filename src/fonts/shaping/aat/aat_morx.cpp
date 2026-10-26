// Owner: shaping-aat. The extended glyph metamorphosis table (`morx`) with its
// feature flags (`feat`, `ltag`).
//
// Spec: Apple TrueType Reference Manual, "The 'morx' table" (chains, feature
// subtables, subtable types 0 rearrangement, 1 contextual, 2 ligature,
// 4 noncontextual, 5 insertion), "The 'feat' table", "The 'ltag' table".
// Where the spec is silent (end-of-text actions, cursor placement after
// insertions, cluster merging) the behaviour is HarfBuzz's
// hb-aat-layout-morx-table.hh, which is what Chrome runs.
#include <algorithm>
#include <cctype>

#include "fonts/shaping/aat/aat_internal.h"

namespace web::fonts::aat {

// --- Feature mapping ---------------------------------------------------------------

namespace {

constexpr uint32_t tag(const char (&t)[5]) { return makeTag(t[0], t[1], t[2], t[3]); }

// OpenType feature tag -> AAT feature type, selector to enable, selector to
// disable (HarfBuzz hb-aat-layout.cc feature_mappings, sorted by tag; values
// from Apple's SFNTLayoutTypes / "Font Feature Registry").
const FeatureMapping kFeatureMappings[] = {
    {tag("afrc"), 11, 1, 0},  {tag("c2pc"), 38, 2, 0},  {tag("c2sc"), 38, 1, 0},  {tag("calt"), 36, 0, 1},
    {tag("case"), 33, 0, 1},  {tag("clig"), 1, 18, 19}, {tag("cpsp"), 33, 2, 3},  {tag("cswh"), 36, 4, 5},
    {tag("dlig"), 1, 4, 5},   {tag("expt"), 20, 10, 16}, {tag("frac"), 11, 2, 0}, {tag("fwid"), 22, 1, 7},
    {tag("halt"), 22, 6, 7},  {tag("hist"), 40, 0, 1},  {tag("hkna"), 34, 0, 1},  {tag("hlig"), 1, 20, 21},
    {tag("hngl"), 23, 1, 0},  {tag("hojo"), 20, 12, 16}, {tag("hwid"), 22, 2, 7}, {tag("ital"), 32, 2, 3},
    {tag("jp04"), 20, 11, 16}, {tag("jp78"), 20, 2, 16}, {tag("jp83"), 20, 3, 16}, {tag("jp90"), 20, 4, 16},
    {tag("liga"), 1, 2, 3},   {tag("lnum"), 21, 1, 2},  {tag("mgrk"), 15, 10, 11}, {tag("nlck"), 20, 13, 16},
    {tag("onum"), 21, 0, 2},  {tag("ordn"), 10, 3, 0},  {tag("palt"), 22, 5, 7},  {tag("pcap"), 37, 2, 0},
    {tag("pkna"), 22, 0, 7},  {tag("pnum"), 6, 1, 4},   {tag("pwid"), 22, 0, 7},  {tag("qwid"), 22, 4, 7},
    {tag("rlig"), 1, 0, 1},   {tag("ruby"), 28, 2, 3},  {tag("sinf"), 10, 4, 0},  {tag("smcp"), 37, 1, 0},
    {tag("smpl"), 20, 1, 16}, {tag("ss01"), 35, 2, 3},  {tag("ss02"), 35, 4, 5},  {tag("ss03"), 35, 6, 7},
    {tag("ss04"), 35, 8, 9},  {tag("ss05"), 35, 10, 11}, {tag("ss06"), 35, 12, 13}, {tag("ss07"), 35, 14, 15},
    {tag("ss08"), 35, 16, 17}, {tag("ss09"), 35, 18, 19}, {tag("ss10"), 35, 20, 21}, {tag("ss11"), 35, 22, 23},
    {tag("ss12"), 35, 24, 25}, {tag("ss13"), 35, 26, 27}, {tag("ss14"), 35, 28, 29}, {tag("ss15"), 35, 30, 31},
    {tag("ss16"), 35, 32, 33}, {tag("ss17"), 35, 34, 35}, {tag("ss18"), 35, 36, 37}, {tag("ss19"), 35, 38, 39},
    {tag("ss20"), 35, 40, 41}, {tag("subs"), 10, 2, 0}, {tag("sups"), 10, 1, 0},  {tag("swsh"), 36, 2, 3},
    {tag("titl"), 19, 4, 0},  {tag("tnam"), 20, 14, 16}, {tag("tnum"), 6, 0, 4},  {tag("trad"), 20, 0, 16},
    {tag("twid"), 22, 3, 7},  {tag("unic"), 3, 14, 15}, {tag("valt"), 22, 5, 7},  {tag("vert"), 4, 0, 1},
    {tag("vhal"), 22, 6, 7},  {tag("vkna"), 34, 2, 3},  {tag("vpal"), 22, 5, 7},  {tag("vrt2"), 4, 0, 1},
    {tag("vrtr"), 4, 2, 3},   {tag("zero"), 14, 4, 5},
};

// Feature types and selectors referenced by name (Font Feature Registry).
constexpr uint16_t kLetterCase = 3, kSmallCapsSelector = 3, kLowerCase = 37, kLowerCaseSmallCaps = 1;
constexpr uint16_t kCharacterAlternatives = 17, kLanguageTagType = 39;

// `feat` FeatureName record for `type` (the array is sorted by type).
// Returns {nSettings, featureFlags}; nSettings 0 = not exposed.
std::pair<unsigned, unsigned> featFeature(Blob feat, uint16_t type) {
  unsigned lo = 0, hi = feat.u16(4);
  while (lo < hi) {
    unsigned mid = (lo + hi) / 2;
    size_t at = 12 + static_cast<size_t>(mid) * 12;
    if (!feat.has(at, 12)) return {0, 0};
    uint16_t t = feat.u16(at);
    if (type < t) hi = mid;
    else if (type > t) lo = mid + 1;
    else return {feat.u16(at + 2), feat.u16(at + 8)};
  }
  return {0, 0};
}

constexpr unsigned kFeatExclusive = 0x8000;

int compareSettings(const FeatureSetting& a, const FeatureSetting& b) {
  // hb_aat_map_builder_t::feature_info_t::cmp: by type, then (for
  // non-exclusive features) by setting pair, then by request order.
  if (a.type != b.type) return a.type < b.type ? -1 : 1;
  if (!a.exclusive && (a.setting & ~1) != (b.setting & ~1)) return a.setting < b.setting ? -1 : 1;
  return a.seq < b.seq ? -1 : a.seq > b.seq ? 1 : 0;
}

// `ltag` string for index i (offset, length pairs after a 12-byte header).
std::string ltagLanguage(Blob ltag, unsigned i) {
  if (ltag.u32(0) != 1 || i >= ltag.u32(8)) return {};
  size_t rec = 12 + static_cast<size_t>(i) * 4;
  size_t off = ltag.u16(rec), length = ltag.u16(rec + 2);
  if (!ltag.has(rec, 4) || !ltag.has(off, length)) return {};
  return std::string(reinterpret_cast<const char*>(ltag.data + off), length);
}

// hb_language_matches: `language` equals `specific` or is a prefix of it
// ending at a subtag boundary (both normalized to lowercase with '-').
bool languageMatches(const std::string& language, StringView specific) {
  if (language.empty() || specific.empty()) return false;
  std::string s;
  for (size_t i = 0; i < specific.length(); ++i) {
    char16_t c = specific[i];
    s.push_back(c == '_' ? '-' : static_cast<char>(std::tolower(c < 128 ? static_cast<int>(c) : '?')));
  }
  std::string l;
  for (char c : language) l.push_back(c == '_' ? '-' : static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  if (l.size() > s.size() || s.compare(0, l.size(), l) != 0) return false;
  return s.size() == l.size() || s[l.size()] == '-';
}

}  // namespace

const FeatureMapping* findFeatureMapping(uint32_t t) {
  auto it = std::lower_bound(std::begin(kFeatureMappings), std::end(kFeatureMappings), t,
                             [](const FeatureMapping& m, uint32_t v) { return m.tag < v; });
  return it != std::end(kFeatureMappings) && it->tag == t ? it : nullptr;
}

std::vector<FeatureSetting> mapFeatures(Blob feat, const std::vector<Feature>& features) {
  std::vector<FeatureSetting> active;
  if (feat.u32(0) == 0) return active;  // no `feat` table: no user feature reaches morx
  for (const Feature& f : features) {
    FeatureSetting s;
    if (f.tag == tag("aalt")) {
      // aalt selects a character alternative by index (exclusive feature 17).
      if (!featFeature(feat, kCharacterAlternatives).first) continue;
      s = {kCharacterAlternatives, static_cast<uint16_t>(f.value), true, 0};
    } else {
      const FeatureMapping* m = findFeatureMapping(f.tag);
      if (!m) continue;
      auto [nSettings, flags] = featFeature(feat, m->type);
      if (!nSettings) {
        // Chain::compile_flags falls back to the deprecated small-caps setting,
        // so a font exposing only letter case still takes smcp.
        if (m->type != kLowerCase || m->selectorOn != kLowerCaseSmallCaps) continue;
        std::tie(nSettings, flags) = featFeature(feat, kLetterCase);
        if (!nSettings) continue;
      }
      s = {m->type, f.value ? m->selectorOn : m->selectorOff, (flags & kFeatExclusive) != 0, 0};
    }
    s.seq = static_cast<unsigned>(active.size()) + 1;
    active.push_back(s);
  }
  // hb_aat_map_builder_t::compile for global features: sort, then keep the
  // first entry of each run of equivalent settings.
  std::stable_sort(active.begin(), active.end(),
                   [](const FeatureSetting& a, const FeatureSetting& b) { return compareSettings(a, b) < 0; });
  std::vector<FeatureSetting> merged;
  for (const FeatureSetting& s : active) {
    if (merged.empty() || s.type != merged.back().type ||
        (!s.exclusive && (s.setting & ~1) != (merged.back().setting & ~1)))
      merged.push_back(s);
  }
  return merged;
}

std::vector<uint32_t> compileChainFlags(Blob morx, Blob ltag, const std::vector<FeatureSetting>& features,
                                        StringView language) {
  std::vector<uint32_t> out;
  auto requested = [&](uint16_t type, uint16_t setting) {
    return std::any_of(features.begin(), features.end(),
                       [&](const FeatureSetting& f) { return f.type == type && f.setting == setting; });
  };
  uint32_t chainCount = morx.u32(4);
  size_t at = 8;
  for (uint32_t c = 0; c < chainCount && morx.has(at, 16); ++c) {
    Blob chain = morx.sub(at, morx.u32(at + 4));
    uint32_t flags = chain.u32(0);
    uint32_t featureCount = chain.u32(8);
    for (uint32_t i = 0; i < featureCount && chain.has(16 + static_cast<size_t>(i) * 12, 12); ++i) {
      size_t f = 16 + static_cast<size_t>(i) * 12;
      uint16_t type = chain.u16(f), setting = chain.u16(f + 2);
      bool apply = requested(type, setting);
      // Deprecated small caps (letter case 3) also answers lower-case small caps.
      if (!apply && type == kLetterCase && setting == kSmallCapsSelector)
        apply = requested(kLowerCase, kLowerCaseSmallCaps);
      // Language tag features enable the setting whose ltag language matches.
      if (!apply && type == kLanguageTagType && setting) apply = languageMatches(ltagLanguage(ltag, setting - 1u), language);
      if (apply) {
        flags &= chain.u32(f + 8);  // disableFlags
        flags |= chain.u32(f + 4);  // enableFlags
      }
    }
    out.push_back(flags);
    uint32_t length = morx.u32(at + 4);
    if (length < 16) break;
    at += length;
  }
  return out;
}

// --- Subtables -------------------------------------------------------------------------

namespace {

using Entry = StateTable::Entry;

// Type 0: rearrangement (verbs 0-15 move up to two glyphs at either end of
// the marked range to the other end, optionally reversing them).
struct Rearrangement {
  static constexpr bool kInPlace = true;
  static constexpr uint16_t kMarkFirst = 0x8000, kMarkLast = 0x2000, kVerb = 0x000F;
  unsigned start = 0, end = 0;

  bool isActionable(const Entry& e) const { return (e.flags & kVerb) != 0; }
  bool isInitiable(const Entry& e) const { return (e.flags & kMarkFirst) != 0; }
  void transition(Buffer& b, const Entry& e) {
    if (e.flags & kMarkFirst) start = b.idx;
    if (e.flags & kMarkLast) end = std::min(b.idx + 1, b.len());
    if (!(e.flags & kVerb) || start >= end) return;
    // Two nibbles per verb, start side and end side: 0-2 = move that many
    // glyphs to the other side, 3 = move two and swap them.
    static constexpr uint8_t kMap[16] = {0x00, 0x10, 0x01, 0x11, 0x20, 0x30, 0x02, 0x03,
                                         0x12, 0x13, 0x21, 0x31, 0x22, 0x32, 0x23, 0x33};
    unsigned m = kMap[e.flags & kVerb];
    unsigned l = std::min(2u, m >> 4), r = std::min(2u, m & 0xFu);
    bool reverseL = (m >> 4) == 3, reverseR = (m & 0xF) == 3;
    if (end - start < l + r || end - start > kMaxContextLength) return;
    b.mergeClusters(start, std::min(b.idx + 1, b.len()));
    b.mergeClusters(start, end);
    std::vector<GlyphInfo>& info = b.info;
    GlyphInfo buf[4];
    std::copy(info.begin() + start, info.begin() + start + l, buf);
    std::copy(info.begin() + end - r, info.begin() + end, buf + 2);
    if (l != r) {  // slide the middle part, which may overlap its destination
      std::vector<GlyphInfo> middle(info.begin() + start + l, info.begin() + end - r);
      std::copy(middle.begin(), middle.end(), info.begin() + start + r);
    }
    std::copy(buf + 2, buf + 2 + r, info.begin() + start);
    std::copy(buf, buf + l, info.begin() + end - l);
    if (reverseL) std::swap(info[end - 1], info[end - 2]);
    if (reverseR) std::swap(info[start], info[start + 1]);
  }
};

// Type 1: contextual substitution through per-entry lookup tables for the
// marked and the current glyph.
struct Contextual {
  static constexpr bool kInPlace = true;
  static constexpr uint16_t kSetMark = 0x8000;
  Blob subtable, list;
  unsigned numGlyphs = 0;
  bool markSet = false;
  unsigned mark = 0;

  bool isActionable(const Entry& e) const { return e.data0 != 0xFFFF || e.data1 != 0xFFFF; }
  bool isInitiable(const Entry& e) const { return (e.flags & kSetMark) != 0; }
  std::optional<uint32_t> substitute(unsigned index, uint32_t glyph) const {
    if (index == 0xFFFF || !list.has(static_cast<size_t>(index) * 4, 4)) return std::nullopt;
    return lookupValue(list.sub(list.u32(static_cast<size_t>(index) * 4)), glyph, numGlyphs, 2);
  }
  void transition(Buffer& b, const Entry& e) {
    // CoreText applies neither substitution at end of text unless a mark was set.
    if (b.idx == b.len() && !markSet) return;
    if (b.len() == 0) return;
    if (mark < b.len()) {
      if (std::optional<uint32_t> g = substitute(e.data0, b.info[mark].codepoint)) {
        b.unsafeToBreak(mark, std::min(b.idx + 1, b.len()));
        replaceInPlace(b, mark, *g);
      }
    }
    unsigned i = std::min(b.idx, b.len() - 1);
    if (std::optional<uint32_t> g = substitute(e.data1, b.info[i].codepoint)) replaceInPlace(b, i, *g);
    if (e.flags & kSetMark) {
      markSet = true;
      mark = b.idx;
    }
  }
  static void replaceInPlace(Buffer& b, unsigned i, uint32_t g) {
    b.noteGlyph(g);
    b.info[i].codepoint = g;
    if (g == kDeletedGlyph) b.setDeleted(b.info[i]);
    b.setGlyphProps(b.info[i]);
  }
};

// Type 2: ligatures. Components are pushed on a stack; a ligature action list
// pops them, accumulating component-table offsets into a ligature index.
struct Ligature {
  static constexpr bool kInPlace = false;
  static constexpr uint16_t kSetComponent = 0x8000, kPerformAction = 0x2000;
  static constexpr uint32_t kActionLast = 0x80000000u, kActionStore = 0x40000000u, kActionOffset = 0x3FFFFFFFu;
  Blob ligActions, components, ligatures;
  unsigned matchLength = 0;
  unsigned matchPositions[kMaxContextLength] = {};

  bool isActionable(const Entry& e) const { return (e.flags & kPerformAction) != 0; }
  bool isInitiable(const Entry& e) const { return (e.flags & kSetComponent) != 0; }
  unsigned& position(unsigned i) { return matchPositions[i % kMaxContextLength]; }
  void transition(Buffer& b, const Entry& e) {
    if (e.flags & kSetComponent) {
      // Never mark the same index twice (DontAdvance loops).
      if (matchLength && position(matchLength - 1) == b.outLen()) --matchLength;
      position(matchLength++) = b.outLen();
    }
    if (!(e.flags & kPerformAction)) return;
    unsigned end = b.outLen();
    if (!matchLength || b.idx >= b.len()) return;
    unsigned cursor = matchLength;
    size_t action = static_cast<size_t>(e.data0) * 4;
    uint32_t ligatureIndex = 0, act = 0;
    do {
      if (!cursor) {  // stack underflow
        matchLength = 0;
        break;
      }
      if (!b.moveTo(position(--cursor))) return;
      if (!ligActions.has(action, 4)) break;
      act = ligActions.u32(action);
      uint32_t offset = act & kActionOffset;
      if (offset & 0x20000000u) offset |= 0xC0000000u;  // sign-extend the 30-bit offset
      uint32_t componentIndex = b.cur().codepoint + offset;
      if (!components.has(static_cast<size_t>(componentIndex) * 2, 2)) break;
      ligatureIndex += components.u16(static_cast<size_t>(componentIndex) * 2);
      if (act & (kActionStore | kActionLast)) {
        if (!ligatures.has(static_cast<size_t>(ligatureIndex) * 2, 2)) break;
        uint32_t lig = ligatures.u16(static_cast<size_t>(ligatureIndex) * 2);
        if (!replace(b, lig)) return;
        unsigned ligEnd = position(matchLength - 1) + 1;
        // Delete the remaining components, then merge the ligature's clusters.
        while (matchLength - 1 > cursor) {
          if (!b.moveTo(position(--matchLength))) return;
          if (!replace(b, kDeletedGlyph)) return;
        }
        if (!b.moveTo(ligEnd)) return;
        b.mergeOutClusters(position(cursor), b.outLen());
      }
      action += 4;
    } while (!(act & kActionLast));
    b.moveTo(end);
  }
  static bool replace(Buffer& b, uint32_t g) {
    if (b.idx >= b.len()) return false;
    b.noteGlyph(g);
    if (g == kDeletedGlyph) b.setDeleted(b.cur());
    GlyphInfo& c = b.cur();
    uint32_t saved = c.codepoint;
    c.codepoint = g;
    b.setGlyphProps(c);
    c.codepoint = saved;
    return b.replaceGlyph(g);
  }
};

// Type 5: insertion of glyph lists before or after the current or marked
// glyph. The kashida-like flags (0x2000, 0x1000) are parsed but not acted on,
// as in HarfBuzz (Chrome parity): both kinds are inserted as plain glyphs.
struct Insertion {
  static constexpr bool kInPlace = false;
  static constexpr uint16_t kSetMark = 0x8000, kCurrentInsertBefore = 0x0800, kMarkedInsertBefore = 0x0400,
                            kCurrentInsertCount = 0x03E0, kMarkedInsertCount = 0x001F;
  Blob actions;
  unsigned mark = 0;

  bool isActionable(const Entry& e) const {
    return (e.flags & (kCurrentInsertCount | kMarkedInsertCount)) && (e.data0 != 0xFFFF || e.data1 != 0xFFFF);
  }
  bool isInitiable(const Entry& e) const { return (e.flags & kSetMark) != 0; }
  bool insert(Buffer& b, unsigned index, unsigned count, bool before) {
    std::vector<uint32_t> glyphs;
    if (!actions.has(static_cast<size_t>(index) * 2, static_cast<size_t>(count) * 2)) count = 0;
    for (unsigned i = 0; i < count; ++i) glyphs.push_back(actions.u16((static_cast<size_t>(index) + i) * 2));
    if (b.idx < b.len() && !before && !b.copyGlyph()) return false;
    for (uint32_t g : glyphs) {
      b.noteGlyph(g);
      bool atEnd = b.idx >= b.len();
      if (atEnd) {
        if (b.out.empty() || !b.outputGlyph(g)) return false;
      }
      GlyphInfo& target = atEnd ? b.prev() : b.cur();
      if (g == kDeletedGlyph) b.setDeleted(target);
      if (!atEnd && !b.outputGlyph(g)) return false;
      b.setGlyphProps(b.prev());
    }
    if (b.idx < b.len() && !before) b.skipGlyph();
    return true;
  }
  void transition(Buffer& b, const Entry& e) {
    unsigned markLoc = b.outLen();
    if (e.data1 != 0xFFFF) {  // marked insertion
      unsigned count = e.flags & kMarkedInsertCount;
      if ((b.maxOps -= count) <= 0) return;
      unsigned end = b.outLen();
      if (!b.moveTo(mark)) return;
      if (!insert(b, e.data1, count, (e.flags & kMarkedInsertBefore) != 0)) return;
      if (!b.moveTo(end + count)) return;
      b.unsafeToBreakFromOutbuffer(mark, std::min(b.idx + 1, b.len()));
    }
    if (e.flags & kSetMark) mark = markLoc;
    if (e.data0 != 0xFFFF) {  // current insertion
      unsigned count = (e.flags & kCurrentInsertCount) >> 5;
      if ((b.maxOps -= count) <= 0) return;
      unsigned end = b.outLen();
      if (!insert(b, e.data0, count, (e.flags & kCurrentInsertBefore) != 0)) return;
      // Without DontAdvance the cursor moves past the inserted glyphs; with it,
      // the first inserted glyph is processed next (HarfBuzz issue 1224).
      b.moveTo((e.flags & kDontAdvance) ? end : end + count);
    }
  }
};

constexpr uint32_t kCoverageVertical = 0x80000000u, kCoverageBackwards = 0x40000000u,
                   kCoverageAllDirections = 0x20000000u, kCoverageLogical = 0x10000000u;

template <typename Ctx>
void runMachine(Blob body, unsigned dataWords, Ctx& ctx, Buffer& b, unsigned numGlyphs) {
  StateTable machine;
  if (machine.init(body, true, dataWords, numGlyphs) && bufferIntersectsMachine(machine, ctx, b)) drive(machine, ctx, b);
}

void applySubtable(Blob st, Buffer& b, unsigned numGlyphs) {
  uint32_t coverage = st.u32(4);
  Blob body = st.sub(12);
  switch (coverage & 0xFF) {
    case 0: {
      Rearrangement ctx;
      runMachine(body, 0, ctx, b, numGlyphs);
      break;
    }
    case 1: {
      Contextual ctx;
      ctx.subtable = body;
      ctx.list = body.sub(body.u32(16));
      ctx.numGlyphs = numGlyphs;
      runMachine(body, 2, ctx, b, numGlyphs);
      break;
    }
    case 2: {
      Ligature ctx;
      ctx.ligActions = body.sub(body.u32(16));
      ctx.components = body.sub(body.u32(20));
      ctx.ligatures = body.sub(body.u32(24));
      if (body.u32(16) && body.u32(20) && body.u32(24)) runMachine(body, 1, ctx, b, numGlyphs);
      break;
    }
    case 4: {
      // Noncontextual: one lookup table maps glyphs to glyphs.
      for (GlyphInfo& g : b.info) {
        if (std::optional<uint32_t> r = lookupValue(body, g.codepoint, numGlyphs, 2)) {
          b.noteGlyph(*r);
          g.codepoint = *r;
          if (*r == kDeletedGlyph) b.setDeleted(g);
          b.setGlyphProps(g);
        }
      }
      break;
    }
    case 5: {
      Insertion ctx;
      ctx.actions = body.sub(body.u32(16));
      if (body.u32(16)) runMachine(body, 2, ctx, b, numGlyphs);
      break;
    }
    default:
      break;  // types 3 and 6+ are reserved
  }
}

}  // namespace

bool applyMorx(Blob morx, const std::vector<uint32_t>& chainFlags, Buffer& b, unsigned numGlyphs) {
  if (morx.u16(0) < 2) return false;
  b.unsafeToConcatAll();
  b.setupGlyphSet();
  bool reversed = false;
  uint32_t chainCount = morx.u32(4);
  size_t at = 8;
  for (uint32_t c = 0; c < chainCount && c < chainFlags.size() && b.successful; ++c) {
    uint32_t chainLength = morx.u32(at + 4);
    if (chainLength < 16 || !morx.has(at, chainLength)) break;
    Blob chain = morx.sub(at, chainLength);
    uint32_t flags = chainFlags[c];
    size_t sub = 16 + static_cast<size_t>(chain.u32(8)) * 12;
    uint32_t subtableCount = chain.u32(12);
    for (uint32_t s = 0; s < subtableCount && b.successful; ++s) {
      uint32_t length = chain.u32(sub);
      if (length < 12 || !chain.has(sub, length)) break;
      Blob st = chain.sub(sub, length);
      sub += length;
      uint32_t coverage = st.u32(4);
      if (!(st.u32(8) & flags)) continue;
      if (!(coverage & kCoverageAllDirections) && b.vertical != ((coverage & kCoverageVertical) != 0)) continue;
      // Processing order (morx chapter, "coverage"): bit 28 selects logical
      // vs layout order, bit 30 reverses it. The buffer is in logical order.
      bool reverse = (coverage & kCoverageLogical) ? (coverage & kCoverageBackwards) != 0
                                                   : ((coverage & kCoverageBackwards) != 0) != b.backward;
      if (reverse != reversed) {
        b.reverse();
        reversed = !reversed;
      }
      applySubtable(st, b, numGlyphs);
    }
    at += chainLength;
  }
  if (reversed) b.reverse();
  return true;
}

}  // namespace web::fonts::aat
