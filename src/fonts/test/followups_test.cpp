// w2-followups: FontData color-glyph wiring (COLR/CPAL, sbix, CBDT), WOFF decoders installed on first use, cmap 14 in
// the font-list coverage rules (space fallback), and hostile calls into the new paths.
#include <cmath>
#include <cstring>
#include <memory>

#include "base/file.h"
#include "canvas.h"
#include "fonts/font.h"
#include "fonts/font_data.h"
#include "fonts/opentype/bitmap_glyphs.h"
#include "fonts/opentype/color.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"

using namespace web;
using namespace web::fonts;

namespace {

RefPtr<FontData> loadTestFont(const char* name, int face = 0) {
  auto bytes = readFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/" + name);
  if (!bytes) {
    ADD_FAILURE() << "missing tests/data/fonts/" << name;
    return nullptr;
  }
  return FontData::loadFromMemory(SharedBuffer::create(std::move(*bytes)), face);
}

// Number of non-white pixels of a (white-cleared) canvas.
int inkedPixels(gfx::ExtCanvas& ext, int size) {
  RefPtr<gfx::Bitmap> px = ext.readPixels(gfx::IntRect(0, 0, size, size));
  int n = 0;
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      const uint8_t* p = px->row(y) + x * 4;
      if (p[0] != 255 || p[1] != 255 || p[2] != 255) ++n;
    }
  return n;
}

}  // namespace

TEST(FollowupsColor, ColrV0V1ThroughFontData) {
  RefPtr<FontData> font = loadTestFont("colr-test.ttf");
  ASSERT_OR_RETURN(font);
  EXPECT_TRUE(font->styleInfo().isColor);
  GlyphId a = font->glyphForCodePoint('A'), b = font->glyphForCodePoint('B'), lower = font->glyphForCodePoint('a');
  EXPECT_TRUE(font->hasColorGlyph(a));
  EXPECT_TRUE(font->hasColorGlyph(b));
  EXPECT_FALSE(font->hasColorGlyph(kMissingGlyph));
  EXPECT_FALSE(font->hasColorGlyph(lower));
  EXPECT_FALSE(font->hasColorGlyph(60000));
  // COLRv0: two layers, palette entries 0 and 2; COLRv1 base glyphs have no v0 layers.
  std::vector<ColorGlyphLayer> layers = font->colorLayers(a);
  ASSERT_EQ(layers.size(), 2u);
  EXPECT_EQ(layers[0].paletteIndex, 0);
  EXPECT_EQ(layers[1].paletteIndex, 2);
  EXPECT_TRUE(font->colorLayers(b).empty());
  EXPECT_TRUE(font->colorLayers(lower).empty());
  gfx::Color red = font->paletteColor(0, 0);
  EXPECT_EQ(red.r8(), 227);
  EXPECT_EQ(red.g8(), 46);
  EXPECT_EQ(font->paletteColor(1, 3).r8(), 255);
  EXPECT_TRUE(font->paletteColor(9, 9) == gfx::Color::black());
  // Painting draws at the canvas origin (the baseline-left of the glyph); a plain glyph is not painted.
  ::Canvas canvas(100, 100);
  gfx::ExtCanvas ext(canvas);
  ext.clear(gfx::Color::white());
  EXPECT_FALSE(font->paintColorGlyph(lower, ext, 40, gfx::Color::black()));
  EXPECT_EQ(inkedPixels(ext, 100), 0);
  ext.save();
  ext.setTransform(gfx::AffineTransform::translation(10, 70));
  EXPECT_TRUE(font->paintColorGlyph(a, ext, 60, gfx::Color::black()));
  ext.restore();
  EXPECT_GT(inkedPixels(ext, 100), 200);
  ext.clear(gfx::Color::white());
  ext.save();
  ext.setTransform(gfx::AffineTransform::translation(10, 70));
  EXPECT_TRUE(font->paintColorGlyph(b, ext, 60, gfx::Color::black()));
  ext.restore();
  EXPECT_GT(inkedPixels(ext, 100), 200);
  // The sources are built once per face and reachable for font-palette handling.
  ASSERT_TRUE(font->colorGlyphs() != nullptr);
  EXPECT_TRUE(font->colorGlyphs() == font->colorGlyphs());
  ASSERT_TRUE(font->colorGlyphs()->palettes().has_value());
  EXPECT_EQ(font->colorGlyphs()->palettes()->firstPaletteWithType(2).value_or(-1), 1);
  EXPECT_TRUE(font->bitmapGlyphs() == nullptr);
  // Non-color fonts have neither.
  EXPECT_TRUE(loadTestFont("geist-latin.woff2") && !loadTestFont("geist-latin.woff2")->hasColorGlyph(5));
}

