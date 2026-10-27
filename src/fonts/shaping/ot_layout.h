// Owner: shaping-ot. OpenType Layout engine internals: table access, GDEF, the GSUB/GPOS lookup engine, the
// feature map and the shaping buffer. Used by shaper.cpp (fonts::shape), by the complex shapers of
// shaping-complex (through ShaperHooks) and by src/fonts/test/shaping_ot_test.cpp.
//
// Reference behaviour: HarfBuzz as vendored in Chrome (hb-ot-layout-common.hh, hb-ot-layout-gsubgpos.hh,
// hb-ot-layout-gsub-table.hh, hb-ot-layout-gpos-table.hh, hb-ot-map.cc, hb-buffer.hh). Spec: OpenType 1.9.1,
// "OpenType Layout Common Table Formats" (ScriptList, FeatureList, LookupList, Coverage, ClassDef, Device and
// VariationIndex tables, FeatureVariations), "GDEF", "GSUB" and "GPOS" chapters.
//
// Positions are HarfBuzz hb_position_t values in the scale of a FontScale: Chrome sets the HarfBuzz font scale
// to the font size in 16.16 fixed-point pixels (Blink's SkiaScalarToHarfBuzzPosition), so 65536 units are one
// CSS px. Font data is untrusted: every read is bounds-checked (Table returns 0 past the end), recursion is
// bounded by HB_MAX_NESTING_LEVEL, contexts by HB_MAX_CONTEXT_LENGTH, and the buffer by max_len/max_ops.
#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "base/bytes.h"
#include "base/string.h"
#include "fonts/font.h"
#include "fonts/opentype/variations.h"
#include "fonts/shaper.h"

namespace web::fonts::ot {

constexpr uint32_t tagOf(const char (&t)[5]) { return makeTag(t[0], t[1], t[2], t[3]); }

constexpr unsigned kMaxNestingLevel = 64;   // HB_MAX_NESTING_LEVEL
constexpr unsigned kMaxContextLength = 64;  // HB_MAX_CONTEXT_LENGTH
constexpr unsigned kNotCovered = 0xFFFFFFFFu;
constexpr unsigned kNoIndex = 0xFFFFu;      // HB_OT_LAYOUT_NO_*_INDEX / DEFAULT_LANGUAGE_INDEX
constexpr unsigned kMapMaxBits = 8;         // HB_OT_MAP_MAX_BITS
constexpr unsigned kMapMaxValue = (1u << kMapMaxBits) - 1;

// --- Table access -------------------------------------------------------------------------------

// Bounds-checked big-endian view of font table bytes. Reads past the end return 0, so a truncated or hostile
// table reads as zero counts and null offsets.
struct Table {
  const uint8_t* data = nullptr;
  size_t size = 0;

