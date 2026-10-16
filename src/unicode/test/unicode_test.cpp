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
