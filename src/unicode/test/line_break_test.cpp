// Hand-written UAX #14 cases (rule numbers in the test names), the CSS Text 3 tailoring options and robustness
// sweeps. The full LineBreakTest.txt runs in tests/conformance/unicode_break.
#include <algorithm>
#include <ostream>
#include <string>
#include <vector>

#include "framework/test.h"
#include "unicode/line_break.h"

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

// Code unit indices (0 < i < size) where a break is allowed or mandatory.
Idx opportunities(const std::u16string& s, const LineBreakOptions& o = {}) {
  LineBreaker lb{StringView(s), o};
  Idx out;
  for (size_t i = 1; i < s.size(); ++i)
    if (lb.at(i) != BreakOpportunity::None) out.push_back(i);
  return out;
}

BreakOpportunity kindAt(const std::u16string& s, size_t i, const LineBreakOptions& o = {}) {
  return LineBreaker{StringView(s), o}.at(i);
}

LineBreakOptions withWord(WordBreakMode m) {
  LineBreakOptions o;
  o.wordBreak = m;
  return o;
}
LineBreakOptions withLine(LineBreakMode m, const char* lang = nullptr) {
  LineBreakOptions o;
  o.lineBreak = m;
  o.language = lang;
  return o;
}

}  // namespace

TEST(LineBreak, LB3LB4LB5HardBreaks) {
  EXPECT_EQ(opportunities(u"a\nb"), (Idx{2}));
  EXPECT_TRUE(kindAt(u"a\nb", 2) == BreakOpportunity::Mandatory);
  EXPECT_EQ(opportunities(u"a\r\nb"), (Idx{3}));  // CR x LF
  EXPECT_EQ(opportunities(u"a\rb"), (Idx{2}));
  EXPECT_EQ(opportunities(u"a\x85" u"b"), (Idx{2}));  // NL
  EXPECT_EQ(opportunities(u"a\v" u"b"), (Idx{2}));  // BK
  EXPECT_EQ(opportunities(u"a\n\nb"), (Idx{2, 3}));
  // LB3: the end of text is an opportunity, mandatory only after a hard break.
  LineBreaker lb{StringView(u"ab"), LineBreakOptions{}};
  EXPECT_TRUE(lb.at(2) == BreakOpportunity::Allowed);
  LineBreaker lb2{StringView(u"ab\n"), LineBreakOptions{}};
  EXPECT_TRUE(lb2.at(3) == BreakOpportunity::Mandatory);
  EXPECT_TRUE(lb.at(0) == BreakOpportunity::None);  // LB2
  EXPECT_TRUE(lb.at(99) == BreakOpportunity::None);
}

TEST(LineBreak, LB7LB8LB18SpacesAndZeroWidthSpace) {
  EXPECT_EQ(opportunities(u"ab cd"), (Idx{3}));
  EXPECT_EQ(opportunities(u"ab  cd"), (Idx{4}));  // LB7: no break before spaces
  EXPECT_EQ(opportunities(u"a\u200Bb"), (Idx{2}));  // LB8
  EXPECT_EQ(opportunities(u"a\u200B  b"), (Idx{4}));  // ZW SP* ÷
  EXPECT_EQ(opportunities(u"a \u200Bb"), (Idx{3}));  // LB7 x ZW, then LB8
}

TEST(LineBreak, LB8aLB9LB10CombiningAndJoiners) {
  EXPECT_EQ(opportunities(u"a\u200Db"), (Idx{}));  // ZWJ x
  EXPECT_EQ(opportunities(u"a\u0301 b"), (Idx{3}));  // LB9: CM glued to its base
  EXPECT_EQ(opportunities(u"a \u0301b"), (Idx{2}));  // LB10: CM after SP is AL; SP ÷ AL, AL x AL
  EXPECT_EQ(opportunities(u"\u0301a"), (Idx{}));     // CM at sot is AL
  EXPECT_EQ(opportunities(u"\u200B\u0301"), (Idx{1}));  // ZW does not take a CM: LB8 breaks after ZW
  // A supplementary base with a combining mark stays whole.
  EXPECT_EQ(opportunities(u"\U00020000\u0301\U00020001"), (Idx{3}));
}

