// shaping-aat tests: AAT lookup tables, morx subtables, kerx/kern/ankr/trak
// on hand-built tables; Apple system fonts against Chrome's measureText
// (tests/probes/shaping-aat/widths.chrome.json) and, when hb-shape exists,
// against HarfBuzz glyph by glyph; corruption sweeps over real AAT tables.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include "base/file.h"
#include "base/json.h"
#include "base/utf.h"
#include "fonts/font.h"
#include "fonts/font_data.h"
#include "fonts/shaper.h"
#include "fonts/shaping/aat/aat_internal.h"
#include "fonts/shaping/aat/aat_shaper.h"
#include "framework/test.h"
#include "unicode/properties.h"

using namespace web;
using namespace web::fonts;
using namespace web::fonts::aat;

namespace {

// --- Table builders --------------------------------------------------------------------

struct W {
  std::vector<uint8_t> d;
  W& u8(unsigned v) { return d.push_back(static_cast<uint8_t>(v)), *this; }
  W& u16(unsigned v) { return u8(v >> 8).u8(v); }
  W& u32(uint32_t v) { return u16(v >> 16).u16(v & 0xFFFF); }
  W& bytes(const W& o) { return d.insert(d.end(), o.d.begin(), o.d.end()), *this; }
  void put32(size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) d[at + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
  }
  size_t size() const { return d.size(); }
  void align4() { while (d.size() % 4) d.push_back(0); }
  Blob blob() const { return Blob(d.data(), d.size()); }
};

// Lookup format 8 (trimmed array) over glyphs [first, first + values.size()).
W lookup8(unsigned first, const std::vector<unsigned>& values) {
  W w;
  w.u16(8).u16(first).u16(static_cast<unsigned>(values.size()));
  for (unsigned v : values) w.u16(v);
  return w;
}

// An extended state table subtable body: header (16 bytes + extra offset
// fields), class lookup, state array, entry table, then `extras`, whose
// offsets (from the body start) are written into the extra header fields.
W stateBody(unsigned nClasses, unsigned firstGlyph, const std::vector<unsigned>& classes,
            const std::vector<std::vector<unsigned>>& states, const std::vector<std::vector<unsigned>>& entries,
            const std::vector<W>& extras = {}, bool extrasRelativeToBody = true) {
  W w;
  size_t header = 16 + 4 * extras.size();
  W classTable = lookup8(firstGlyph, classes);
  W stateArray, entryTable;
  for (const auto& row : states)
    for (unsigned c = 0; c < nClasses; ++c) stateArray.u16(c < row.size() ? row[c] : 0);
  for (const auto& e : entries)
    for (unsigned v : e) entryTable.u16(v);
  size_t classAt = header, stateAt = classAt + classTable.size(), entryAt = stateAt + stateArray.size();
  w.u32(nClasses).u32(static_cast<uint32_t>(classAt)).u32(static_cast<uint32_t>(stateAt)).u32(static_cast<uint32_t>(entryAt));
  for (size_t i = 0; i < extras.size(); ++i) w.u32(0);
  w.bytes(classTable).bytes(stateArray).bytes(entryTable);
  for (size_t i = 0; i < extras.size(); ++i) {
    w.align4();
    w.put32(16 + 4 * i, static_cast<uint32_t>(extrasRelativeToBody ? w.size() : w.size()));
    w.bytes(extras[i]);
  }
  return w;
}

// morx with one chain (default flags 1) holding the given subtables; each
// subtable is {type, coverage high bits, body}.
struct Sub {
  unsigned type;
  uint32_t coverage;
  W body;
  uint32_t flags = 1;
};
W morxTable(const std::vector<Sub>& subs, const W& features = W(), unsigned featureCount = 0) {
  W chain;
  for (const Sub& s : subs) {
    W st;
    st.u32(static_cast<uint32_t>(12 + s.body.size())).u32(s.coverage | s.type).u32(s.flags).bytes(s.body);
    chain.bytes(st);
  }
  W w;
  w.u16(2).u16(0).u32(1);
  w.u32(1).u32(static_cast<uint32_t>(16 + features.size() + chain.size())).u32(featureCount).u32(static_cast<uint32_t>(subs.size()));
  w.bytes(features).bytes(chain);
  return w;
}

Buffer bufferOf(const std::vector<uint32_t>& glyphs) {
  Buffer b;
  for (size_t i = 0; i < glyphs.size(); ++i) {
    GlyphInfo g;
    g.codepoint = glyphs[i];
    g.cluster = static_cast<uint32_t>(i);
    g.mask = kKernMask;
    b.info.push_back(g);
  }
  b.resetLimits();
  return b;
}

std::vector<uint32_t> glyphsOf(const Buffer& b) {
  std::vector<uint32_t> out;
  for (const GlyphInfo& g : b.info) out.push_back(g.codepoint);
  return out;
}
std::vector<uint32_t> clustersOf(const Buffer& b) {
  std::vector<uint32_t> out;
  for (const GlyphInfo& g : b.info) out.push_back(g.cluster);
  return out;
}

bool runMorx(const W& morx, Buffer& b) {
  std::vector<uint32_t> flags = compileChainFlags(morx.blob(), Blob(), {}, StringView());
  return applyMorx(morx.blob(), flags, b, 100);
}

}  // namespace

// --- Lookup tables ---------------------------------------------------------------------

TEST(ShapingAAT, LookupFormats) {
  W f0;
  f0.u16(0).u16(7).u16(8).u16(9);
  EXPECT_EQ(lookupValue(f0.blob(), 1, 3).value_or(0), 8u);
  EXPECT_FALSE(lookupValue(f0.blob(), 3, 3).has_value());  // beyond numGlyphs
  // Format 2: segments (last, first, value) with a 0xFFFF terminator.
  W f2;
  f2.u16(2).u16(6).u16(3).u16(12).u16(1).u16(6);
  f2.u16(20).u16(10).u16(100).u16(40).u16(30).u16(200).u16(0xFFFF).u16(0xFFFF).u16(0);
  EXPECT_EQ(lookupValue(f2.blob(), 15, 100).value_or(0), 100u);
  EXPECT_EQ(lookupValue(f2.blob(), 30, 100).value_or(0), 200u);
  EXPECT_FALSE(lookupValue(f2.blob(), 25, 100).has_value());
  EXPECT_FALSE(lookupValue(f2.blob(), 0xFFFF, 100).has_value());
  // Format 4: segments pointing at value arrays.
  W f4;
  f4.u16(4).u16(6).u16(1).u16(6).u16(0).u16(0);
  f4.u16(12).u16(10).u16(20).u16(0);  // glyphs 10..12, values at offset 20
  f4.u16(500).u16(501).u16(502);
  EXPECT_EQ(lookupValue(f4.blob(), 11, 100).value_or(0), 501u);
  EXPECT_FALSE(lookupValue(f4.blob(), 13, 100).has_value());
  // Format 6: single entries.
  W f6;
  f6.u16(6).u16(4).u16(2).u16(8).u16(1).u16(0);
  f6.u16(3).u16(33).u16(9).u16(99);
  EXPECT_EQ(lookupValue(f6.blob(), 9, 100).value_or(0), 99u);
  EXPECT_FALSE(lookupValue(f6.blob(), 4, 100).has_value());
  // Format 8: trimmed array.
  EXPECT_EQ(lookupValue(lookup8(5, {50, 60}).blob(), 6, 100).value_or(0), 60u);
  EXPECT_FALSE(lookupValue(lookup8(5, {50, 60}).blob(), 7, 100).has_value());
  // Format 10: extended trimmed array with 4-byte values.
  W f10;
  f10.u16(10).u16(4).u16(2).u16(2).u32(0x10002).u32(0x30004);
  EXPECT_EQ(lookupValue(f10.blob(), 3, 100).value_or(0), 0x30004u);
  // 4-byte values in a format 2 lookup (kerx format 6 long index tables).
  W f2l;
  f2l.u16(2).u16(8).u16(1).u16(8).u16(0).u16(0).u16(5).u16(1).u32(0x12345678);
  EXPECT_EQ(lookupValue(f2l.blob(), 3, 100, 4).value_or(0), 0x12345678u);
  // Truncated tables never read out of bounds.
  for (size_t n = 0; n < f2.size(); ++n) lookupValue(f2.blob().sub(0, n), 15, 100);
}

TEST(ShapingAAT, StateTableClassesAndEntries) {
  W body = stateBody(5, 1, {4, 4}, {{0, 0, 0, 0, 1}, {0, 0, 0, 0, 1}}, {{0, 0}, {1, 0x8000}});
  StateTable m;
  ASSERT_TRUE(m.init(body.blob(), true, 0, 10));
  EXPECT_EQ(m.classOf(1), 4u);
  EXPECT_EQ(m.classOf(3), static_cast<unsigned>(kClassOutOfBounds));
  EXPECT_EQ(m.classOf(kDeletedGlyph), static_cast<unsigned>(kClassDeletedGlyph));
  StateTable::Entry e;
  ASSERT_TRUE(m.entry(0, 4, e));
  EXPECT_EQ(e.newState, 1);
  EXPECT_EQ(e.flags, 0x8000);
  EXPECT_FALSE(m.entry(7, 4, e));  // state row past the table
  // Fewer than the four predefined classes is invalid.
  W bad = stateBody(3, 1, {1}, {{0, 0, 0}}, {{0, 0}});
  EXPECT_FALSE(m.init(bad.blob(), true, 0, 10));
}