TEST(FollowupsColor, VariableColrUsesTheInstanceCoordinates) {
  RefPtr<FontData> base = loadTestFont("colr-var-test.ttf");
  ASSERT_OR_RETURN(base);
  ASSERT_FALSE(base->variationAxes().empty());
  const VariationAxis& axis = base->variationAxes()[0];
  RefPtr<FontData> instance = base->instance({{axis.tag, axis.maxValue}});
  ASSERT_OR_RETURN(instance);
  GlyphId g = base->glyphForCodePoint('A');
  ASSERT_NE(g, kMissingGlyph);
  EXPECT_TRUE(base->hasColorGlyph(g));
  EXPECT_TRUE(instance->hasColorGlyph(g));
  ASSERT_TRUE(instance->colorGlyphs() != nullptr);
  EXPECT_TRUE(instance->colorGlyphs() != base->colorGlyphs());  // each instance borrows its own outlines and coordinates
  int inkBase = 0, inkInstance = 0;
  for (RefPtr<FontData> f : {base, instance}) {
    ::Canvas canvas(120, 120);
    gfx::ExtCanvas ext(canvas);
    ext.clear(gfx::Color::white());
    ext.setTransform(gfx::AffineTransform::translation(10, 90));
    f->paintColorGlyph(g, ext, 80, gfx::Color::black());
    (f == base ? inkBase : inkInstance) = inkedPixels(ext, 120);
  }
  EXPECT_GT(inkBase, 0);
  EXPECT_GT(inkInstance, 0);
}

