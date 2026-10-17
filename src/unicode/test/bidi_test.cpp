// Hand-written UAX #9 cases (rule references in the test names) plus robustness sweeps.
#include <string>
#include <vector>

#include "framework/test.h"
#include "unicode/bidi.h"

using namespace web;
using namespace web::unicode;

namespace {

BidiParagraph resolve(const std::u16string& s, const Direction* d = nullptr) { return resolveLevels(StringView(s), d); }

std::vector<int> levelsOf(const std::u16string& s, const Direction* d = nullptr) {
  BidiParagraph p = resolve(s, d);
  std::vector<int> out;
  for (uint8_t l : p.levels) out.push_back(l);
  return out;
}

// Visual order of code units for the whole text as one line (L1 applied, L2 order).
std::vector<size_t> visualOrder(const std::u16string& s, const Direction* d = nullptr) {
  BidiParagraph p = resolve(s, d);
  uint8_t para = p.baseDirection == Direction::Rtl ? 1 : 0;
  resetTrailingWhitespaceLevels(StringView(s), p.levels, 0, s.size(), para);
  std::vector<size_t> order;
  for (const VisualRun& r : reorderLine(p.levels, 0, s.size())) {
    if (r.level & 1)
      for (size_t i = r.end; i-- > r.start;) order.push_back(i);
    else
      for (size_t i = r.start; i < r.end; ++i) order.push_back(i);
  }
  return order;
}

using V = std::vector<int>;
const char16_t kAlef = 0x5D0, kBet = 0x5D1, kArabicAlef = 0x627;
const Direction kLtr = Direction::Ltr, kRtl = Direction::Rtl;

}  // namespace

TEST(BidiParagraph, P2P3FirstStrong) {
  bool found = false;
  EXPECT_EQ(static_cast<int>(detectBaseDirection(u"123 abc", &found)), static_cast<int>(Direction::Ltr));
  EXPECT_TRUE(found);
  EXPECT_EQ(static_cast<int>(detectBaseDirection(std::u16string(u"12 ") + kAlef, &found)), static_cast<int>(Direction::Rtl));
  EXPECT_TRUE(found);
  EXPECT_EQ(static_cast<int>(detectBaseDirection(u"123 !?", &found)), static_cast<int>(Direction::Ltr));
  EXPECT_FALSE(found);
  EXPECT_EQ(static_cast<int>(detectBaseDirection(std::u16string(1, kArabicAlef))), static_cast<int>(Direction::Rtl));
  // P2: characters between an isolate initiator and its matching PDI are skipped.
  std::u16string skipped = u"\u2067";
  skipped += kAlef;
  skipped += u"\u2069a";
  EXPECT_EQ(static_cast<int>(detectBaseDirection(skipped)), static_cast<int>(Direction::Ltr));
  // An unmatched isolate initiator skips to the end of the paragraph.
  std::u16string unmatched = u"\u2067";
  unmatched += kAlef;
  bool f2 = true;
  detectBaseDirection(unmatched, &f2);
  EXPECT_FALSE(f2);
  // Astral strong characters (U+10800 Cypriot syllable, R) are seen as one character.
  EXPECT_EQ(static_cast<int>(detectBaseDirection(u"\xD802\xDC00")), static_cast<int>(Direction::Rtl));
}

TEST(BidiParagraph, ForcedDirectionWinsOverContent) {
  EXPECT_EQ(levelsOf(u"abc", &kRtl), (V{2, 2, 2}));
  std::u16string he;
  he += kAlef;
  he += kBet;
  EXPECT_EQ(levelsOf(he, &kLtr), (V{1, 1}));
  EXPECT_EQ(static_cast<int>(resolve(he, &kLtr).baseDirection), static_cast<int>(Direction::Ltr));
  EXPECT_EQ(static_cast<int>(resolve(he).baseDirection), static_cast<int>(Direction::Rtl));
}

TEST(BidiParagraph, EmptyAndSeparators) {
  EXPECT_TRUE(resolve(u"").levels.empty());
  // P1: the paragraph separator ends a paragraph; the second paragraph detects its own direction (X8: B takes the
  // paragraph level).
  std::u16string s = u"a\u2029";
  s += kAlef;
  s += kBet;
  BidiParagraph p = resolve(s);
  EXPECT_EQ(static_cast<int>(p.baseDirection), static_cast<int>(Direction::Ltr));
  EXPECT_EQ(p.levels[0], 0);
  EXPECT_EQ(p.levels[1], 0);
  EXPECT_EQ(p.levels[2], 1);
  EXPECT_EQ(p.levels[3], 1);
}

TEST(BidiRules, W2ArabicNumbersAndW7) {
  // W2: EN after AL becomes AN (level 2 inside an RTL paragraph); W7: EN after L becomes L.
  std::u16string ar;
  ar += kArabicAlef;
  ar += u"1";
  EXPECT_EQ(levelsOf(ar), (V{1, 2}));
  EXPECT_EQ(levelsOf(u"a1"), (V{0, 0}));
  std::u16string he;
  he += kAlef;
  he += u"1";
  EXPECT_EQ(levelsOf(he), (V{1, 2}));  // EN after R stays EN: level 2 in an RTL paragraph (I2)
}