// --- morx subtables --------------------------------------------------------------------

TEST(ShapingAAT, RearrangementVerb) {
  // MarkFirst at the first glyph, MarkLast + verb at end of text.
  auto table = [](unsigned verb) {
    W body = stateBody(5, 1, {4, 4, 4}, {{0, 0, 0, 0, 1}, {2, 0, 0, 0, 3}},
                       {{0, 0}, {1, 0x8000}, {0, 0x2000 | verb}, {1, 0}});
    return morxTable({{0, 0, body}});
  };
  Buffer b = bufferOf({1, 2, 3});
  ASSERT_TRUE(runMorx(table(1), b));  // Ax => xA
  EXPECT_EQ(glyphsOf(b), (std::vector<uint32_t>{2, 3, 1}));
  EXPECT_EQ(clustersOf(b), (std::vector<uint32_t>{0, 0, 0}));
  Buffer c = bufferOf({1, 2, 3, 1});
  ASSERT_TRUE(runMorx(table(15), c));  // ABxCD => DCxBA
  EXPECT_EQ(glyphsOf(c), (std::vector<uint32_t>{1, 3, 2, 1}));
  Buffer d = bufferOf({1, 2, 3});
  ASSERT_TRUE(runMorx(table(3), d));  // AxD => DxA
  EXPECT_EQ(glyphsOf(d), (std::vector<uint32_t>{3, 2, 1}));
  Buffer e = bufferOf({1, 2, 3});
  ASSERT_TRUE(runMorx(table(6), e));  // xCD => CDx
  EXPECT_EQ(glyphsOf(e), (std::vector<uint32_t>{2, 3, 1}));
}

TEST(ShapingAAT, ContextualSubstitution) {
  // Glyph 1 sets the mark; a following glyph 2 replaces the mark with 10 and itself with 20.
  W subs;
  W l0 = lookup8(1, {10}), l1 = lookup8(2, {20});
  subs.u32(8).u32(static_cast<uint32_t>(8 + l0.size())).bytes(l0).bytes(l1);
  W body = stateBody(6, 1, {4, 5}, {{0, 0, 0, 0, 1, 0}, {0, 0, 0, 0, 1, 2}},
                     {{0, 0, 0xFFFF, 0xFFFF}, {1, 0x8000, 0xFFFF, 0xFFFF}, {0, 0, 0, 1}}, {subs});
  W morx = morxTable({{1, 0, body}});
  Buffer b = bufferOf({1, 2, 2});
  ASSERT_TRUE(runMorx(morx, b));
  EXPECT_EQ(glyphsOf(b), (std::vector<uint32_t>{10, 20, 2}));
  // The marked substitution makes the range unsafe to break.
  EXPECT_TRUE(b.info[1].mask & kUnsafeToBreak);
}

namespace {
// f (1) + i (2) -> fi (30): push both components, pop with two actions.
W ligatureMorx(uint32_t flags = 1) {
  W actions, components, ligatures;
  actions.u32(0x3FFFFFFE).u32(0x80000000u);  // 'i': component index 2 - 2 = 0; 'f' (last): 1 + 0 = 1
  components.u16(1).u16(0);                  // ligature index 1 + 0 = 1
  ligatures.u16(0).u16(30);
  W body = stateBody(6, 1, {4, 5}, {{0, 0, 0, 0, 1, 0}, {0, 0, 0, 0, 1, 2}},
                     {{0, 0, 0}, {1, 0x8000, 0}, {0, 0xA000, 0}}, {actions, components, ligatures});
  Sub s{2, 0, body};
  s.flags = flags;
  return morxTable({s});
}
}  // namespace

TEST(ShapingAAT, LigatureDeletesComponentsAndMergesClusters) {
  Buffer b = bufferOf({1, 2, 3});
  ASSERT_TRUE(runMorx(ligatureMorx(), b));
  EXPECT_EQ(glyphsOf(b), (std::vector<uint32_t>{30, kDeletedGlyph, 3}));
  EXPECT_EQ(clustersOf(b), (std::vector<uint32_t>{0, 0, 2}));
  EXPECT_TRUE(b.hasDeleted);
  EXPECT_TRUE(b.info[1].flags & kAatDeleted);
  // A lone f is left alone, and an action with an empty stack is harmless.
  Buffer c = bufferOf({2, 1});
  ASSERT_TRUE(runMorx(ligatureMorx(), c));
  EXPECT_EQ(glyphsOf(c), (std::vector<uint32_t>{2, 1}));
}

TEST(ShapingAAT, NoncontextualAndSubtableFlags) {
  W lookup;
  lookup.u16(2).u16(6).u16(1).u16(6).u16(0).u16(0).u16(9).u16(5).u16(77);
  Buffer b = bufferOf({4, 5, 9, 10});
  ASSERT_TRUE(runMorx(morxTable({{4, 0, lookup}}), b));
  EXPECT_EQ(glyphsOf(b), (std::vector<uint32_t>{4, 77, 77, 10}));
  // A subtable whose feature flags are not in the chain flags is skipped.
  Sub off{4, 0, lookup};
  off.flags = 2;
  Buffer c = bufferOf({5});
  ASSERT_TRUE(runMorx(morxTable({off}), c));
  EXPECT_EQ(glyphsOf(c), (std::vector<uint32_t>{5}));
  // Vertical-only subtables do not run on horizontal text, and vice versa.
  Buffer d = bufferOf({5});
  ASSERT_TRUE(runMorx(morxTable({{4, 0x80000000u, lookup}}), d));
  EXPECT_EQ(glyphsOf(d), (std::vector<uint32_t>{5}));
  d.vertical = true;
  ASSERT_TRUE(runMorx(morxTable({{4, 0x80000000u, lookup}}), d));
  EXPECT_EQ(glyphsOf(d), (std::vector<uint32_t>{77}));
}

TEST(ShapingAAT, InsertionCurrentAndMarked) {
  W glyphs;
  glyphs.u16(40).u16(41).u16(42);
  // Glyph 1: insert 40 41 after it (current, count 2); glyph 2: marked insertion of 42 before the mark.
  W body = stateBody(6, 1, {4, 5}, {{0, 0, 0, 0, 1, 2}, {0, 0, 0, 0, 1, 2}},
                     {{0, 0, 0xFFFF, 0xFFFF}, {0, 0x8000 | (2 << 5), 0, 0xFFFF}, {0, 0x0400 | 1, 0xFFFF, 2}}, {glyphs});
  Buffer b = bufferOf({1, 2});
  ASSERT_TRUE(runMorx(morxTable({{5, 0, body}}), b));
  // The mark is glyph 1 (set by its own entry): 42 goes before it, 40 41 after it.
  EXPECT_EQ(glyphsOf(b), (std::vector<uint32_t>{42, 1, 40, 41, 2}));
  EXPECT_EQ(clustersOf(b), (std::vector<uint32_t>{0, 0, 0, 0, 1}));
}

TEST(ShapingAAT, SubtablesWithoutInitialGlyphsAreSkipped) {
  // An end-of-text insertion from the start state runs only when the buffer
  // holds (or held) a glyph the machine starts on, as HarfBuzz decides.
  W glyphs;
  glyphs.u16(9);
  W body = stateBody(5, 1, {4}, {{1, 0, 0, 0, 2}, {0, 0, 0, 0, 2}, {0, 0, 0, 0, 2}},
                     {{0, 0, 0xFFFF, 0xFFFF}, {0, 1 << 5, 0, 0xFFFF}, {1, 0, 0xFFFF, 0xFFFF}}, {glyphs});
  W morx = morxTable({{5, 0, body}});
  Buffer without = bufferOf({5, 5, 5, 5});
  ASSERT_TRUE(runMorx(morx, without));
  EXPECT_EQ(glyphsOf(without), (std::vector<uint32_t>{5, 5, 5, 5}));
  Buffer with = bufferOf({5, 1, 5, 5});
  ASSERT_TRUE(runMorx(morx, with));
  EXPECT_EQ(glyphsOf(with), (std::vector<uint32_t>{5, 1, 5, 5, 9}));
}

TEST(ShapingAAT, InsertionLoopIsBounded) {
  // A DontAdvance self-loop inserting before the current glyph forever must stop.
  W glyphs;
  glyphs.u16(7);
  W body = stateBody(5, 1, {4}, {{0, 0, 0, 0, 1}, {0, 0, 0, 0, 1}},
                     {{0, 0, 0xFFFF, 0xFFFF}, {1, 0x4000 | 0x0800 | (1 << 5), 0, 0xFFFF}}, {glyphs});
  Buffer b = bufferOf({1, 1});
  runMorx(morxTable({{5, 0, body}}), b);
  EXPECT_LT(b.info.size(), 100000u);
}

