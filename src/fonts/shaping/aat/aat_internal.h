// Owner: shaping-aat. Internal building blocks of the AAT shaper, shared by
// aat_tables.cpp (lookups, state tables, glyph buffer), aat_morx.cpp,
// aat_position.cpp (kerx, kern, ankr, trak) and aat_shaper.cpp (pipeline),
// and exposed to src/fonts/test/shaping_aat_test.cpp.
//
// Specifications: Apple TrueType Reference Manual, chapters "AAT Special
// Tables" (lookup tables, extended state tables), "morx", "kerx", "kern",
// "trak", "ankr", "feat", "ltag". Behaviour where the spec is silent or where
// Chrome differs follows HarfBuzz (the shaper Chrome uses on macOS):
// hb-aat-layout-common.hh, hb-aat-layout-morx-table.hh,
// hb-aat-layout-kerx-table.hh, hb-ot-kern-table.hh, hb-aat-layout-trak-table.hh.
//
// Font data is untrusted: every read goes through Blob, which returns 0 for
// out-of-range offsets and lets callers ask has(); state machines stop on a
// malformed transition, and the glyph buffer caps its length and operation
// count (HarfBuzz's max_len / max_ops), so hostile tables cannot loop forever
// or grow memory without bound.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "base/bytes.h"
#include "base/string.h"
#include "fonts/font_database.h"
#include "generated/unicode/ucd_tables.h"

namespace web::fonts::aat {

constexpr uint32_t kDeletedGlyph = 0xFFFF;  // morx DELETED_GLYPH marker
constexpr unsigned kMaxContextLength = 64;  // HB_MAX_CONTEXT_LENGTH

// Bounds-checked big-endian view of table bytes.
struct Blob {
  const uint8_t* data = nullptr;
  size_t size = 0;

  Blob() = default;
  Blob(ByteSpan s) : data(s.data()), size(s.size()) {}
  Blob(const uint8_t* d, size_t n) : data(d), size(n) {}
  bool empty() const { return size == 0; }
  bool has(size_t offset, size_t length) const { return offset <= size && length <= size - offset; }
  uint8_t u8(size_t o) const { return has(o, 1) ? data[o] : 0; }
  uint16_t u16(size_t o) const { return has(o, 2) ? static_cast<uint16_t>((data[o] << 8) | data[o + 1]) : 0; }
  int16_t i16(size_t o) const { return static_cast<int16_t>(u16(o)); }
  uint32_t u32(size_t o) const {
    return has(o, 4) ? (static_cast<uint32_t>(data[o]) << 24) | (static_cast<uint32_t>(data[o + 1]) << 16) |
                           (static_cast<uint32_t>(data[o + 2]) << 8) | data[o + 3]
                     : 0;
  }
  int32_t i32(size_t o) const { return static_cast<int32_t>(u32(o)); }
  // Sub-view [offset, offset + length), clamped to this blob (empty when offset is past the end).
  Blob sub(size_t offset, size_t length = SIZE_MAX) const {
    if (offset > size) return {};
    return Blob(data + offset, length < size - offset ? length : size - offset);
  }
  // Byte offset of `inner` inside this blob (inner must be a sub-view).
  size_t offsetOf(const Blob& inner) const { return static_cast<size_t>(inner.data - data); }
};

// AAT lookup table ("AAT Special Tables: Lookup Tables"): formats 0 (simple
// array), 2 (segment single), 4 (segment array), 6 (single table), 8 (trimmed
// array) and 10 (extended trimmed array). `valueSize` is 2 or 4 bytes (format
// 10 carries its own size). Returns nullopt when the glyph is not covered.
std::optional<uint32_t> lookupValue(Blob table, uint32_t glyph, unsigned numGlyphs, unsigned valueSize = 2);

// Glyph and glyph-position records of the shaping buffer (hb_glyph_info_t /
// hb_glyph_position_t). Positions are in font units; y is up.
enum GlyphFlag : uint32_t {
  kUnsafeToBreak = 0x1,   // HB_GLYPH_FLAG_UNSAFE_TO_BREAK
  kUnsafeToConcat = 0x2,  // HB_GLYPH_FLAG_UNSAFE_TO_CONCAT
  kGlyphFlagsDefined = 0x3,
  kKernMask = 0x100,      // the glyph takes part in kerning (feature `kern` on)
};
enum UnicodeFlag : uint16_t {
  kIgnorable = 0x1,     // Default_Ignorable (HarfBuzz's list)
  kHidden = 0x2,        // hidden from lookups (CGJ, Mongolian FVS, TAG, deleted glyphs)
  kContinuation = 0x4,  // continues the grapheme of the previous glyph
  kZwj = 0x8,
  kZwnj = 0x10,
  kVariationSelector = 0x20,
  kAatDeleted = 0x40,   // replaced by DELETED_GLYPH in morx
  kIsMark = 0x80,       // glyph class mark (synthesized from General_Category Mn)
};
enum AttachType : uint8_t { kAttachNone = 0, kAttachMark = 1, kAttachCursive = 2 };

struct GlyphInfo {
  uint32_t codepoint = 0;  // Unicode before glyph mapping, glyph id after
  uint32_t cluster = 0;
  uint32_t mask = 0;
  uint32_t glyphIndex = 0;  // glyph chosen by the normalizer (normalizer_glyph_index)
  uint8_t generalCategory = 0;  // unicode::GeneralCategory
  uint8_t combiningClass = 0;   // HarfBuzz's modified combining class (marks only)
  uint8_t spaceType = 0;        // space fallback type (0 = not a fallback space)
  uint16_t flags = 0;           // UnicodeFlag bits
};

struct GlyphPos {
  float xAdvance = 0, yAdvance = 0, xOffset = 0, yOffset = 0;
  int32_t attachChain = 0;  // relative index of the glyph this one is attached to
  uint8_t attachType = kAttachNone;
};

// hb_buffer_t semantics needed by the AAT machinery: an input array `info`
// with cursor `idx`, an optional output array `out`, cluster merging in
// HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES, and unsafe-to-break flags.
class Buffer {
 public:
  std::vector<GlyphInfo> info;
  std::vector<GlyphInfo> out;
  std::vector<GlyphPos> pos;
  unsigned idx = 0;
  bool haveOutput = false;
  bool successful = true;
  bool hasDeleted = false;      // HB_BUFFER_SCRATCH_FLAG_AAT_HAS_DELETED
  bool hasAttachment = false;   // HB_BUFFER_SCRATCH_FLAG_HAS_GPOS_ATTACHMENT
  bool backward = false;        // direction is RTL or BTT
  bool vertical = false;
  int64_t maxOps = 0;
  size_t maxLen = 0;