TEST(FollowupsColor, SbixAndCbdtBitmaps) {
  RefPtr<FontData> sbix = loadTestFont("bitmap-sbix.ttf");
  ASSERT_OR_RETURN(sbix);
  EXPECT_TRUE(sbix->styleInfo().isColor);
  EXPECT_TRUE(sbix->hasColorGlyph(1));
  EXPECT_TRUE(sbix->hasColorGlyph(3));
  EXPECT_FALSE(sbix->hasColorGlyph(4));
  EXPECT_FALSE(sbix->hasColorGlyph(0));
  float scale = 0;
  gfx::Point offset;
  RefPtr<gfx::Bitmap> bm = sbix->colorBitmap(1, 16, &scale, &offset);
  ASSERT_OR_RETURN(bm);
  EXPECT_EQ(bm->width(), 8);
  EXPECT_NEAR(scale, 0.8f, 1e-6);  // the 20 ppem strike drawn at 16 px
  EXPECT_EQ(offset.x, 1.f);
  EXPECT_EQ(offset.y, -10.f);
  // Decoded once per (glyph, size); another size picks another strike.
  float scale2 = 0;
  EXPECT_TRUE(sbix->colorBitmap(1, 16, &scale2, nullptr) == bm);
  RefPtr<gfx::Bitmap> big = sbix->colorBitmap(1, 30, &scale2, &offset);
  ASSERT_OR_RETURN(big);
  EXPECT_TRUE(big != bm);
  EXPECT_EQ(big->width(), 16);  // the 40 ppem strike
  EXPECT_NEAR(scale2, 0.75f, 1e-6);
  // No bitmap, hostile sizes: nothing, and no output written.
  scale = -1;
  EXPECT_TRUE(sbix->colorBitmap(4, 16, &scale, &offset) == nullptr);
  EXPECT_EQ(scale, -1.f);
  EXPECT_TRUE(sbix->colorBitmap(1, 0, nullptr, nullptr) == nullptr);
  EXPECT_TRUE(sbix->colorBitmap(1, -5, nullptr, nullptr) == nullptr);
  EXPECT_TRUE(sbix->colorBitmap(1, NAN, nullptr, nullptr) == nullptr);
  EXPECT_TRUE(sbix->colorBitmap(1, INFINITY, nullptr, nullptr) == nullptr);
  EXPECT_TRUE(sbix->colorBitmap(65535, 16, nullptr, nullptr) == nullptr);
  ::Canvas tiny(4, 4);
  gfx::ExtCanvas tinyExt(tiny);
  EXPECT_FALSE(sbix->paintColorGlyph(1, tinyExt, 16, gfx::Color::black()));  // bitmaps are drawn by the caller

  RefPtr<FontData> cbdt = loadTestFont("bitmap-cbdt.ttf");
  ASSERT_OR_RETURN(cbdt);
  EXPECT_TRUE(cbdt->styleInfo().isColor);  // CBDT/CBLC counts as a color font
  ASSERT_TRUE(cbdt->bitmapGlyphs() != nullptr);
  ASSERT_FALSE(cbdt->bitmapGlyphs()->strikePpems().empty());
  int found = 0;
  for (GlyphId g = 0; g < cbdt->glyphCount(); ++g) {
    EXPECT_EQ(cbdt->hasColorGlyph(g), cbdt->bitmapGlyphs()->hasGlyph(g));
    if (cbdt->hasColorGlyph(g)) {
      ++found;
      RefPtr<gfx::Bitmap> b = cbdt->colorBitmap(g, 24, &scale, &offset);
      EXPECT_TRUE(b != nullptr);
      EXPECT_GT(scale, 0.f);
    }
  }
  EXPECT_GT(found, 0);
}

TEST(FollowupsColor, AppleColorEmojiSbix) {
  RefPtr<FontData> font = FontData::loadFromFile("/System/Library/Fonts/Apple Color Emoji.ttc", 0);
  if (!font) return;  // not a macOS machine
  EXPECT_TRUE(font->styleInfo().isColor);
  GlyphId smile = font->glyphForCodePoint(0x1F600);
  ASSERT_NE(smile, kMissingGlyph);
  EXPECT_TRUE(font->hasColorGlyph(smile));
  float scale = 0;
  gfx::Point offset;
  RefPtr<gfx::Bitmap> bm = font->colorBitmap(smile, 16, &scale, &offset);
  ASSERT_OR_RETURN(bm);
  EXPECT_EQ(bm->width(), 20);  // the 20 ppem strike
  EXPECT_NEAR(scale, 0.8f, 1e-6);
  EXPECT_LT(offset.y, 0.f);  // the bitmap sits above the baseline (y down)
  EXPECT_FALSE(font->hasColorGlyph(font->glyphForCodePoint('a')));
  EXPECT_TRUE(font->colorBitmap(font->glyphForCodePoint('a'), 16, nullptr, nullptr) == nullptr);
}