TEST(ShapingAAT, FeatureMappingAndChainFlags) {
  ASSERT_TRUE(findFeatureMapping(makeTag('l', 'i', 'g', 'a')) != nullptr);
  EXPECT_EQ(findFeatureMapping(makeTag('l', 'i', 'g', 'a'))->selectorOff, 3);
  EXPECT_EQ(findFeatureMapping(makeTag('s', 'm', 'c', 'p'))->type, 37);
  EXPECT_TRUE(findFeatureMapping(makeTag('k', 'e', 'r', 'n')) == nullptr);
  // feat exposing ligatures (type 1, non-exclusive).
  W feat;
  feat.u32(0x00010000).u16(1).u16(0).u32(0);
  feat.u16(1).u16(2).u32(24).u16(0).u16(256);
  feat.u16(2).u16(257).u16(3).u16(258);
  // liga=0 then liga=1: the earliest request wins (HarfBuzz's map builder).
  std::vector<FeatureSetting> s =
      mapFeatures(feat.blob(), {{makeTag('l', 'i', 'g', 'a'), 0}, {makeTag('l', 'i', 'g', 'a'), 1}});
  ASSERT_EQ(s.size(), 1u);
  EXPECT_EQ(s[0].setting, 3);
  // Without feat, features never reach morx.
  EXPECT_TRUE(mapFeatures(Blob(), {{makeTag('l', 'i', 'g', 'a'), 0}}).empty());
  // Chain feature (1, 3) clears flag 1: the ligature subtable is skipped.
  W features;
  features.u16(1).u16(3).u32(0).u32(0xFFFFFFFEu);
  // The ligature morx of ligatureMorx(), with the feature entry in its chain.
  W actions, components, ligatures;
  actions.u32(0x3FFFFFFE).u32(0x80000000u);
  components.u16(1).u16(0);
  ligatures.u16(0).u16(30);
  W body = stateBody(6, 1, {4, 5}, {{0, 0, 0, 0, 1, 0}, {0, 0, 0, 0, 1, 2}},
                     {{0, 0, 0}, {1, 0x8000, 0}, {0, 0xA000, 0}}, {actions, components, ligatures});
  W morx = morxTable({{2, 0, body}}, features, 1);
  std::vector<uint32_t> flags = compileChainFlags(morx.blob(), Blob(), s, StringView());
  ASSERT_EQ(flags.size(), 1u);
  EXPECT_EQ(flags[0], 0u);
  Buffer b = bufferOf({1, 2});
  applyMorx(morx.blob(), flags, b, 100);
  EXPECT_EQ(glyphsOf(b), (std::vector<uint32_t>{1, 2}));
  std::vector<uint32_t> defaults = compileChainFlags(morx.blob(), Blob(), {}, StringView());
  EXPECT_EQ(defaults[0], 1u);
}

TEST(ShapingAAT, LanguageTagFeature) {
  // ltag with "tr"; chain feature (39, 1) enables flag 2 for Turkish text.
  W ltag;
  ltag.u32(1).u32(0).u32(1).u16(16).u16(2).u8('t').u8('r');
  W features;
  features.u16(39).u16(1).u32(2).u32(0xFFFFFFFFu);
  W morx = morxTable({}, features, 1);
  EXPECT_EQ(compileChainFlags(morx.blob(), ltag.blob(), {}, u"tr-TR")[0], 3u);
  EXPECT_EQ(compileChainFlags(morx.blob(), ltag.blob(), {}, u"en")[0], 1u);
  EXPECT_EQ(compileChainFlags(morx.blob(), ltag.blob(), {}, u"try")[0], 1u);
}

// --- Positioning -------------------------------------------------------------------------

namespace {
Buffer positioned(const std::vector<uint32_t>& glyphs, float advance = 500) {
  Buffer b = bufferOf(glyphs);
  b.clearPositions();
  for (GlyphPos& p : b.pos) p.xAdvance = advance;
  return b;
}
W kerxTable(const std::vector<W>& subtables) {
  W w;
  w.u16(2).u16(0).u32(static_cast<uint32_t>(subtables.size()));
  for (const W& s : subtables) w.bytes(s);
  return w;
}
W kerxSubtable(unsigned format, const W& body, uint32_t coverageBits = 0, uint32_t tupleCount = 0) {
  W w;
  w.u32(static_cast<uint32_t>(12 + body.size())).u32(coverageBits | format).u32(tupleCount).bytes(body);
  return w;
}
}  // namespace

TEST(ShapingAAT, KerxFormat0PairsSplitAcrossBothGlyphs) {
  W body;
  body.u32(2).u32(12).u32(1).u32(0);
  body.u16(1).u16(2).u16(static_cast<uint16_t>(-100)).u16(2).u16(3).u16(40);
  W kerx = kerxTable({kerxSubtable(0, body)});
  Buffer b = positioned({1, 2, 3});
  KernParams p;
  p.numGlyphs = 10;
  applyKerx(kerx.blob(), Blob(), b, p);
  EXPECT_NEAR(b.pos[0].xAdvance, 450, 1e-4);
  EXPECT_NEAR(b.pos[1].xAdvance, 450 + 20, 1e-4);
  EXPECT_NEAR(b.pos[1].xOffset, -50, 1e-4);
  EXPECT_NEAR(b.pos[2].xAdvance, 520, 1e-4);
  EXPECT_TRUE(b.info[1].mask & kUnsafeToBreak);
  // Marks are skipped (pair 1-2 across a mark), kerning off (no mask) is not kerned.
  Buffer m = positioned({1, 9, 2});
  m.info[1].flags |= kIsMark;
  applyKerx(kerx.blob(), Blob(), m, p);
  EXPECT_NEAR(m.pos[0].xAdvance, 450, 1e-4);
  EXPECT_NEAR(m.pos[2].xAdvance, 450, 1e-4);
  Buffer off = positioned({1, 2});
  for (GlyphInfo& g : off.info) g.mask = 0;
  applyKerx(kerx.blob(), Blob(), off, p);
  EXPECT_NEAR(off.pos[0].xAdvance, 500, 1e-4);
}

TEST(ShapingAAT, KerxFormat2And6ClassKerning) {
  // Format 2: left classes 0/1 (rows of 2 values), right classes 0/1, array index = l + r.
  W f2;
  W left = lookup8(1, {2}), right = lookup8(2, {1});
  size_t leftAt = 12 + 16, rightAt = leftAt + left.size(), arrayAt = rightAt + right.size();
  f2.u32(4).u32(static_cast<uint32_t>(leftAt)).u32(static_cast<uint32_t>(rightAt)).u32(static_cast<uint32_t>(arrayAt));
  f2.bytes(left).bytes(right);
  f2.u16(0).u16(0).u16(0).u16(static_cast<uint16_t>(-60));
  // Format 6 (short values): row index 2 for glyph 1, column 1 for glyph 3.
  W f6;
  W rows = lookup8(1, {2}), cols = lookup8(3, {1});
  size_t rowsAt = 12 + 24, colsAt = rowsAt + rows.size(), arr6 = colsAt + cols.size();
  f6.u32(0).u16(2).u16(2).u32(static_cast<uint32_t>(rowsAt)).u32(static_cast<uint32_t>(colsAt)).u32(static_cast<uint32_t>(arr6)).u32(0);
  f6.bytes(rows).bytes(cols);
  f6.u16(0).u16(0).u16(0).u16(static_cast<uint16_t>(-30));
  W kerx = kerxTable({kerxSubtable(2, f2), kerxSubtable(6, f6)});
  KernParams p;
  p.numGlyphs = 10;
  Buffer b = positioned({1, 2});
  applyKerx(kerx.blob(), Blob(), b, p);
  EXPECT_NEAR(b.pos[0].xAdvance + b.pos[1].xAdvance, 1000 - 60, 1e-4);
  Buffer c = positioned({1, 3});
  applyKerx(kerx.blob(), Blob(), c, p);
  EXPECT_NEAR(c.pos[0].xAdvance + c.pos[1].xAdvance, 1000 - 30, 1e-4);
}

TEST(ShapingAAT, KerxFormat1StateKerning) {
  // Push glyph 1, push glyph 2, then kern both from one value list.
  W values;
  values.u16(static_cast<uint16_t>(-20)).u16(static_cast<uint16_t>(-39));  // second ends the list (odd; -39 & ~1 = -40)
  W body = stateBody(6, 1, {4, 5}, {{0, 0, 0, 0, 1, 0}, {0, 0, 0, 0, 1, 2}},
                     {{0, 0, 0xFFFF}, {1, 0x8000, 0xFFFF}, {0, 0x8000, 0}}, {values});
  W kerx = kerxTable({kerxSubtable(1, body)});
  KernParams p;
  p.numGlyphs = 10;
  Buffer b = positioned({1, 2});
  applyKerx(kerx.blob(), Blob(), b, p);
  // Popped in reverse: glyph 2 takes -20, glyph 1 takes -40 (odd bit cleared).
  EXPECT_NEAR(b.pos[1].xAdvance, 480, 1e-4);
  EXPECT_NEAR(b.pos[0].xAdvance, 460, 1e-4);
}

