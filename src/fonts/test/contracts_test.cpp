// Tests for the wave-0 fonts contracts (ARCHITECTURE.md §3.7): FontDescription,
// Font(FontSynthesis, MetricsOverride), ScaledMetrics, FontList::fontForCluster,
// itemize options and shapeOptionsFor.
#include <algorithm>
#include <type_traits>

#include "fonts/font.h"
#include "fonts/font_data.h"
#include "fonts/font_database.h"
#include "fonts/shaper.h"
#include "fonts/shaping/aat/aat_shaper.h"
#include "fonts/shaping/complex/complex_shaper.h"
#include "framework/test.h"

using namespace web;
using namespace web::fonts;

namespace {
bool hasFeature(const ShapeOptions& o, const char (&tag)[5], uint32_t value) {
  uint32_t t = makeTag(tag[0], tag[1], tag[2], tag[3]);
  return std::any_of(o.features.begin(), o.features.end(), [&](const Feature& f) { return f.tag == t && f.value == value; });
}

RefPtr<FontData> loadTimes() {
  FontDatabase& db = FontDatabase::instance();
  FontDescription desc;
  desc.families = {String("Times")};
  const FaceRecord* rec = db.matchStyle(db.facesForFamily(String("Times")), desc);
  return rec ? db.load(*rec) : nullptr;
}
}  // namespace

TEST(WritingModeEnums, FontsUseTheSharedTextDirection) {
  static_assert(std::is_same_v<decltype(ShapeOptions::direction), gfx::TextDirection>);
  static_assert(std::is_same_v<decltype(ShapeResult::direction), gfx::TextDirection>);
  static_assert(std::is_same_v<decltype(Run::direction), gfx::TextDirection>);
  static_assert(std::is_same_v<decltype(ItemizeOptions::textOrientation), gfx::TextOrientation>);
  static_assert(std::is_same_v<decltype(ShapeOptions::orientation), GlyphOrientation>);
  ShapeOptions o = shapeOptionsFor(FontDescription(), unicode::Script::Arabic, gfx::TextDirection::Rtl, GlyphOrientation::Horizontal);
  EXPECT_EQ(static_cast<int>(o.direction), static_cast<int>(gfx::TextDirection::Rtl));
  EXPECT_EQ(static_cast<int>(o.script), static_cast<int>(unicode::Script::Arabic));
}

TEST(FontDescription, EqualityCoversEveryNewField) {
  FontDescription base;
  base.families = {String("Times")};
  EXPECT_TRUE(base == FontDescription(base));
  auto differs = [&](auto mutate) {
    FontDescription d = base;
    mutate(d);
    return !(d == base);
  };
  EXPECT_TRUE(differs([](FontDescription& d) { d.featureSettings.push_back({makeTag('s', 's', '0', '1'), 1}); }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.variantLigatures.common = FontVariantLigatures::State::Disabled; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.variantCaps = FontVariantCaps::SmallCaps; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.variantNumeric.spacing = FontVariantNumeric::Spacing::Tabular; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.variantEastAsian.ruby = true; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.variantAlternates.styleset = {1}; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.variantPosition = FontVariantPosition::Super; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.variantEmoji = FontVariantEmoji::Text; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.kerning = FontKerning::None; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.opticalSizing = FontOpticalSizing::None; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.paletteName = String("dark"); }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.sizeAdjust = 0.9f; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.fontSizeAdjust = 0.5f; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.synthesisSmallCaps = false; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.synthesisPosition = false; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.textRendering = TextRendering::GeometricPrecision; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.orientation = FontOrientation::VerticalUpright; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.locale = String("ja"); }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.specifiedSize = 20; }));
  EXPECT_TRUE(differs([](FontDescription& d) { d.computedSize = 20; }));
}

TEST(FontDescription, FontCacheKeysOnEveryField) {
  FontDescription a;
  a.families = {String("Helvetica")};
  FontDescription b = a;
  b.variantCaps = FontVariantCaps::SmallCaps;
  RefPtr<FontList> la = FontCache::instance().fontList(a, nullptr);
  RefPtr<FontList> lb = FontCache::instance().fontList(b, nullptr);
  EXPECT_TRUE(la.get() != lb.get());
  EXPECT_TRUE(la.get() == FontCache::instance().fontList(a, nullptr).get());
}