  Table() = default;
  explicit Table(ByteSpan s) : data(s.data()), size(s.size()) {}
  Table(const uint8_t* d, size_t n) : data(d), size(n) {}
  bool empty() const { return size == 0; }
  bool has(size_t offset, size_t length) const { return offset <= size && length <= size - offset; }
  uint8_t u8(size_t o) const { return o < size ? data[o] : 0; }
  uint16_t u16(size_t o) const { return has(o, 2) ? static_cast<uint16_t>((data[o] << 8) | data[o + 1]) : 0; }
  int16_t i16(size_t o) const { return static_cast<int16_t>(u16(o)); }
  uint32_t u32(size_t o) const { return has(o, 4) ? (static_cast<uint32_t>(u16(o)) << 16) | u16(o + 2) : 0; }
  // View from `offset` to the end (empty when out of range).
  Table sub(size_t offset) const { return offset < size ? Table(data + offset, size - offset) : Table(); }
  // The subtable an Offset16 / Offset32 stored at `field` points to; empty for a null or out-of-range offset.
  Table at16(size_t field) const {
    uint16_t o = u16(field);
    return o ? sub(o) : Table();
  }
  Table at32(size_t field) const {
    uint32_t o = u32(field);
    return o ? sub(o) : Table();
  }
  bool operator==(const Table& o) const { return data == o.data && size == o.size; }
};

// Coverage table formats 1 and 2 (Common Table Formats §Coverage): the coverage index of `glyph` or kNotCovered.
unsigned coverageIndex(Table coverage, uint32_t glyph);
// Class definition table formats 1 and 2 (§Class Definition Table): 0 for glyphs not listed.
unsigned classOf(Table classDef, uint32_t glyph);

// --- GDEF ---------------------------------------------------------------------------------------

// HB_OT_LAYOUT_GLYPH_PROPS_*: the low byte holds the GDEF class bits plus substitution history, the high byte the
// mark attachment class (GDEF §Mark Attachment Class Definition Table).
enum GlyphProps : uint16_t {
  kPropsBaseGlyph = 0x02,
  kPropsLigature = 0x04,
  kPropsMark = 0x08,
  kPropsSubstituted = 0x10,
  kPropsLigated = 0x20,
  kPropsMultiplied = 0x40,
  kPropsPreserve = kPropsSubstituted | kPropsLigated | kPropsMultiplied,
};

// LookupFlag bits (Common Table Formats §Lookup Table).
enum LookupFlag : uint32_t {
  kRightToLeft = 0x0001,
  kIgnoreBaseGlyphs = 0x0002,
  kIgnoreLigatures = 0x0004,
  kIgnoreMarks = 0x0008,
  kIgnoreFlags = 0x000E,
  kUseMarkFilteringSet = 0x0010,
  kMarkAttachmentType = 0xFF00,
};

class Gdef {
 public:
  void init(ByteSpan gdef, size_t gsubLength, size_t gposLength);
  bool hasGlyphClasses() const { return !glyphClasses_.empty(); }
  // GDEF::get_glyph_props: class 1 base, 2 ligature, 3 mark (with its attachment class << 8), else 0.
  uint16_t glyphProps(uint32_t glyph) const;
  bool markSetCovers(unsigned set, uint32_t glyph) const;
  const opentype::ItemVariationStore& varStore() const { return store_; }

 private:
  Table glyphClasses_, markAttachClasses_, markGlyphSets_;
  opentype::ItemVariationStore store_;
};

// --- GSUB / GPOS common structures --------------------------------------------------------------

class LayoutTable {
 public:
  // Accepts version 1.0 and 1.1 (FeatureVariations) headers; anything else leaves the table empty.
  void init(ByteSpan bytes);
  bool valid() const { return !table_.empty(); }
  unsigned lookupCount() const { return lookupList_.u16(0); }
  Table lookup(unsigned index) const { return index < lookupCount() ? lookupList_.at16(2 + 2 * index) : Table(); }
  unsigned featureCount() const { return featureList_.u16(0); }
  uint32_t featureTag(unsigned index) const { return featureList_.u32(2 + 6 * static_cast<size_t>(index)); }
  // The Feature table, replaced by its FeatureTableSubstitution alternate for `variationsIndex`.
  Table feature(unsigned index, unsigned variationsIndex) const;
  // FeatureVariations record whose ConditionSet matches the normalized (F2Dot14) coordinates, or kNoIndex.
  unsigned findVariationsIndex(const std::vector<int>& coords) const;
  // hb_ot_layout_table_select_script: true when one of `tags` was found; else DFLT, dflt or latn are tried.
  bool selectScript(const uint32_t* tags, unsigned count, unsigned& scriptIndex, uint32_t& chosen) const;
  // hb_ot_layout_script_select_language: `languageIndex` is kNoIndex for the default LangSys.
  bool selectLanguage(unsigned scriptIndex, const uint32_t* tags, unsigned count, unsigned& languageIndex) const;
  Table langSys(unsigned scriptIndex, unsigned languageIndex) const;
  bool findFeature(unsigned scriptIndex, unsigned languageIndex, uint32_t tag, unsigned& featureIndex) const;
  bool findFeatureAnywhere(uint32_t tag, unsigned& featureIndex) const;
  unsigned requiredFeature(unsigned scriptIndex, unsigned languageIndex, uint32_t& tag) const;
  // Lookup indices of a feature (with feature variations applied).
  std::vector<unsigned> featureLookups(unsigned featureIndex, unsigned variationsIndex) const;
  Table raw() const { return table_; }