TEST(LineBreak, LB11LB12GlueAndWordJoiner) {
  EXPECT_EQ(opportunities(u"a\u2060 b"), (Idx{3}));  // WJ x
  EXPECT_EQ(opportunities(u"a \u2060b"), (Idx{}));  // x WJ outranks the space break (LB11 before LB18)
  EXPECT_EQ(opportunities(u"a\u00A0b"), (Idx{}));  // GL x and x GL
  EXPECT_EQ(opportunities(u"a \u00A0b"), (Idx{2}));  // LB12a: after SP a break before GL is allowed
  EXPECT_EQ(opportunities(u"a-\u00A0b"), (Idx{2}));  // after a hyphen too
}

TEST(LineBreak, LB13LB14LB15Punctuation) {
  EXPECT_EQ(opportunities(u"a ]"), (Idx{}));      // LB13 even after spaces
  EXPECT_EQ(opportunities(u"a !b"), (Idx{3}));  // none before '!', an opportunity after it
  EXPECT_EQ(opportunities(u"a /b"), (Idx{3}));
  EXPECT_EQ(opportunities(u"( a"), (Idx{}));      // LB14: OP SP* x
  EXPECT_EQ(opportunities(u"a ( b"), (Idx{2}));
  // LB15a: a word-initial Pi quote glues to what follows, spaces included.
  EXPECT_EQ(opportunities(u"\u201C b"), (Idx{}));
  EXPECT_EQ(opportunities(u"a \u201C b"), (Idx{2}));
  // LB15b: a Pf quote may not start a line when a space, closer or the end follows.
  EXPECT_EQ(opportunities(u"a \u201D b"), (Idx{4}));
  // LB15c, LB15d: a decimal mark after a space starts a break; otherwise IS never starts a line.
  EXPECT_EQ(opportunities(u"a .5"), (Idx{2}));
  EXPECT_EQ(opportunities(u"a .b"), (Idx{}));
  EXPECT_EQ(opportunities(u"a,b"), (Idx{}));
}

TEST(LineBreak, LB16LB17) {
  EXPECT_EQ(opportunities(u"a) \u3041"), (Idx{}));  // (CL|CP) SP* x NS: small kana is CJ -> NS
  EXPECT_EQ(opportunities(u"\u2014 \u2014"), (Idx{}));  // B2 SP* x B2
  EXPECT_EQ(opportunities(u"\u2014 a"), (Idx{2}));
}

TEST(LineBreak, LB19LB19aQuotes) {
  EXPECT_EQ(opportunities(u"a\"b"), (Idx{}));
  EXPECT_EQ(opportunities(u"a \"b"), (Idx{2}));  // SP ÷ comes first
  EXPECT_EQ(opportunities(u"\u300C\u201Cx"), (Idx{}));  // OP x
  // LB19: a break is possible only before an initial (Pi) and after a final (Pf) quote; LB19a then requires East
  // Asian neighbours.
  EXPECT_EQ(opportunities(u"\u65E5\u201C\u672C"), (Idx{1}));
  EXPECT_EQ(opportunities(u"a\u201Cb"), (Idx{}));
  EXPECT_EQ(opportunities(u"\u672C\u201D\u65E5"), (Idx{2}));
  EXPECT_EQ(opportunities(u"\u672C\u201Db"), (Idx{}));
}

TEST(LineBreak, LB20LB20aLB21LB22) {
  EXPECT_EQ(opportunities(u"a\uFFFCb"), (Idx{1, 2}));  // CB breaks on both sides
  EXPECT_EQ(opportunities(u"-a"), (Idx{}));            // LB20a word-initial hyphen
  EXPECT_EQ(opportunities(u"a -b"), (Idx{2}));         // only the space break; HY x AL
  EXPECT_EQ(opportunities(u"a-b"), (Idx{2}));          // a hyphen ends a line, AL x HY
  EXPECT_EQ(opportunities(u"\u00B4b"), (Idx{}));        // BB x
  EXPECT_EQ(opportunities(u"a\u3041"), (Idx{}));       // x NS (CJ)
  EXPECT_EQ(opportunities(u"a\u2026"), (Idx{}));       // LB22 x IN
  EXPECT_EQ(opportunities(u"\u05D0-a"), (Idx{}));      // LB21a: HL HY x non-HL
  EXPECT_EQ(opportunities(u"/\u05D0"), (Idx{}));       // LB21b SY x HL
}