TEST(ShapeOptionsFor, MapsKerningCapsAndLigatures) {
  FontDescription d;
  // Defaults: kerning auto and ligatures on add no feature.
  ShapeOptions plain = shapeOptionsFor(d, unicode::Script::Latin, gfx::TextDirection::Ltr, GlyphOrientation::Horizontal);
  EXPECT_TRUE(plain.kerning);
  EXPECT_TRUE(plain.ligatures);
  EXPECT_TRUE(plain.features.empty());

  d.kerning = FontKerning::None;
  d.variantLigatures.common = FontVariantLigatures::State::Disabled;
  d.variantLigatures.discretionary = FontVariantLigatures::State::Enabled;
  d.variantCaps = FontVariantCaps::AllSmallCaps;
  d.locale = String("tr");
  ShapeOptions o = shapeOptionsFor(d, unicode::Script::Latin, gfx::TextDirection::Ltr, GlyphOrientation::Horizontal);
  EXPECT_FALSE(o.kerning);
  EXPECT_FALSE(o.ligatures);
  EXPECT_TRUE(o.smallCaps);
  EXPECT_TRUE(hasFeature(o, "kern", 0));
  EXPECT_TRUE(hasFeature(o, "liga", 0));
  EXPECT_TRUE(hasFeature(o, "clig", 0));
  EXPECT_TRUE(hasFeature(o, "dlig", 1));
  EXPECT_TRUE(hasFeature(o, "smcp", 1));
  EXPECT_TRUE(hasFeature(o, "c2sc", 1));
  EXPECT_EQ(o.language, String("tr"));

  d.synthesisSmallCaps = false;
  EXPECT_FALSE(shapeOptionsFor(d, unicode::Script::Latin, gfx::TextDirection::Ltr, GlyphOrientation::Horizontal).smallCaps);
}

TEST(ShapeOptionsFor, VariantsVerticalAndAuthorSettingsLast) {
  FontDescription d;
  d.variantNumeric.figure = FontVariantNumeric::Figure::Oldstyle;
  d.variantNumeric.spacing = FontVariantNumeric::Spacing::Tabular;
  d.variantNumeric.slashedZero = true;
  d.variantEastAsian.variant = FontVariantEastAsian::Variant::Jis90;
  d.variantPosition = FontVariantPosition::Sub;
  d.variantAlternates.styleset = {3};
  d.variantAlternates.swash = 2;
  d.featureSettings = {{makeTag('o', 'n', 'u', 'm'), 0}};
  ShapeOptions o = shapeOptionsFor(d, unicode::Script::Han, gfx::TextDirection::Ltr, GlyphOrientation::VerticalUpright);
  EXPECT_TRUE(hasFeature(o, "onum", 1));
  EXPECT_TRUE(hasFeature(o, "tnum", 1));
  EXPECT_TRUE(hasFeature(o, "zero", 1));
  EXPECT_TRUE(hasFeature(o, "jp90", 1));
  EXPECT_TRUE(hasFeature(o, "subs", 1));
  EXPECT_TRUE(hasFeature(o, "ss03", 1));
  EXPECT_TRUE(hasFeature(o, "swsh", 2));
  EXPECT_TRUE(hasFeature(o, "vert", 1));
  // font-feature-settings come last so they override the variant mapping.
  EXPECT_EQ(o.features.back().tag, makeTag('o', 'n', 'u', 'm'));
  EXPECT_EQ(o.features.back().value, 0u);
  // Rotated vertical runs and horizontal text get no vert.
  EXPECT_FALSE(hasFeature(shapeOptionsFor(FontDescription(), unicode::Script::Latin, gfx::TextDirection::Ltr, GlyphOrientation::VerticalRotated),
                          "vert", 1));
}

TEST(FontContract, SynthesisMetricsOverrideAndNewMetrics) {
  RefPtr<FontData> data = loadTimes();
  ASSERT_OR_RETURN(data);
  FontSynthesis synth;
  synth.bold = true;
  RefPtr<Font> bold = FontCache::instance().font(data, 16, synth);
  EXPECT_TRUE(bold->syntheticBold());
  EXPECT_FALSE(bold->syntheticItalic());
  RefPtr<Font> plain = FontCache::instance().font(data, 16, FontSynthesis());
  EXPECT_TRUE(bold.get() != plain.get());
  EXPECT_TRUE(plain.get() == FontCache::instance().font(data, 16, FontSynthesis()).get());

  MetricsOverride o;
  o.ascent = 0.9f;
  o.descent = 0.25f;
  o.lineGap = 0.0f;
  RefPtr<Font> overridden = FontCache::instance().font(data, 20, FontSynthesis(), o);
  EXPECT_EQ(overridden->metrics().ascent, 18.0f);
  EXPECT_EQ(overridden->metrics().descent, 5.0f);
  EXPECT_EQ(overridden->metrics().lineGap, 0.0f);
  EXPECT_EQ(overridden->metrics().lineSpacing, 23.0f);
  // The override is part of the cache key.
  EXPECT_TRUE(overridden.get() != FontCache::instance().font(data, 20, FontSynthesis()).get());
  MetricsOverride scaled;
  scaled.sizeAdjust = 0.5f;
  RefPtr<Font> half = FontCache::instance().font(data, 20, FontSynthesis(), scaled);
  RefPtr<Font> full = FontCache::instance().font(data, 20, FontSynthesis());
  EXPECT_NEAR(half->advance(data->glyphForCodePoint('a')), full->advance(data->glyphForCodePoint('a')) / 2, 1e-3);

  const ScaledMetrics& m = full->metrics();
  EXPECT_GT(m.avgCharWidth, 0);
  EXPECT_GE(m.maxCharWidth, m.avgCharWidth);
  EXPECT_TRUE(m.hasValidAvgCharWidth);
  EXPECT_EQ(m.ideographicBaseline, -m.descent);
  EXPECT_GT(m.hangingBaseline, 0);
}