 private:
  Table table_, scriptList_, featureList_, lookupList_, featureVariations_;
};

// --- Shaping buffer -----------------------------------------------------------------------------

enum class Direction : uint8_t { Ltr, Rtl, Ttb, Btt };
constexpr bool isHorizontal(Direction d) { return d == Direction::Ltr || d == Direction::Rtl; }
constexpr bool isBackward(Direction d) { return d == Direction::Rtl || d == Direction::Btt; }
constexpr bool isForward(Direction d) { return !isBackward(d); }
constexpr Direction reverseDirection(Direction d) {
  return d == Direction::Ltr ? Direction::Rtl : d == Direction::Rtl ? Direction::Ltr : d == Direction::Ttb ? Direction::Btt : Direction::Ttb;
}

// hb_glyph_flags_t in the low bits of GlyphInfo::mask.
enum GlyphFlag : uint32_t {
  kUnsafeToBreak = 0x1,
  kUnsafeToConcat = 0x2,
  kSafeToInsertTatweel = 0x4,
  kGlyphFlagsDefined = 0x7,
};

// The unicode_props() bits of hb-ot-layout.hh besides the general category and combining class.
enum UnicodeFlag : uint16_t {
  kIgnorable = 0x01,      // Default_Ignorable (HarfBuzz's list)
  kHidden = 0x02,         // CGJ, Mongolian FVS, TAG characters: hidden from GPOS, kept for GSUB
  kContinuation = 0x04,   // continues the grapheme of the previous character
  kZwj = 0x08,
  kZwnj = 0x10,
  kVariationSelectorFallback = 0x20,
};

enum AttachType : uint8_t { kAttachNone = 0, kAttachMark = 1, kAttachCursive = 2 };

struct GlyphInfo {
  uint32_t codepoint = 0;   // Unicode code point; the glyph id once glyphs are mapped
  uint32_t mask = 0;        // feature masks above the glyph-flag bits
  uint32_t cluster = 0;     // UTF-16 offset of the cluster start in the caller's text
  uint32_t glyphIndex = 0;  // glyph chosen by normalization (glyph_index())
  uint16_t glyphProps = 0;  // GlyphProps
  uint16_t uflags = 0;      // UnicodeFlag
  uint8_t ligProps = 0;     // lig_id << 5 | IS_LIG_BASE 0x10 | component
  uint8_t syllable = 0;     // complex shapers' syllable serial and type
  uint8_t generalCategory = 0;  // unicode::GeneralCategory
  uint8_t combiningClass = 0;   // HarfBuzz's modified combining class (marks only)
  uint8_t spaceType = 0;        // space fallback type (decomposition of Zs characters to U+0020)
  uint8_t shaperCategory = 0, shaperPosition = 0, shaperAux = 0;  // complex shapers' per-glyph data
};

struct GlyphPos {
  int64_t xAdvance = 0, yAdvance = 0, xOffset = 0, yOffset = 0;  // y grows upward, as in HarfBuzz
  int32_t attachChain = 0;  // relative index of the glyph this one hangs off
  uint8_t attachType = kAttachNone;
};

// hb_buffer_t: input array `info` with cursor `idx`, an optional output array `out`, positions, cluster
// merging (HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES) and glyph flags.
class Buffer {
 public:
  std::vector<GlyphInfo> info;
  std::vector<GlyphInfo> out;
  std::vector<GlyphPos> pos;
  unsigned idx = 0;
  bool haveOutput = false;
  bool successful = true;
  Direction direction = Direction::Ltr;
  unicode::Script script = unicode::Script::Common;
  // Up to five code points of context before and after the run (hb_buffer_add_utf16 pre/post context), and
  // whether the run starts / ends the text (HB_BUFFER_FLAG_BOT / EOT).
  std::vector<uint32_t> preContext, postContext;
  bool beginningOfText = true, endOfText = true;
  // Scratch flags (HB_BUFFER_SCRATCH_FLAG_*).
  bool hasNonAscii = false, hasDefaultIgnorables = false, hasSpaceFallback = false, hasGposAttachment = false,
       hasCgj = false, hasGlyphFlags = false;
  // HB_BUFFER_FLAG_PRODUCE_UNSAFE_TO_CONCAT. Blink does not set it, so unsafe-to-concat only accompanies
  // unsafe-to-break (and hb-shape's default output agrees).
  bool produceUnsafeToConcat = false;
  unsigned serial = 0;
  int64_t maxOps = 0;
  size_t maxLen = 0;