TEST(ShapingAAT, KerxFormat4AnchorsAndCoordinates) {
  // ankr: glyph 1 anchor 0 = (300, 400); glyph 2 anchor 1 = (10, 20).
  W ankr;
  W lookup = lookup8(1, {0, 8});
  ankr.u16(0).u16(0).u32(12).u32(static_cast<uint32_t>(12 + lookup.size()));
  ankr.bytes(lookup);
  W anchorData;
  anchorData.u32(1).u16(300).u16(400);              // glyph 1 at offset 0
  anchorData.u32(2).u16(0).u16(0).u16(10).u16(20);  // glyph 2 at offset 8
  ankr.bytes(anchorData);
  auto build = [](unsigned actionType, const W& actions) {
    W body = stateBody(6, 1, {4, 5}, {{0, 0, 0, 0, 1, 0}, {0, 0, 0, 0, 1, 2}},
                       {{0, 0, 0xFFFF}, {1, 0x8000, 0xFFFF}, {0, 0, 0}});
    // Format 4 appends a flags word after the state table header; place it at body + 16.
    W full;
    full.d.assign(body.d.begin(), body.d.begin() + 16);
    full.u32(0);
    size_t shift = 4;
    W rest;
    rest.d.assign(body.d.begin() + 16, body.d.end());
    full.bytes(rest);
    for (int i = 1; i < 4; ++i) {  // class, state and entry offsets moved by the inserted word
      size_t at = 4 * i;
      uint32_t v = (full.d[at] << 24) | (full.d[at + 1] << 16) | (full.d[at + 2] << 8) | full.d[at + 3];
      full.put32(at, static_cast<uint32_t>(v + shift));
    }
    full.align4();
    full.put32(16, (actionType << 30) | static_cast<uint32_t>(full.size()));
    full.bytes(actions);
    return kerxTable({kerxSubtable(4, full)});
  };
  KernParams p;
  p.numGlyphs = 10;
  W anchorActions;
  anchorActions.u16(0).u16(1);
  Buffer b = positioned({1, 2});
  applyKerx(build(1, anchorActions).blob(), ankr.blob(), b, p);
  EXPECT_EQ(b.pos[1].attachType, kAttachMark);
  EXPECT_EQ(b.pos[1].attachChain, -1);
  propagateAttachments(b);
  EXPECT_NEAR(b.pos[1].xOffset, 290 - 500, 1e-4);  // mark x - current x, minus the base advance
  EXPECT_NEAR(b.pos[1].yOffset, 380, 1e-4);
  W coords;
  coords.u16(100).u16(200).u16(30).u16(40);
  Buffer c = positioned({1, 2});
  applyKerx(build(2, coords).blob(), Blob(), c, p);
  EXPECT_NEAR(c.pos[1].xOffset, 70, 1e-4);
  EXPECT_NEAR(c.pos[1].yOffset, 160, 1e-4);
  // Control point actions need contour points, which Chrome's HarfBuzz font lacks.
  Buffer d = positioned({1, 2});
  applyKerx(build(0, anchorActions).blob(), Blob(), d, p);
  EXPECT_EQ(d.pos[1].attachType, kAttachNone);
}

TEST(ShapingAAT, LegacyKernTables) {
  // OpenType kern version 0, format 0, horizontal.
  W ot;
  ot.u16(0).u16(1);
  ot.u16(0).u16(6 + 8 + 6).u8(0).u8(1);
  ot.u16(1).u16(6).u16(0).u16(0).u16(1).u16(2).u16(static_cast<uint16_t>(-80));
  KernParams p;
  p.numGlyphs = 10;
  Buffer b = positioned({1, 2});
  applyKern(ot.blob(), b, p);
  EXPECT_NEAR(b.pos[0].xAdvance + b.pos[1].xAdvance, 920, 1e-4);
  // Apple kern version 1, format 3 (class indices into a value array).
  W apple;
  apple.u32(0x00010000).u32(1);
  W f3;
  f3.u16(3).u8(2).u8(2).u8(2).u8(0);  // glyphCount 3, 2 values, 2 left classes, 2 right classes
  f3.u16(0).u16(static_cast<uint16_t>(-55));
  f3.u8(0).u8(1).u8(0);  // left classes of glyphs 0..2
  f3.u8(0).u8(0).u8(1);  // right classes
  f3.u8(0).u8(0).u8(0).u8(1);
  apple.u32(static_cast<uint32_t>(8 + f3.size())).u8(0).u8(3).u16(0).bytes(f3);
  Buffer c = positioned({1, 2});
  applyKern(apple.blob(), c, p);
  EXPECT_NEAR(c.pos[0].xAdvance + c.pos[1].xAdvance, 945, 1e-4);
  // Cross-stream format 0: the second glyph moves up, and the shift carries along the line.
  W cross;
  cross.u32(0x00010000).u32(1);
  W f0;
  f0.u16(1).u16(6).u16(0).u16(0).u16(1).u16(2).u16(120);
  cross.u32(static_cast<uint32_t>(8 + f0.size())).u8(0x40).u8(0).u16(0).bytes(f0);
  Buffer d = positioned({1, 2, 3});
  applyKern(cross.blob(), d, p);
  EXPECT_NEAR(d.pos[1].yOffset, 120, 1e-4);
  propagateAttachments(d);
  EXPECT_NEAR(d.pos[2].yOffset, 120, 1e-4);
  EXPECT_NEAR(d.pos[0].xAdvance + d.pos[1].xAdvance, 1000, 1e-4);
  EXPECT_TRUE(kernHasCrossStream(cross.blob()));
  EXPECT_FALSE(kernHasStateMachine(cross.blob()));
}

TEST(ShapingAAT, TrackingInterpolatesBySizeAndTrack) {
  // Tracks -1, 0, +1 at sizes 12 and 24.
  W trak;
  trak.u32(0x00010000).u16(0).u16(12).u16(0).u16(0);
  size_t sizesAt = 12 + 8 + 3 * 8;
  trak.u16(3).u16(2).u32(static_cast<uint32_t>(sizesAt));
  size_t valuesAt = sizesAt + 8;
  for (int t = -1; t <= 1; ++t) trak.u32(static_cast<uint32_t>(t * 65536)).u16(256).u16(static_cast<uint16_t>(valuesAt + (t + 1) * 4));
  trak.u32(12 << 16).u32(24 << 16);
  trak.u16(static_cast<uint16_t>(-10)).u16(static_cast<uint16_t>(-20)).u16(0).u16(100).u16(10).u16(200);
  EXPECT_NEAR(trackingFor(trak.blob(), 18, false), 50, 1e-4);
  EXPECT_NEAR(trackingFor(trak.blob(), 6, false), 0, 1e-4);     // below the first size
  EXPECT_NEAR(trackingFor(trak.blob(), 30, false), 100, 1e-4);  // above the last size
  EXPECT_NEAR(trackingFor(trak.blob(), 0, false), 0, 1e-4);     // unknown size: CoreText's 12
  EXPECT_NEAR(trackingFor(trak.blob(), 18, true), 0, 1e-4);     // no vertical data
  Buffer b = positioned({1, 2, 3});
  b.info[2].flags |= kContinuation;
  applyTracking(trak.blob(), 24, b);
  EXPECT_NEAR(b.pos[0].xAdvance, 600, 1e-4);
  EXPECT_NEAR(b.pos[1].xAdvance, 600, 1e-4);
  EXPECT_NEAR(b.pos[2].xAdvance, 500, 1e-4);  // continuation of the previous grapheme
  for (size_t n = 0; n < trak.size(); ++n) trackingFor(trak.blob().sub(0, n), 18, false);
}

TEST(ShapingAAT, BufferMoveToAndClusterMerging) {
  Buffer b = bufferOf({1, 2, 3, 4});
  b.clearOutput();
  b.nextGlyph();
  b.nextGlyph();
  b.nextGlyph();
  ASSERT_TRUE(b.moveTo(1));  // rewind: glyphs 2 and 3 return to the input
  EXPECT_EQ(b.idx, 1u);
  EXPECT_EQ(b.cur().codepoint, 2u);
  ASSERT_TRUE(b.moveTo(3));
  EXPECT_EQ(b.outLen(), 3u);
  b.mergeOutClusters(0, 3);
  b.sync();
  EXPECT_EQ(clustersOf(b), (std::vector<uint32_t>{0, 0, 0, 3}));
  // Deleting glyphs in place merges their cluster into the neighbour.
  Buffer c = bufferOf({1, 2, 3});
  c.clearPositions();
  c.deleteGlyphsInplace([](const GlyphInfo& g) { return g.codepoint == 1; });
  EXPECT_EQ(glyphsOf(c), (std::vector<uint32_t>{2, 3}));
  EXPECT_EQ(clustersOf(c), (std::vector<uint32_t>{0, 2}));
}

// --- System fonts --------------------------------------------------------------------------