TEST(LineBreak, LB23toLB25Numbers) {
  EXPECT_EQ(opportunities(u"a1"), (Idx{}));
  EXPECT_EQ(opportunities(u"1a"), (Idx{}));
  EXPECT_EQ(opportunities(u"$12"), (Idx{}));
  EXPECT_EQ(opportunities(u"12%"), (Idx{}));
  EXPECT_EQ(opportunities(u"1,000.50"), (Idx{}));
  EXPECT_EQ(opportunities(u"(12.5)%"), (Idx{}));
  EXPECT_EQ(opportunities(u"$(12)"), (Idx{}));        // PR x OP NU
  EXPECT_EQ(opportunities(u"-12"), (Idx{}));          // HY x NU
  EXPECT_EQ(opportunities(u"12 34"), (Idx{3}));
  EXPECT_EQ(opportunities(u"\u00A5\u65E5"), (Idx{}));  // LB23a PR x ID
  EXPECT_EQ(opportunities(u"\u65E5%"), (Idx{}));       // ID x PO
  EXPECT_EQ(opportunities(u"$a"), (Idx{}));            // LB24
  EXPECT_EQ(opportunities(u"a%"), (Idx{}));
}

TEST(LineBreak, LB26LB27Hangul) {
  EXPECT_EQ(opportunities(u"\u1100\u1161\u11A8"), (Idx{}));  // JL JV JT
  EXPECT_EQ(opportunities(u"\uAC00\u11A8"), (Idx{}));        // H2 x JT
  EXPECT_EQ(opportunities(u"\uAC01\u11A8"), (Idx{}));        // H3 x JT
  EXPECT_EQ(opportunities(u"\uAC00\uAC00"), (Idx{1}));       // syllables break (LB31)
  EXPECT_EQ(opportunities(u"\uAC00%"), (Idx{}));             // LB27
  EXPECT_EQ(opportunities(u"$\uAC00"), (Idx{}));
}

TEST(LineBreak, LB28toLB30Alphabetics) {
  EXPECT_EQ(opportunities(u"abc"), (Idx{}));
  EXPECT_EQ(opportunities(u"e.g"), (Idx{}));             // LB29 IS x AL
  EXPECT_EQ(opportunities(u"person(s)"), (Idx{}));       // LB30
  EXPECT_EQ(opportunities(u"a\u300C"), (Idx{1}));        // East Asian OP: break before it
  EXPECT_EQ(opportunities(u"\u300Da"), (Idx{1}));        // after an East Asian CP
  EXPECT_EQ(opportunities(u"\u65E5\u672C"), (Idx{1}));   // LB31 between ideographs
}

TEST(LineBreak, LB28aBrahmicSyllables) {
  // Balinese: AK VI x AK (no break inside the orthographic syllable), AK x VI.
  EXPECT_EQ(opportunities(u"\u1B05\u1B44\u1B05"), (Idx{}));
  EXPECT_EQ(opportunities(u"\u1B05\u1B44"), (Idx{}));
  EXPECT_EQ(opportunities(u"\U00011003\u1B05"), (Idx{}));  // AP x AK
  EXPECT_EQ(opportunities(u"\u1B05\u1B05"), (Idx{1}));     // two aksaras without a linker may break
  EXPECT_EQ(opportunities(u"\u25CC\u1B44\u1B05"), (Idx{}));  // dotted circle behaves as AK
}