  // hb_buffer_t::enter: limits proportional to the length (HB_BUFFER_MAX_LEN/OPS_FACTOR).
  void enter();
  unsigned len() const { return static_cast<unsigned>(info.size()); }
  unsigned outLen() const { return haveOutput ? static_cast<unsigned>(out.size()) : idx; }
  GlyphInfo& cur(unsigned i = 0) { return info[idx + i]; }
  GlyphPos& curPos() { return pos[idx]; }
  GlyphInfo& prev() { return out.back(); }
  // Glyph `i` of the backtrack: the output buffer while it exists, else the input before idx.
  GlyphInfo& backtrack(unsigned i) { return haveOutput ? out[i] : info[i]; }
  unsigned backtrackLen() const { return haveOutput ? static_cast<unsigned>(out.size()) : idx; }
  unsigned lookaheadLen() const { return len() - idx; }
  unsigned nextSerial() { return ++serial; }
  uint8_t allocateLigId();

  void clearOutput();
  void clearPositions();
  bool sync();
  bool nextGlyph();
  bool nextGlyphs(unsigned n);
  void skipGlyph() { ++idx; }
  bool copyGlyph();
  bool replaceGlyph(uint32_t glyph);
  bool replaceGlyphs(unsigned numIn, unsigned numOut, const uint32_t* glyphs);
  GlyphInfo* outputGlyph(uint32_t glyph);
  bool outputInfo(const GlyphInfo& g);
  void deleteGlyph();
  bool moveTo(unsigned i);

  void mergeClusters(unsigned start, unsigned end);
  void mergeOutClusters(unsigned start, unsigned end);
  void unsafeToBreak(unsigned start = 0, unsigned end = ~0u) { setGlyphFlags(kUnsafeToBreak | kUnsafeToConcat, start, end, true, false); }
  void unsafeToConcat(unsigned start = 0, unsigned end = ~0u) {
    if (produceUnsafeToConcat) setGlyphFlags(kUnsafeToConcat, start, end, false, false);
  }
  void unsafeToBreakFromOutbuffer(unsigned start, unsigned end) { setGlyphFlags(kUnsafeToBreak | kUnsafeToConcat, start, end, true, true); }
  void unsafeToConcatFromOutbuffer(unsigned start, unsigned end) {
    if (produceUnsafeToConcat) setGlyphFlags(kUnsafeToConcat, start, end, false, true);
  }
  void unsafeToBreakAll();
  // Sets `value` under `mask` on glyphs whose cluster lies in [clusterStart, clusterEnd) (hb_buffer_t::set_masks).
  void setMasks(uint32_t value, uint32_t mask, unsigned clusterStart, unsigned clusterEnd);
  void reverseRange(unsigned start, unsigned end);
  void reverse() { reverseRange(0, len()); }
  // _hb_ot_layout_reverse_graphemes: reverses the buffer keeping each grapheme's characters in order.
  void reverseGraphemes();
  // Stable insertion sort of info[start, end) by `cmp`, merging the clusters of moved glyphs (hb_buffer_t::sort).
  template <typename Cmp>
  void sort(unsigned start, unsigned end, Cmp cmp);
  // hb_buffer_t::delete_glyphs_inplace: removes glyphs matching `filter`, merging their clusters.
  template <typename Filter>
  void deleteGlyphsInplace(Filter filter);