namespace {

struct Face {
  const char* family;
  int weight;
  const char* path;
  int index;
};
const Face kFaces[] = {
    {"Zapfino", 400, "/System/Library/Fonts/Supplemental/Zapfino.ttf", 0},
    {"Apple Chancery", 400, "/System/Library/Fonts/Supplemental/Apple Chancery.ttf", 0},
    {"Helvetica", 400, "/System/Library/Fonts/Helvetica.ttc", 0},
    {"Helvetica", 300, "/System/Library/Fonts/Helvetica.ttc", 4},
    {"Helvetica Neue", 400, "/System/Library/Fonts/HelveticaNeue.ttc", 0},
    {"Helvetica Neue", 300, "/System/Library/Fonts/HelveticaNeue.ttc", 12},  // Chrome picks Thin for 300
    {"Helvetica Neue", 700, "/System/Library/Fonts/HelveticaNeue.ttc", 1},
    {"Times", 400, "/System/Library/Fonts/Times.ttc", 0},
    {"Lucida Grande", 400, "/System/Library/Fonts/LucidaGrande.ttc", 0},
    {"Menlo", 400, "/System/Library/Fonts/Menlo.ttc", 0},
    {"Geeza Pro", 400, "/System/Library/Fonts/GeezaPro.ttc", 0},
    {"Arial Hebrew", 400, "/System/Library/Fonts/ArialHB.ttc", 0},
    {"Apple SD Gothic Neo", 400, "/System/Library/Fonts/AppleSDGothicNeo.ttc", 0},
    {"system-ui", 400, "/System/Library/Fonts/SFNS.ttf", 0},
};

const Face* faceFor(const std::string& family, int weight) {
  for (const Face& f : kFaces)
    if (family == f.family && weight == f.weight) return &f;
  return nullptr;
}

RefPtr<FontData> loadFace(const Face& f) {
  static std::map<std::string, RefPtr<FontData>> cache;
  std::string key = std::string(f.path) + "#" + std::to_string(f.index);
  auto it = cache.find(key);
  if (it != cache.end()) return it->second;
  RefPtr<FontData> data = FontData::loadFromFile(f.path, f.index);
  cache[key] = data;
  return data;
}

std::vector<std::vector<std::string>> probeRows(const char* file) {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/shaping-aat/" + file);
  auto json = text ? JsonValue::parse(*text) : std::nullopt;
  if (!json || !json->isString()) return rows;
  std::vector<std::string> cells(1);
  for (char c : json->asString()) {
    if (c == '\n') {
      rows.push_back(std::move(cells));
      cells.assign(1, std::string());
    } else if (c == '\t') {
      cells.emplace_back();
    } else {
      cells.back() += c;
    }
  }
  if (cells.size() > 1) rows.push_back(std::move(cells));
  return rows;
}

// Script and direction as HarfBuzz guesses them: the first character with a
// real script.
ShapeOptions optionsFor(const String& text, bool kerning) {
  ShapeOptions o;
  StringView v = text.view();
  for (size_t i = 0; i < v.size();) {
    unicode::Script s = unicode::script(decodeUtf16(v, i));
    if (s != unicode::Script::Common && s != unicode::Script::Inherited && s != unicode::Script::Unknown) {
      o.script = s;
      break;
    }
  }
  if (o.script == unicode::Script::Arabic || o.script == unicode::Script::Hebrew) o.direction = gfx::TextDirection::Rtl;
  o.kerning = kerning;
  if (!kerning) o.features.push_back({makeTag('k', 'e', 'r', 'n'), 0});
  return o;
}

bool shapeAAT(const RefPtr<FontData>& data, float size, const String& text, const ShapeOptions& o, ShapeResult& r) {
  RefPtr<Font> font = FontCache::instance().font(data, size, FontSynthesis());
  return shapeWithAAT(*font, text.view(), 0, text.length(), o, r);
}

std::string hbShapePath() {
  for (const char* p : {"/opt/homebrew/bin/hb-shape", "/usr/local/bin/hb-shape", "/usr/bin/hb-shape"})
    if (access(p, X_OK) == 0) return p;
  return {};
}


// Runs hb-shape over `lines` (one buffer per line) at size = upem and returns
// one JSON array per line; empty when hb-shape is missing.
std::vector<std::string> hbShapeLines(const std::string& hb, const char* path, int index, int upem,
                                      const std::vector<std::string>& lines, const std::string& features = "") {
  std::vector<std::string> out;
  char dir[] = "/tmp/shaping_aat_hbXXXXXX";
  if (hb.empty() || !mkdtemp(dir)) return out;
  std::string textFile = std::string(dir) + "/lines.txt";
  if (FILE* tf = std::fopen(textFile.c_str(), "w")) {
    for (const std::string& w : lines) std::fprintf(tf, "%s\n", w.c_str());
    std::fclose(tf);
    std::string cmd = hb + " --font-file='" + path + "' --face-index=" + std::to_string(index) +
                      " --font-size=" + std::to_string(upem) + " --output-format=json --no-glyph-names --show-flags" +
                      (features.empty() ? "" : " --features='" + features + "'") + " --text-file='" + textFile + "' 2>/dev/null";
    if (FILE* pipe = popen(cmd.c_str(), "r")) {
      std::string line;
      for (int c; (c = std::fgetc(pipe)) != EOF;) {
        if (c == '\n') out.push_back(std::move(line)), line.clear();
        else line.push_back(static_cast<char>(c));
      }
      pclose(pipe);
    }
    std::remove(textFile.c_str());
  }
  rmdir(dir);
  return out;
}

// Compares our AAT shaping of `text` at size = upem with one hb-shape JSON
// line: glyph ids, clusters (code point indices), advances, offsets and, for
// LTR runs, the unsafe-to-break flag of each cluster's first glyph.
bool sameAsHarfBuzz(const RefPtr<FontData>& data, const std::string& utf8, const std::string& json, std::string* ours,
                    const std::vector<Feature>& features = {}) {
  auto expected = JsonValue::parse(json);
  if (!expected || !expected->isArray()) return false;
  String text = String::fromUtf8(utf8);
  ShapeResult r;
  ShapeOptions options = optionsFor(text, true);
  options.features.insert(options.features.end(), features.begin(), features.end());
  if (!shapeAAT(data, static_cast<float>(data->metrics().unitsPerEm), text, options, r)) return false;
  std::vector<uint32_t> cpIndex(text.length() + 1, 0);
  StringView v = text.view();
  for (size_t i = 0, n = 0; i < v.size(); ++n) {
    size_t at = i;
    decodeUtf16(v, i);
    for (size_t u = at; u < i; ++u) cpIndex[u] = static_cast<uint32_t>(n);
  }
  bool same = expected->size() == r.glyphs.size();
  for (size_t g = 0; same && g < r.glyphs.size(); ++g) {
    const JsonValue& e = (*expected)[g];
    const ShapedGlyph& s = r.glyphs[g];
    same = e["g"].asInt() == s.glyph && static_cast<uint32_t>(e["cl"].asInt()) == cpIndex[s.cluster] &&
           std::fabs(e["ax"].asNumber() - s.advance) < 0.01 && std::fabs(e["dx"].asNumber() - s.offset.x) < 0.01 &&
           std::fabs(e["dy"].asNumber() + s.offset.y) < 0.01;
    bool clusterStart = g == 0 || (*expected)[g - 1]["cl"].asInt() != e["cl"].asInt();
    if (same && clusterStart && r.direction == gfx::TextDirection::Ltr)
      same = ((e["fl"].asInt() & 1) == 0) == s.safeToBreakBefore;
  }
  if (!same && ours) {
    char buf[96];
    for (const ShapedGlyph& s : r.glyphs) {
      std::snprintf(buf, sizeof buf, " [g%u cl%u ax%.2f dx%.2f dy%.2f %s]", s.glyph, cpIndex[s.cluster], s.advance,
                    s.offset.x, -s.offset.y, s.safeToBreakBefore ? "safe" : "unsafe");
      *ours += buf;
    }
  }
  return same;
}
}  // namespace

TEST(ShapingAAT, AppleFontsMatchChromeMeasureText) {
  std::vector<std::vector<std::string>> rows = probeRows("widths.chrome.json");
  ASSERT_GT(rows.size(), 800u);
  int compared = 0, failures = 0, unloadable = 0;
  for (const auto& row : rows) {
    if (row.size() != 6 || row[0] == "system-ui") continue;
    const Face* face = faceFor(row[0], std::stoi(row[1]));
    ASSERT_OR_RETURN(face != nullptr);
    RefPtr<FontData> data = loadFace(*face);
    if (!data) {  // CFF faces (Apple SD Gothic Neo) load once fonts-outlines lands
      ++unloadable;
      continue;
    }
    float size = std::stof(row[2]);
    String text = String::fromUtf8(row[4]);
    ShapeResult r;
    bool aat = shapeAAT(data, size, text, optionsFor(text, row[3] == "auto"), r);
    double chrome = std::stod(row[5]);
    ++compared;
    if (!aat || std::fabs(r.width - chrome) > 0.01) {
      if (++failures <= 12)
        std::printf("  width mismatch %s %s %spx kerning=%s '%s': ours %.5f (aat=%d), Chrome %.5f\n", row[0].c_str(),
                    row[1].c_str(), row[2].c_str(), row[3].c_str(), row[4].c_str(), r.width, aat, chrome);
    }
  }
  std::printf("  AAT widths: %d of %d probe rows equal Chrome within 0.01 px (%d rows in faces FontData cannot load)\n",
              compared - failures, compared, unloadable);
  EXPECT_GT(compared, 750);
  EXPECT_EQ(failures, 0);
}