  // Resets limits for the current length (HB_BUFFER_MAX_OPS_FACTOR 64, MAX_LEN_FACTOR 32).
  void resetLimits();
  unsigned len() const { return static_cast<unsigned>(info.size()); }
  unsigned outLen() const { return static_cast<unsigned>(out.size()); }
  GlyphInfo& cur() { return info[idx]; }
  GlyphInfo& prev() { return out.back(); }
  unsigned backtrackLen() const { return haveOutput ? outLen() : idx; }

  void clearOutput();
  void clearPositions();
  bool sync();
  bool nextGlyph();
  void skipGlyph() { ++idx; }
  bool copyGlyph();
  bool outputInfo(const GlyphInfo& g);
  bool replaceGlyphs(unsigned numIn, unsigned numOut, const uint32_t* glyphs);
  bool replaceGlyph(uint32_t g) { return replaceGlyphs(1, 1, &g); }
  bool outputGlyph(uint32_t g) { return replaceGlyphs(0, 1, &g); }
  bool moveTo(unsigned i);  // i is an output-buffer index

  void mergeClusters(unsigned start, unsigned end);
  void mergeOutClusters(unsigned start, unsigned end);
  void unsafeToBreak(unsigned start, unsigned end) { setGlyphFlags(kUnsafeToBreak | kUnsafeToConcat, start, end, true, false); }
  void unsafeToBreakFromOutbuffer(unsigned start, unsigned end) {
    setGlyphFlags(kUnsafeToBreak | kUnsafeToConcat, start, end, true, true);
  }
  void unsafeToConcatAll();
  void reverseRange(unsigned start, unsigned end);
  void reverse() { reverseRange(0, len()); }
  // Reverses grapheme groups (continuation glyphs follow their base), then the buffer.
  void reverseGraphemes();
  // Removes glyphs matching `filter`, merging their clusters into neighbours (in place, with positions).
  template <typename Filter>
  void deleteGlyphsInplace(Filter filter);
  // Stable insertion sort of info[start, end) by `less`, merging clusters of moved glyphs.
  template <typename Cmp>
  void sort(unsigned start, unsigned end, Cmp cmp);

  // Glyph-index helpers used by the AAT contexts.
  // Glyphs seen while applying a table (hb_aat_apply_context_t's
  // buffer_glyph_set): with 4 or more glyphs HarfBuzz skips subtables whose
  // initial glyphs never occurred in the buffer, from the set it accumulates.
  std::vector<bool> glyphSet;
  std::vector<uint32_t> glyphList;  // the members of glyphSet, in insertion order
  bool useGlyphSet = false;
  void setupGlyphSet();
  void noteGlyph(uint32_t g) {
    if (!useGlyphSet || g >= glyphSet.size() || glyphSet[g]) return;
    glyphSet[g] = true;
    glyphList.push_back(g);
  }
  // GDEF glyph classes (ClassDef) when the font has them; marks otherwise come
  // from General_Category Mn (hb_synthesize_glyph_classes).
  Blob glyphClassDef;
  void setGlyphProps(GlyphInfo& g) const;
  void setDeleted(GlyphInfo& g) {
    hasDeleted = true;
    g.flags |= kAatDeleted | kHidden;
    g.generalCategory = static_cast<uint8_t>(unicode::GeneralCategory::Cf);
  }