 private:
  bool makeRoom();
  void setGlyphFlags(uint32_t mask, unsigned start, unsigned end, bool interior, bool fromOutBuffer);
  void infosSetGlyphFlags(std::vector<GlyphInfo>& infos, unsigned start, unsigned end, unsigned cluster, uint32_t mask);
};

inline void setCluster(GlyphInfo& g, uint32_t cluster, uint32_t mask = 0) {
  if (g.cluster != cluster) g.mask = (g.mask & ~kGlyphFlagsDefined) | (mask & kGlyphFlagsDefined);
  g.cluster = cluster;
}

template <typename Cmp>
void Buffer::sort(unsigned start, unsigned end, Cmp cmp) {
  for (unsigned i = start + 1; i < end; ++i) {
    unsigned j = i;
    while (j > start && cmp(info[j - 1], info[i]) > 0) --j;
    if (i == j) continue;
    mergeClusters(j, i + 1);
    GlyphInfo t = info[i];
    for (unsigned k = i; k > j; --k) info[k] = info[k - 1];
    info[j] = t;
  }
}

template <typename Filter>
void Buffer::deleteGlyphsInplace(Filter filter) {
  unsigned j = 0, count = len();
  for (unsigned i = 0; i < count; ++i) {
    if (filter(info[i])) {
      // Merge clusters (the logic of delete_glyph): the cluster survives, merges backward or forward.
      uint32_t cluster = info[i].cluster;
      if (i + 1 < count && cluster == info[i + 1].cluster) continue;
      if (j) {
        if (cluster < info[j - 1].cluster) {
          uint32_t mask = info[i].mask, old = info[j - 1].cluster;
          for (unsigned k = j; k && info[k - 1].cluster == old; --k) setCluster(info[k - 1], cluster, mask);
        }
        continue;
      }
      if (i + 1 < count) mergeClusters(i, i + 2);
      continue;
    }
    if (j != i) {
      info[j] = info[i];
      if (i < pos.size()) pos[j] = pos[i];
    }
    ++j;
  }
  info.resize(j);
  if (pos.size() > j) pos.resize(j);
}

// Glyph-info predicates of hb-ot-layout.hh.
inline bool isMarkGc(uint8_t gc) { return gc >= 6 && gc <= 8; }  // Mn, Mc, Me
inline bool isUnicodeMark(const GlyphInfo& g) { return isMarkGc(g.generalCategory); }
inline bool isSubstituted(const GlyphInfo& g) { return g.glyphProps & kPropsSubstituted; }
inline bool isLigated(const GlyphInfo& g) { return g.glyphProps & kPropsLigated; }
inline bool isMultiplied(const GlyphInfo& g) { return g.glyphProps & kPropsMultiplied; }
inline bool isBaseGlyph(const GlyphInfo& g) { return g.glyphProps & kPropsBaseGlyph; }
inline bool isLigature(const GlyphInfo& g) { return g.glyphProps & kPropsLigature; }
inline bool isMark(const GlyphInfo& g) { return g.glyphProps & kPropsMark; }
inline bool isDefaultIgnorable(const GlyphInfo& g) { return (g.uflags & kIgnorable) && !isSubstituted(g); }
inline bool isHidden(const GlyphInfo& g) { return g.uflags & kHidden; }
inline bool isContinuation(const GlyphInfo& g) { return g.uflags & kContinuation; }
inline bool isZwj(const GlyphInfo& g) { return (g.uflags & kZwj) && g.generalCategory == 27; }    // Cf
inline bool isZwnj(const GlyphInfo& g) { return (g.uflags & kZwnj) && g.generalCategory == 27; }  // Cf
inline unsigned ligId(const GlyphInfo& g) { return g.ligProps >> 5; }
inline bool ligatedInternal(const GlyphInfo& g) { return g.ligProps & 0x10; }
inline unsigned ligComp(const GlyphInfo& g) { return ligatedInternal(g) ? 0 : g.ligProps & 0x0F; }
inline unsigned ligNumComps(const GlyphInfo& g) { return (isLigature(g) && ligatedInternal(g)) ? g.ligProps & 0x0F : 1; }
inline void setLigPropsForLigature(GlyphInfo& g, unsigned id, unsigned comps) { g.ligProps = static_cast<uint8_t>((id << 5) | 0x10 | (comps & 0x0F)); }
inline void setLigPropsForMark(GlyphInfo& g, unsigned id, unsigned comp) { g.ligProps = static_cast<uint8_t>((id << 5) | (comp & 0x0F)); }

// --- Feature map --------------------------------------------------------------------------------

// hb_ot_map_feature_flags_t.
enum FeatureFlags : unsigned {
  kFeatureNone = 0x00,
  kFeatureGlobal = 0x01,
  kFeatureHasFallback = 0x02,
  kFeatureManualZwnj = 0x04,
  kFeatureManualZwj = 0x08,
  kFeatureManualJoiners = kFeatureManualZwnj | kFeatureManualZwj,
  kFeatureGlobalSearch = 0x10,
  kFeatureRandom = 0x20,
  kFeaturePerSyllable = 0x40,
};

struct Plan;
class Face;
struct FontScale;
// A GSUB/GPOS pause callback (hb_ot_map_t::pause_func_t); returns true when it changed the buffer.
using PauseFunc = bool (*)(const Plan& plan, const FontScale& font, Buffer& buffer);

class Map {
 public:
  struct FeatureMap {
    uint32_t tag = 0;
    unsigned index[2] = {kNoIndex, kNoIndex};
    unsigned stage[2] = {0, 0};
    unsigned shift = 0;
    uint32_t mask = 0, oneMask = 0;
    bool autoZwnj = true, autoZwj = true, random = false, perSyllable = false, needsFallback = false;
  };
  struct LookupMap {
    unsigned index = 0;
    uint32_t mask = 0;
    uint32_t featureTag = 0;
    bool autoZwnj = true, autoZwj = true, random = false, perSyllable = false;
  };
  struct StageMap {
    unsigned lastLookup = 0;
    PauseFunc pause = nullptr;
  };

