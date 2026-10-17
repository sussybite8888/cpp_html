#include "framework/test.h"
#include "unicode/bidi.h"
#include "unicode/properties.h"
#include "unicode/segmentation.h"

using namespace web;
using namespace web::unicode;

TEST(UnicodeProperties, GeneralCategoryAndScript) {
  EXPECT_EQ(static_cast<int>(generalCategory('A')), static_cast<int>(GeneralCategory::Lu));
  EXPECT_EQ(static_cast<int>(generalCategory('a')), static_cast<int>(GeneralCategory::Ll));
  EXPECT_EQ(static_cast<int>(generalCategory(0x0301)), static_cast<int>(GeneralCategory::Mn));
  EXPECT_EQ(static_cast<int>(generalCategory(0x4E00)), static_cast<int>(GeneralCategory::Lo));  // CJK range
  EXPECT_EQ(static_cast<int>(generalCategory(0x10FFFF)), static_cast<int>(GeneralCategory::Cn));
  EXPECT_EQ(static_cast<int>(script(0x05D0)), static_cast<int>(Script::Hebrew));
  EXPECT_EQ(static_cast<int>(script(0x0627)), static_cast<int>(Script::Arabic));
  EXPECT_TRUE(isRtlScript(script(0x0627)));
  EXPECT_EQ(static_cast<int>(bidiClass(0x05D0)), static_cast<int>(BidiClass::R));
  EXPECT_EQ(static_cast<int>(bidiClass(0x0627)), static_cast<int>(BidiClass::AL));
  EXPECT_EQ(static_cast<int>(bidiClass('1')), static_cast<int>(BidiClass::EN));
  EXPECT_TRUE(isWhiteSpace(0x3000));
  EXPECT_TRUE(isWide(0x4E00));
  EXPECT_TRUE(isExtendedPictographic(0x1F600));
  EXPECT_TRUE(isEmojiPresentation(0x1F600));
  EXPECT_EQ(static_cast<int>(lineBreakClass(0x4E00)), static_cast<int>(LineBreakClass::ID));
  EXPECT_EQ(static_cast<int>(lineBreakClass(' ')), static_cast<int>(LineBreakClass::SP));
  EXPECT_EQ(combiningClass(0x0301), 230);
}

TEST(UnicodeProperties, CaseMapping) {
  EXPECT_EQ(toLowerSimple('A'), static_cast<uint32_t>('a'));
  EXPECT_EQ(toUpperSimple(0x00E9), 0x00C9u);
  EXPECT_EQ(toUpperSimple(0x0101), 0x0100u);
  EXPECT_EQ(caseFold(0x1E9E), 0x00DFu);  // capital sharp s folds to ß (S)
  EXPECT_EQ(bidiMirror('('), static_cast<uint32_t>(')'));
  bool open = false;
  EXPECT_EQ(bidiPairedBracket('[', open), static_cast<uint32_t>(']'));
  EXPECT_TRUE(open);
  EXPECT_EQ(toUpper(String::fromUtf8("stra\xC3\x9F" "e")).toUtf8(), std::string("STRASSE"));
  EXPECT_EQ(toLower(String::fromUtf8("\xCE\x9F\xCE\x94\xCE\xA5\xCE\xA3\xCE\xA3\xCE\x95\xCE\xA5\xCE\xA3")).toUtf8(),
            std::string("\xCE\xBF\xCE\xB4\xCF\x85\xCF\x83\xCF\x83\xCE\xB5\xCF\x85\xCF\x82"));  // final sigma
}

TEST(Bidi, BaseDirectionAndReorder) {
  EXPECT_EQ(static_cast<int>(detectBaseDirection(u"hello")), static_cast<int>(Direction::Ltr));
  EXPECT_EQ(static_cast<int>(detectBaseDirection(String::fromUtf8("\xD7\x90\xD7\x91").view())), static_cast<int>(Direction::Rtl));
  std::vector<uint8_t> levels = {0, 0, 1, 1, 1, 0};
  auto runs = reorderLine(levels, 0, 6);
  ASSERT_EQ(runs.size(), 3u);
  EXPECT_EQ(runs[0].start, 0u);
  EXPECT_EQ(runs[1].start, 2u);
  EXPECT_EQ(runs[1].level, 1);
}

TEST(Segmentation, GraphemeClusters) {
  String s = String::fromUtf8("e\xCC\x81" "a");  // e + combining acute, a
  auto b = graphemeBoundaries(s.view());
  ASSERT_EQ(b.size(), 3u);
  EXPECT_EQ(b[1], 2u);
}

namespace {
std::string U(const String& s) { return s.toUtf8(); }
String F(const char* utf8) { return String::fromUtf8(utf8); }
}  // namespace

TEST(CaseMapping, SpecialCasingUnconditional) {
  EXPECT_EQ(U(toUpper(F("\xC3\x9F"))), std::string("SS"));                      // sharp s
  EXPECT_EQ(U(toUpper(F("\xEF\xAC\x81"))), std::string("FI"));                  // ligature fi
  EXPECT_EQ(U(toUpper(F("\xC5\x89"))), std::string("\xCA\xBCN"));               // n preceded by apostrophe
  EXPECT_EQ(U(toLower(F("\xC4\xB0"))), std::string("i\xCC\x87"));               // I with dot above
  EXPECT_EQ(U(toUpper(F("\xCE\x90"))), std::string("\xCE\x99\xCC\x88\xCC\x81"));  // iota dialytika tonos
  EXPECT_EQ(U(toUpper(F("\xE1\xBE\x80"))), std::string("\xE1\xBC\x88\xCE\x99"));  // U+1F80
  EXPECT_EQ(U(toLower(F("ABC xyz"))), std::string("abc xyz"));
  EXPECT_EQ(U(toUpper(F("abc \xC3\xA9"))), std::string("ABC \xC3\x89"));
  EXPECT_EQ(U(toLower(F("\xF0\x90\x90\x80"))), std::string("\xF0\x90\x90\xA8"));  // astral Deseret
}