TEST(BidiRules, W4W5Separators) {
  std::u16string s;
  s += kAlef;
  s += u" 1,2";  // CS between two EN becomes EN (W4)
  EXPECT_EQ(levelsOf(s), (V{1, 1, 2, 2, 2}));
  std::u16string t;
  t += kAlef;
  t += u"$1";  // W5: ET adjacent to EN becomes EN
  EXPECT_EQ(levelsOf(t), (V{1, 2, 2}));
}

TEST(BidiRules, N1N2Neutrals) {
  std::u16string s;
  s += kAlef;
  s += u" ";
  s += kBet;  // N1: neutral between R and R is R
  EXPECT_EQ(levelsOf(s), (V{1, 1, 1}));
  std::u16string t = u"a ";
  t += kAlef;  // N2: neutral between L and R takes the embedding direction (L)
  EXPECT_EQ(levelsOf(t), (V{0, 0, 1}));
}

TEST(BidiRules, N0PairedBrackets) {
  // R ( R ) in an LTR paragraph: the brackets enclose only opposite-direction text and the context before is R, so
  // they resolve to R (N0 c.1).
  std::u16string s;
  s += kAlef;
  s += u"(";
  s += kBet;
  s += u")";
  EXPECT_EQ(levelsOf(s, &kLtr), (V{1, 1, 1, 1}));
  // "a(" R ")" : context before the opening bracket is L, so N0 c.2 resolves to the embedding direction.
  std::u16string t = u"a(";
  t += kAlef;
  t += u")";
  EXPECT_EQ(levelsOf(t, &kLtr), (V{0, 0, 1, 0}));
  // U+2329/U+3009 canonical equivalence (BD16).
  std::u16string u = u"\u2329";
  u += kAlef;
  u += u"\u3009";
  EXPECT_EQ(levelsOf(u, &kRtl), (V{1, 1, 1}));
}

TEST(BidiRules, ExplicitEmbeddingsAndOverrides) {
  std::u16string s = u"a\u202B";
  s += u"b\u202Cc";  // RLE b PDF c: b is L at level 1+1=2
  BidiParagraph p = resolve(s, &kLtr);
  EXPECT_EQ(p.levels[0], 0);
  EXPECT_EQ(p.levels[2], 2);
  EXPECT_EQ(p.levels[4], 0);
  // RLO makes everything R: digits and Latin letters get level 1.
  std::u16string o = u"\u202Eab1\u202C";
  BidiParagraph q = resolve(o, &kLtr);
  EXPECT_EQ(q.levels[1], 1);
  EXPECT_EQ(q.levels[2], 1);
  EXPECT_EQ(q.levels[3], 1);
  // LRO inside an RTL paragraph.
  std::u16string l;
  l += kAlef;
  l += u"\u202D";
  l += kBet;
  l += u"\u202C";
  BidiParagraph r = resolve(l, &kRtl);
  EXPECT_EQ(r.levels[2], 2);
}

TEST(BidiRules, IsolatesX5aToX6a) {
  // a RLI R PDI b: the isolate content is RTL at level 1; the controls stay at the outer level.
  std::u16string s = u"a\u2067";
  s += kAlef;
  s += u"\u2069b";
  EXPECT_EQ(levelsOf(s, &kLtr), (V{0, 0, 1, 0, 0}));
  // FSI chooses the direction of the first strong character inside.
  std::u16string f = u"\u2068";
  f += kAlef;
  f += u"\u2069";
  BidiParagraph p = resolve(f, &kLtr);
  EXPECT_EQ(p.levels[1], 1);
  // Unmatched PDI is a neutral and does not pop anything (X6a).
  EXPECT_EQ(levelsOf(u"a\u2069b", &kLtr), (V{0, 0, 0}));
}

TEST(BidiRules, DepthLimit125) {
  // 130 nested RLE/LRE pairs overflow at depth 125 (BD2): no level exceeds 125, nothing crashes.
  std::u16string s;
  for (int i = 0; i < 130; ++i) s += (i & 1) ? u'\u202A' : u'\u202B';
  s += u"x";
  BidiParagraph p = resolve(s, &kLtr);
  int maxLevel = 0;
  for (uint8_t l : p.levels) maxLevel = std::max<int>(maxLevel, l);
  EXPECT_TRUE(maxLevel <= 126);  // I1/I2 can add one or two to an explicit level of 125
  EXPECT_EQ(p.levels.size(), s.size());
  std::u16string iso;
  for (int i = 0; i < 200; ++i) iso += u'\u2067';
  iso += u"a";
  EXPECT_EQ(resolve(iso, &kLtr).levels.size(), iso.size());
}