  uint32_t globalMask = 0;
  std::vector<FeatureMap> features;  // sorted by tag
  std::vector<LookupMap> lookups[2];
  std::vector<StageMap> stages[2];
  uint32_t chosenScript[2] = {0, 0};
  bool foundScript[2] = {false, false};

  const FeatureMap* find(uint32_t tag) const;
  uint32_t mask(uint32_t tag, unsigned* shift = nullptr) const;
  uint32_t oneMask(uint32_t tag) const;
  bool needsFallback(uint32_t tag) const;
};

class MapBuilder {
 public:
  MapBuilder(const Face& face, const uint32_t* scriptTags, unsigned scriptCount, const uint32_t* languageTags,
             unsigned languageCount);
  void addFeature(uint32_t tag, unsigned flags = kFeatureNone, unsigned value = 1);
  void enableFeature(uint32_t tag, unsigned flags = kFeatureNone, unsigned value = 1) { addFeature(tag, flags | kFeatureGlobal, value); }
  void disableFeature(uint32_t tag) { addFeature(tag, kFeatureGlobal, 0); }
  void addGsubPause(PauseFunc f) { addPause(0, f); }
  void addGposPause(PauseFunc f) { addPause(1, f); }
  bool hasFeature(uint32_t tag) const;
  void compile(Map& m, const unsigned variationsIndex[2]);