TEST(CaseMapping, FinalSigma) {
  // Final_Sigma needs a cased letter before and none after (skipping case-ignorables).
  EXPECT_EQ(U(toLower(F("\xCE\xA3"))), std::string("\xCF\x83"));                   // lone capital sigma
  EXPECT_EQ(U(toLower(F("A\xCE\xA3"))), std::string("a\xCF\x82"));                 // word-final
  EXPECT_EQ(U(toLower(F("A\xCE\xA3" "B"))), std::string("a\xCF\x83" "b"));          // medial
  EXPECT_EQ(U(toLower(F("A.\xCE\xA3"))), std::string("a.\xCF\x82"));               // '.' is case-ignorable
  EXPECT_EQ(U(toLower(F("A\xCE\xA3 B"))), std::string("a\xCF\x82 b"));
  EXPECT_EQ(U(toLower(F("1\xCE\xA3"))), std::string("1\xCF\x83"));                 // no cased letter before
}

TEST(CaseMapping, TurkicAndLithuanian) {
  EXPECT_EQ(U(toLower(F("I"), u"tr")), std::string("\xC4\xB1"));                    // dotless i
  EXPECT_EQ(U(toLower(F("I"), u"en")), std::string("i"));
  EXPECT_EQ(U(toLower(F("\xC4\xB0"), u"az")), std::string("i"));
  EXPECT_EQ(U(toUpper(F("i"), u"tr-TR")), std::string("\xC4\xB0"));                // dotted capital I
  EXPECT_EQ(U(toUpper(F("i"), u"tra")), std::string("I"));                          // not a tr subtag
  EXPECT_EQ(U(toLower(F("I\xCC\x87"), u"tr")), std::string("i"));                   // After_I removes dot above
  // Lithuanian: lowercase I keeps its dot when followed by an accent above; uppercase drops it after soft-dotted.
  EXPECT_EQ(U(toLower(F("I\xCC\x81"), u"lt")), std::string("i\xCC\x87\xCC\x81"));
  EXPECT_EQ(U(toUpper(F("i\xCC\x87"), u"lt")), std::string("I"));
  EXPECT_EQ(U(toUpper(F("i\xCC\x87"), u"en")), std::string("I\xCC\x87"));
}

TEST(CaseMapping, TitleCaseWords) {
  EXPECT_EQ(U(toTitleCaseWords(F("hello wORLD"))), std::string("Hello WORLD"));
  EXPECT_EQ(U(toTitleCaseWords(F("don't stop"))), std::string("Don't Stop"));
  EXPECT_EQ(U(toTitleCaseWords(F("\"quoted\" 3rd"))), std::string("\"Quoted\" 3rd"));
  EXPECT_EQ(U(toTitleCaseWords(F("\xC3\x9F" "x"))), std::string("Ssx"));            // ß titlecases to Ss
  EXPECT_EQ(U(toTitleCaseWords(F("\xC7\x86" "a"))), std::string("\xC7\x85" "a"));    // dz digraph -> Dz
  EXPECT_EQ(U(toTitleCaseWords(F("istanbul"), u"tr")), std::string("\xC4\xB0stanbul"));
}

TEST(CaseMapping, FullWidthAndKana) {
  EXPECT_EQ(U(toFullWidth(F("A b!"))), std::string("\xEF\xBC\xA1\xE3\x80\x80\xEF\xBD\x82\xEF\xBC\x81"));
  EXPECT_EQ(U(toFullWidth(F("\xEF\xBD\xB1"))), std::string("\xE3\x82\xA2"));        // halfwidth katakana a
  EXPECT_EQ(U(toFullWidth(F("\xE4\xB8\x80"))), std::string("\xE4\xB8\x80"));
  EXPECT_EQ(U(toFullSizeKana(F("\xE3\x81\x81\xE3\x83\x83"))), std::string("\xE3\x81\x82\xE3\x83\x84"));
  EXPECT_EQ(U(toFullSizeKana(F("abc"))), std::string("abc"));
}

TEST(CaseMapping, InstallHooksAndRobustness) {
  installCaseMappers();
  installCaseMappers();  // idempotent
  EXPECT_EQ(U(toUpper(String())), std::string());
  EXPECT_EQ(U(toLower(String(u"\xD800" u"A"))), std::string(U(String(u"\xD800" u"a"))));  // lone surrogate kept
  EXPECT_EQ(U(toTitleCaseWords(String(u"\xDC00"))).size(), U(String(u"\xDC00")).size());
}

TEST(UnicodeProperties, BidiMirroringAndBrackets) {
  EXPECT_EQ(bidiMirror('<'), static_cast<uint32_t>('>'));
  EXPECT_EQ(bidiMirror('a'), static_cast<uint32_t>('a'));
  bool open = true;
  EXPECT_EQ(bidiPairedBracket(')', open), static_cast<uint32_t>('('));
  EXPECT_FALSE(open);
  EXPECT_EQ(bidiPairedBracket('a', open), 0u);
  EXPECT_EQ(bidiPairedBracket(0x2329, open), 0x232Au);
  EXPECT_TRUE(isBidiMirrored('('));
  EXPECT_EQ(caseFold('A'), static_cast<uint32_t>('a'));
  EXPECT_EQ(toTitleSimple(0x01C6), 0x01C5u);
}