TEST(FollowupsContainers, WoffDecodersInstallThemselves) {
  // No installContainerDecoders() call here: FontData installs the decoders on first use.
  RefPtr<FontData> w2 = loadTestFont("geist-latin.woff2");
  ASSERT_OR_RETURN(w2);
  EXPECT_EQ(w2->glyphCount(), 285);
  RefPtr<FontData> w1 = loadTestFont("geist-latin.woff");
  ASSERT_OR_RETURN(w1);
  EXPECT_EQ(w1->glyphCount(), 285);
  auto collection = readFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/geist-collection.woff2");
  ASSERT_OR_RETURN(collection);
  EXPECT_TRUE(FontData::sniff(ByteSpan(*collection)));
  EXPECT_EQ(FontData::faceCount(ByteSpan(*collection)), 3);
  auto plain = readFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/geist-latin.woff2");
  ASSERT_OR_RETURN(plain);
  EXPECT_EQ(FontData::faceCount(ByteSpan(*plain)), 1);
  auto woff = readFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/geist-latin.woff");
  ASSERT_OR_RETURN(woff);
  EXPECT_EQ(FontData::faceCount(ByteSpan(*woff)), 1);
  // Collections load face by face through the decoded 'ttcf'.
  RefPtr<SharedBuffer> shared = SharedBuffer::create(*collection);
  RefPtr<FontData> mono = FontData::loadFromMemory(shared, 1);
  ASSERT_OR_RETURN(mono);
  EXPECT_EQ(mono->styleInfo().family.toUtf8(), "Geist Mono");
  EXPECT_TRUE(FontData::loadFromMemory(shared, 3) == nullptr);
  // Truncated or corrupt containers are rejected, not crashed on.
  for (size_t n : {size_t(0), size_t(3), size_t(11), size_t(40), plain->size() / 2, plain->size() - 1}) {
    Bytes cut(plain->begin(), plain->begin() + static_cast<long>(n));
    EXPECT_EQ(FontData::faceCount(ByteSpan(cut)) == 0 || n == plain->size(), true) << n;
    EXPECT_TRUE(FontData::loadFromMemory(SharedBuffer::create(cut)) == nullptr) << n;
  }
}

TEST(FollowupsFontList, SpaceFallbackCountsAsCoverage) {
  // HarfBuzz shapes a space character the font lacks with its U+0020 glyph, and Blink only falls back for .notdef
  // glyphs, so the primary font keeps U+2003 and friends (FontList::choose counts that as coverage).
  FontDescription desc;
  desc.families = {String("Georgia")};
  desc.computedSize = 16;
  RefPtr<FontList> list = FontCache::instance().fontList(desc, nullptr);
  ASSERT_OR_RETURN(list);
  const Font& primary = list->primaryFont();
  if (primary.data().hasGlyphFor(0x2003) || !primary.data().hasGlyphFor(0x20)) return;  // nothing to prove with this font
  for (uint32_t space : {0x2000u, 0x2003u, 0x2009u, 0x200Au, 0x202Fu, 0x205Fu, 0x3000u}) {
    if (primary.data().hasGlyphFor(space)) continue;
    String cluster = String::fromCodePoint(space);
    list->beginRun();
    RefPtr<Font> font = list->fontForCluster(cluster.view(), unicode::Script::Common, EmojiPresentation::Default, String());
    EXPECT_TRUE(font.get() == &primary) << std::hex << space;
  }
}

// --- proto-followups: web font segments, synthesis from descriptors, override fractions ---------------------------------

namespace {

// A provider with scripted segments, highest priority first.
class SegmentProvider final : public WebFontProvider {
 public:
  RefPtr<FontData> matchWebFont(const FontDescription&, const String&, bool& stillLoading) override {
    stillLoading = false;
    return nullptr;
  }
  std::vector<WebFontSegment> matchWebFonts(const FontDescription&, const String& family) override {
    ++matches;
    return family == "Split" ? segments : std::vector<WebFontSegment>();
  }
  std::vector<WebFontSegment> segments;
  int matches = 0;
};

WebFontSegment loadedSegment(RefPtr<FontData> data, std::vector<std::pair<uint32_t, uint32_t>> ranges) {
  WebFontSegment s;
  s.state = WebFontSegment::State::Loaded;
  s.data = std::move(data);
  s.ranges = std::move(ranges);
  return s;
}

}  // namespace