TEST(ShapingAAT, AppleFontsMatchHbShapeGlyphs) {
  std::string hb = hbShapePath();
  if (hb.empty()) {
    std::printf("  hb-shape not found; glyph comparison skipped\n");
    return;
  }
  // The probe words per face, shaped by one hb-shape run per face.
  std::map<const Face*, std::vector<std::string>> words;
  for (const auto& row : probeRows("widths.chrome.json")) {
    if (row.size() != 6 || row[0] == "system-ui" || row[3] != "auto") continue;
    const Face* face = faceFor(row[0], std::stoi(row[1]));
    if (face && std::find(words[face].begin(), words[face].end(), row[4]) == words[face].end())
      words[face].push_back(row[4]);
  }
  int runs = 0, mismatches = 0;
  for (const auto& [face, list] : words) {
    RefPtr<FontData> data = loadFace(*face);
    if (!data) continue;
    std::vector<std::string> lines = hbShapeLines(hb, face->path, face->index, data->metrics().unitsPerEm, list);
    for (size_t k = 0; k < list.size() && k < lines.size(); ++k) {
      std::string ours;
      ++runs;
      if (!sameAsHarfBuzz(data, list[k], lines[k], &ours) && ++mismatches <= 10)
        std::printf("  hb-shape mismatch %s w%d '%s': %s\n    ours:%s\n", face->family, face->weight, list[k].c_str(),
                    lines[k].c_str(), ours.c_str());
    }
  }
  std::printf("  hb-shape: %d of %d runs identical (glyphs, clusters, advances, offsets, break flags)\n",
              runs - mismatches, runs);
  EXPECT_GT(runs, 300);
  EXPECT_EQ(mismatches, 0);
}

TEST(ShapingAAT, ScriptCorpusMatchesHbShape) {
  // morx-driven scripts (Indic reordering and insertion, Thai, Khmer, Myanmar,
  // Ethiopic, Cherokee, Hebrew points with kerx anchors, Arabic harakat with
  // kern state machines) and Latin marks through fallback mark positioning.
  std::string hb = hbShapePath();
  if (hb.empty()) {
    std::printf("  hb-shape not found; corpus comparison skipped\n");
    return;
  }
  struct Corpus {
    const char* path;
    int index;
    std::vector<std::string> lines;
  };
  const std::string S = "/System/Library/Fonts/Supplemental/";
  const std::vector<Corpus> corpus = {
      {"Devanagari Sangam MN.ttc", 0, {"नमस्ते", "हिन्दी", "क्षत्रिय", "र्क", "कि", "द्ध", "श्री", "प्रेम", "र्कि"}},
      {"Bangla MN.ttc", 0, {"বাংলা", "কি", "র্ক", "ক্ষ", "কো"}},
      {"Tamil MN.ttc", 0, {"தமிழ்", "கொ", "கௌ"}},
      {"Telugu Sangam MN.ttc", 0, {"తెలుగు", "క్ష"}},
      {"Kannada MN.ttc", 0, {"ಕನ್ನಡ", "ಕೊ"}},
      {"Malayalam MN.ttc", 0, {"മലയാളം", "ക്ക"}},
      {"Oriya MN.ttc", 0, {"ଓଡ଼ିଆ", "କି"}},
      {"Gurmukhi MN.ttc", 0, {"ਪੰਜਾਬੀ", "ਕਿ"}},
      {"Gujarati Sangam MN.ttc", 0, {"ગુજરાતી", "ર્ક"}},
      {"Sinhala MN.ttc", 0, {"සිංහල", "ශ්‍රී"}},
      {"Khmer MN.ttc", 0, {"ខ្មែរ", "ស្ត្រី"}},
      {"Lao MN.ttc", 0, {"ລາວ", "ນ້ຳ"}},
      {"Ayuthaya.ttf", 0, {"ภาษาไทย", "น้ำ", "ปู่"}},
      {"Myanmar MN.ttc", 0, {"မြန်မာ", "ကြို"}},
      {"Kefa.ttc", 0, {"ኢትዮጵያ", "ሰላም"}},
      {"PlantagenetCherokee.ttf", 0, {"ᏣᎳᎩ"}},
      {"Farisi.ttf", 0, {"فارسی", "لا"}},
      {"Mishafi.ttf", 0, {"بسم", "الله"}},
      {"Damascus.ttc", 0, {"دمشق"}},
      {"Skia.ttf", 0, {"Skia", "AVATAR", "office", "Wave"}},
      {"/System/Library/Fonts/ArialHB.ttc", 0, {"בְּרֵאשִׁית", "שָׁלוֹם", "עִבְרִית"}},
      {"/System/Library/Fonts/GeezaPro.ttc", 0, {"مُحَمَّد", "بِسْمِ", "ﷲ", "لآ"}},
      {"/System/Library/Fonts/Helvetica.ttc", 0, {"q\u0303", "x\u0301\u0323", "A\u030A", "i\u0308", "\u05D0"}},
      {"/System/Library/Fonts/Times.ttc", 0, {"A\u030A\u0301", "o\u0328\u0304", "\u2003\u2009x\u202F"}},
      {"/System/Library/Fonts/Supplemental/Zapfino.ttf", 0, {"TheQuickBrownFoxJumps", "Hamburgefonstiv", "AAAA", "zz"}},
      {"/System/Library/Fonts/Menlo.ttc", 0, {"->=!==<=>", "fi\u200Bfl"}},
      // morx + GPOS without kerx: the GPOS `mark` feature attaches the right half of a two-person emoji (a zero-width
      // mark glyph) to the left half, which only works when GPOS runs on the morx output.
      {"/System/Library/Fonts/Apple Color Emoji.ttc", 0,
       {"🫱🏻‍🫲🏿", "👩🏻‍❤️‍👨🏿",
        "👨🏻‍❤️‍👨🏽", "a👍🏽 b"}},
      {"/System/Library/Fonts/Supplemental/Athelas.ttc", 3, {"Café fi", "e\u0301\u0323"}},
      {"/System/Library/Fonts/Supplemental/Brush Script.ttf", 0, {"Hello fi", "e\u0301"}},
      {"/System/Library/Fonts/Supplemental/Papyrus.ttc", 0, {"Papyrus Café", "e\u0301\u0323"}},
      {"/System/Library/Fonts/Supplemental/Futura.ttc", 0, {"Futura Ç", "e\u0301"}},
  };
  int runs = 0, mismatches = 0, skipped = 0;
  for (const Corpus& c : corpus) {
    std::string path = c.path[0] == '/' ? c.path : S + c.path;
    RefPtr<FontData> data = FontData::loadFromFile(path, c.index);
    if (!data) {
      ++skipped;
      continue;
    }
    std::vector<std::string> lines;
    for (const std::string& l : c.lines) {
      // \uXXXX escapes in the corpus become the characters.
      std::string out;
      for (size_t i = 0; i < l.size(); ++i) {
        if (l[i] == '\\' && i + 5 < l.size() + 0 && l[i + 1] == 'u') {
          String cp = String::fromCodePoint(static_cast<CodePoint>(std::stoul(l.substr(i + 2, 4), nullptr, 16)));
          out += cp.toUtf8();
          i += 5;
        } else {
          out += l[i];
        }
      }
      lines.push_back(out);
    }
    std::vector<std::string> expected = hbShapeLines(hb, path.c_str(), c.index, data->metrics().unitsPerEm, lines);
    for (size_t k = 0; k < lines.size() && k < expected.size(); ++k) {
      String text = String::fromUtf8(lines[k]);
      std::string ours;
      ++runs;
      if (!sameAsHarfBuzz(data, lines[k], expected[k], &ours) && ++mismatches <= 16)
        std::printf("  hb-shape mismatch %s '%s': %s\n    ours:%s\n", path.c_str(), lines[k].c_str(), expected[k].c_str(),
                    ours.c_str());
    }
  }
  std::printf("  corpus: %d of %d runs identical to hb-shape (%d fonts unavailable)\n", runs - mismatches, runs, skipped);
  EXPECT_GT(runs, 50);
  EXPECT_EQ(mismatches, 0);
}

TEST(ShapingAAT, FeatureSettingsReachMorx) {
  // Hoefler Text exposes ligatures, small caps, old-style figures and swashes
  // through `feat`; CSS features map onto its chain flags.
  std::string hb = hbShapePath();
  RefPtr<FontData> data = FontData::loadFromFile("/System/Library/Fonts/Supplemental/Hoefler Text.ttc", 0);
  if (hb.empty() || !data) return;
  struct Case {
    std::string hbFeatures;
    std::vector<Feature> features;
  };
  auto t = [](const char* s) { return makeTag(s[0], s[1], s[2], s[3]); };
  const std::vector<Case> cases = {
      {"-liga", {{t("liga"), 0}}},
      {"+smcp", {{t("smcp"), 1}}},
      {"+onum,+dlig", {{t("onum"), 1}, {t("dlig"), 1}}},
      {"+swsh", {{t("swsh"), 1}}},
      {"-liga,+liga", {{t("liga"), 0}, {t("liga"), 1}}},
      {"+c2sc,+smcp", {{t("c2sc"), 1}, {t("smcp"), 1}}},
  };
  const std::vector<std::string> words = {"office", "1234", "Quick", "Ast", "THE", "fly"};
  int runs = 0, mismatches = 0;
  for (const Case& c : cases) {
    std::vector<std::string> lines = hbShapeLines(hb, "/System/Library/Fonts/Supplemental/Hoefler Text.ttc", 0,
                                                  data->metrics().unitsPerEm, words, c.hbFeatures);
    for (size_t k = 0; k < words.size() && k < lines.size(); ++k) {
      std::string ours;
      ++runs;
      if (!sameAsHarfBuzz(data, words[k], lines[k], &ours, c.features) && ++mismatches <= 8)
        std::printf("  features %s '%s': %s\n    ours:%s\n", c.hbFeatures.c_str(), words[k].c_str(), lines[k].c_str(),
                    ours.c_str());
    }
  }
  EXPECT_EQ(runs, 36);
  EXPECT_EQ(mismatches, 0);
}