  const Face& face;
  unsigned scriptIndex[2] = {kNoIndex, kNoIndex};
  unsigned languageIndex[2] = {kNoIndex, kNoIndex};
  uint32_t chosenScript[2] = {0, 0};
  bool foundScript[2] = {false, false};

 private:
  struct FeatureInfo {
    uint32_t tag = 0;
    unsigned seq = 0, maxValue = 0, flags = 0, defaultValue = 0;
    unsigned stage[2] = {0, 0};
  };
  struct StageInfo {
    unsigned index = 0;
    PauseFunc pause = nullptr;
  };
  void addPause(unsigned table, PauseFunc f);
  void addLookups(Map& m, unsigned table, unsigned featureIndex, unsigned variationsIndex, uint32_t mask,
                  bool autoZwnj, bool autoZwj, bool random, bool perSyllable, uint32_t tag);
  std::vector<FeatureInfo> infos_;
  std::vector<StageInfo> stages_[2];
  unsigned currentStage_[2] = {0, 0};
};

// --- Face, font scale and plan ------------------------------------------------------------------

// Parsed layout tables of one FontData (shared by every plan for that face).
class Face {
 public:
  explicit Face(RefPtr<FontData> data);
  const FontData& data() const { return *data_; }
  RefPtr<FontData> data_;
  Gdef gdef;
  LayoutTable gsub, gpos;
  std::vector<int> coords;  // normalized coordinates in F2Dot14 units (feature variations)
  opentype::NormalizedCoords normalized;
  unsigned numGlyphs = 0;
  int upem = 1000;
  bool hasMorx = false, hasKerx = false, hasKern = false, hasTrak = false;
};

// hb_font_t for one shaping call: scale, metrics callbacks and variation coordinates.
struct FontScale {
  const Face* face = nullptr;
  const Font* font = nullptr;
  int64_t xScale = 0, yScale = 0, xMult = 0, yMult = 0;
  float size = 0;  // px; output positions are pos * size / xScale

