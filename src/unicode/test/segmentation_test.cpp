// Hand-written UAX #29 cases (rule numbers in the test names), the random-access grapheme functions and robustness
// sweeps. The full Grapheme/Word/SentenceBreakTest files run in tests/conformance/unicode_break.
#include <algorithm>
#include <ostream>
#include <string>
#include <vector>

#include "framework/test.h"
#include "unicode/segmentation.h"

using namespace web;
using namespace web::unicode;

namespace {

// Index list that prints in failure messages.
struct Idx : std::vector<size_t> {
  using std::vector<size_t>::vector;
  Idx(const std::vector<size_t>& v) : std::vector<size_t>(v) {}
};
std::ostream& operator<<(std::ostream& os, const Idx& v) {
  os << "{";
  for (size_t x : v) os << x << " ";
  return os << "}";
}

Idx graphemes(const std::u16string& s) { return graphemeBoundaries(StringView(s)); }
Idx words(const std::u16string& s) { return wordBoundaries(StringView(s)); }
Idx sentences(const std::u16string& s) { return sentenceBoundaries(StringView(s)); }

}  // namespace

TEST(Grapheme, EmptyAndSimple) {
  EXPECT_EQ(graphemes(u""), (Idx{0}));
  EXPECT_EQ(graphemes(u"abc"), (Idx{0, 1, 2, 3}));
  EXPECT_EQ(graphemes(u"\U0001F600x"), (Idx{0, 2, 3}));  // a surrogate pair is one code point
}

TEST(Grapheme, GB3toGB5Controls) {
  EXPECT_EQ(graphemes(u"a\r\nb"), (Idx{0, 1, 3, 4}));
  EXPECT_EQ(graphemes(u"\n\r"), (Idx{0, 1, 2}));
  EXPECT_EQ(graphemes(u"\x01\u0301"), (Idx{0, 1, 2}));  // GB4: no extension after a control
  EXPECT_EQ(graphemes(u"a\x01"), (Idx{0, 1, 2}));       // GB5
}

TEST(Grapheme, GB6toGB8Hangul) {
  EXPECT_EQ(graphemes(u"\u1100\u1161\u11A8"), (Idx{0, 3}));  // L V T
  EXPECT_EQ(graphemes(u"\uAC00\u11A8"), (Idx{0, 2}));        // LV T
  EXPECT_EQ(graphemes(u"\uAC01\u11A8"), (Idx{0, 2}));        // LVT T
  EXPECT_EQ(graphemes(u"\uAC00\uAC00"), (Idx{0, 1, 2}));
  EXPECT_EQ(graphemes(u"\u11A8\u1100"), (Idx{0, 1, 2}));
}

TEST(Grapheme, GB9toGB9bExtendSpacingPrepend) {
  EXPECT_EQ(graphemes(u"e\u0301\u0302x"), (Idx{0, 3, 4}));  // Extend
  EXPECT_EQ(graphemes(u"a\u200Db"), (Idx{0, 2, 3}));        // ZWJ
  EXPECT_EQ(graphemes(u"\u0915\u093E"), (Idx{0, 2}));       // GB9a: SpacingMark
  EXPECT_EQ(graphemes(u"\u0600a"), (Idx{0, 2}));            // GB9b: Prepend
  EXPECT_EQ(graphemes(u"\u0600\n"), (Idx{0, 1, 2}));        // Prepend does not glue to a control
}

TEST(Grapheme, GB9cIndicConjuncts) {
  // Unicode 18: Linker Extend* x Consonant.
  EXPECT_EQ(graphemes(u"\u0915\u094D\u0937"), (Idx{0, 3}));          // KA VIRAMA SSA
  EXPECT_EQ(graphemes(u"\u0915\u094D\u200D\u0937"), (Idx{0, 4}));    // with a ZWJ in between
  EXPECT_EQ(graphemes(u"\u0915\u094D\u0937\u094D\u0924"), (Idx{0, 5}));
  EXPECT_EQ(graphemes(u"\u0915\u0937"), (Idx{0, 1, 2}));             // no linker
  EXPECT_EQ(graphemes(u"\u0915\u094Da"), (Idx{0, 2, 3}));
  EXPECT_EQ(graphemes(u"\u0915\u094D\u200C\u0937"), (Idx{0, 3, 4}));  // ZWNJ is not InCB=Extend
}

TEST(Grapheme, GB11GB12EmojiAndFlags) {
  EXPECT_EQ(graphemes(u"\U0001F468\u200D\U0001F469\u200D\U0001F467"), (Idx{0, 8}));  // family
  EXPECT_EQ(graphemes(u"\U0001F44D\U0001F3FD"), (Idx{0, 4}));                         // modifier
  EXPECT_EQ(graphemes(u"a\u200D\U0001F469"), (Idx{0, 2, 4}));                         // ZWJ needs a pictograph before
  EXPECT_EQ(graphemes(u"\U0001F1E6\U0001F1E7\U0001F1E8"), (Idx{0, 4, 6}));            // flags pair up
  EXPECT_EQ(graphemes(u"\U0001F1E6\U0001F1E7\U0001F1E8\U0001F1E9"), (Idx{0, 4, 8}));
}