TEST(ShapingAAT, NativeDirectionAndPositioningHook) {
  RefPtr<FontData> helvetica = loadFace(*faceFor("Helvetica", 400));
  RefPtr<FontData> sf = loadFace(*faceFor("system-ui", 400));
  if (!helvetica || !sf) return;
  // Latin in an RTL run is shaped left to right and returned in visual RTL order.
  String text(u"AVA");
  ShapeOptions rtl = optionsFor(text, true);
  rtl.direction = gfx::TextDirection::Rtl;
  ShapeResult r, l;
  ASSERT_TRUE(shapeAAT(helvetica, 20, text, rtl, r));
  ASSERT_TRUE(shapeAAT(helvetica, 20, text, optionsFor(text, true), l));
  ASSERT_EQ(r.glyphs.size(), 3u);
  EXPECT_EQ(r.glyphs[0].cluster, 2u);
  EXPECT_EQ(r.glyphs[2].cluster, 0u);
  EXPECT_NEAR(r.width, l.width, 1e-3);  // kerned the same way as LTR
  // applyAATPositioning adds SF's 13 px tracking to an OpenType result.
  RefPtr<Font> font = FontCache::instance().font(sf, 13, FontSynthesis());
  ShapeResult ot;
  ot.font = font;
  ot.textEnd = 5;
  const char16_t* hello = u"Hello";
  for (uint32_t i = 0; i < 5; ++i) {
    GlyphId g = sf->glyphForCodePoint(hello[i]);
    ot.glyphs.push_back({g, font->advance(g), gfx::Point(), i, true});
    ot.width += font->advance(g);
  }
  float before = ot.width;
  ShapeOptions latin = optionsFor(String(hello), true);
  applyAATPositioning(*font, StringView(hello), latin, true, ot);
  EXPECT_NEAR(ot.width - before, 5 * trackingFor(Blob(sf->table(makeTag('t', 'r', 'a', 'k'))), 13, false) * font->scale(),
              1e-4);
}

TEST(ShapingAAT, SfTrackingMatchesChrome) {
  // SF has trak + STAT, so HarfBuzz tracks it at the font size in CSS px. The
  // untracked width comes from hb-shape at the same optical size and 12 pt
  // (where SF's track 0 value is 0); ours adds trackingFor() per grapheme.
  std::string hb = hbShapePath();
  if (hb.empty()) {
    std::printf("  hb-shape not found; SF tracking comparison skipped\n");
    return;
  }
  const Face* face = faceFor("system-ui", 400);
  RefPtr<FontData> data = loadFace(*face);
  ASSERT_OR_RETURN(data);
  Blob trak(data->table(makeTag('t', 'r', 'a', 'k')));
  ASSERT_GT(trak.size, 0u);
  EXPECT_NEAR(trackingFor(trak, 12, false), 0, 1e-4);
  EXPECT_NEAR(trackingFor(trak, 13, false), -12, 1e-4);
  EXPECT_NEAR(trackingFor(trak, 18.5f, false), -49, 1e-4);  // between the 17 and 20 pt entries
  int upem = data->metrics().unitsPerEm, compared = 0, failures = 0;
  for (const auto& row : probeRows("widths.chrome.json")) {
    if (row.size() != 6 || row[0] != "system-ui") continue;
    float size = std::stof(row[2]);
    char opsz[32];
    std::snprintf(opsz, sizeof opsz, "%g", std::min(96.f, std::max(17.f, size)));
    std::string cmd = hb + " --font-file='" + face->path + "' --font-size=" + std::to_string(upem) +
                      " --variations=opsz=" + opsz + (row[3] == "none" ? " --features=-kern" : "") +
                      " --output-format=json --no-glyph-names -- '" + row[4] + "' 2>/dev/null";
    FILE* pipe = popen(cmd.c_str(), "r");
    ASSERT_OR_RETURN(pipe != nullptr);
    std::string out;
    for (int c; (c = std::fgetc(pipe)) != EOF;) out.push_back(static_cast<char>(c));
    pclose(pipe);
    auto glyphs = JsonValue::parse(out);
    if (!glyphs || !glyphs->isArray()) continue;
    double untracked = 0;
    std::vector<int> clusters;
    for (size_t g = 0; g < glyphs->size(); ++g) {
      untracked += (*glyphs)[g]["ax"].asNumber();
      clusters.push_back((*glyphs)[g]["cl"].asInt());
    }
    int graphemes = static_cast<int>(std::unique(clusters.begin(), clusters.end()) - clusters.begin());
    double ours = (untracked + graphemes * trackingFor(trak, size, false)) * size / upem;
    double chrome = std::stod(row[5]);
    ++compared;
    if (std::fabs(ours - chrome) > 0.01 && ++failures <= 8)
      std::printf("  SF %spx '%s': ours %.5f, Chrome %.5f\n", row[2].c_str(), row[4].c_str(), ours, chrome);
  }
  std::printf("  SF tracking: %d of %d probe rows equal Chrome within 0.01 px\n", compared - failures, compared);
  EXPECT_EQ(compared, 80);
  EXPECT_EQ(failures, 0);
}

TEST(ShapingAAT, SfProbeWidthsThroughShape) {
  // The full SF path: GSUB/GPOS, the opsz instance (HVAR) and `trak` through the OpenType shaper.
  const Face* face = faceFor("system-ui", 400);
  RefPtr<FontData> base = loadFace(*face);
  ASSERT_OR_RETURN(base);
  int failures = 0;
  for (const auto& row : probeRows("widths.chrome.json")) {
    if (row.size() != 6 || row[0] != "system-ui") continue;
    float size = std::stof(row[2]);
    RefPtr<FontData> data = base->instance({{makeTag('o', 'p', 's', 'z'), std::min(96.f, std::max(17.f, size))}});
    RefPtr<Font> font = FontCache::instance().font(data, size, FontSynthesis());
    String text = String::fromUtf8(row[4]);
    ShapeResult r = shape(*font, text.view(), 0, text.length(), optionsFor(text, row[3] == "auto"));
    if (std::fabs(r.width - std::stod(row[5])) > 0.01) ++failures;
  }
  EXPECT_EQ(failures, 0);
}

TEST(ShapingAAT, SyntheticBoldAddsNoAdvance) {
  // Chrome adds nothing to the advances of synthesized bold (Impact at weight 700 measures like 400); the OpenType
  // path follows it and so does the AAT path.
  RefPtr<FontData> helvetica = loadFace(*faceFor("Helvetica", 400));
  if (!helvetica) return;
  String text(u"Hello, world AV");
  ShapeOptions o = optionsFor(text, true);
  FontSynthesis bold;
  bold.bold = true;
  RefPtr<Font> regularFont = FontCache::instance().font(helvetica, 16, FontSynthesis());
  RefPtr<Font> boldFont = FontCache::instance().font(helvetica, 16, bold);
  ShapeResult regular, synthetic;
  ASSERT_TRUE(shapeWithAAT(*regularFont, text.view(), 0, text.length(), o, regular));
  ASSERT_TRUE(shapeWithAAT(*boldFont, text.view(), 0, text.length(), o, synthetic));
  ASSERT_EQ(regular.glyphs.size(), synthetic.glyphs.size());
  EXPECT_NEAR(synthetic.width, regular.width, 1e-4);
  for (size_t i = 0; i < regular.glyphs.size(); ++i) EXPECT_NEAR(synthetic.glyphs[i].advance, regular.glyphs[i].advance, 1e-4);
}

TEST(ShapingAAT, GposRunsOnMorxOutput) {
  // Apple Color Emoji has morx and GPOS but no kerx: the right half of a skin-toned couple is a zero-width mark glyph
  // that GPOS attaches to the left half (hb-shape: advance 1000 then -1000 offset with advance 0).
  const char* path = "/System/Library/Fonts/Apple Color Emoji.ttc";
  RefPtr<FontData> data = FontData::loadFromFile(path, 0);
  if (!data) return;
  String couple = String::fromUtf8("\xF0\x9F\x91\xA9\xF0\x9F\x8F\xBB\xE2\x80\x8D\xE2\x9D\xA4\xEF\xB8\x8F\xE2\x80\x8D\xF0\x9F\x91\xA8\xF0\x9F\x8F\xBF");
  ShapeOptions o = optionsFor(couple, true);
  aat::Plan plan = aat::planFor(*data, o);
  EXPECT_TRUE(plan.applyMorx);
  EXPECT_TRUE(plan.applyGpos);
  EXPECT_FALSE(plan.applyKerx);
  ShapeResult r;
  ASSERT_TRUE(shapeAAT(data, 100, couple, o, r));
  ASSERT_EQ(r.glyphs.size(), 2u);
  EXPECT_NEAR(r.glyphs[0].advance, 100.f, 1e-3);
  EXPECT_NEAR(r.glyphs[1].advance, 0.f, 1e-3);
  EXPECT_NEAR(r.glyphs[1].offset.x, -100.f, 1e-3);
  EXPECT_NEAR(r.glyphs[1].offset.y, 0.f, 1e-3);
}