TEST(LineBreak, LB30aLB30bEmoji) {
  // Four regional indicators: break only between the pairs.
  EXPECT_EQ(opportunities(u"\U0001F1E6\U0001F1E7\U0001F1E8\U0001F1E9"), (Idx{4}));
  EXPECT_EQ(opportunities(u"\U0001F1E6\U0001F1E7\U0001F1E8"), (Idx{4}));
  EXPECT_EQ(opportunities(u"\U0001F44D\U0001F3FD"), (Idx{}));  // EB x EM
  EXPECT_EQ(opportunities(u"\U0001F468\u200D\U0001F469"), (Idx{}));  // emoji ZWJ sequence
}

TEST(LineBreak, WordBreakBreakAllAndKeepAll) {
  // break-all: letters and digits behave like ideographs (CSS Text 3 section 5.1).
  EXPECT_EQ(opportunities(u"abc", withWord(WordBreakMode::BreakAll)), (Idx{1, 2}));
  EXPECT_EQ(opportunities(u"a1", withWord(WordBreakMode::BreakAll)), (Idx{1}));
  EXPECT_EQ(opportunities(u"a)", withWord(WordBreakMode::BreakAll)), (Idx{}));  // punctuation unchanged
  EXPECT_EQ(opportunities(u"abc", withWord(WordBreakMode::Normal)), (Idx{}));
  // keep-all: no breaks between letters, ideographs and Hangul.
  EXPECT_EQ(opportunities(u"\u65E5\u672C\u8A9E", withWord(WordBreakMode::KeepAll)), (Idx{}));
  EXPECT_EQ(opportunities(u"\u65E5\u672C\u8A9E", withWord(WordBreakMode::Normal)), (Idx{1, 2}));
  EXPECT_EQ(opportunities(u"\uAC00\uAC00", withWord(WordBreakMode::KeepAll)), (Idx{}));
  EXPECT_EQ(opportunities(u"\u65E5 \u672C", withWord(WordBreakMode::KeepAll)), (Idx{2}));  // spaces still break
  EXPECT_EQ(opportunities(u"\u65E5\u3002\u672C", withWord(WordBreakMode::KeepAll)), (Idx{2}));  // after punctuation
  // break-word is the legacy alias of normal for opportunities.
  EXPECT_EQ(opportunities(u"abc", withWord(WordBreakMode::BreakWord)), (Idx{}));
}

TEST(LineBreak, LineBreakStrictnessLooseNormalStrict) {
  // Small kana and the prolonged sound mark: no break before in normal/strict, break in loose.
  const std::u16string kana = u"\u3042\u3063";
  EXPECT_EQ(opportunities(kana, withLine(LineBreakMode::Normal)), (Idx{}));
  EXPECT_EQ(opportunities(kana, withLine(LineBreakMode::Strict)), (Idx{}));
  EXPECT_EQ(opportunities(kana, withLine(LineBreakMode::Auto)), (Idx{}));
  EXPECT_EQ(opportunities(kana, withLine(LineBreakMode::Loose)), (Idx{1}));
  EXPECT_EQ(opportunities(u"\u3042\u30FC", withLine(LineBreakMode::Loose)), (Idx{1}));
  // Iteration marks and inseparables in loose.
  EXPECT_EQ(opportunities(u"\u3042\u3005", withLine(LineBreakMode::Normal)), (Idx{}));
  EXPECT_EQ(opportunities(u"\u3042\u3005", withLine(LineBreakMode::Loose)), (Idx{1}));
  EXPECT_EQ(opportunities(u"a\u2026", withLine(LineBreakMode::Normal)), (Idx{}));
  EXPECT_EQ(opportunities(u"a\u2026", withLine(LineBreakMode::Loose)), (Idx{1}));
  // Hyphens after an ideograph in loose.
  EXPECT_EQ(opportunities(u"\u65E5\u2013", withLine(LineBreakMode::Loose)), (Idx{1}));
  EXPECT_EQ(opportunities(u"a\u2013", withLine(LineBreakMode::Loose)), (Idx{}));
  // Chinese/Japanese only: wave dash in normal and loose, centered punctuation and wide affixes in loose.
  EXPECT_EQ(opportunities(u"\u3042\u301C", withLine(LineBreakMode::Normal)), (Idx{}));
  EXPECT_EQ(opportunities(u"\u3042\u301C", withLine(LineBreakMode::Normal, "ja")), (Idx{1}));
  EXPECT_EQ(opportunities(u"\u3042\u301C", withLine(LineBreakMode::Strict, "ja")), (Idx{}));
  EXPECT_EQ(opportunities(u"\u3042\u30FB", withLine(LineBreakMode::Normal, "ja-JP")), (Idx{}));
  EXPECT_EQ(opportunities(u"\u3042\u30FB", withLine(LineBreakMode::Loose, "ja-JP")), (Idx{1}));
  EXPECT_EQ(opportunities(u"\u3042\u30FB", withLine(LineBreakMode::Loose, "en")), (Idx{}));
  EXPECT_EQ(opportunities(u"\u3042\uFF01", withLine(LineBreakMode::Loose, "zh-Hans")), (Idx{1}));
  EXPECT_EQ(opportunities(u"\u3042\uFF01", withLine(LineBreakMode::Normal, "zh-Hans")), (Idx{}));
  // An opening bracket still glues to its content in every mode.
  EXPECT_EQ(opportunities(u"\u3042\u300C\u30FB", withLine(LineBreakMode::Loose, "ja")), (Idx{1}));
}