// Item 6: a family split into unicode-range faces draws every cluster from the face whose range holds it.
TEST(WebFontSegments, EachClusterComesFromTheSegmentWhoseRangeHoldsIt) {
  RefPtr<FontData> upper = loadTestFont("colr-var-test.ttf"), lower = loadTestFont("geist-latin.woff");
  ASSERT_TRUE(upper && lower);
  ASSERT_TRUE(lower->hasGlyphFor('a') && lower->hasGlyphFor('H'));
  SegmentProvider provider;
  provider.segments = {loadedSegment(lower, {{0x61, 0x7A}}), loadedSegment(upper, {{0x41, 0x5A}, {0x3A, 0x3E}})};
  FontDescription desc;
  desc.families = {String("Split"), String("Helvetica")};
  desc.computedSize = 20;
  RefPtr<FontList> list = FontCache::instance().fontList(desc, &provider);
  auto fontFor = [&](const char16_t* s) {
    return list->fontForCluster(StringView(s), unicode::Script::Latin, EmojiPresentation::Default, String());
  };
  RefPtr<Font> a = fontFor(u"a");
  ASSERT_TRUE(a != nullptr);
  EXPECT_TRUE(a->dataRef().get() == lower.get());
  // 'H' is in the other segment's range; the first segment has the glyph but not the range, so it is not used.
  RefPtr<Font> h = fontFor(u"H");
  if (upper->hasGlyphFor('H')) EXPECT_TRUE(h->dataRef().get() == upper.get());
  // Outside both ranges ('0'): the next family in the list.
  RefPtr<Font> zero = fontFor(u"0");
  EXPECT_TRUE(zero->dataRef().get() != lower.get() && zero->dataRef().get() != upper.get());
  EXPECT_EQ(list->postScriptNameFor(*zero).toUtf8(), std::string("Helvetica"));
}

// A face nobody asked for is loaded the first time text in its range needs it, and not before.
TEST(WebFontSegments, AnUnloadedSegmentLoadsWhenTextInItsRangeNeedsIt) {
  RefPtr<FontData> data = loadTestFont("geist-latin.woff");
  ASSERT_TRUE(data);
  int requests = 0;
  SegmentProvider provider;
  WebFontSegment lazy;
  lazy.state = WebFontSegment::State::Unloaded;
  lazy.ranges = {{0x61, 0x7A}};
  lazy.request = [&requests, data] {
    ++requests;
    return loadedSegment(data, {{0x61, 0x7A}});
  };
  provider.segments = {lazy};
  FontDescription desc;
  desc.families = {String("Split"), String("Helvetica")};
  desc.computedSize = 18;
  RefPtr<FontList> list = FontCache::instance().fontList(desc, &provider);
  EXPECT_EQ(requests, 0);  // building the list loads nothing
  RefPtr<Font> digit = list->fontForCluster(StringView(u"7"), unicode::Script::Latin, EmojiPresentation::Default, String());
  EXPECT_EQ(requests, 0);  // '7' is outside the range
  RefPtr<Font> letter = list->fontForCluster(StringView(u"q"), unicode::Script::Latin, EmojiPresentation::Default, String());
  EXPECT_EQ(requests, 1);
  EXPECT_TRUE(letter->dataRef().get() == data.get());
  list->fontForCluster(StringView(u"r"), unicode::Script::Latin, EmojiPresentation::Default, String());
  EXPECT_EQ(requests, 1);  // asked once
}