TEST(ShapingAAT, PlannerFollowsHarfBuzz) {
  ShapeOptions latin;
  latin.script = unicode::Script::Latin;
  RefPtr<FontData> helvetica = loadFace(*faceFor("Helvetica", 400));
  RefPtr<FontData> light = loadFace(*faceFor("Helvetica", 300));
  RefPtr<FontData> geeza = loadFace(*faceFor("Geeza Pro", 400));
  RefPtr<FontData> hebrew = loadFace(*faceFor("Arial Hebrew", 400));
  RefPtr<FontData> sf = loadFace(*faceFor("system-ui", 400));
  if (!helvetica || !light || !geeza || !hebrew || !sf) return;
  aat::Plan p = aat::planFor(*helvetica, latin);
  EXPECT_TRUE(p.applyMorx);
  EXPECT_TRUE(p.applyKern);  // morx + kern, default shaper
  EXPECT_FALSE(p.applyKerx);
  EXPECT_TRUE(p.zeroMarks);
  p = aat::planFor(*light, latin);
  EXPECT_TRUE(p.applyKerx);
  EXPECT_FALSE(p.applyKern);
  ShapeOptions arabic;
  arabic.script = unicode::Script::Arabic;
  arabic.direction = gfx::TextDirection::Rtl;
  p = aat::planFor(*geeza, arabic);
  EXPECT_TRUE(p.applyMorx);
  EXPECT_FALSE(p.defaultShaper);  // "dumber" shaper under morx
  EXPECT_TRUE(p.applyKern);       // the Arabic shaper has fallback positioning
  ShapeOptions hebrewRun;
  hebrewRun.script = unicode::Script::Hebrew;
  p = aat::planFor(*hebrew, hebrewRun);
  EXPECT_TRUE(p.applyMorx);  // morx wins over GSUB in horizontal text
  EXPECT_TRUE(p.applyKerx);
  p = aat::planFor(*sf, latin);
  EXPECT_FALSE(p.applyMorx);
  EXPECT_TRUE(p.applyGpos);
  EXPECT_TRUE(p.applyTrak);
  ShapeResult r;
  RefPtr<Font> sfFont = FontCache::instance().font(sf, 13, FontSynthesis());
  EXPECT_FALSE(shapeWithAAT(*sfFont, u"Hello", 0, 5, latin, r));  // OpenType path
}

TEST(ShapingAAT, ClustersAndFlagsOnRealFonts) {
  RefPtr<FontData> zapfino = loadFace(*faceFor("Zapfino", 400));
  RefPtr<FontData> geeza = loadFace(*faceFor("Geeza Pro", 400));
  if (!zapfino || !geeza) return;
  // Zapfino "office": the ffi ligature covers three code units in one cluster.
  String office(u"office");
  ShapeResult r;
  ASSERT_TRUE(shapeAAT(zapfino, 16, office, optionsFor(office, true), r));
  ASSERT_EQ(r.glyphs.size(), 4u);
  EXPECT_EQ(r.glyphs[1].cluster, 1u);
  EXPECT_EQ(r.glyphs[2].cluster, 4u);
  EXPECT_NEAR(r.positionForOffset(4), r.glyphs[0].advance + r.glyphs[1].advance, 1e-3);
  EXPECT_TRUE(r.glyphs[0].unsafeToConcat);  // morx marks the whole run
  // Arabic is shaped right to left: visual order, clusters non-increasing.
  String arabic(u"مرحبا");
  ASSERT_TRUE(shapeAAT(geeza, 20, arabic, optionsFor(arabic, true), r));
  ASSERT_FALSE(r.glyphs.empty());
  for (size_t i = 1; i < r.glyphs.size(); ++i) EXPECT_LE(r.glyphs[i].cluster, r.glyphs[i - 1].cluster);
  EXPECT_EQ(r.glyphs.front().cluster, 4u);
  EXPECT_EQ(r.glyphs.back().cluster, 0u);
  // Absolute clusters: shaping a sub-range keeps offsets into the whole text.
  String padded(u"xx" u"مرحبا");
  RefPtr<Font> font = FontCache::instance().font(geeza, 20, FontSynthesis());
  ShapeResult sub;
  ASSERT_TRUE(shapeWithAAT(*font, padded.view(), 2, padded.length(), optionsFor(arabic, true), sub));
  EXPECT_EQ(sub.glyphs.back().cluster, 2u);
  EXPECT_NEAR(sub.width, r.width, 1e-3);
  EXPECT_EQ(sub.textStart, 2u);
}

namespace {
uint32_t nextRandom(uint32_t& s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}
}  // namespace

TEST(ShapingAAT, CorruptedTablesNeverCrash) {
  // Truncation and byte-corruption sweeps over real morx/kerx/kern/trak/ankr
  // tables, through the whole pipeline (the font is re-parsed from mutated bytes).
  struct Case {
    const char* path;
    int index;
    const char16_t* text;
  };
  const Case cases[] = {
      {"/System/Library/Fonts/Supplemental/Zapfino.ttf", 0, u"Zapfino offie"},
      {"/System/Library/Fonts/GeezaPro.ttc", 0, u"مرحبا الله"},
      {"/System/Library/Fonts/HelveticaNeue.ttc", 1, u"AVATAR office"},
      {"/System/Library/Fonts/ArialHB.ttc", 0, u"שָׁלוֹם"},
      {"/System/Library/Fonts/Supplemental/Apple Chancery.ttf", 0, u"Chancery"},
      // morx + GPOS (the GPOS bridge). Apple Color Emoji is not swept: the shaping caches keep every mutated copy of its
      // 190 MB file alive.
      {"/System/Library/Fonts/Supplemental/Futura.ttc", 0, u"Futura \u00C7a\u0301"},
  };
  const uint32_t tags[] = {makeTag('m', 'o', 'r', 'x'), makeTag('k', 'e', 'r', 'x'), makeTag('k', 'e', 'r', 'n'),
                           makeTag('a', 'n', 'k', 'r'), makeTag('t', 'r', 'a', 'k'), makeTag('f', 'e', 'a', 't'),
                           makeTag('G', 'P', 'O', 'S'), makeTag('G', 'D', 'E', 'F')};
  uint32_t seed = 0x9E3779B9u;
  int runs = 0;
  for (const Case& c : cases) {
    std::optional<Bytes> file = readFile(c.path);
    if (!file) continue;
    RefPtr<FontData> original = FontData::loadFromMemory(SharedBuffer::create(*file), c.index);
    if (!original) continue;
    String text(c.text);
    if (std::strstr(c.path, "Futura")) {  // the GPOS bridge is part of this sweep
      aat::Plan plan = aat::planFor(*original, optionsFor(text, true));
      EXPECT_TRUE(plan.applyMorx && plan.applyGpos);
    }
    for (uint32_t tag : tags) {
      ByteSpan table = original->table(tag);
      if (table.empty()) continue;
      // Internal APIs on truncated tables.
      for (size_t cut = 0; cut < table.size(); cut += std::max<size_t>(1, table.size() / 40)) {
        Blob t(table.data(), cut);
        Buffer b = bufferOf({10, 20, 30, 40, 50, 60, 3, 3, 3});
        b.clearPositions();
        if (tag == makeTag('m', 'o', 'r', 'x')) applyMorx(t, compileChainFlags(t, Blob(), {}, StringView()), b, 2000);
        else if (tag == makeTag('k', 'e', 'r', 'x')) applyKerx(t, Blob(), b, KernParams{2000, true});
        else if (tag == makeTag('k', 'e', 'r', 'n')) applyKern(t, b, KernParams{2000, true});
        else if (tag == makeTag('t', 'r', 'a', 'k')) applyTracking(t, 13, b);
        ++runs;
      }
    }
    // Byte corruption inside each AAT table of a private copy of the file.
    for (int round = 0; round < 60; ++round) {
      RefPtr<SharedBuffer> buffer = SharedBuffer::create(*file);
      RefPtr<FontData> parsed = FontData::loadFromMemory(buffer, c.index);
      if (!parsed) continue;
      uint8_t* bytes = const_cast<uint8_t*>(buffer->data());
      for (uint32_t tag : tags) {
        ByteSpan t = parsed->table(tag);
        if (t.empty()) continue;
        size_t at = static_cast<size_t>(t.data() - buffer->data());
        int flips = 1 + static_cast<int>(nextRandom(seed) % 24);
        for (int k = 0; k < flips; ++k) bytes[at + nextRandom(seed) % t.size()] = static_cast<uint8_t>(nextRandom(seed));
        if (nextRandom(seed) % 4 == 0) {  // a run of 0xFF (huge offsets and counts)
          size_t from = nextRandom(seed) % t.size(), len = std::min<size_t>(t.size() - from, 16);
          for (size_t k = 0; k < len; ++k) bytes[at + from + k] = 0xFF;
        }
      }
      for (float size : {13.f, 24.f}) {
        RefPtr<Font> font = adoptRef(new Font(parsed, size, FontSynthesis()));
        ShapeResult r;
        ShapeOptions o = optionsFor(text, round % 2 == 0);
        shapeWithAAT(*font, text.view(), 0, text.length(), o, r);
        for (const ShapedGlyph& g : r.glyphs) EXPECT_TRUE(std::isfinite(g.advance));
        ++runs;
      }
    }
  }
  std::printf("  corruption sweep: %d shaping runs\n", runs);
  EXPECT_GT(runs, 0);
}