TEST(FontContract, FontForClusterAndLoadingFallback) {
  FontDescription desc;
  desc.families = {String("Helvetica")};
  RefPtr<FontList> list = FontCache::instance().fontList(desc, nullptr);
  ASSERT_OR_RETURN(!list->fonts().empty());
  String latin("a");
  RefPtr<Font> a = list->fontForCluster(latin.view(), unicode::Script::Latin, EmojiPresentation::Default, String());
  ASSERT_OR_RETURN(a);
  EXPECT_TRUE(a->data().hasGlyphFor('a'));
  EXPECT_FALSE(list->isLoadingFallback(*a));
  String han(u"中");
  RefPtr<Font> z = list->fontForCluster(han.view(), unicode::Script::Han, EmojiPresentation::Default, String("zh"));
  ASSERT_OR_RETURN(z);
  EXPECT_TRUE(z->data().hasGlyphFor(0x4E2D));
  // An empty cluster still yields a font (the primary one).
  EXPECT_TRUE(list->fontForCluster(StringView(), unicode::Script::Latin, EmojiPresentation::Default, String()));
}

TEST(ShaperContract, GlyphFieldsRunsAndUsedFonts) {
  RefPtr<FontData> data = loadTimes();
  ASSERT_OR_RETURN(data);
  RefPtr<Font> font = FontCache::instance().font(data, 16, FontSynthesis());
  String text("ab");
  ShapeOptions opts;
  ShapeResult r = shape(*font, text.view(), 0, 2, opts);
  ASSERT_OR_RETURN(r.glyphs.size() == 2u);
  EXPECT_EQ(r.glyphs[1].cluster, 1u);  // absolute UTF-16 index
  EXPECT_FALSE(r.glyphs[0].unsafeToConcat);
  EXPECT_GT(r.glyphs[0].verticalAdvance, 0);
  EXPECT_NEAR(r.glyphs[0].verticalOrigin.x, r.glyphs[0].advance / 2, 1e-4);
  ASSERT_EQ(r.usedFonts().size(), 1u);
  EXPECT_TRUE(r.usedFonts()[0].get() == font.get());
  FontDescription other;
  other.families = {String("Helvetica")};
  RefPtr<Font> second = FontCache::instance().fontList(other, nullptr)->primaryFont().dataRef()
                            ? FontCache::instance().font(FontCache::instance().fontList(other, nullptr)->primaryFont().dataRef(), 16, FontSynthesis())
                            : nullptr;
  r.extraFonts = {second, font, second};
  EXPECT_EQ(r.usedFonts().size(), second.get() == font.get() ? 1u : 2u);  // deduplicated, `font` first

  // The shaped substring starts mid-text: clusters stay absolute.
  String longer("xxab");
  ShapeResult tail = shape(*font, longer.view(), 2, 4, opts);
  ASSERT_OR_RETURN(tail.glyphs.size() == 2u);
  EXPECT_EQ(tail.glyphs[0].cluster, 2u);
}

TEST(ShaperContract, ItemizeOrientationAndStubDispatch) {
  FontDescription desc;
  desc.families = {String("Helvetica")};
  RefPtr<FontList> list = FontCache::instance().fontList(desc, nullptr);
  String text(u"ab中");
  std::vector<uint8_t> levels(text.length(), 0);
  ItemizeOptions horizontal;
  auto runs = itemize(text.view(), levels, *list, horizontal);
  ASSERT_OR_RETURN(!runs.empty());
  for (const Run& run : runs) EXPECT_EQ(static_cast<int>(run.orientation), static_cast<int>(GlyphOrientation::Horizontal));
  ItemizeOptions vertical;
  vertical.vertical = true;
  vertical.textOrientation = gfx::TextOrientation::Mixed;
  runs = itemize(text.view(), levels, *list, vertical);
  ASSERT_OR_RETURN(runs.size() >= 2u);
  EXPECT_EQ(static_cast<int>(runs.front().orientation), static_cast<int>(GlyphOrientation::VerticalRotated));
  EXPECT_EQ(static_cast<int>(runs.back().orientation), static_cast<int>(GlyphOrientation::VerticalUpright));
  vertical.textOrientation = gfx::TextOrientation::Sideways;
  for (const Run& run : itemize(text.view(), levels, *list, vertical))
    EXPECT_EQ(static_cast<int>(run.orientation), static_cast<int>(GlyphOrientation::VerticalRotated));
  // wave-0 dispatch stubs; shapeWithAAT is real since shaping-aat and applies exactly when the plan picks morx
  EXPECT_TRUE(complexShaperFor(unicode::Script::Arabic) != nullptr);  // real since shaping-complex
  RefPtr<Font> f = runs.front().font;
  ShapeResult unused;
  EXPECT_EQ(shapeWithAAT(*f, text.view(), 0, 1, ShapeOptions(), unused), aat::planFor(f->data(), ShapeOptions()).applyMorx);
}