TEST(LineBreak, LineBreakAnywhere) {
  const LineBreakOptions o = withLine(LineBreakMode::Anywhere);
  EXPECT_EQ(opportunities(u"abc", o), (Idx{1, 2}));
  EXPECT_EQ(opportunities(u"a\u00A0b", o), (Idx{1, 2}));  // overrides GL
  EXPECT_EQ(opportunities(u"a\u2060b", o), (Idx{1, 2}));  // and WJ
  EXPECT_EQ(opportunities(u"e\u0301x", o), (Idx{2}));     // not inside a grapheme cluster
  EXPECT_EQ(opportunities(u"\U0001F468\u200D\U0001F469", o), (Idx{}));
  EXPECT_EQ(opportunities(u"a\r\nb", o), (Idx{3}));       // CR LF stays whole; the hard break remains
  EXPECT_EQ(opportunities(u"a b", o), (Idx{2}));          // not before a collapsible space
  EXPECT_TRUE(kindAt(u"a\nb", 2, o) == BreakOpportunity::Mandatory);
  LineBreakOptions spaces = o;
  spaces.breakSpaces = true;
  EXPECT_EQ(opportunities(u"a b", spaces), (Idx{1, 2}));
  // anywhere wins over keep-all (CSS Text 3 section 5.1).
  LineBreakOptions both = o;
  both.wordBreak = WordBreakMode::KeepAll;
  EXPECT_EQ(opportunities(u"abc", both), (Idx{1, 2}));
}

TEST(LineBreak, BreakSpacesAndSoftHyphens) {
  LineBreakOptions o;
  EXPECT_EQ(opportunities(u"a  b", o), (Idx{3}));
  o.breakSpaces = true;
  EXPECT_EQ(opportunities(u"a  b", o), (Idx{2, 3}));  // every preserved space may end a line
  EXPECT_EQ(opportunities(u"a \t b", o), (Idx{2, 3, 4}));
  EXPECT_EQ(opportunities(u"a \nb", o), (Idx{3}));    // the hard break still wins
  // Soft hyphen: reported separately, removed for hyphens: none.
  EXPECT_TRUE(kindAt(u"co\u00ADop", 3) == BreakOpportunity::SoftHyphen);
  EXPECT_TRUE(kindAt(u"co\u00ADop", 2) == BreakOpportunity::None);
  LineBreakOptions none;
  none.allowSoftHyphen = false;
  EXPECT_EQ(opportunities(u"co\u00ADop", none), (Idx{}));
  EXPECT_TRUE(kindAt(u"a-b", 2) == BreakOpportunity::Allowed);
}

