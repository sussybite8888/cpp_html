#include "fonts/font.h"
#include "fonts/font_data.h"
#include "fonts/font_database.h"
#include "fonts/shaper.h"
#include "framework/test.h"

using namespace web;
using namespace web::fonts;

// Provided by tests/framework (w0-build); this fallback only matters before that package is merged.
#ifndef TEST_SKIP_UNTIL
#define TEST_SKIP_UNTIL(owner) return
#endif

TEST(FontDatabase, FindsChromeDefaults) {
  FontDatabase& db = FontDatabase::instance();
  db.ensureScanned();
  EXPECT_GT(db.faceCount(), 20u);
  // Chrome's macOS defaults must resolve.
  EXPECT_TRUE(db.hasFamily(String("Times")));
  EXPECT_TRUE(db.hasFamily(String("Helvetica")));
  EXPECT_TRUE(db.hasFamily(String("serif")));
  EXPECT_TRUE(db.hasFamily(String("sans-serif")));
  EXPECT_TRUE(db.hasFamily(String("monospace")));
  FontDescription desc;
  desc.families = {String("Times")};
  const FaceRecord* regular = db.matchStyle(db.facesForFamily(String("Times")), desc);
  ASSERT_TRUE(regular != nullptr);
  EXPECT_EQ(static_cast<int>(regular->style), static_cast<int>(FontStyle::Normal));
  desc.weight = 700;
  const FaceRecord* bold = db.matchStyle(db.facesForFamily(String("Times")), desc);
  ASSERT_TRUE(bold != nullptr);
  EXPECT_GE(bold->weight, 600);
}

TEST(FontData, LoadsTimesAndMeasures) {
  TEST_SKIP_UNTIL("fonts-database");  // needs the +15% Times/Helvetica/Courier ascent rule (ARCHITECTURE.md §11)
  FontDatabase& db = FontDatabase::instance();
  FontDescription desc;
  desc.families = {String("Times")};
  desc.computedSize = 16;
  const FaceRecord* rec = db.matchStyle(db.facesForFamily(String("Times")), desc);
  ASSERT_TRUE(rec != nullptr);
  RefPtr<FontData> data = db.load(*rec);
  ASSERT_TRUE(data);
  EXPECT_GT(data->glyphCount(), 100);
  GlyphId a = data->glyphForCodePoint('a');
  EXPECT_NE(a, kMissingGlyph);
  EXPECT_FALSE(data->outline(a).isEmpty());
  RefPtr<Font> font = FontCache::instance().font(data, 16, FontSynthesis());
  // Times 16px in Chrome: ascent 14, descent 4 (hhea 1825/-443 at 2048 upem), line spacing 18.
  EXPECT_NEAR(font->metrics().ascent, 14, 1.01);
  EXPECT_NEAR(font->metrics().descent, 4, 1.01);
  EXPECT_GT(font->metrics().spaceAdvance, 2);
  ShapeOptions opts;
  String text("Hello");
  ShapeResult r = shape(*font, text.view(), 0, text.length(), opts);
  EXPECT_EQ(r.glyphs.size(), 5u);
  EXPECT_GT(r.width, 20);
  EXPECT_LT(r.width, 60);
}

TEST(FontList, FallbackCoversCjkAndEmoji) {
  FontDescription desc;
  desc.families = {String("Helvetica")};
  RefPtr<FontList> list = FontCache::instance().fontList(desc, nullptr);
  ASSERT_FALSE(list->fonts().empty());
  RefPtr<Font> han = list->fontForCluster(String(u"\u4E2D").view(), unicode::Script::Han, EmojiPresentation::Default, String());
  ASSERT_TRUE(han);
  EXPECT_TRUE(han->data().hasGlyphFor(0x4E2D));
}