TEST(BidiRules, SurrogatePairsShareLevel) {
  std::u16string s = u"a ";
  s += u"\xD802\xDC00";  // U+10800, class R
  BidiParagraph p = resolve(s, &kLtr);
  EXPECT_EQ(p.levels[2], 1);
  EXPECT_EQ(p.levels[3], 1);
  // A lone surrogate is a neutral and must not crash.
  EXPECT_EQ(resolve(u"a\xD800" u"b", &kLtr).levels.size(), 3u);
}

TEST(BidiLine, L1TrailingWhitespace) {
  std::u16string s;
  s += kAlef;
  s += u"  ";
  BidiParagraph p = resolve(s, &kLtr);
  resetTrailingWhitespaceLevels(StringView(s), p.levels, 0, s.size(), 0);
  EXPECT_EQ(p.levels[0], 1);
  EXPECT_EQ(p.levels[1], 0);
  EXPECT_EQ(p.levels[2], 0);
  // Whitespace before a segment separator (tab) is reset too.
  std::u16string t;
  t += kAlef;
  t += u" \t";
  t += kBet;
  BidiParagraph q = resolve(t, &kRtl);
  resetTrailingWhitespaceLevels(StringView(t), q.levels, 0, t.size(), 1);
  EXPECT_EQ(q.levels[1], 1);
  EXPECT_EQ(q.levels[2], 1);
  // Out-of-range arguments are clamped, not crashing.
  resetTrailingWhitespaceLevels(StringView(t), q.levels, 2, 999, 1);
  resetTrailingWhitespaceLevels(StringView(t), q.levels, 7, 3, 1);
}

TEST(BidiLine, L2Reordering) {
  std::u16string s = u"ab ";
  s += kAlef;
  s += kBet;
  s += u" cd";
  EXPECT_EQ(visualOrder(s, &kLtr), (std::vector<size_t>{0, 1, 2, 4, 3, 5, 6, 7}));
  std::u16string r = u"ab ";
  r += kAlef;
  r += kBet;
  EXPECT_EQ(visualOrder(r, &kRtl), (std::vector<size_t>{4, 3, 2, 0, 1}));
  std::vector<uint8_t> levels = {0, 1, 1, 2, 2, 1, 0};
  auto runs = reorderLine(levels, 0, 7);
  ASSERT_EQ(runs.size(), 5u);
  EXPECT_EQ(runs[0].start, 0u);
  EXPECT_EQ(runs[1].start, 5u);  // the level-1 run after the level-2 run comes first
  EXPECT_EQ(runs[2].start, 3u);
  EXPECT_EQ(runs[3].start, 1u);
  EXPECT_EQ(runs[4].start, 6u);
  EXPECT_TRUE(reorderLine(levels, 3, 3).empty());
  EXPECT_TRUE(reorderLine(levels, 5, 2).empty());
  EXPECT_EQ(reorderLine(levels, 0, 99).back().end, 7u);
}

TEST(BidiRobustness, ControlCharacterSweep) {
  // Every adjacent pair and triple drawn from the explicit controls and representative classes must resolve
  // without crashing and give one level per code unit.
  const char16_t pool[] = {u'a', kAlef, kArabicAlef, u'1', u'\u0661', u'+', u'$', u',', u' ', u'(', u')', u'\u0300', u'\t',
                           u'\u2029', u'\u200B', u'\u202A', u'\u202B', u'\u202C', u'\u202D', u'\u202E', u'\u2066',
                           u'\u2067', u'\u2068', u'\u2069', u'!'};
  const size_t n = sizeof(pool) / sizeof(pool[0]);
  size_t count = 0;
  for (size_t a = 0; a < n; ++a)
    for (size_t b = 0; b < n; ++b)
      for (size_t c = 0; c < n; ++c) {
        std::u16string s{pool[a], pool[b], pool[c]};
        for (const Direction* d : {static_cast<const Direction*>(nullptr), &kLtr, &kRtl}) {
          BidiParagraph p = resolve(s, d);
          if (p.levels.size() != 3) ++count;
          resetTrailingWhitespaceLevels(StringView(s), p.levels, 0, 3, 0);
          reorderLine(p.levels, 0, 3);
        }
      }
  EXPECT_EQ(count, 0u);
}

TEST(BidiRobustness, LargeParagraphsStayLinearish) {
  // 300k code units of brackets, digits, neutrals and both directions: finishes quickly and keeps one level per unit.
  std::u16string s;
  uint32_t x = 12345;
  const char16_t pool[] = {u'a', 0x5D0, 0x627, u'1', u'(', u')', u' ', u',', u'+', 0x2067, 0x2069, 0x202B, 0x202C, 0x300};
  for (int i = 0; i < 300000; ++i) {
    x = x * 1664525u + 1013904223u;
    s += pool[(x >> 16) % (sizeof(pool) / sizeof(pool[0]))];
  }
  BidiParagraph p = resolve(s);
  EXPECT_EQ(p.levels.size(), s.size());
  std::u16string brackets(100000, u'(');
  brackets += std::u16string(100000, u')');
  brackets += static_cast<char16_t>(0x5D0);
  EXPECT_EQ(resolve(brackets, &kLtr).levels.size(), brackets.size());
}