TEST(LineBreak, NextAndPrevious) {
  LineBreaker lb{StringView(u"ab cd ef"), LineBreakOptions{}};
  EXPECT_EQ(lb.next(0), 3u);
  EXPECT_EQ(lb.next(3), 6u);
  EXPECT_EQ(lb.next(6), 8u);  // end of text
  EXPECT_EQ(lb.next(8), 8u);
  EXPECT_EQ(lb.previous(8), 8u);
  EXPECT_EQ(lb.previous(5), 3u);
  EXPECT_EQ(lb.previous(2), 0u);
  LineBreaker empty{StringView(u""), LineBreakOptions{}};
  EXPECT_EQ(empty.next(0), 0u);
  EXPECT_EQ(empty.previous(0), 0u);
}

TEST(LineBreak, HyphenationPointsAreSoftHyphens) {
  EXPECT_EQ(Idx(hyphenationPoints(StringView(u"co\u00ADop\u00ADer"), "en")), (Idx{3, 6}));
  EXPECT_EQ(Idx(hyphenationPoints(StringView(u"\u00ADab\u00AD"), "en")), (Idx{}));  // not at the edges
  EXPECT_EQ(Idx(hyphenationPoints(StringView(u"plain"), "en")), (Idx{}));
  EXPECT_EQ(Idx(hyphenationPoints(StringView(u""), nullptr)), (Idx{}));
}

TEST(LineBreak, NoOpportunityInsideSurrogatePairs) {
  const std::u16string s = u"\U0001F600\U0001F600\U00020000\U00020001";
  for (auto mode : {LineBreakMode::Auto, LineBreakMode::Anywhere, LineBreakMode::Loose}) {
    LineBreaker lb{StringView(s), withLine(mode)};
    for (size_t i = 1; i < s.size(); i += 2) EXPECT_TRUE(lb.at(i) == BreakOpportunity::None) << i;
  }
}

TEST(LineBreak, UntrustedInputNeverCrashes) {
  // Lone surrogates, every code unit class, truncation at every length, all option combinations.
  std::u16string s;
  const char16_t samples[] = {u'a', u' ', u'\n', u'\r', 0x200B, 0x200D, 0x0301, 0xD800, 0xDC00, 0xDBFF, 0xDFFF,
                              0x3042, 0x65E5, 0x1100, 0xAC00, 0x1B44, 0x00AD, u'"', u'(', u')', u'1', u'%'};
  uint32_t seed = 12345;
  for (int i = 0; i < 400; ++i) {
    seed = seed * 1664525u + 1013904223u;
    s.push_back(samples[(seed >> 16) % (sizeof samples / sizeof samples[0])]);
  }
  for (size_t len = 0; len <= s.size(); len += 7) {
    std::u16string t = s.substr(0, len);
    for (int w = 0; w < 4; ++w)
      for (int l = 0; l < 5; ++l) {
        LineBreakOptions o;
        o.wordBreak = static_cast<WordBreakMode>(w);
        o.lineBreak = static_cast<LineBreakMode>(l);
        o.breakSpaces = (w + l) & 1;
        o.language = (l & 1) ? "ja" : nullptr;
        LineBreaker lb{StringView(t), o};
        size_t at = 0;
        for (int guard = 0; guard < 1000 && at < t.size(); ++guard) {
          size_t nx = lb.next(at);
          EXPECT_TRUE(nx > at);
          at = nx;
        }
        EXPECT_TRUE(lb.at(0) == BreakOpportunity::None);
      }
  }
}

TEST(LineBreak, LongRunsStayLinear) {
  // Pathological runs that a naive look-behind would rescan at every position.
  EXPECT_TRUE(opportunities(std::u16string(200000, u'/')).empty());
  std::u16string digits;
  for (int i = 0; i < 50000; ++i) digits += u"1,";
  EXPECT_TRUE(opportunities(digits).empty());
  EXPECT_TRUE(opportunities(std::u16string(200000, u' ')).empty());
  std::u16string ri;
  for (int i = 0; i < 50000; ++i) ri += u"\U0001F1E6";
  EXPECT_EQ(opportunities(ri).size(), 24999u);  // a break between each pair of flags only
}