// Text in the range of a segment still in its block period is laid out with the fallback's metrics and drawn invisible.
TEST(WebFontSegments, ASegmentInItsBlockPeriodGivesAnInvisibleStandIn) {
  RefPtr<FontData> data = loadTestFont("geist-latin.woff");
  ASSERT_TRUE(data);
  SegmentProvider provider;
  WebFontSegment blocking;
  blocking.state = WebFontSegment::State::Blocking;
  blocking.ranges = {{0x61, 0x7A}};
  provider.segments = {blocking, loadedSegment(data, {{0x41, 0x5A}})};
  FontDescription desc;
  desc.families = {String("Split"), String("Helvetica")};
  desc.computedSize = 16;
  RefPtr<FontList> list = FontCache::instance().fontList(desc, &provider);
  RefPtr<Font> lower = list->fontForCluster(StringView(u"x"), unicode::Script::Latin, EmojiPresentation::Default, String());
  EXPECT_TRUE(list->isLoadingFallback(*lower));
  RefPtr<Font> fallback = list->fontForCluster(StringView(u"0"), unicode::Script::Latin, EmojiPresentation::Default, String());
  EXPECT_EQ(lower->metrics().ascent, fallback->metrics().ascent);  // the next family's metrics, not the web font's
  EXPECT_TRUE(lower->dataRef().get() == fallback->dataRef().get());
  RefPtr<Font> upper = list->fontForCluster(StringView(u"X"), unicode::Script::Latin, EmojiPresentation::Default, String());
  EXPECT_FALSE(list->isLoadingFallback(*upper));
  EXPECT_TRUE(upper->dataRef().get() == data.get());
}

// Item 7: CSS Fonts 4 section 5.4, the face's @font-face descriptors decide synthesis, not the file's own weight/style.
TEST(WebFontSegments, SyntheticBoldAndItalicFollowTheFaceDescriptors) {
  RefPtr<FontData> data = loadTestFont("geist-latin.woff");
  ASSERT_TRUE(data);
  SegmentProvider provider;
  FontDescription desc;
  desc.families = {String("Split")};
  desc.computedSize = 16;
  desc.weight = 700;
  desc.style = FontStyle::Italic;
  auto primary = [&](float weightMax, bool italicCapable) {
    provider.segments = {loadedSegment(data, {})};
    provider.segments[0].faceStyle = WebFontSegment::FaceStyle{weightMax, italicCapable};
    FontDescription d = desc;
    d.computedSize += weightMax / 1000 + (italicCapable ? 1 : 0);  // distinct FontList cache keys
    return FontCache::instance().fontList(d, &provider);
  };
  RefPtr<FontList> regular = primary(400, false);
  EXPECT_TRUE(regular->primaryFont().syntheticBold());     // `font-weight: normal` face asked for 700
  EXPECT_TRUE(regular->primaryFont().syntheticItalic());   // `font-style: normal` face asked for italic
  RefPtr<FontList> declared700 = primary(700, true);
  EXPECT_FALSE(declared700->primaryFont().syntheticBold());  // declared 700: the file already is the bold face
  EXPECT_FALSE(declared700->primaryFont().syntheticItalic());
  RefPtr<FontList> variable = primary(900, false);           // `font-weight: 100 900`
  EXPECT_FALSE(variable->primaryFont().syntheticBold());
  EXPECT_TRUE(variable->primaryFont().syntheticItalic());
}

// Item 8: ascent / descent / line-gap overrides are fractions of the size-adjusted size.
TEST(WebFontSegments, OverrideFractionsApplyToTheSizeAdjustedSize) {
  RefPtr<FontData> data = loadTestFont("geist-latin.woff");
  ASSERT_TRUE(data);
  MetricsOverride o;
  o.sizeAdjust = 1.5f;
  o.ascent = 0.5f;
  o.descent = 0.2f;
  o.lineGap = 0.1f;
  RefPtr<Font> font = FontCache::instance().font(data, 20, FontSynthesis(), o);
  EXPECT_EQ(font->metrics().ascent, 15.f);   // 0.5 * 20 * 1.5
  EXPECT_EQ(font->metrics().descent, 6.f);   // 0.2 * 20 * 1.5
  EXPECT_EQ(font->metrics().lineGap, 3.f);   // 0.1 * 20 * 1.5
  EXPECT_EQ(font->metrics().lineSpacing, 24.f);
  o.sizeAdjust = 1;
  EXPECT_EQ(FontCache::instance().font(data, 20, FontSynthesis(), o)->metrics().ascent, 10.f);
}