 private:
  bool ensure(size_t size);
  bool shiftForward(unsigned count);
  void mergeClustersImpl(unsigned start, unsigned end);
  void setGlyphFlags(uint32_t mask, unsigned start, unsigned end, bool interior, bool fromOutBuffer);
  void setGlyphFlagsRange(std::vector<GlyphInfo>& infos, unsigned start, unsigned end, uint32_t cluster, uint32_t mask);
  static void setCluster(GlyphInfo& g, uint32_t cluster, uint32_t mask = 0) {
    if (g.cluster != cluster) g.mask = (g.mask & ~kGlyphFlagsDefined) | (mask & kGlyphFlagsDefined);
    g.cluster = cluster;
  }
};

template <typename Filter>
void Buffer::deleteGlyphsInplace(Filter filter) {
  // hb_buffer_t::delete_glyphs_inplace: merge clusters of removed glyphs.
  unsigned j = 0, count = len();
  for (unsigned i = 0; i < count; ++i) {
    if (filter(info[i])) {
      uint32_t cluster = info[i].cluster;
      if (i + 1 < count && cluster == info[i + 1].cluster) continue;  // cluster survives
      if (j) {
        if (cluster < info[j - 1].cluster) {  // merge backward
          uint32_t mask = info[i].mask, old = info[j - 1].cluster;
          for (unsigned k = j; k && info[k - 1].cluster == old; --k) setCluster(info[k - 1], cluster, mask);
        }
        continue;
      }
      if (i + 1 < count) mergeClusters(i, i + 2);  // merge forward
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

// OpenType GDEF ClassDef lookup (1 base, 2 ligature, 3 mark, 4 component).
unsigned glyphClass(Blob classDef, uint32_t glyph);

// AAT state table ("AAT Special Tables: State Tables"): the extended form of
// morx/kerx (32-bit header, lookup class table, 16-bit states, state numbers)
// or the original form of the Apple `kern` format 1 (16-bit header, trimmed
// class array, 8-bit states, byte offsets as state references).
enum Class : unsigned { kClassEndOfText = 0, kClassOutOfBounds = 1, kClassDeletedGlyph = 2, kClassEndOfLine = 3 };

class StateTable {
 public:
  struct Entry {
    int newState = 0;
    uint16_t flags = 0;
    uint16_t data0 = 0xFFFF, data1 = 0xFFFF;  // per-entry data words (meaning depends on the subtable)
  };
  // `table` starts at the state table header; `entryDataWords` is 0, 1 or 2.
  bool init(Blob table, bool extended, unsigned entryDataWords, unsigned numGlyphs);
  unsigned classOf(uint32_t glyph) const;
  // The class of `glyph` when the class table lists it (HarfBuzz's
  // collect_glyphs coverage), else nullopt.
  std::optional<unsigned> listedClass(uint32_t glyph) const;
  unsigned classCount() const { return nClasses_; }
  // False when the transition reads outside the table (the machine stops).
  bool entry(int state, unsigned klass, Entry& out) const;
  Blob table() const { return table_; }
  size_t headerSize() const { return extended_ ? 16 : 8; }

 private:
  Blob table_;
  bool extended_ = true;
  unsigned entryDataWords_ = 0;
  unsigned numGlyphs_ = 0;
  uint32_t nClasses_ = 0, classTable_ = 0, stateArray_ = 0, entryTable_ = 0;
};

constexpr uint16_t kDontAdvance = 0x4000;  // shared by every state-table subtable type

// hb_aat_apply_context_t::buffer_intersects_machine over the machine's
// initial glyphs (StateTable::collect_initial_glyphs): glyphs whose class,
// from the start state, moves to another state or starts or performs an action.
template <typename Ctx>
bool bufferIntersectsMachine(const StateTable& m, const Ctx& c, const Buffer& b) {
  std::vector<bool> filter(m.classCount(), false);
  bool all = m.classCount() > 512;  // hb_bit_page_t::BITS: every listed glyph counts
  for (unsigned k = 0; !all && k < m.classCount(); ++k) {
    StateTable::Entry e;
    if (m.entry(0, k, e) && (e.newState != 0 || c.isInitiable(e) || c.isActionable(e))) filter[k] = true;
  }
  auto initial = [&](uint32_t g) {
    if (g == kDeletedGlyph) return all || filter[kClassDeletedGlyph];
    std::optional<unsigned> k = m.listedClass(g);
    return k && (all || (*k < filter.size() && filter[*k]));
  };
  if (b.useGlyphSet) {
    for (uint32_t g : b.glyphList)
      if (initial(g)) return true;
    return false;
  }
  for (const GlyphInfo& g : b.info)
    if (initial(g.codepoint)) return true;
  return false;
}

// Drives a state machine over the buffer (HarfBuzz StateTableDriver::drive),
// including the unsafe-to-break bookkeeping. Ctx provides:
//   static constexpr bool kInPlace;
//   bool isActionable(const StateTable::Entry&) const;
//   void transition(Buffer&, const StateTable::Entry&);
template <typename Ctx>
void drive(const StateTable& machine, Ctx& c, Buffer& b) {
  using E = StateTable::Entry;
  if (!Ctx::kInPlace) b.clearOutput();
  int state = 0;
  for (b.idx = 0; b.successful;) {
    unsigned klass = b.idx < b.len() ? machine.classOf(b.cur().codepoint) : kClassEndOfText;
    E e, eot, wouldBe;
    if (!machine.entry(state, klass, e) || !machine.entry(state, kClassEndOfText, eot)) break;
    int next = e.newState;
    // Safe to break before the current glyph when this transition has no
    // action, the result would be the same starting from the start state, and
    // no end-of-text action is pending after the previous glyph.
    bool safe = !c.isActionable(e) &&
                (state == 0 || ((e.flags & kDontAdvance) && next == 0) ||
                 (machine.entry(0, klass, wouldBe) && !c.isActionable(wouldBe) && next == wouldBe.newState &&
                  (e.flags & kDontAdvance) == (wouldBe.flags & kDontAdvance))) &&
                !c.isActionable(eot);
    if (!safe && b.backtrackLen() && b.idx < b.len()) b.unsafeToBreakFromOutbuffer(b.backtrackLen() - 1, b.idx + 1);
    c.transition(b, e);
    state = next;
    if (b.idx >= b.len()) break;
    if (!(e.flags & kDontAdvance) || b.maxOps-- <= 0) b.nextGlyph();
  }
  if (!Ctx::kInPlace) b.sync();
}

// --- morx ---------------------------------------------------------------------

// A feature requested by the caller, as HarfBuzz's AAT map builder records it.
struct FeatureSetting {
  uint16_t type = 0, setting = 0;
  bool exclusive = false;
  unsigned seq = 0;
};
// OpenType tag -> AAT (type, selector on, selector off), HarfBuzz's feature_mappings.
struct FeatureMapping {
  uint32_t tag;
  uint16_t type, selectorOn, selectorOff;
};
const FeatureMapping* findFeatureMapping(uint32_t tag);
// The AAT feature list for user features (hb_aat_map_builder_t::add_feature +
// compile): only features the font's `feat` table exposes, sorted, with
// duplicates of the same setting pair resolved to the earliest request.
std::vector<FeatureSetting> mapFeatures(Blob feat, const std::vector<Feature>& features);
// Per-chain subtable flags (Chain::compile_flags), `language` for ltag matching.
std::vector<uint32_t> compileChainFlags(Blob morx, Blob ltag, const std::vector<FeatureSetting>& features,
                                        StringView language);
// Applies every chain of `morx` to b.info (glyph ids). Returns false when the
// table is not a usable morx table (version < 2).
bool applyMorx(Blob morx, const std::vector<uint32_t>& chainFlags, Buffer& b, unsigned numGlyphs);

// --- positioning ----------------------------------------------------------------

// Glyph contour points are not available to HarfBuzz in Chrome (Blink installs
// no contour-point callback and hb-ot-font has none), so kerx format 4 control
// point actions are skipped as there.
struct KernParams {
  unsigned numGlyphs = 0;
  bool kerningRequested = true;  // plan.requested_kerning (horizontal, or `vkrn` requested in vertical)
};
void applyKerx(Blob kerx, Blob ankr, Buffer& b, const KernParams& p);
void applyKern(Blob kern, Buffer& b, const KernParams& p);
bool kernHasStateMachine(Blob kern);
bool kernHasCrossStream(Blob kern);
// Tracking (trak, font units) for `ptem` points (CSS px in Chrome) on track 0.
float trackingFor(Blob trak, float ptem, bool vertical);
// Adds tracking to the first glyph of every grapheme.
void applyTracking(Blob trak, float ptem, Buffer& b);
// GPOS::position_finish_offsets: resolves mark and cursive attachment chains.
void propagateAttachments(Buffer& b);

}  // namespace web::fonts::aat