TEST(Grapheme, LoneSurrogatesAreSingleCodePoints) {
  EXPECT_EQ(graphemes(u"\xD800" u"a"), (Idx{0, 1, 2}));
  EXPECT_EQ(graphemes(u"a\xDC00"), (Idx{0, 1, 2}));
  EXPECT_EQ(graphemes(u"\xD800\xD800"), (Idx{0, 1, 2}));
}

TEST(Grapheme, RandomAccessMatchesBatch) {
  const std::u16string texts[] = {
      u"a\r\nb\u0301", u"\U0001F468\u200D\U0001F469x\U0001F1E6\U0001F1E7\U0001F1E8", u"\u0915\u094D\u0937\u0915",
      u"\u0600\u0600a\u1100\u1161\u11A8", u"e\u0301\u0301\u0301\u0301", u"\xD800" u"a\xDC00"};
  for (const auto& t : texts) {
    StringView v(t);
    Idx b = graphemes(t);
    for (size_t i = 0; i <= t.size(); ++i) {
      bool isB = std::find(b.begin(), b.end(), i) != b.end();
      EXPECT_EQ(isGraphemeBoundary(v, i), isB) << i;
      if (i < t.size()) {
        size_t nx = *std::upper_bound(b.begin(), b.end(), i);
        EXPECT_EQ(nextGraphemeBoundary(v, i), nx) << i;
      }
      if (i > 0) {
        size_t pv = *(std::lower_bound(b.begin(), b.end(), i) - 1);
        EXPECT_EQ(previousGraphemeBoundary(v, i), pv) << i;
      }
    }
    EXPECT_EQ(nextGraphemeBoundary(v, t.size()), t.size());
    EXPECT_EQ(previousGraphemeBoundary(v, 0), 0u);
    EXPECT_FALSE(isGraphemeBoundary(v, t.size() + 1));
  }
}

TEST(Grapheme, RandomAccessOnLongRuns) {
  // Restart points keep the per-call cost bounded for ordinary text; a long glued run still answers correctly.
  std::u16string s(5000, u'x');
  s += u"e";
  for (int i = 0; i < 3000; ++i) s += u"\u0301";
  s += u"y";
  StringView v(s);
  EXPECT_EQ(nextGraphemeBoundary(v, 5000), s.size() - 1);
  EXPECT_EQ(previousGraphemeBoundary(v, s.size() - 1), 5000u);
  EXPECT_EQ(previousGraphemeBoundary(v, 2500), 2499u);
  EXPECT_FALSE(isGraphemeBoundary(v, 5001));
  EXPECT_TRUE(isGraphemeBoundary(v, s.size() - 1));
}

TEST(Word, WB3toWB4NewlinesAndIgnorables) {
  EXPECT_EQ(words(u""), (Idx{0}));
  EXPECT_EQ(words(u"a\r\nb"), (Idx{0, 1, 3, 4}));
  EXPECT_EQ(words(u"a\u0301b"), (Idx{0, 3}));           // WB4: Extend after a letter
  EXPECT_EQ(words(u"\n\u0301"), (Idx{0, 1, 2}));        // not after a newline
  EXPECT_EQ(words(u"a \u200D\U0001F600"), (Idx{0, 1, 5}));  // WB3c: ZWJ x Extended_Pictographic after anything
  EXPECT_EQ(words(u"\U0001F468\u200D\U0001F469"), (Idx{0, 5}));  // WB3c
  EXPECT_EQ(words(u"a   b"), (Idx{0, 1, 4, 5}));        // WB3d: runs of horizontal whitespace stay together
}

TEST(Word, WB5toWB13LettersNumbersPunctuation) {
  EXPECT_EQ(words(u"Hello, world"), (Idx{0, 5, 6, 7, 12}));
  EXPECT_EQ(words(u"can't"), (Idx{0, 5}));            // WB6, WB7 with an apostrophe
  EXPECT_EQ(words(u"e.g."), (Idx{0, 3, 4}));          // WB6/WB7: letter . letter stays, trailing dot splits
  EXPECT_EQ(words(u"3.14"), (Idx{0, 4}));             // WB11, WB12
  EXPECT_EQ(words(u"1,000"), (Idx{0, 5}));
  EXPECT_EQ(words(u"a1b2"), (Idx{0, 4}));             // WB9, WB10
  EXPECT_EQ(words(u"a_b"), (Idx{0, 3}));              // WB13a, WB13b
  EXPECT_EQ(words(u"\u30AB\u30BF\u30AB\u30CA"), (Idx{0, 4}));  // WB13 Katakana
  EXPECT_EQ(words(u"\u05D0\"\u05D1"), (Idx{0, 3}));   // WB7b, WB7c Hebrew double quote
  EXPECT_EQ(words(u"\U0001F1E6\U0001F1E7\U0001F1E8"), (Idx{0, 4, 6}));  // WB15, WB16
  EXPECT_EQ(words(u"\u65E5\u672C"), (Idx{0, 1, 2}));  // ideographs are word-per-character
}

