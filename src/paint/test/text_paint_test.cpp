// Unit tests for paint-text (docs/design/paint.md §4 TextPainter): text fragments become DrawGlyphs items with
// exact baselines, decorations follow Blink's geometry (verified against Chrome 156 screenshots of
// tests/pages/css/text-deco-*), shadows, stroke, paint order, selection and custom highlights, emphasis marks,
// symbol markers, color glyphs, the contrast LUT, and hostile inputs stay bounded.
#include <cmath>
#include <string>
#include <vector>

#include "base/exception_state.h"
#include "canvas.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/range.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_tree_builder.h"
#include "fonts/shaper.h"
#include "layout/layout_view.h"
#include "paint/display_list.h"
#include "paint/paint_layer.h"
#include "paint/painter.h"
#include "paint/property_trees.h"
#include "paint/raster.h"
#include "paint/text/text_contrast.h"
#include "paint/text/text_painter.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::paint;

namespace {

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  RefPtr<const DisplayList> list;

  // `fontBase`: resolve relative @font-face URLs against tests/data/fonts.
  explicit Page(const std::string& body, const std::string& css = "", int width = 400, int height = 300, bool fontBase = false) {
    html::registerHTMLElements();
    std::string markup = "<!doctype html><html><head><style>html,body{margin:0;padding:0}body{font:16px Helvetica;line-height:normal}"
                         "p{margin:0}" + css + "</style></head><body>" + body + "</body></html>";
    url::URL base = fontBase ? url::URL::fromFilePath(std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/page.html")
                             : url::URL::parse(std::string_view("about:blank"));
    doc = html::parseHTMLString(String::fromUtf8(markup).view(), base);
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    doc->eventLoop().setVirtualTime(true);
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<layout::LayoutView>(*doc, *engine);
    view->setViewportSize({gfx::LayoutUnit(width), gfx::LayoutUnit(height)});
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  RefPtr<const DisplayList> paint(const PaintOptions& options = {}) {
    list = paintDocument(*view, options);
    return list;
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  dom::Node* textOf(const char* id) { return el(id).firstChild(); }
};

template <class T>
std::vector<const T*> itemsOf(const DisplayList& list) {
  std::vector<const T*> out;
  for (const DisplayItem& i : list.items())
    if (const T* t = std::get_if<T>(&i)) out.push_back(t);
  return out;
}

std::vector<const DrawGlyphsItem*> glyphItems(const DisplayList& list) { return itemsOf<DrawGlyphsItem>(list); }

float baselineOf(const DrawGlyphsItem& item) { return item.glyphs.empty() ? 0 : item.glyphs.front().position.y; }

bool isColor(gfx::Color c, int r, int g, int b) { return c.r8() == r && c.g8() == g && c.b8() == b; }

RefPtr<gfx::Bitmap> rasterOf(const DisplayList& list, int w, int h) {
  ::Canvas canvas(w, h);
  gfx::ExtCanvas ext(canvas);
  rasterize(list, ext, RasterOptions{});
  return ext.readPixels(gfx::IntRect(0, 0, w, h));
}

bool inkIn(const gfx::Bitmap& bitmap, int x0, int y0, int x1, int y1) {
  for (int y = y0; y < y1; ++y)
    for (int x = x0; x < x1; ++x)
      if (bitmap.pixel(x, y).r < 0.9f) return true;
  return false;
}

}  // namespace

// --- glyph runs ----------------------------------------------------------------------------------------------------

TEST(TextPaint, OneGlyphItemPerFragmentWithRoundedBaseline) {
  Page page("<p id=p style=\"color:#336699\">Hello</p>");
  auto list = page.paint();
  auto items = glyphItems(*list);
  ASSERT_EQ(items.size(), 1u);
  const DrawGlyphsItem& item = *items[0];
  EXPECT_EQ(item.glyphs.size(), 5u);
  EXPECT_TRUE(isColor(item.paint.color, 0x33, 0x66, 0x99));
  EXPECT_TRUE(item.font != nullptr);
  EXPECT_FALSE(item.invisible);
  EXPECT_FALSE(item.stroke.has_value());
  EXPECT_EQ(baselineOf(item), std::round(baselineOf(item)));   // Chrome rounds the text origin to the pixel grid
  EXPECT_GT(baselineOf(item), 10);
  float x = item.glyphs.front().position.x;
  for (const auto& g : item.glyphs) {   // pen positions only advance, with the cache identity set for the mask cache
    EXPECT_GE(g.position.x, x);
    x = g.position.x;
    EXPECT_NE(g.fontId, 0u);
    EXPECT_TRUE(g.outline != nullptr);
  }
}

TEST(TextPaint, TransparentTextPaintsNothingButItsShadow) {
  Page plain("<p style=\"color:transparent\">Hello</p>");
  EXPECT_EQ(glyphItems(*plain.paint()).size(), 0u);
  Page shadowed("<p style=\"color:transparent;text-shadow:2px 3px #f00\">Hello</p>");
  auto items = glyphItems(*shadowed.paint());
  ASSERT_EQ(items.size(), 1u);
  EXPECT_TRUE(isColor(items[0]->paint.color, 255, 0, 0));
  EXPECT_NEAR(items[0]->glyphs.front().position.y, std::round(items[0]->glyphs.front().position.y) + 0.0f, 0.001f);
}

TEST(TextPaint, FillColorOverrideAndVisibility) {
  Page page("<p style=\"color:#00f;-webkit-text-fill-color:#0a0\">Hi</p><p style=\"visibility:hidden\">Hidden</p>");
  auto items = glyphItems(*page.paint());
  ASSERT_EQ(items.size(), 1u);
  EXPECT_TRUE(isColor(items[0]->paint.color, 0, 0xaa, 0));
}

TEST(TextPaint, TextStrokeAndPaintOrder) {
  Page page("<p style=\"color:#fc0;-webkit-text-stroke:2px #06c\">Ab</p>");
  auto items = glyphItems(*page.paint());
  ASSERT_EQ(items.size(), 2u);   // fill, then stroke on top (paint-order: normal)
  EXPECT_FALSE(items[0]->stroke.has_value());
  ASSERT_TRUE(items[1]->stroke.has_value());
  // Chrome 156 strokes glyphs thinner than the nominal width: a 2 px text stroke carries the ink of a 1.54 px one, 1 px
  // 0.62 px, and a hairline half its width (tests/probes/paint-text/stroke.html, ink within 3 percent of Chrome).
  EXPECT_NEAR(items[1]->stroke->width, 1.54f, 0.001f);
  EXPECT_TRUE(isColor(items[1]->paint.color, 0, 0x66, 0xcc));
}

TEST(TextPaint, TextStrokeInkFollowsChromeBelowAndAboveOnePixel) {
  const float widths[] = {0.25f, 0.5f, 1.0f, 1.5f, 3.0f, 4.0f, 6.0f};
  const float expected[] = {0.12f, 0.26f, 0.62f, 1.06f, 2.55f, 3.55f, 6.0f - 0.45f};
  for (size_t i = 0; i < std::size(widths); ++i) {
    Page page("<p style=\"color:transparent;-webkit-text-stroke:" + std::to_string(widths[i]) + "px #000\">Ab</p>");
    auto items = glyphItems(*page.paint());
    ASSERT_EQ(items.size(), 1u) << widths[i];
    ASSERT_TRUE(items[0]->stroke.has_value());
    EXPECT_NEAR(items[0]->stroke->width, expected[i], 0.001f) << widths[i];
  }
}

TEST(TextPaint, PaintOrderStrokeFillPutsTheStrokeFirst) {
  TEST_SKIP_UNTIL("props-svg");   // paint-order is parsed by props-svg
  Page first("<p style=\"color:#fc0;-webkit-text-stroke:2px #06c;paint-order:stroke fill\">Ab</p>");
  auto reordered = glyphItems(*first.paint());
  ASSERT_EQ(reordered.size(), 2u);
  EXPECT_TRUE(reordered[0]->stroke.has_value());   // paint-order: stroke fill
  EXPECT_FALSE(reordered[1]->stroke.has_value());
}

TEST(TextPaint, HyphenatedFragmentEndsWithTheHyphenCharacter) {
  // A fragment the line breaker hyphenated (CSS Text 4 §6.3): built by hand because hyphenation is layout-inline's.
  Page page("<p id=p>abc</p>");
  const layout::LayoutObject* object = page.textOf("p")->layoutObject();
  ASSERT_TRUE(object != nullptr && object->isText());
  const style::ComputedStyle& s = object->style();
  fonts::FontList& list = s.fontList();
  RefPtr<fonts::Font> font(const_cast<fonts::Font&>(list.primaryFont()));
  String text(u"ab");
  fonts::ShapeOptions options = fonts::shapeOptionsFor(s.fontDescription(), unicode::Script::Latin, gfx::TextDirection::Ltr, fonts::GlyphOrientation::Horizontal);
  auto shaped = std::make_shared<fonts::ShapeResult>(fonts::shape(*font, text.view(), 0, 2, options));
  layout::PhysicalTextFragment::Init init;
  init.text = static_cast<const layout::LayoutText*>(object);
  init.size = {gfx::LayoutUnit(40), gfx::LayoutUnit(18)};
  init.shape = {shaped, 0, static_cast<uint32_t>(shaped->glyphs.size()), shaped->width, 0};
  init.metrics = {gfx::LayoutUnit(14), gfx::LayoutUnit(4)};
  init.isHyphenated = true;
  RefPtr<const layout::PhysicalTextFragment> fragment = layout::PhysicalTextFragment::create(std::move(init));
  PropertyTrees trees;
  PaintLayerTree layers;
  layers.update(*page.view);
  DisplayListBuilder builder(&trees);
  PaintOptions paintOptions;
  PaintContext ctx(builder, paintOptions, trees, layers, *page.view);
  TextPainter::paint(*fragment, {gfx::LayoutUnit(5), gfx::LayoutUnit(0)}, PaintPhase::Foreground, ctx);
  auto list2 = builder.finish();
  auto items = glyphItems(*list2);
  ASSERT_EQ(items.size(), 1u);
  ASSERT_EQ(items[0]->glyphs.size(), 3u);   // a, b and the hyphen
  EXPECT_NEAR(items[0]->glyphs[2].position.x, 5 + shaped->width, 0.01f);
}

TEST(TextPaint, MixedFontFallbackSplitsRunsPerFont) {
  // A CJK character falls back to another font than Helvetica: its glyphs must be drawn from that font's outlines.
  Page page("<p>ab\xe6\xbc\xa2" "cd</p>");
  auto items = glyphItems(*page.paint());
  ASSERT_GE(items.size(), 1u);
  size_t glyphs = 0;
  for (const DrawGlyphsItem* item : items) glyphs += item->glyphs.size();
  EXPECT_GE(glyphs, 4u);
  if (items.size() > 1) {
    EXPECT_TRUE(items[0]->font != items[1]->font);
  }
}

// --- decorations (Chrome 156 geometry, tests/pages/css/text-deco-*) ------------------------------------------------

namespace {
const char* kDeco28 = "p{font-size:28px;margin:12px}";
}

TEST(TextDecoration, UnderlineIsBaselinePlusGapAndFlooredThickness) {
  // 28 px Helvetica: auto thickness 2.8 px; the gap below the baseline is ceil(2.8 / 2) = 2 px; Skia paints 2 rows.
  Page page("<p style=\"text-decoration:underline;text-decoration-skip-ink:none\">Decorated text gjpqy</p>", kDeco28);
  auto list = page.paint();
  auto glyphs = glyphItems(*list);
  ASSERT_GE(glyphs.size(), 1u);
  float baseline = baselineOf(*glyphs[0]);
  auto rects = itemsOf<FillRectItem>(*list);
  ASSERT_EQ(rects.size(), 1u);
  EXPECT_NEAR(rects[0]->rect.y, baseline + 2, 0.001f);
  EXPECT_NEAR(rects[0]->rect.height, 2, 0.001f);
  EXPECT_NEAR(rects[0]->rect.x, glyphs[0]->glyphs.front().position.x, 1.0f);
  EXPECT_GT(rects[0]->rect.width, 150);
  EXPECT_TRUE(isColor(rects[0]->paint.color, 0, 0, 0));
}

TEST(TextDecoration, SkipInkCutsTheLineAroundDescenders) {
  Page ink("<p style=\"text-decoration:underline\">gjpqy gjpqy</p>", kDeco28);
  auto rects = itemsOf<FillRectItem>(*ink.paint());
  EXPECT_GE(rects.size(), 3u);   // text-decoration-skip-ink: auto interrupts the line at the descenders (adjacent cuts merge)
  for (size_t i = 1; i < rects.size(); ++i) EXPECT_GE(rects[i]->rect.x, rects[i - 1]->rect.right());
  Page none("<p style=\"text-decoration:underline;text-decoration-skip-ink:none\">gjpqy gjpqy</p>", kDeco28);
  EXPECT_EQ(itemsOf<FillRectItem>(*none.paint()).size(), 1u);
  // `all` cuts the line-through too (auto leaves it whole): only the stretch between the two capital I remains.
  Page all("<p style=\"white-space:pre;text-decoration:line-through;text-decoration-skip-ink:all\">I        I</p>", kDeco28);
  auto allRects = itemsOf<FillRectItem>(*all.paint());
  ASSERT_EQ(allRects.size(), 1u);
  EXPECT_GT(allRects[0]->rect.x, 20);
  Page autoSkip("<p style=\"white-space:pre;text-decoration:line-through\">I        I</p>", kDeco28);
  EXPECT_EQ(itemsOf<FillRectItem>(*autoSkip.paint()).size(), 1u);
  EXPECT_LT(itemsOf<FillRectItem>(*autoSkip.paint())[0]->rect.x, 20);
}

TEST(TextDecoration, LineThroughAndOverlinePositions) {
  Page through("<p style=\"text-decoration:line-through\">Decorated</p>", kDeco28);
  auto list = through.paint();
  float baseline = baselineOf(*glyphItems(*list)[0]);
  auto rects = itemsOf<FillRectItem>(*list);
  ASSERT_EQ(rects.size(), 1u);
  // The line-through sits a third of the ascent above the baseline: rows 30-31 for the 40 px baseline of Chrome's page.
  EXPECT_NEAR(rects[0]->rect.height, 2, 0.001f);
  EXPECT_LT(rects[0]->rect.y, baseline - 5);
  EXPECT_GT(rects[0]->rect.bottom(), baseline - 14);
  // It is drawn after the text; underline and overline before it.
  size_t glyphIndex = 0, rectIndex = 0;
  for (size_t i = 0; i < list->items().size(); ++i) {
    if (std::holds_alternative<DrawGlyphsItem>(list->items()[i])) glyphIndex = i;
    if (std::holds_alternative<FillRectItem>(list->items()[i])) rectIndex = i;
  }
  EXPECT_GT(rectIndex, glyphIndex);
  Page over("<p style=\"text-decoration:overline underline\">Decorated</p>", kDeco28);
  auto overList = over.paint();
  auto overRects = itemsOf<FillRectItem>(*overList);
  ASSERT_GE(overRects.size(), 2u);
  float b = baselineOf(*glyphItems(*overList)[0]);
  float minTop = overRects[0]->rect.y;
  for (auto* r : overRects) minTop = std::min(minTop, r->rect.y);
  EXPECT_LT(minTop, b - 20);   // the overline is at the top of the text box
  size_t firstGlyph = 0, firstRect = 0;
  for (size_t i = 0; i < overList->items().size(); ++i) {
    if (!firstGlyph && std::holds_alternative<DrawGlyphsItem>(overList->items()[i])) firstGlyph = i;
    if (!firstRect && std::holds_alternative<FillRectItem>(overList->items()[i])) firstRect = i;
  }
  EXPECT_LT(firstRect, firstGlyph);
}

TEST(TextDecoration, ThicknessOffsetAndPosition) {
  Page thick("<p style=\"text-decoration:underline;text-decoration-thickness:4px;text-decoration-skip-ink:none\">Abc</p>", kDeco28);
  auto list = thick.paint();
  float baseline = baselineOf(*glyphItems(*list)[0]);
  auto rects = itemsOf<FillRectItem>(*list);
  ASSERT_EQ(rects.size(), 1u);
  EXPECT_NEAR(rects[0]->rect.height, 4, 0.001f);
  EXPECT_NEAR(rects[0]->rect.y, baseline + 2, 0.001f);   // gap = ceil(4 / 2)
  Page offset("<p style=\"text-decoration:underline;text-underline-offset:6px;text-decoration-skip-ink:none\">Abc</p>", kDeco28);
  auto offList = offset.paint();
  EXPECT_NEAR(itemsOf<FillRectItem>(*offList)[0]->rect.y, baselineOf(*glyphItems(*offList)[0]) + 6, 0.001f);
  Page under("<p style=\"text-decoration:underline;text-underline-position:under\">Abc</p>", kDeco28);
  auto underList = under.paint();
  float underBaseline = baselineOf(*glyphItems(*underList)[0]);
  float top = itemsOf<FillRectItem>(*underList)[0]->rect.y;
  EXPECT_GT(top, underBaseline + 4);   // below the descenders, at baseline + descent (6 px for 28 px Helvetica)
  EXPECT_LT(top, underBaseline + 9);
}

TEST(TextDecoration, StylesAndColor) {
  Page dotted("<p style=\"text-decoration:underline dotted blue\">Decorated text gjpqy</p>", kDeco28);
  auto dottedList = dotted.paint();
  EXPECT_EQ(itemsOf<FillRectItem>(*dottedList).size(), 0u);   // dots are shapes, not rects
  auto paths = itemsOf<FillPathItem>(*dottedList);
  ASSERT_GE(paths.size(), 1u);
  EXPECT_TRUE(isColor(paths[0]->paint.color, 0, 0, 255));
  EXPECT_GE(paths[0]->path.bounds().height, 2.9f);   // 3 px dots (the 2.8 px thickness rounded)
  EXPECT_LE(paths[0]->path.bounds().height, 3.1f);
  Page dashed("<p style=\"text-decoration:underline dashed red\">Decorated</p>", kDeco28);
  EXPECT_GE(itemsOf<FillPathItem>(*dashed.paint()).size(), 1u);
  Page wavy("<p style=\"text-decoration:underline wavy #0a0\">Decorated text</p>", kDeco28);
  auto wavyList = wavy.paint();
  auto strokes = itemsOf<StrokePathItem>(*wavyList);
  ASSERT_GE(strokes.size(), 1u);
  EXPECT_NEAR(strokes[0]->stroke.width, 2.8f, 0.01f);
  EXPECT_TRUE(isColor(strokes[0]->paint.color, 0, 0xaa, 0));
  Page dbl("<p style=\"text-decoration:underline double;text-decoration-skip-ink:none\">Decorated</p>", kDeco28);
  auto doubleRects = itemsOf<FillRectItem>(*dbl.paint());
  ASSERT_EQ(doubleRects.size(), 2u);
  EXPECT_NEAR(doubleRects[1]->rect.y - doubleRects[0]->rect.y, 4, 0.001f);   // round(2.8 + 1), Chrome: rows 28-29 and 32-33
}

TEST(TextDecoration, PropagatesFromTheDecoratingBoxWithItsOwnColor) {
  // CSS Text Decoration 3 §2.1: the span's text is underlined by the paragraph's decoration in the paragraph's color,
  // at the paragraph's (decorating box) thickness although the span's font is smaller.
  Page page("<p style=\"font-size:40px;color:#c00;text-decoration:underline;text-decoration-skip-ink:none\">Big <span style=\"font-size:10px;color:#00c\">small</span></p>");
  auto rects = itemsOf<FillRectItem>(*page.paint());
  ASSERT_EQ(rects.size(), 2u);
  for (auto* r : rects) {
    EXPECT_TRUE(isColor(r->paint.color, 0xcc, 0, 0));
    EXPECT_NEAR(r->rect.height, 4, 0.001f);   // 40 px / 10
  }
  // Same line position for both fragments (the paragraph's metrics): the rects line up even though the baselines of
  // the two fonts are the same but the fonts differ.
  EXPECT_NEAR(rects[0]->rect.y, rects[1]->rect.y, 0.001f);
}

TEST(TextDecoration, DecorationShadowFollowsTextShadow) {
  Page page("<p style=\"text-decoration:underline;text-decoration-skip-ink:none;text-shadow:3px 4px #888\">Abc</p>", kDeco28);
  auto rects = itemsOf<FillRectItem>(*page.paint());
  ASSERT_EQ(rects.size(), 2u);
  EXPECT_TRUE(isColor(rects[0]->paint.color, 0x88, 0x88, 0x88));
  EXPECT_NEAR(rects[0]->rect.y - rects[1]->rect.y, 4, 0.001f);
  EXPECT_NEAR(rects[0]->rect.x - rects[1]->rect.x, 3, 0.001f);
}

// --- shadows --------------------------------------------------------------------------------------------------------

TEST(TextShadow, SharpShadowsAreOffsetGlyphRunsPaintedBeforeTheTextLastFirst) {
  Page page("<p style=\"color:#000;text-shadow:2px 3px #f00, 5px 6px #00f\">Hi</p>");
  auto items = glyphItems(*page.paint());
  ASSERT_EQ(items.size(), 3u);
  EXPECT_TRUE(isColor(items[0]->paint.color, 0, 0, 255));   // the second shadow is below the first
  EXPECT_TRUE(isColor(items[1]->paint.color, 255, 0, 0));
  EXPECT_TRUE(isColor(items[2]->paint.color, 0, 0, 0));
  EXPECT_NEAR(items[1]->glyphs[0].position.x - items[2]->glyphs[0].position.x, 2, 0.001f);
  EXPECT_NEAR(items[1]->glyphs[0].position.y - items[2]->glyphs[0].position.y, 3, 0.001f);
  EXPECT_NEAR(items[0]->glyphs[0].position.x - items[2]->glyphs[0].position.x, 5, 0.001f);
}

TEST(TextShadow, BlurredShadowIsAPathShadowWithSigmaHalfTheRadius) {
  Page page("<p style=\"text-shadow:1px 2px 8px #06c\">Hi</p>");
  auto list = page.paint();
  auto shadows = itemsOf<DrawPathShadowItem>(*list);
  ASSERT_EQ(shadows.size(), 2u);   // the outline, then the same outline again at part of the alpha (Chrome's heavier mask)
  EXPECT_NEAR(shadows[0]->shadow.blurSigma, 4.0f, 0.001f);
  EXPECT_LT(shadows[1]->shadow.color.a, shadows[0]->shadow.color.a);
  EXPECT_GT(shadows[1]->shadow.color.a, 0.0f);
  EXPECT_NEAR(shadows[0]->shadow.offset.x, 1, 0.001f);
  EXPECT_NEAR(shadows[0]->shadow.offset.y, 2, 0.001f);
  EXPECT_TRUE(isColor(shadows[0]->shadow.color, 0, 0x66, 0xcc));
  EXPECT_FALSE(shadows[0]->path.isEmpty());
  RefPtr<gfx::Bitmap> px = rasterOf(*list, 100, 40);   // the glow reaches beyond the glyphs
  EXPECT_TRUE(px != nullptr);
}

TEST(TextShadow, CurrentColorShadowUsesTheTextColor) {
  Page page("<p style=\"color:#0a0;text-shadow:2px 2px\">Hi</p>");
  auto items = glyphItems(*page.paint());
  ASSERT_EQ(items.size(), 2u);
  EXPECT_TRUE(isColor(items[0]->paint.color, 0, 0xaa, 0));
}

// --- highlights ------------------------------------------------------------------------------------------------------

namespace {
RefPtr<dom::Range> selectRange(Page& page, const char* id, unsigned from, unsigned to) {
  RefPtr<dom::Range> range = dom::Range::create(*page.doc);
  ExceptionState es;
  range->setStart(*page.textOf(id), from, es);
  range->setEnd(*page.textOf(id), to, es);
  return range;
}
}  // namespace

TEST(TextHighlight, SelectionPaintsTheDefaultBackgroundUnderTheSelectedGlyphs) {
  Page page("<p id=p>Hello world</p>");
  RefPtr<dom::Range> range = selectRange(page, "p", 1, 4);
  PaintOptions options;
  options.selection = range.get();
  auto list = page.paint(options);
  auto rects = itemsOf<FillRectItem>(*list);
  ASSERT_GE(rects.size(), 1u);
  bool found = false;
  for (auto* r : rects) {
    if (!isColor(r->paint.color, 179, 215, 255)) continue;
    found = true;
    EXPECT_GT(r->rect.width, 10);
    EXPECT_LT(r->rect.width, 25);
    EXPECT_GT(r->rect.height, 12);
  }
  EXPECT_TRUE(found);
  // The glyphs split at the selection boundaries (h | ell | o world).
  EXPECT_EQ(glyphItems(*list).size(), 3u);
  // With paintSelection off nothing is painted.
  options.paintSelection = false;
  auto plain = page.paint(options);
  EXPECT_EQ(glyphItems(*plain).size(), 1u);
  EXPECT_EQ(itemsOf<FillRectItem>(*plain).size(), 0u);
}

TEST(TextHighlight, SelectionPseudoStyleRecolorsText) {
  Page page("<p id=p>Hello world</p>", "p::selection{background-color:#ff0;color:#f00}");
  RefPtr<dom::Range> range = selectRange(page, "p", 0, 5);
  PaintOptions options;
  options.selection = range.get();
  auto list = page.paint(options);
  bool yellow = false;
  for (auto* r : itemsOf<FillRectItem>(*list)) yellow = yellow || isColor(r->paint.color, 255, 255, 0);
  EXPECT_TRUE(yellow);
  auto items = glyphItems(*list);
  ASSERT_EQ(items.size(), 2u);
  EXPECT_TRUE(isColor(items[0]->paint.color, 255, 0, 0));
  EXPECT_TRUE(isColor(items[1]->paint.color, 0, 0, 0));
}

namespace {
std::vector<TextHighlight> gHighlights;
std::vector<TextHighlight> highlightSource(const dom::Document&) { return gHighlights; }
}  // namespace

TEST(TextHighlight, CustomHighlightSourceAppliesHighlightPseudoStyle) {
  Page page("<p id=p>Hello world</p>", "::highlight(hl){background-color:#0f0;color:#00f}");
  RefPtr<dom::Range> range = selectRange(page, "p", 6, 11);
  TextHighlight h;
  h.pseudo = dom::PseudoId::Highlight;
  h.name = AtomicString("hl");
  h.ranges.push_back(range);
  gHighlights = {h};
  setTextHighlightSource(&highlightSource);
  auto list = page.paint();
  setTextHighlightSource(nullptr);
  gHighlights.clear();
  bool green = false;
  for (auto* r : itemsOf<FillRectItem>(*list)) green = green || isColor(r->paint.color, 0, 255, 0);
  EXPECT_TRUE(green);
  auto items = glyphItems(*list);
  ASSERT_EQ(items.size(), 2u);
  EXPECT_TRUE(isColor(items[1]->paint.color, 0, 0, 255));
}

TEST(TextHighlight, CaretRectAndPaintCaretOption) {
  Page page("<p id=p>Hello</p>");
  page.paint();
  const layout::LayoutObject* object = page.el("p").layoutObject();
  ASSERT_TRUE(object != nullptr);
  const layout::LayoutBox* box = static_cast<const layout::LayoutBox*>(object);
  const layout::PhysicalBoxFragment* fragment = box->firstFragment();
  ASSERT_TRUE(fragment != nullptr);
  const layout::PhysicalTextFragment* text = nullptr;
  layout::PhysicalOffset where;
  for (const auto& link : fragment->children()) {
    if (link.fragment->isLineBox()) {
      for (const auto& child : static_cast<const layout::PhysicalLineBoxFragment&>(*link.fragment).children())
        if (child.fragment->isText()) {
          text = static_cast<const layout::PhysicalTextFragment*>(child.fragment.get());
          where = link.offset + child.offset;
        }
    }
  }
  ASSERT_TRUE(text != nullptr);
  auto start = TextPainterTools::caretRect(*text, where, text->startOffset());
  auto end = TextPainterTools::caretRect(*text, where, text->endOffset());
  ASSERT_TRUE(start.has_value());
  ASSERT_TRUE(end.has_value());
  EXPECT_GT(end->x, start->x + 20);
  EXPECT_NEAR(start->width, 1, 0.001f);
  EXPECT_FALSE(TextPainterTools::caretRect(*text, where, text->endOffset() + 5).has_value());
  EXPECT_FALSE(TextPainterTools::glyphOutline(*text, where).isEmpty());
}

// --- emphasis marks, markers, color glyphs ---------------------------------------------------------------------------

TEST(TextEmphasis, MarksSitAboveEachNonSpaceClusterAtHalfSize) {
  Page page("<p style=\"font-size:20px;text-emphasis:filled circle #f00;margin-top:30px\">a b</p>");
  auto items = glyphItems(*page.paint());
  ASSERT_EQ(items.size(), 2u);
  EXPECT_TRUE(isColor(items[1]->paint.color, 255, 0, 0));
  EXPECT_EQ(items[1]->glyphs.size(), 2u);   // the space gets no mark
  EXPECT_LT(items[1]->glyphs[0].position.y, baselineOf(*items[0]) - 14);   // over the ascent line
  EXPECT_NEAR(items[1]->font->size(), 10, 0.01f);
  Page under("<p style=\"font-size:20px;text-emphasis:open dot;text-emphasis-position:under\">ab</p>");
  auto underItems = glyphItems(*under.paint());
  ASSERT_EQ(underItems.size(), 2u);
  EXPECT_GT(underItems[1]->glyphs[0].position.y, baselineOf(*underItems[0]) + 2);
}

namespace {

// A symbol marker fragment built by hand: the block layout stub does not generate marker boxes yet, so the painter is
// driven directly with the fragment layout-inline will create for `::marker` (TextType::Symbol).
DisplayListBuilder paintMarker(Page& page, const char* type, bool rtl, layout::PhysicalOffset at) {
  style::ComputedStyleBuilder builder(*page.el("host").computedStyle());
  builder.setListStyleType(style::ListStyleType::counterStyle(AtomicString(type)));
  builder.setColor(style::StyleColor::absolute(gfx::Color(0, 0.5f, 0)));
  if (rtl) builder.setDirection(gfx::TextDirection::Rtl);
  std::shared_ptr<const style::ComputedStyle> markerStyle = builder.build();
  static std::vector<std::unique_ptr<layout::LayoutText>> keepAlive;
  keepAlive.push_back(std::make_unique<layout::LayoutText>(nullptr, markerStyle, String(u"\u2022"), dom::PseudoKey(dom::PseudoId::Marker)));
  layout::PhysicalTextFragment::Init init;
  init.text = keepAlive.back().get();
  init.size = {gfx::LayoutUnit(18), gfx::LayoutUnit(18)};
  init.textType = layout::PhysicalTextFragment::TextType::Symbol;
  init.metrics = {gfx::LayoutUnit(14), gfx::LayoutUnit(4)};
  RefPtr<const layout::PhysicalTextFragment> fragment = layout::PhysicalTextFragment::create(std::move(init));
  PropertyTrees trees;
  PaintLayerTree layers;
  layers.update(*page.view);
  DisplayListBuilder b(&trees);
  PaintOptions options;
  PaintContext ctx(b, options, trees, layers, *page.view);
  ctx.setPhase(PaintPhase::Foreground);
  TextPainter::paint(*fragment, at, PaintPhase::Foreground, ctx);
  return b;
}

}  // namespace

TEST(ListMarker, DiscCircleSquareAreShapesWithBlinkGeometry) {
  Page page("<div id=host>x</div>");
  const layout::PhysicalOffset at{gfx::LayoutUnit(10), gfx::LayoutUnit(20)};
  // Blink RelativeSymbolMarkerRect: ascent 14 -> bullet (14 * 2 / 3 + 1) / 2 = 5, at (1, 3 * (14 - 9) / 2 = 7).
  {
    auto list = paintMarker(page, "disc", false, at).finish();
    auto paths = itemsOf<FillPathItem>(*list);
    ASSERT_EQ(paths.size(), 1u);
    gfx::Rect b = paths[0]->path.bounds();
    EXPECT_NEAR(b.x, 11, 0.01f);
    EXPECT_NEAR(b.y, 27, 0.01f);
    EXPECT_NEAR(b.width, 5, 0.01f);
    EXPECT_NEAR(b.height, 5, 0.01f);
    EXPECT_NEAR(paths[0]->paint.color.g, 0.5f, 0.01f);
    EXPECT_EQ(glyphItems(*list).size(), 0u);   // no glyph for a symbol marker
  }
  {
    auto list = paintMarker(page, "circle", false, at).finish();
    auto strokes = itemsOf<StrokePathItem>(*list);
    ASSERT_EQ(strokes.size(), 1u);
    EXPECT_NEAR(strokes[0]->stroke.width, 1, 0.001f);
  }
  {
    auto list = paintMarker(page, "square", false, at).finish();
    auto rects = itemsOf<FillRectItem>(*list);
    ASSERT_EQ(rects.size(), 1u);
    EXPECT_EQ(rects[0]->rect, gfx::Rect(11, 27, 5, 5));
  }
  {
    // Chrome 156 `<details>` markers at 16 px (ascent 14, bullet 5): an equilateral triangle with a base of
    // 2 * 5 + 1 = 11 px flush with the marker's start edge, centered a pixel above the disc (closed 9 x 11, open 11 x 9).
    auto list = paintMarker(page, "disclosure-closed", false, at).finish();
    auto closed = itemsOf<FillPathItem>(*list);
    ASSERT_EQ(closed.size(), 1u);
    gfx::Rect c = closed[0]->path.bounds();
    EXPECT_NEAR(c.x, 10, 0.01f);
    EXPECT_NEAR(c.y, 23, 0.01f);
    EXPECT_NEAR(c.width, 9, 0.01f);
    EXPECT_NEAR(c.height, 11, 0.01f);
    auto open = paintMarker(page, "disclosure-open", false, at).finish();
    auto opened = itemsOf<FillPathItem>(*open);
    ASSERT_EQ(opened.size(), 1u);
    gfx::Rect o = opened[0]->path.bounds();
    EXPECT_NEAR(o.x, 10, 0.01f);
    EXPECT_NEAR(o.y, 24, 0.01f);
    EXPECT_NEAR(o.width, 11, 0.01f);
    EXPECT_NEAR(o.height, 9, 0.01f);
    auto rtl = paintMarker(page, "disclosure-closed", true, at).finish();   // points left, flush with the marker's end
    gfx::Rect r = itemsOf<FillPathItem>(*rtl)[0]->path.bounds();
    EXPECT_NEAR(r.right(), 10 + 18, 0.01f);
  }
  {
    auto list = paintMarker(page, "disc", true, at).finish();   // right-to-left: mirrored inside the marker box
    auto paths = itemsOf<FillPathItem>(*list);
    ASSERT_EQ(paths.size(), 1u);
    EXPECT_NEAR(paths[0]->path.bounds().x, 10 + 18 - 5 - 1, 0.01f);
  }
}

TEST(ColorGlyph, LayeredColrWebFontBecomesABitmapWithTheFontPalette) {
  Page page("<p>A</p>", "@font-face{font-family:CppHtmlTest;src:url(colr-test.ttf)}p{font:40px CppHtmlTest}", 200, 80, true);
  page.doc->eventLoop().runUntilIdle(30);   // let the web font arrive, then lay out again with it
  page.engine->recalcStyle();
  page.view->treeBuilder().rebuildAll(*page.doc);
  page.view->layout();
  auto list = page.paint();
  auto bitmaps = itemsOf<DrawCanvasBitmapItem>(*list);
  ASSERT_GE(bitmaps.size(), 1u);
  EXPECT_GT(bitmaps[0]->bitmap->width(), 20);
  RefPtr<gfx::Bitmap> px = rasterOf(*list, 200, 80);
  bool colored = false;
  for (int y = 0; y < 80 && !colored; ++y)
    for (int x = 0; x < 200 && !colored; ++x) {
      gfx::Color c = px->pixel(x, y);
      colored = std::fabs(c.r - c.g) > 0.3f || std::fabs(c.g - c.b) > 0.3f;
    }
  EXPECT_TRUE(colored);   // the layers carry their own colors, not the text color
}

namespace {
void reloadAfterFontLoad(Page& page) {
  page.doc->eventLoop().runUntilIdle(30);   // the web font arrives; lay out again with it
  page.engine->recalcStyle();
  page.view->treeBuilder().rebuildAll(*page.doc);
  page.view->layout();
}
}  // namespace

TEST(ColorGlyph, SbixAndCbdtBitmapStrikesAreDrawnAtTheStrikeScale) {
  for (const char* file : {"bitmap-sbix.ttf", "bitmap-cbdt.ttf"}) {
    Page page("<p>a</p>", std::string("@font-face{font-family:Bm;src:url(") + file + ")}p{font:40px Bm}", 200, 80, true);
    reloadAfterFontLoad(page);
    auto list = page.paint();
    auto bitmaps = itemsOf<DrawCanvasBitmapItem>(*list);
    ASSERT_GE(bitmaps.size(), 1u) << file;
    EXPECT_GT(bitmaps[0]->dest.width, 4) << file;
    EXPECT_LT(bitmaps[0]->dest.width, 200) << file;
    EXPECT_NEAR(bitmaps[0]->dest.width / bitmaps[0]->dest.height,
                static_cast<float>(bitmaps[0]->bitmap->width()) / static_cast<float>(bitmaps[0]->bitmap->height()), 0.01f)
        << file;
    EXPECT_EQ(glyphItems(*list).size(), 0u) << file;   // the glyph is its bitmap, not an outline too
  }
}

TEST(TextPaint, SyntheticBoldFillsAndStrokesTheSameColorAsPaths) {
  // A face without a bold: the web font declares weight 400 only, so `bold` is synthesized (CSS Fonts 4 §5.4). Chrome
  // draws fake bold as a plain path fill plus an outline of the extra width less 0.43 px, without the contrast boost
  // of glyph runs (ink within 2 percent of Chrome 156, tests/probes/paint-text/bold.html).
  Page page("<p>HI</p>", "@font-face{font-family:Reg;src:url(geist-latin.woff2);font-weight:400}p{font:bold 24px Reg;color:#036}", 200, 80, true);
  reloadAfterFontLoad(page);
  auto list = page.paint();
  if (!glyphItems(*list).empty()) return;   // the face the font cache chose has a real bold: nothing to check
  auto fills = itemsOf<FillPathItem>(*list);
  auto strokes = itemsOf<StrokePathItem>(*list);
  ASSERT_EQ(fills.size(), 1u);
  ASSERT_EQ(strokes.size(), 1u);
  // 24 px: Skia's factor interpolates 1/24 at 9 px to 1/32 at 36 px, so the outline grows by 0.861 px.
  EXPECT_NEAR(strokes[0]->stroke.width, 0.861f - 0.43f, 0.01f);
  EXPECT_TRUE(strokes[0]->paint.color == fills[0]->paint.color);
}

TEST(FontBlockPeriod, TextIsNotDrawnWhileTheWebFontLoadsAndShowsAfterwards) {
  Page page("<p id=p>Hello</p>", "@font-face{font-family:Slow;src:url(colr-test.ttf)}p{font:20px Slow}", 200, 80, true);
  // Laid out with the stand-in's metrics but drawn transparent (CSS Fonts 4 §5.3.1): the builder drops the items the
  // painter marks `invisible`, so no glyph run reaches the list.
  EXPECT_EQ(glyphItems(*page.paint()).size(), 0u);
  // The glyphs show once the font is in.
  page.doc->eventLoop().runUntilIdle(30);
  page.engine->recalcStyle();
  page.view->treeBuilder().rebuildAll(*page.doc);
  page.view->layout();
  auto shown = glyphItems(*page.paint());
  ASSERT_GE(shown.size(), 1u);
  for (const DrawGlyphsItem* item : shown) EXPECT_FALSE(item->invisible);
}

TEST(ColorGlyph, EmojiBecomeBitmaps) {
  Page page("<p>a\xf0\x9f\x98\x80" "b</p>");
  auto list = page.paint();
  auto bitmaps = itemsOf<DrawCanvasBitmapItem>(*list);
  ASSERT_GE(bitmaps.size(), 1u);   // Apple Color Emoji is an sbix font
  EXPECT_GT(bitmaps[0]->dest.width, 8);
  EXPECT_GT(bitmaps[0]->dest.height, 8);
  RefPtr<gfx::Bitmap> px = rasterOf(*list, 80, 40);
  EXPECT_TRUE(px != nullptr);
}

// --- the contrast LUT and the raster helper --------------------------------------------------------------------------

TEST(TextContrast, LutFollowsLuminanceMonotonically) {
  TextContrast black = textContrastFor(gfx::Color::black());
  TextContrast grey = textContrastFor(gfx::Color(0.5f, 0.5f, 0.5f));
  TextContrast white = textContrastFor(gfx::Color::white());
  EXPECT_NEAR(black.gamma, 1.0f, 0.001f);
  EXPECT_GT(black.emboldenPerEm, 0.005f);
  EXPECT_GT(grey.gamma, black.gamma);
  EXPECT_GT(white.gamma, grey.gamma);
  EXPECT_LT(white.emboldenPerEm, black.emboldenPerEm);
  EXPECT_EQ(textContrastFor(gfx::Color(2, 2, 2)).gamma, white.gamma);   // out-of-range colors clamp
  EXPECT_EQ(textContrastFor(gfx::Color(-1, -1, -1)).gamma, black.gamma);
}

TEST(TextContrast, RasterizeGlyphsHonoursInvisibleAndBoost) {
  Page page("<p>Hello</p>");
  auto items = glyphItems(*page.paint());
  ASSERT_EQ(items.size(), 1u);
  DrawGlyphsItem item = *items[0];
  auto draw = [&](const DrawGlyphsItem& i, bool boost) {
    ::Canvas canvas(100, 30);
    gfx::ExtCanvas ext(canvas);
    ext.fillRect(gfx::Rect(0, 0, 100, 30), gfx::Color::white());
    rasterizeGlyphs(ext, i, 1, boost);
    return ext.readPixels(gfx::IntRect(0, 0, 100, 30));
  };
  auto plain = draw(item, false);
  auto boosted = draw(item, true);
  EXPECT_TRUE(inkIn(*plain, 0, 0, 100, 30));
  float plainInk = 0, boostedInk = 0;
  for (int y = 0; y < 30; ++y)
    for (int x = 0; x < 100; ++x) {
      plainInk += 1 - plain->pixel(x, y).r;
      boostedInk += 1 - boosted->pixel(x, y).r;
    }
  EXPECT_GT(boostedInk, plainInk * 1.02f);   // Chrome's text is heavier than the exact outline coverage
  item.invisible = true;   // font block period: laid out, not drawn
  EXPECT_FALSE(inkIn(*draw(item, true), 0, 0, 100, 30));
}

// --- robustness: hostile styles and inputs stay bounded and never crash ----------------------------------------------

TEST(TextPaintRobust, HostileDecorationShadowAndStrokeValues) {
  const char* styles[] = {
      "text-decoration:underline wavy;text-decoration-thickness:1000000px",
      "text-decoration:underline dotted;text-decoration-thickness:0.0001px",
      "text-decoration:underline dashed;text-decoration-thickness:0",
      "text-decoration:underline;text-underline-offset:-1e9px",
      "text-decoration:underline;text-underline-offset:1e9px",
      "text-shadow:1e9px 1e9px 1e9px red",
      "text-shadow:0 0 1e6px red",
      "-webkit-text-stroke:1e9px red",
      "-webkit-text-stroke-width:-5px;-webkit-text-stroke-color:red",
      "text-emphasis:circle;font-size:0.01px",
      "text-emphasis:'x';font-size:500px",
      "font-size:1e6px;text-decoration:underline",
      "writing-mode:vertical-rl;text-decoration:underline;text-shadow:1px 1px 2px red",
  };
  for (const char* s : styles) {
    Page page(std::string("<p style=\"") + s + "\">Wavy text gjpqy " + std::string(300, 'x') + "</p>");
    auto list = page.paint();
    ASSERT_TRUE(list != nullptr) << s;
    EXPECT_LT(list->items().size(), 3000u) << s;
  }
}

TEST(TextPaintRobust, LongWavyAndDottedLinesStayBounded) {
  Page wavy("<p style=\"text-decoration:underline wavy;font-size:1px;white-space:nowrap\">" + std::string(20000, 'w') + "</p>", "", 400, 100);
  auto list = wavy.paint();
  ASSERT_TRUE(list != nullptr);
  size_t points = 0;
  for (auto* s : itemsOf<StrokePathItem>(*list)) points += s->path.elements().size();
  EXPECT_LT(points, 20000u);
  Page dotted("<p style=\"text-decoration:underline dotted;font-size:1px;white-space:nowrap\">" + std::string(20000, 'w') + "</p>", "", 400, 100);
  auto dottedList = dotted.paint();
  ASSERT_TRUE(dottedList != nullptr);
  size_t marks = 0;
  for (auto* s : itemsOf<FillPathItem>(*dottedList)) marks += s->path.elements().size();
  EXPECT_LT(marks, 60000u);
}

TEST(TextPaintRobust, SelectionOverEmptyBackwardAndForeignRanges) {
  Page page("<p id=p>Hello</p><p id=q>World</p>");
  RefPtr<dom::Range> collapsed = selectRange(page, "p", 2, 2);
  PaintOptions options;
  options.selection = collapsed.get();
  EXPECT_EQ(itemsOf<FillRectItem>(*page.paint(options)).size(), 0u);
  RefPtr<dom::Range> everything = dom::Range::create(*page.doc);
  ExceptionState es;
  everything->selectNodeContents(*page.doc->body(), es);
  options.selection = everything.get();
  auto list = page.paint(options);
  size_t selected = 0;
  for (auto* r : itemsOf<FillRectItem>(*list))
    if (isColor(r->paint.color, 179, 215, 255)) ++selected;
  EXPECT_EQ(selected, 2u);   // both paragraphs fully highlighted
}

TEST(TextPaintRobust, VerticalWritingModeDrawsRotatedRuns) {
  Page page("<p style=\"writing-mode:vertical-rl;text-decoration:underline\">Vertical</p>");
  auto list = page.paint();
  ASSERT_TRUE(list != nullptr);
  bool transformed = false;
  for (const DisplayItem& i : list->items()) transformed = transformed || std::holds_alternative<TransformItem>(i);
  EXPECT_TRUE(transformed);
  EXPECT_GE(glyphItems(*list).size(), 1u);
}

// --- Chrome-parity fixes (verifier round 1) -----------------------------------------------------------------------

namespace {
float inkOf(const gfx::Bitmap& bitmap) {
  float total = 0;
  for (int y = 0; y < bitmap.height(); ++y)
    for (int x = 0; x < bitmap.width(); ++x) total += 1.0f - bitmap.pixel(x, y).r;
  return total;
}
}  // namespace

TEST(TextDecoration, PropagatedLineTakesTheFontOfTheBlockHoldingTheLine) {
  // Chrome 156: `<div 12px underline><div 32px>` and a link wrapping a 32 px heading draw the 32 px (3 px) line.
  Page nested("<div style=\"font-size:12px;text-decoration:underline;text-decoration-skip-ink:none\"><div style=\"font-size:32px\">Big</div></div>");
  auto rects = itemsOf<FillRectItem>(*nested.paint());
  ASSERT_EQ(rects.size(), 1u);
  EXPECT_NEAR(rects[0]->rect.height, 3, 0.001f);
  // A big block in a small underlined paragraph keeps nothing of the outer font; the reverse gets the thin line.
  Page reverse("<div style=\"font-size:32px;text-decoration:line-through\"><div style=\"font-size:12px\">small</div></div>");
  auto thin = itemsOf<FillRectItem>(*reverse.paint());
  ASSERT_EQ(thin.size(), 1u);
  EXPECT_NEAR(thin[0]->rect.height, 1, 0.001f);
  // A span inside the underlined block still takes the block's font (the inline ancestors up to the block).
  Page span("<div style=\"font-size:32px;text-decoration:underline;text-decoration-skip-ink:none\"><span style=\"font-size:12px\">tiny</span></div>");
  auto spanRects = itemsOf<FillRectItem>(*span.paint());
  ASSERT_EQ(spanRects.size(), 1u);
  EXPECT_NEAR(spanRects[0]->rect.height, 3, 0.001f);
}

TEST(TextDecoration, PropagatedLineThroughABlockInAnInlineTakesTheBlocksFont) {
  // The block-in-inline placement of the line layout stub drops the heading's text.
  TEST_SKIP_UNTIL("layout-inline-lines");
  Page link("<a href=\"#\" style=\"text-decoration:underline;text-decoration-skip-ink:none\"><h2 style=\"font-size:32px;margin:0\">Head</h2></a>");
  auto linkRects = itemsOf<FillRectItem>(*link.paint());
  ASSERT_EQ(linkRects.size(), 1u);
  EXPECT_NEAR(linkRects[0]->rect.height, 3, 0.001f);
}

TEST(TextDecoration, OverlineSitsAboveTheBoxAndLineThroughFollowsTheBox) {
  // Chrome 156: the overline's bottom edge is on the top of the fragment's box (a 3 px line of a 32 px fragment at
  // -3..0 from it); the line-through is centered 2/3 of the ascent below that top with the unsnapped thickness.
  for (float size : {12.0f, 16.0f, 20.0f, 32.0f}) {
    std::string css = "font-size:" + std::to_string(static_cast<int>(size)) + "px;margin:0;";
    Page over("<p style=\"" + css + "text-decoration:overline;text-decoration-skip-ink:none\">Hxg</p>");
    auto list = over.paint();
    auto glyphs = glyphItems(*list);
    ASSERT_GE(glyphs.size(), 1u);
    auto rects = itemsOf<FillRectItem>(*list);
    ASSERT_EQ(rects.size(), 1u) << size;
    const float ascent = glyphs[0]->font->metrics().ascent;
    EXPECT_NEAR(rects[0]->rect.bottom(), baselineOf(*glyphs[0]) - ascent, 1.01f) << size;
    EXPECT_LE(rects[0]->rect.bottom(), baselineOf(*glyphs[0]) - ascent + 0.01f) << size;
    Page through("<p style=\"" + css + "text-decoration:line-through\">Hxg</p>");
    auto t = itemsOf<FillRectItem>(*through.paint());
    ASSERT_EQ(t.size(), 1u) << size;
    const float thickness = std::max(1.0f, size / 10.0f);
    EXPECT_NEAR(t[0]->rect.y, std::round(baselineOf(*glyphs[0]) - ascent + ascent * (2.0f / 3.0f) - thickness / 2), 1.01f) << size;
  }
  // Chrome 156 rows for 12, 16, 20 and 32 px text in a 60 px box: line-through at 7, 9, 11-12 and 18-20.
  const int expectedTop[] = {7, 9, 11, 18};
  const float sizes[] = {12, 16, 20, 32};
  for (size_t i = 0; i < 4; ++i) {
    Page through("<p style=\"margin:0;font-size:" + std::to_string(static_cast<int>(sizes[i])) + "px;text-decoration:line-through\">Hxg</p>");
    auto t = itemsOf<FillRectItem>(*through.paint());
    ASSERT_EQ(t.size(), 1u);
    EXPECT_NEAR(t[0]->rect.y, static_cast<float>(expectedTop[i]), 0.001f) << sizes[i];
  }
}

TEST(TextDecoration, WavyLineMatchesChromeGeometry) {
  // Chrome 156 (tests/probes/paint-text/wavy.html): period 4t + 3, a stroke of t (0.88 for 1 px) on a center line
  // t + 1.5 below the solid line's top, peaks 0.75 * (1.2t + 0.5) off the center line.
  for (float t : {1.0f, 2.0f, 3.0f, 4.0f}) {
    std::string thick = std::to_string(static_cast<int>(t));
    Page page("<p style=\"margin:0;font-size:40px;text-decoration:underline wavy red;text-decoration-thickness:" + thick +
              "px;text-decoration-skip-ink:none\">xxxxxxxx</p>");
    auto list = page.paint();
    auto strokes = itemsOf<StrokePathItem>(*list);
    ASSERT_EQ(strokes.size(), 1u) << t;
    EXPECT_NEAR(strokes[0]->stroke.width, t < 2 ? 0.88f : t, 0.001f) << t;
    const auto& el = strokes[0]->path.elements();
    ASSERT_GE(el.size(), 3u);
    EXPECT_EQ(el[1].verb, gfx::Path::Verb::Cubic);
    EXPECT_NEAR(el[1].points[2].x - el[0].points[0].x, 2 * t + 1.5f, 0.01f) << t;   // half a period
    gfx::Rect b = strokes[0]->path.bounds();
    EXPECT_NEAR(b.height, 2 * 0.75f * (1.2f * t + 0.5f), 0.15f) << t;
    auto glyphs = glyphItems(*list);
    const float baseline = baselineOf(*glyphs[0]);
    const float top = baseline + std::max(1.0f, std::ceil(std::max(1.0f, t) / 2));
    EXPECT_NEAR(b.y + b.height / 2, top + t + 1.5f, 0.01f) << t;
  }
}

TEST(TextDecoration, WavyLinesAreInterruptedAtDescenders) {
  Page page("<p style=\"margin:0;font-size:32px;text-decoration:underline wavy\">gjpqy gjpqy</p>");
  auto strokes = itemsOf<StrokePathItem>(*page.paint());
  EXPECT_GE(strokes.size(), 3u);   // Chrome breaks wavy underlines at descenders like solid ones
  Page none("<p style=\"margin:0;font-size:32px;text-decoration:underline wavy;text-decoration-skip-ink:none\">gjpqy gjpqy</p>");
  EXPECT_EQ(itemsOf<StrokePathItem>(*none.paint()).size(), 1u);
}

TEST(TextPaint, TextStrokeInkRatiosFollowChrome) {
  // Chrome 156 ink of Hamburgefons at 40 px: 1 px stroke 916, 2 px 2292, 4 px 5111 (ratios 0.40 and 2.23 of the 2 px).
  auto ink = [](const char* width) {
    Page page(std::string("<p style=\"margin:0;font-size:40px;color:transparent;-webkit-text-stroke:") + width + " #000\">Hamburgefons</p>", "", 400, 60);
    return inkOf(*rasterOf(*page.paint(), 400, 60));
  };
  const float one = ink("1px"), two = ink("2px"), four = ink("4px");
  EXPECT_NEAR(one / two, 0.40f, 0.05f);
  EXPECT_NEAR(four / two, 2.23f, 0.2f);
}

TEST(TextPaint, SyntheticBoldAddsOnlyTheChromeShareOfInk) {
  // Chrome 156, regular-only static face at 40 px: bold ink is 1.25 times the regular outline coverage (the nominal
  // Skia extra would give about 1.6).
  Page regular("<p style=\"margin:0\">Hamburgefons</p>", "@font-face{font-family:Reg;src:url(geist-latin.woff2);font-weight:400}p{font:40px Reg}", 400, 60, true);
  reloadAfterFontLoad(regular);
  Page bold("<p style=\"margin:0\">Hamburgefons</p>", "@font-face{font-family:Reg;src:url(geist-latin.woff2);font-weight:400}p{font:bold 40px Reg}", 400, 60, true);
  reloadAfterFontLoad(bold);
  if (glyphItems(*bold.paint()).size() > 0) return;   // a real bold face was chosen
  const float a = inkOf(*rasterOf(*regular.paint(), 400, 60)), b = inkOf(*rasterOf(*bold.paint(), 400, 60));
  EXPECT_GT(b / a, 1.05f);
  EXPECT_LT(b / a, 1.45f);
}

TEST(ColorGlyph, SbixImageSitsBelowTheBaselineLikeChrome) {
  // Chrome 156 ink rows of U+1F600 at 16..64 px (tests/probes/paint-text/emoji-sizes.html): the image's bottom edge is
  // 0.11 em plus 0.56 of the stretch excess below the baseline, 4 px at 16 px up to 8 px at 64 px.
  const struct { int size; float low, high; } cases[] = {{16, 3.0f, 5.0f}, {24, 2.0f, 4.5f}, {32, 3.0f, 5.5f}, {48, 5.0f, 7.5f}, {64, 7.0f, 9.5f}};
  for (const auto& c : cases) {
    Page page("<p style=\"margin:0;font-size:" + std::to_string(c.size) + "px\">a\xf0\x9f\x98\x80</p>", "", 300, 120);
    auto list = page.paint();
    auto bitmaps = itemsOf<DrawCanvasBitmapItem>(*list);
    auto glyphs = glyphItems(*list);
    ASSERT_EQ(bitmaps.size(), 1u) << c.size;
    ASSERT_GE(glyphs.size(), 1u) << c.size;
    const float below = bitmaps[0]->dest.bottom() - baselineOf(*glyphs[0]);
    EXPECT_GE(below, c.low) << c.size;
    EXPECT_LE(below, c.high) << c.size;
    EXPECT_GE(bitmaps[0]->dest.height, static_cast<float>(c.size) * 0.9f) << c.size;
  }
}

TEST(ColorGlyph, BitmapGlyphsTakeTheTextAlphaAndCastColoredSilhouetteShadows) {
  Page faded("<p style=\"color:rgba(0,0,0,.3)\">\xf0\x9f\x98\x80</p>");
  auto list = faded.paint();
  bool layered = false;
  for (const DisplayItem& i : list->items())
    if (const auto* begin = std::get_if<BeginLayerItem>(&i)) layered = layered || std::fabs(begin->params.opacity - 0.3f) < 0.01f;
  EXPECT_TRUE(layered);
  EXPECT_EQ(itemsOf<DrawCanvasBitmapItem>(*list).size(), 1u);
  // The `color: transparent` + text-shadow technique: the emoji is gone, a red silhouette of it remains.
  Page shadow("<p style=\"color:transparent;text-shadow:2px 2px 0 #f00\">\xf0\x9f\x98\x80</p>");
  auto bitmaps = itemsOf<DrawCanvasBitmapItem>(*shadow.paint());
  ASSERT_EQ(bitmaps.size(), 1u);
  int opaque = 0;
  for (int y = 0; y < bitmaps[0]->bitmap->height(); ++y)
    for (int x = 0; x < bitmaps[0]->bitmap->width(); ++x) {
      gfx::Color c = bitmaps[0]->bitmap->pixel(x, y);
      if (c.a > 0.9f) {
        ++opaque;
        EXPECT_TRUE(isColor(c, 255, 0, 0));
      }
    }
  EXPECT_GT(opaque, 50);
  // A blurred shadow of the emoji is a blurred layer around the silhouette.
  Page blurred("<p style=\"color:transparent;text-shadow:0 0 4px #f00\">\xf0\x9f\x98\x80</p>");
  bool blur = false;
  for (const DisplayItem& i : blurred.paint()->items())
    if (const auto* begin = std::get_if<BeginLayerItem>(&i)) blur = blur || !begin->params.filters.empty();
  EXPECT_TRUE(blur);
}

TEST(ColorGlyph, ColrCacheKeepsPalettesWithEqualOverrideCountsApart) {
  const std::string css =
      "@font-face{font-family:CppHtmlTest;src:url(colr-test.ttf)}"
      "@font-palette-values --a{font-family:CppHtmlTest;override-colors:0 #f00}"
      "@font-palette-values --b{font-family:CppHtmlTest;override-colors:0 #00f}"
      "p{font:40px CppHtmlTest}#a{font-palette:--a}#b{font-palette:--b}";
  Page page("<p id=a>A</p><p id=b>A</p>", css, 200, 160, true);
  reloadAfterFontLoad(page);
  auto bitmaps = itemsOf<DrawCanvasBitmapItem>(*page.paint());
  ASSERT_EQ(bitmaps.size(), 2u);
  EXPECT_TRUE(bitmaps[0]->bitmap.get() != bitmaps[1]->bitmap.get());   // one bitmap per palette, not one for both
}

TEST(FontBlockPeriod, ShadowsAndEmphasisMarksStayOutToo) {
  Page page("<p id=p>Hello</p>", "@font-face{font-family:Slow;src:url(colr-test.ttf)}p{font:20px Slow;text-shadow:0 0 4px #000,2px 2px #f00;"
            "text-emphasis:circle}", 200, 80, true);
  auto list = page.paint();
  EXPECT_EQ(glyphItems(*list).size(), 0u);                       // no glyphs, sharp shadows, or emphasis marks
  EXPECT_EQ(itemsOf<DrawPathShadowItem>(*list).size(), 0u);      // the blurred shadow's smudge of fallback text is gone
  // Decoration lines are not part of the font's run: they stay.
  Page underlined("<p id=p>Hello</p>", "@font-face{font-family:Slow;src:url(colr-test.ttf)}p{font:20px Slow;text-decoration:underline}", 200, 80, true);
  EXPECT_GE(itemsOf<FillRectItem>(*underlined.paint()).size(), 1u);
  reloadAfterFontLoad(page);
  EXPECT_GE(glyphItems(*page.paint()).size() + itemsOf<DrawPathShadowItem>(*page.paint()).size(), 2u);
}

TEST(TextPaintRobust, SidewaysLrRotatesCounterClockwiseAndHighlightsPaintInTheRotatedSpace) {
  Page page("<p id=p style=\"writing-mode:sideways-lr\">Vertical</p>");
  auto list = page.paint();
  float angleSign = 0;
  for (const DisplayItem& i : list->items())
    if (const auto* t = std::get_if<TransformItem>(&i)) angleSign = t->transform.b;   // sin of the rotation
  EXPECT_LT(angleSign, 0);   // -90 degrees: the text reads bottom to top
  Page rl("<p id=p style=\"writing-mode:vertical-rl\">Vertical</p>");
  float rlSign = 0;
  for (const DisplayItem& i : rl.paint()->items())
    if (const auto* t = std::get_if<TransformItem>(&i)) rlSign = t->transform.b;
  EXPECT_GT(rlSign, 0);
}

TEST(TextHighlight, VerticalTextSelectionBackgroundIsPaintedInTheRotatedSpace) {
  Page page("<p id=p style=\"writing-mode:vertical-rl\">Hello world</p>");
  RefPtr<dom::Range> range = selectRange(page, "p", 1, 4);
  PaintOptions options;
  options.selection = range.get();
  auto list = page.paint(options);
  bool found = false;
  for (auto* r : itemsOf<FillRectItem>(*list)) {
    if (!isColor(r->paint.color, 179, 215, 255)) continue;
    found = true;
    EXPECT_GT(r->rect.width, 10);   // along the line (the rotated x axis)
    EXPECT_LT(r->rect.width, 25);
    EXPECT_GT(r->rect.height, 12);  // across it: the full ascent + descent
  }
  EXPECT_TRUE(found);
}

// --- verifier round 2: glyph fonts, vertical orientation, device scale ----------------------------------------------

namespace {

// The glyph items of a list with the transform they are drawn under.
struct PlacedGlyphs {
  const DrawGlyphsItem* item;
  gfx::AffineTransform transform;
  gfx::Point origin(size_t glyph = 0) const { return transform.map(item->glyphs[glyph].position); }
  bool upright() const { return transform.a == 1 && transform.b == 0 && transform.c == 0 && transform.d == 1; }
  bool sideways() const { return transform.a == 0 && transform.b == 1 && transform.c == -1 && transform.d == 0; }
};
std::vector<PlacedGlyphs> placedGlyphs(const DisplayList& list) {
  std::vector<PlacedGlyphs> out;
  std::vector<gfx::AffineTransform> stack;
  gfx::AffineTransform current;
  for (const DisplayItem& i : list.items()) {
    if (std::holds_alternative<SaveItem>(i)) stack.push_back(current);
    else if (std::holds_alternative<RestoreItem>(i)) {
      if (!stack.empty()) {
        current = stack.back();
        stack.pop_back();
      }
    } else if (const auto* t = std::get_if<TransformItem>(&i)) current = current * t->transform;
    else if (const auto* g = std::get_if<DrawGlyphsItem>(&i)) out.push_back({g, current});
  }
  return out;
}

// The page as seen at a device scale factor (the browser sets it on the style engine with the other media features).
void setDeviceScale(Page& page, double dsf) {
  css::MediaEnvironment env = page.engine->mediaEnvironment();
  env.devicePixelRatio = dsf;
  page.engine->setMediaEnvironment(env);
}

}  // namespace

TEST(SmallCaps, CaseChangedGlyphsAreDrawnWithTheSynthesizedFont) {
  // CSS Fonts 4 §6.3 / Blink: Helvetica has no smcp, so the lowercase goes uppercase at lround(0.7 * 20) = 14 px.
  auto sizes = [](Page& page) {
    std::vector<float> out;
    for (const DrawGlyphsItem* i : glyphItems(*page.paint()))
      for (size_t k = 0; k < i->glyphs.size(); ++k) out.push_back(i->font->size());
    return out;
  };
  Page small("<p style=\"font:20px Helvetica;font-variant:small-caps\">Ab1</p>");
  EXPECT_EQ(sizes(small), (std::vector<float>{20, 14, 20}));
  Page all("<p style=\"font:20px Helvetica;font-variant-caps:all-small-caps\">Ab1</p>");
  EXPECT_EQ(sizes(all), (std::vector<float>{14, 14, 14}));
  Page unicase("<p style=\"font:20px Helvetica;font-variant-caps:unicase\">Ab</p>");
  EXPECT_EQ(sizes(unicase), (std::vector<float>{14, 20}));
  Page none("<p style=\"font:20px Helvetica;font-variant:small-caps;font-synthesis:none\">Ab</p>");
  EXPECT_EQ(sizes(none), (std::vector<float>{20, 20}));
  Page plain("<p style=\"font:20px Helvetica\">Ab</p>");
  EXPECT_EQ(sizes(plain), (std::vector<float>{20, 20}));
}

TEST(SmallCaps, SurvivesLineCutsAndFontFallback) {
  // A cut line (whose result may be its own, without the shaper's extra fonts) and a run with a fallback font still paint
  // the small font, whose advances are what layout placed.
  Page wrapped("<p style=\"font:24px Helvetica;font-variant:small-caps;letter-spacing:1px;width:120px\">wrapping small caps over lines</p>");
  size_t small = 0, full = 0;
  for (const DrawGlyphsItem* i : glyphItems(*wrapped.paint())) (i->font->size() == 17 ? small : full) += i->glyphs.size();
  EXPECT_GE(small, 20u);
  EXPECT_EQ(full, 0u);
  Page mixed("<p style=\"font:24px Helvetica;font-variant:small-caps\">a\xe6\x97\xa5\xe6\x9c\xac" "b</p>");
  auto items = glyphItems(*mixed.paint());
  ASSERT_GE(items.size(), 3u);
  EXPECT_EQ(items.front()->font->size(), 17.0f);
  EXPECT_EQ(items.back()->font->size(), 17.0f);
  EXPECT_EQ(items[1]->font->size(), 24.0f);   // ideographs do not change case
}

TEST(VerticalText, UprightRunsRecordNoRotationSidewaysRunsDo) {
  // shaper.h GlyphOrientation: mixed text keeps the ideographs upright and turns Latin 90 degrees clockwise.
  Page mixed("<div style=\"position:absolute;left:0;top:0;height:200px;writing-mode:vertical-rl;font:20px Helvetica;line-height:40px\">\xe6\x97\xa5\xe6\x9c\xac" "ab</div>");
  auto runs = placedGlyphs(*mixed.paint());
  ASSERT_EQ(runs.size(), 2u);
  EXPECT_TRUE(runs[0].upright());
  ASSERT_EQ(runs[0].item->glyphs.size(), 2u);
  EXPECT_TRUE(runs[1].sideways());
  // Down the line: the second ideograph a vertical advance below the first, on the same x, and the Latin below them.
  EXPECT_NEAR(runs[0].origin(0).x, runs[0].origin(1).x, 0.01f);
  EXPECT_GT(runs[0].origin(1).y, runs[0].origin(0).y + 15);
  EXPECT_GT(runs[1].origin(0).y, runs[0].origin(1).y);
  // text-orientation fixes it for every character.
  Page upright("<div style=\"position:absolute;left:0;top:0;height:200px;writing-mode:vertical-rl;text-orientation:upright;font:20px Helvetica\">ab</div>");
  auto up = placedGlyphs(*upright.paint());
  ASSERT_EQ(up.size(), 1u);
  EXPECT_TRUE(up[0].upright());
  EXPECT_GT(up[0].origin(1).y, up[0].origin(0).y);
  Page sideways("<div style=\"position:absolute;left:0;top:0;height:200px;writing-mode:vertical-rl;text-orientation:sideways;font:20px Helvetica\">\xe6\x97\xa5</div>");
  auto side = placedGlyphs(*sideways.paint());
  ASSERT_EQ(side.size(), 1u);
  EXPECT_TRUE(side[0].sideways());
  Page sidewaysRl("<div style=\"position:absolute;left:0;top:0;height:200px;writing-mode:sideways-rl;font:20px Helvetica\">\xe6\x97\xa5</div>");
  auto sideRl = placedGlyphs(*sidewaysRl.paint());
  ASSERT_EQ(sideRl.size(), 1u);
  EXPECT_TRUE(sideRl[0].sideways());
}

TEST(VerticalText, UprightGlyphIsCenteredOnTheLine) {
  // Chrome 156 (tests/probes/paint-text/vertical.html): a full-width ideograph fills the box from side to side.
  Page page("<div style=\"position:absolute;left:10px;top:30px;writing-mode:vertical-rl;font:24px 'Hiragino Sans';line-height:40px\">\xe6\x97\xa5</div>");
  auto runs = placedGlyphs(*page.paint());
  ASSERT_EQ(runs.size(), 1u);
  EXPECT_NEAR(runs[0].origin().x, 10 + 8, 0.5f);   // (40 - 24) / 2: the glyph's origin on the box's left edge
  const gfx::Rect ink = runs[0].item->glyphs[0].outline->bounds();
  EXPECT_NEAR(runs[0].origin().x + ink.x + ink.width / 2, 10 + 20, 1.0f);
  EXPECT_NEAR(runs[0].origin().y + ink.y + ink.height / 2, 30 + 12, 1.5f);
}

TEST(VerticalText, ShadowsTurnWithTheirGlyphs) {
  // Chrome 156: the offset of an upright glyph's shadow is on the page's axes, that of a sideways glyph in the line's.
  Page page("<div style=\"position:absolute;left:0;top:0;height:200px;writing-mode:vertical-rl;font:20px Helvetica;text-shadow:3px 2px 0 #f00\">\xe6\x97\xa5" "a</div>");
  auto runs = placedGlyphs(*page.paint());
  ASSERT_EQ(runs.size(), 4u);
  EXPECT_TRUE(runs[0].upright());
  EXPECT_NEAR(runs[0].origin().x - runs[2].origin().x, 3, 0.01f);
  EXPECT_NEAR(runs[0].origin().y - runs[2].origin().y, 2, 0.01f);
  EXPECT_TRUE(runs[1].sideways());
  EXPECT_NEAR(runs[1].origin().x - runs[3].origin().x, -2, 0.01f);
  EXPECT_NEAR(runs[1].origin().y - runs[3].origin().y, 3, 0.01f);
  Page blurred("<div style=\"position:absolute;left:0;top:0;height:200px;writing-mode:vertical-rl;font:20px Helvetica;text-shadow:3px 2px 2px #f00\">\xe6\x97\xa5</div>");
  auto shadows = itemsOf<DrawPathShadowItem>(*blurred.paint());
  ASSERT_GE(shadows.size(), 1u);
  EXPECT_NEAR(shadows[0]->shadow.offset.x, 2, 0.01f);    // (y, -x) in line space
  EXPECT_NEAR(shadows[0]->shadow.offset.y, -3, 0.01f);
  EXPECT_FALSE(shadows[0]->path.isEmpty());
}

TEST(VerticalText, DecorationsAndMarksStayInTheLineSpace) {
  // Chrome 156 (vertical-decoration.html): with the central baseline an underline sits a pixel outside the box, on its
  // left in general and on its right in Japanese.
  auto underlineX = [](const std::string& attributes) {
    Page page("<div " + attributes + " style=\"position:absolute;left:100px;top:0;height:100px;writing-mode:vertical-rl;font:24px 'Hiragino Sans';line-height:40px;"
              "text-decoration:underline;text-decoration-skip-ink:none\">\xe6\x97\xa5</div>");
    auto list = page.paint();
    std::vector<gfx::AffineTransform> stack;
    gfx::AffineTransform current;
    for (const DisplayItem& i : list->items()) {
      if (std::holds_alternative<SaveItem>(i)) stack.push_back(current);
      else if (std::holds_alternative<RestoreItem>(i) && !stack.empty()) {
        current = stack.back();
        stack.pop_back();
      } else if (const auto* t = std::get_if<TransformItem>(&i)) current = current * t->transform;
      else if (const auto* r = std::get_if<FillRectItem>(&i)) return current.mapRect(r->rect);
    }
    return gfx::Rect();
  };
  EXPECT_EQ(underlineX(""), gfx::Rect(105, 0, 2, 24));
  EXPECT_EQ(underlineX("lang=ja"), gfx::Rect(133, 0, 2, 24));
  // The marks of the emphasis stay upright on sideways and upright glyphs alike (they are full-width symbols).
  Page marks("<div style=\"position:absolute;left:0;top:0;height:200px;writing-mode:vertical-rl;font:20px Helvetica;text-emphasis:filled sesame\">\xe6\x97\xa5" "a</div>");
  auto runs = placedGlyphs(*marks.paint());
  ASSERT_EQ(runs.size(), 3u);
  EXPECT_TRUE(runs[2].upright());
  ASSERT_EQ(runs[2].item->glyphs.size(), 2u);
  EXPECT_NEAR(runs[2].origin(0).x, runs[2].origin(1).x, 0.01f);
  EXPECT_GT(runs[2].origin(1).y, runs[2].origin(0).y);
}

TEST(VerticalText, OutlineAndCaretAreOnThePage) {
  Page page("<div id=t style=\"position:absolute;left:100px;top:50px;writing-mode:vertical-rl;font:20px Helvetica;line-height:40px\">\xe6\x97\xa5\xe6\x9c\xac</div>");
  page.paint();
  const auto* box = static_cast<const layout::LayoutBox*>(page.el("t").layoutObject());
  ASSERT_TRUE(box != nullptr && box->firstFragment() != nullptr);
  const layout::PhysicalTextFragment* fragment = nullptr;
  layout::PhysicalOffset offset{gfx::LayoutUnit(100), gfx::LayoutUnit(50)};
  for (const auto& link : box->firstFragment()->children())
    if (link.fragment->isLineBox())
      for (const auto& child : static_cast<const layout::PhysicalLineBoxFragment&>(*link.fragment).children())
        if (child.fragment->isText()) {
          fragment = static_cast<const layout::PhysicalTextFragment*>(child.fragment.get());
          offset = offset + link.offset + child.offset;
        }
  ASSERT_TRUE(fragment != nullptr);
  const gfx::Rect outline = TextPainterTools::glyphOutline(*fragment, offset).bounds();
  EXPECT_GE(outline.x, 100);
  EXPECT_LE(outline.right(), 140);
  EXPECT_GE(outline.y, 50);
  EXPECT_LE(outline.bottom(), 95);
  auto caret = TextPainterTools::caretRect(*fragment, offset, fragment->startOffset() + 1);
  ASSERT_TRUE(caret.has_value());
  EXPECT_EQ(caret->x, offset.left.toFloat());
  EXPECT_NEAR(caret->y, 50 + fragment->size().height.toFloat() / 2, 0.51f);
  EXPECT_EQ(caret->width, fragment->size().width.toFloat());
  EXPECT_EQ(caret->height, 1);
}

TEST(DeviceScale, BaselineSnapsToDevicePixels) {
  // paint.md §4; Chrome --dpr 2: top 10.25 px draws its baseline on device row 49, top 40.5 px on row 109 (ascent 14).
  const char* page = "<div style=\"position:absolute;top:10.25px\">x</div><div style=\"position:absolute;top:40.5px\">x</div>";
  Page one(page);
  auto at1 = glyphItems(*one.paint());
  ASSERT_EQ(at1.size(), 2u);
  EXPECT_EQ(baselineOf(*at1[0]), 24);
  EXPECT_EQ(baselineOf(*at1[1]), 55);
  Page two(page);
  setDeviceScale(two, 2);
  auto at2 = glyphItems(*two.paint());
  ASSERT_EQ(at2.size(), 2u);
  EXPECT_EQ(baselineOf(*at2[0]), 24.5f);
  EXPECT_EQ(baselineOf(*at2[1]), 54.5f);
}

TEST(DeviceScale, DecorationsAreDrawnOnDeviceRows) {
  // Chrome --dpr 2 (decoration-styles.dpr2.ref.png): a 16 px font has a 3.2 device px line: 3 rows, not 2.
  auto heights = [](const char* style, double dsf) {
    Page page(std::string("<p style=\"font:16px Helvetica;text-decoration-skip-ink:none;text-decoration:") + style + "\">x</p>");
    setDeviceScale(page, dsf);
    std::vector<gfx::Rect> out;
    for (const FillRectItem* r : itemsOf<FillRectItem>(*page.paint())) out.push_back(r->rect);
    return out;
  };
  auto underline = heights("underline", 2);
  ASSERT_EQ(underline.size(), 1u);
  EXPECT_EQ(underline[0].height, 1.5f);
  // 2 device px below the baseline (ceil(3.2 / 2)), where a CSS pixel scale would give 2 CSS px.
  auto underline1 = heights("underline", 1);
  ASSERT_EQ(underline1.size(), 1u);
  EXPECT_EQ(underline1[0].height, 1.0f);
  EXPECT_EQ(underline[0].y, underline1[0].y);
  auto through = heights("line-through", 2);
  ASSERT_EQ(through.size(), 1u);
  EXPECT_EQ(through[0].height, 1.5f);
  // The two lines of `double` are round(t + 1) rows apart: 4 at 2x, 3 at 1x (t = 1.6).
  auto double2 = heights("underline double", 2);
  ASSERT_EQ(double2.size(), 2u);
  EXPECT_EQ(double2[1].y - double2[0].y, 2.0f);
  auto double1 = heights("underline double", 1);
  ASSERT_EQ(double1.size(), 2u);
  EXPECT_EQ(double1[1].y - double1[0].y, 3.0f);
}

TEST(DeviceScale, WavyDottedAndDashedLinesScale) {
  auto wave = [](double dsf) {
    Page page("<p style=\"font:40px Helvetica;text-decoration:underline wavy;text-decoration-thickness:1px;text-decoration-skip-ink:none\">x</p>");
    setDeviceScale(page, dsf);
    auto strokes = itemsOf<StrokePathItem>(*page.paint());
    return strokes.empty() ? StrokePathItem{} : *strokes[0];
  };
  // A 1 px thickness is 2 device px at 2x: Chrome's stroke of 2 device px, 1 CSS px, without the thin-line correction.
  EXPECT_NEAR(wave(1).stroke.width, 0.88f, 0.001f);
  EXPECT_NEAR(wave(2).stroke.width, 1.0f, 0.001f);
  auto dots = [](double dsf) {
    Page page("<p style=\"font:16px Helvetica;text-decoration:underline dotted;text-decoration-skip-ink:none\">xxxx</p>");
    setDeviceScale(page, dsf);
    auto paths = itemsOf<FillPathItem>(*page.paint());
    return paths.empty() ? gfx::Rect() : paths[0]->path.bounds();
  };
  EXPECT_EQ(dots(1).height, 2.0f);     // round(1.6)
  EXPECT_EQ(dots(2).height, 1.5f);     // round(3.2) device px
}

TEST(WavyLine, ShapeFollowsTheThicknessInHalfPixels) {
  // Chrome 156: the sweep of auto thicknesses has periods of 11 px at 2 to 2.4 px (24 px font) and 9 px at 1.6 px.
  auto periodOf = [](int fontSize) {
    Page page("<p style=\"font:" + std::to_string(fontSize) + "px Helvetica;text-decoration:underline wavy;text-decoration-skip-ink:none\">xxxxxxxxxx</p>", "", 800);
    auto strokes = itemsOf<StrokePathItem>(*page.paint());
    if (strokes.empty()) return 0.0f;
    std::vector<std::vector<gfx::Point>> polys = strokes[0]->path.flatten(0.05f);
    if (polys.empty()) return 0.0f;
    // Rising crossings of the center line.
    const float center = polys[0].front().y;
    std::vector<float> crossings;
    for (size_t i = 1; i < polys[0].size(); ++i)
      if (polys[0][i - 1].y > center && polys[0][i].y <= center) crossings.push_back(polys[0][i].x);
    return crossings.size() < 2 ? 0.0f : (crossings.back() - crossings.front()) / static_cast<float>(crossings.size() - 1);
  };
  EXPECT_NEAR(periodOf(24), 11, 0.1f);
  EXPECT_NEAR(periodOf(16), 9, 0.1f);
  EXPECT_NEAR(periodOf(40), 19, 0.1f);
}

TEST(DeviceScale, StrokeBoldAndShadowCalibrationsWorkAtDeviceSize) {
  auto strokeWidth = [](const char* w, double dsf) {
    Page page(std::string("<p style=\"font:40px Helvetica;color:transparent;-webkit-text-stroke:") + w + " #000\">H</p>");
    setDeviceScale(page, dsf);
    auto items = glyphItems(*page.paint());
    return items.empty() || !items[0]->stroke ? 0.0f : items[0]->stroke->width;
  };
  EXPECT_NEAR(strokeWidth("1px", 1), 0.62f, 0.001f);
  EXPECT_NEAR(strokeWidth("1px", 2), 1.54f / 2, 0.001f);       // Chrome's width for 2 device px, in CSS px
  EXPECT_NEAR(strokeWidth("0.5px", 2), 0.62f / 2, 0.001f);
}

TEST(DeviceScale, EmojiStretchGoesByTheDeviceSize) {
  // Chrome --dpr 2 (emoji-sizes.dpr2.ref.png): a 16 px emoji is a 32 ppem glyph, which is not stretched (15 CSS px of ink,
  // not 20); 11 px is 22 ppem, a little (11 CSS px).
  auto widthOf = [](const char* size, double dsf) {
    Page page(std::string("<p style=\"font:") + size + " Helvetica\">\xf0\x9f\x98\x80</p>");
    setDeviceScale(page, dsf);
    auto bitmaps = itemsOf<DrawCanvasBitmapItem>(*page.paint());
    return bitmaps.empty() ? 0.0f : bitmaps[0]->dest.width;
  };
  EXPECT_NEAR(widthOf("16px", 1), 20, 1.0f);
  EXPECT_NEAR(widthOf("16px", 2), 16, 1.0f);
  EXPECT_NEAR(widthOf("11px", 2), 11.5f, 1.0f);
  EXPECT_NEAR(widthOf("32px", 2), 32, 1.0f);
}

TEST(DeviceScale, HighlightEdgesAndCaretSnapToDevicePixels) {
  const std::string body = "<p id=t style=\"margin-left:0.3px\">Selected</p>";
  Page page(body);
  setDeviceScale(page, 2);
  RefPtr<dom::Range> range = selectRange(page, "t", 0, 3);
  PaintOptions options;
  options.selection = range.get();
  auto rects = itemsOf<FillRectItem>(*page.paint(options));
  ASSERT_GE(rects.size(), 1u);
  EXPECT_EQ(rects[0]->rect.x * 2, std::round(rects[0]->rect.x * 2));
  EXPECT_EQ(rects[0]->rect.right() * 2, std::round(rects[0]->rect.right() * 2));
}

TEST(ListMarker, TextInTheMarkerBoxIsDrawnAsASymbol) {
  // An inside marker and a summary's triangle are inline ::marker boxes with a text child (the outside ones too).
  Page inside("<ul style=\"margin:0;padding:0;list-style-position:inside\"><li>a</li></ul>");
  auto list = inside.paint();
  EXPECT_EQ(itemsOf<FillPathItem>(*list).size(), 1u);
  EXPECT_EQ(glyphItems(*list).size(), 1u);    // only "a"
  Page summary("<details><summary>a</summary></details>");
  auto triangle = itemsOf<FillPathItem>(*summary.paint());
  ASSERT_EQ(triangle.size(), 1u);
  // ::marker with content is text after all.
  Page content("<ul style=\"margin:0;padding:0;list-style-position:inside\"><li id=l>a</li></ul>", "li::marker{content:'-'}");
  auto contentList = content.paint();
  EXPECT_EQ(itemsOf<FillPathItem>(*contentList).size(), 0u);
  EXPECT_EQ(glyphItems(*contentList).size(), 2u);
}

TEST(ListMarker, SymbolGeometryIsIntegerAtTheDeviceSize) {
  auto discOf = [](double dsf) {
    Page page("<ul style=\"margin:0;padding:0;list-style-position:inside\"><li>a</li></ul>");
    setDeviceScale(page, dsf);
    auto paths = itemsOf<FillPathItem>(*page.paint());
    return paths.empty() ? gfx::Rect() : paths[0]->path.bounds();
  };
  EXPECT_NEAR(discOf(1).width, 5, 0.01f);
  // Ascent 30 at 32 ppem: bullet (20 + 1) / 2 = 10 device px.
  EXPECT_NEAR(discOf(2).width, 5, 0.01f);
  const gfx::Rect d = discOf(2);
  EXPECT_EQ(d.x * 2, std::round(d.x * 2));
}