  void init(const Face& f, const Font& font);
  int64_t emScaleX(int v) const { return (static_cast<int64_t>(v) * xMult + 32768) >> 16; }
  int64_t emScaleY(int v) const { return (static_cast<int64_t>(v) * yMult + 32768) >> 16; }
  float emFscaleX(float v) const { return v * static_cast<float>(xScale) / static_cast<float>(face->upem); }
  float emFscaleY(float v) const { return v * static_cast<float>(yScale) / static_cast<float>(face->upem); }
  int64_t emScalefX(float v) const;
  int64_t emScalefY(float v) const;
  bool hasNonzeroCoords() const { return !face->normalized.empty() && !opentype::allZero(face->normalized); }
  bool nominalGlyph(uint32_t cp, uint32_t& glyph) const;
  bool variationGlyph(uint32_t cp, uint32_t selector, uint32_t& glyph) const;
  bool hasGlyph(uint32_t cp) const {
    uint32_t g;
    return nominalGlyph(cp, g);
  }
  int64_t hAdvance(uint32_t glyph) const;
  int64_t vAdvance(uint32_t glyph) const;  // positive, downward
  struct Extents {
    int64_t xBearing = 0, yBearing = 0, width = 0, height = 0;  // height <= 0, as hb_glyph_extents_t
  };
  bool extents(uint32_t glyph, Extents& e) const;
  float toPx(int64_t v) const { return xScale ? static_cast<float>(static_cast<double>(v) * size / static_cast<double>(xScale)) : 0; }
};

enum class ZeroWidthMarks : uint8_t { None, ByGdefEarly, ByGdefLate };
enum class NormalizationMode : uint8_t { None, Decomposed, ComposedDiacritics, ComposedDiacriticsNoShortCircuit, Auto };

// The parts of HarfBuzz's hb_ot_shaper_t a complex shaper supplies (hb-ot-shaper.hh). A ComplexShaper
// (shaping/complex/complex_shaper.h) that also derives from ShaperHooks is driven through these by
// fonts::shape(); the defaults are HarfBuzz's default shaper.
class ShaperHooks {
 public:
  virtual ~ShaperHooks() = default;
  virtual void collectFeatures(MapBuilder&) const {}
  virtual void overrideFeatures(MapBuilder&) const {}
  // Per-plan data (data_create); kept alive by the plan.
  virtual std::shared_ptr<void> createData(const Plan&) const { return nullptr; }
  virtual void preprocessText(const Plan&, Buffer&, const FontScale&) const {}
  virtual void postprocessGlyphs(const Plan&, Buffer&, const FontScale&) const {}
  // Unicode decomposition / composition used by normalization; return false for "none".
  virtual bool decompose(uint32_t ab, uint32_t& a, uint32_t& b) const;
  virtual bool compose(uint32_t a, uint32_t b, uint32_t& ab) const;
  virtual bool hasCustomCompose() const { return false; }
  virtual void setupMasks(const Plan&, Buffer&, const FontScale&) const {}
  virtual void reorderMarks(const Plan&, Buffer&, unsigned, unsigned) const {}
  virtual uint32_t gposTag() const { return 0; }
  virtual NormalizationMode normalizationPreference() const { return NormalizationMode::Auto; }
  virtual ZeroWidthMarks zeroWidthMarks() const { return ZeroWidthMarks::ByGdefLate; }
  virtual bool fallbackPosition() const { return true; }
};
const ShaperHooks& defaultShaperHooks();

// hb_ot_shape_plan_t: everything decided once per (face, script, language, direction, features).
struct Plan {
  std::shared_ptr<const Face> face;
  Direction direction = Direction::Ltr;
  unicode::Script script = unicode::Script::Common;
  const ShaperHooks* shaper = nullptr;
  std::shared_ptr<void> shaperData;
  Map map;
  uint32_t fracMask = 0, numrMask = 0, dnomMask = 0, rtlmMask = 0, kernMask = 0, trakMask = 0;
  bool requestedKerning = false, requestedTracking = false, hasFrac = false, hasVert = false, hasGposMark = false;
  bool zeroMarks = false, fallbackGlyphClasses = false, fallbackMarkPositioning = false,
       adjustMarkPositioningWhenZeroing = false;
  bool applyGpos = false, applyKerx = false, applyKern = false, applyTrak = false;
  struct UserFeature {
    uint32_t tag, value;
  };
  std::vector<UserFeature> userFeatures;
};

// Script and language tags (hb-ot-tag.cc): the OpenType script tags to try for a script (new Indic/Myanmar tags
// first, then the old one) and the language system tags for a BCP 47 tag.
std::vector<uint32_t> scriptTags(unicode::Script script);
std::vector<uint32_t> languageTags(StringView bcp47);
// ISO 15924 code of a script ("Latn"), as HarfBuzz's hb_script_t.
uint32_t isoScriptTag(unicode::Script script);

// --- Lookup application -------------------------------------------------------------------------

// Applies the GSUB (table 0) or GPOS (table 1) lookups of `plan` to `buffer` (hb_ot_map_t::substitute/position).
void applyLayout(unsigned table, const Plan& plan, const FontScale& font, Buffer& buffer);
// GPOS::position_finish_offsets: resolves mark and cursive attachment chains into offsets.
void propagateAttachmentOffsets(Buffer& buffer);
// Applies one lookup of `table` to the whole buffer with the given mask (tests and complex shapers).
void applyLookupForTesting(unsigned table, const Face& face, const FontScale& font, Buffer& buffer, unsigned lookupIndex,
                           uint32_t mask);

}  // namespace web::fonts::ot