TEST(Sentence, SB3toSB11) {
  EXPECT_EQ(sentences(u""), (Idx{0}));
  EXPECT_EQ(sentences(u"Hello. World."), (Idx{0, 7, 13}));           // SB11 after Sp
  EXPECT_EQ(sentences(u"a\r\nb"), (Idx{0, 3, 4}));                    // SB3, SB4
  EXPECT_EQ(sentences(u"3.14 is pi"), (Idx{0, 10}));                  // SB6
  EXPECT_EQ(sentences(u"U.S. army"), (Idx{0, 9}));                    // SB7/SB8: lowercase follows
  EXPECT_EQ(sentences(u"Really?! Yes."), (Idx{0, 9, 13}));            // SB8a: STerm STerm
  EXPECT_EQ(sentences(u"He said \"Go.\" Then left."), (Idx{0, 14, 24}));  // SB9: Close after the term
  EXPECT_EQ(sentences(u"Hi.\u2029Yo"), (Idx{0, 4, 6}));               // Sep
  EXPECT_EQ(sentences(u"a, b"), (Idx{0, 4}));                         // SB998
  EXPECT_EQ(sentences(u"One.  two"), (Idx{0, 9}));                    // SB8: lowercase after spaces
}

TEST(Word, IsWordLike) {
  const std::u16string t = u"Hi, \u65E5\u672C 42 !";
  StringView v(t);
  EXPECT_TRUE(isWordLike(v, 0, 2));
  EXPECT_FALSE(isWordLike(v, 2, 3));  // comma
  EXPECT_FALSE(isWordLike(v, 3, 4));  // space
  EXPECT_TRUE(isWordLike(v, 4, 5));   // ideograph
  EXPECT_TRUE(isWordLike(v, 7, 9));   // digits
  EXPECT_FALSE(isWordLike(v, 10, 11));
  EXPECT_FALSE(isWordLike(v, 5, 5));
  EXPECT_TRUE(isWordLike(v, 0, 999));  // clamped
  EXPECT_FALSE(isWordLike(StringView(u"\U0001F600"), 0, 2));  // emoji
}

TEST(Segmentation, UntrustedInputNeverCrashes) {
  const char16_t samples[] = {u'a', u'.', u' ', u'\n', u'\r', 0x200D, 0x0301, 0xD800, 0xDC00, 0xDBFF, 0xDFFF, u'1',
                              u'\'', u'"', 0x094D, 0x0915, 0x1100, 0xAC00, 0x1F1E6 & 0xFFFF, 0x2029, 0x05D0};
  std::u16string s;
  uint32_t seed = 777;
  for (int i = 0; i < 600; ++i) {
    seed = seed * 1664525u + 1013904223u;
    s.push_back(samples[(seed >> 16) % (sizeof samples / sizeof samples[0])]);
  }
  for (size_t len = 0; len <= s.size(); len += 5) {
    std::u16string t = s.substr(0, len);
    StringView v(t);
    for (const Idx& b : {graphemes(t), words(t), sentences(t)}) {
      EXPECT_EQ(b.front(), 0u);
      EXPECT_EQ(b.back(), t.size());
      for (size_t k = 1; k < b.size(); ++k) EXPECT_TRUE(b[k] > b[k - 1]);
    }
    for (size_t i = 0; i <= t.size() + 1; i += 3) {
      (void)isGraphemeBoundary(v, i);
      EXPECT_TRUE(nextGraphemeBoundary(v, i) <= t.size());
      EXPECT_TRUE(previousGraphemeBoundary(v, i) <= t.size());
      (void)isWordLike(v, i, i + 4);
    }
  }
}

TEST(Segmentation, LongRunsStayLinear) {
  std::u16string flags, extend(100000, u'\u0301'), letters(300000, u'a'), dots;
  for (int i = 0; i < 40000; ++i) flags += u"\U0001F1E6";
  for (int i = 0; i < 40000; ++i) dots += u". ";
  EXPECT_EQ(graphemes(flags).size(), 20001u);
  EXPECT_EQ(graphemes(u"a" + extend).size(), 2u);
  EXPECT_EQ(words(letters).size(), 2u);
  EXPECT_EQ(words(flags).size(), 20001u);
  EXPECT_TRUE(sentences(dots).size() >= 2);
}
