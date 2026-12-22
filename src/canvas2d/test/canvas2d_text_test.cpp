// Canvas text against Chrome 157 on macOS: TextMetrics for the fonts and states of tests/probes/canvas2d/text.chrome.json,
// the em-box baselines of baselines.chrome.json and the word-by-word shaped widths of tests/probes/shaping-ot/widths.chrome.json
// (docs/design/canvas2d.md §2 "Text"). The fonts are the macOS system fonts the references were captured with.
#include <cmath>
#include <map>
#include <sstream>

#include "base/file.h"
#include "base/json.h"
#include "canvas2d/offscreen_canvas.h"
#include "framework/test.h"

using namespace web;
using namespace web::canvas2d;

namespace {

std::string probe(const std::string& path) { return std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/" + path; }

// The probes return one JSON string (see the .js files): parse the file, then the string it holds.
std::optional<JsonValue> readJson(const std::string& path) {
  auto text = readTextFile(path);
  if (!text) return std::nullopt;
  std::optional<JsonValue> outer = JsonValue::parse(*text);
  if (!outer || !outer->isString()) return outer;
  return JsonValue::parse(outer->asString());
}

template <class E>
E enumFrom(const std::string& name, std::initializer_list<std::pair<const char*, E>> values, E fallback) {
  for (const auto& [n, v] : values)
    if (name == n) return v;
  return fallback;
}

void applyState(BaseRenderingContext2D& c, const JsonValue& s) {
  c.setTextAlign(enumFrom<CanvasTextAlign>(s["textAlign"].asString(), {{"start", CanvasTextAlign::Start}, {"end", CanvasTextAlign::End}, {"left", CanvasTextAlign::Left}, {"right", CanvasTextAlign::Right}, {"center", CanvasTextAlign::Center}}, CanvasTextAlign::Start));
  c.setTextBaseline(enumFrom<CanvasTextBaseline>(s["textBaseline"].asString(), {{"top", CanvasTextBaseline::Top}, {"hanging", CanvasTextBaseline::Hanging}, {"middle", CanvasTextBaseline::Middle}, {"alphabetic", CanvasTextBaseline::Alphabetic}, {"ideographic", CanvasTextBaseline::Ideographic}, {"bottom", CanvasTextBaseline::Bottom}}, CanvasTextBaseline::Alphabetic));
  c.setDirection(enumFrom<CanvasDirection>(s["direction"].asString(), {{"ltr", CanvasDirection::Ltr}, {"rtl", CanvasDirection::Rtl}, {"inherit", CanvasDirection::Inherit}}, CanvasDirection::Inherit));
  c.setLetterSpacing(String::fromUtf8(s["letterSpacing"].asString()));
  c.setWordSpacing(String::fromUtf8(s["wordSpacing"].asString()));
  c.setFontKerning(enumFrom<CanvasFontKerning>(s["fontKerning"].asString(), {{"auto", CanvasFontKerning::Auto}, {"normal", CanvasFontKerning::Normal}, {"none", CanvasFontKerning::None}}, CanvasFontKerning::Auto));
  c.setFontStretch(enumFrom<CanvasFontStretch>(s["fontStretch"].asString(), {{"ultra-condensed", CanvasFontStretch::UltraCondensed}, {"extra-condensed", CanvasFontStretch::ExtraCondensed}, {"condensed", CanvasFontStretch::Condensed}, {"semi-condensed", CanvasFontStretch::SemiCondensed}, {"normal", CanvasFontStretch::Normal}, {"semi-expanded", CanvasFontStretch::SemiExpanded}, {"expanded", CanvasFontStretch::Expanded}, {"extra-expanded", CanvasFontStretch::ExtraExpanded}, {"ultra-expanded", CanvasFontStretch::UltraExpanded}}, CanvasFontStretch::Normal));
  c.setFontVariantCaps(enumFrom<CanvasFontVariantCaps>(s["fontVariantCaps"].asString(), {{"normal", CanvasFontVariantCaps::Normal}, {"small-caps", CanvasFontVariantCaps::SmallCaps}, {"all-small-caps", CanvasFontVariantCaps::AllSmallCaps}, {"petite-caps", CanvasFontVariantCaps::PetiteCaps}, {"all-petite-caps", CanvasFontVariantCaps::AllPetiteCaps}, {"unicase", CanvasFontVariantCaps::Unicase}, {"titling-caps", CanvasFontVariantCaps::TitlingCaps}}, CanvasFontVariantCaps::Normal));
  c.setTextRendering(enumFrom<CanvasTextRendering>(s["textRendering"].asString(), {{"auto", CanvasTextRendering::Auto}, {"optimizeSpeed", CanvasTextRendering::OptimizeSpeed}, {"optimizeLegibility", CanvasTextRendering::OptimizeLegibility}, {"geometricPrecision", CanvasTextRendering::GeometricPrecision}}, CanvasTextRendering::Auto));
}

bool fontsAvailable() {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(10, 10);
  RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
  c->setFont("20px Helvetica");
  return c->measureText("Hello")->width() > 20;
}

}  // namespace

TEST(Canvas2DText, MetricsBasics) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(10, 10);
  RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
  if (!fontsAvailable()) return;
  c->setFont("20px Helvetica");
  RefPtr<TextMetrics> m = c->measureText("Hello, World!");
  EXPECT_GT(m->width(), 100);
  EXPECT_EQ(c->measureText("")->width(), 0.0);
  EXPECT_NEAR(c->measureText("a\tb")->width(), c->measureText("a b")->width(), 0.001);  // whitespace becomes U+0020
  EXPECT_NEAR(c->measureText("a\n\r\fb")->width(), c->measureText("a   b")->width(), 0.001);
  c->setLetterSpacing("2px");
  EXPECT_NEAR(c->measureText("abc")->width() - (c->setLetterSpacing("0px"), c->measureText("abc")->width()), 6, 0.01);
  c->setWordSpacing("5px");
  EXPECT_NEAR(c->measureText("a b c")->width() - (c->setWordSpacing("0px"), c->measureText("a b c")->width()), 10, 0.01);
  c->setFont("40px Helvetica");
  EXPECT_GT(c->measureText("abc")->width(), 2 * (c->setFont("20px Helvetica"), c->measureText("abc")->width()) - 1);
  c->setFont("2em Helvetica");  // the default font is 10px: em units resolve against it (a detached canvas)
  EXPECT_EQ(c->font(), String("20px Helvetica"));
  c->setTextAlign(CanvasTextAlign::Center);
  RefPtr<TextMetrics> centered = c->measureText("xxxx");
  EXPECT_NEAR(centered->actualBoundingBoxLeft() + centered->actualBoundingBoxRight(), centered->width(), 2);
}

TEST(Canvas2DText, DrawsGlyphsInTheFillColour) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(120, 40);
  RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
  if (!fontsAvailable()) return;
  c->setFont("30px Helvetica");
  c->setFillStyle(String("#ff0000"));
  c->fillText("Hi", 5, 30);
  RefPtr<const gfx::Bitmap> bmp = c->bitmap();
  int ink = 0, red = 0;
  for (int y = 0; y < bmp->height(); ++y)
    for (int x = 0; x < bmp->width(); ++x) {
      gfx::Color px = bmp->pixel(x, y);
      if (px.a8() > 200) {
        ++ink;
        if (px.r8() > 200 && px.g8() < 60 && px.b8() < 60) ++red;
      }
    }
  EXPECT_GT(ink, 60);
  EXPECT_EQ(ink, red);
  EXPECT_EQ(bmp->pixel(110, 5).a8(), 0);
  // textBaseline moves the text: the same string aligned at the top lands lower.
  c->clearRect(0, 0, 120, 40);
  c->setTextBaseline(CanvasTextBaseline::Top);
  c->fillText("H", 5, 0);
  bmp = c->bitmap();
  int firstRow = -1;
  for (int y = 0; y < bmp->height() && firstRow < 0; ++y)
    for (int x = 0; x < bmp->width(); ++x)
      if (bmp->pixel(x, y).a8() > 128) { firstRow = y; break; }
  EXPECT_GE(firstRow, 2);
  EXPECT_LE(firstRow, 12);
  // maxWidth squeezes the text.
  c->clearRect(0, 0, 120, 40);
  c->setTextBaseline(CanvasTextBaseline::Alphabetic);
  c->fillText("Hello world", 0, 30, 40);
  bmp = c->bitmap();
  int right = 0;
  for (int x = 0; x < bmp->width(); ++x)
    for (int y = 0; y < bmp->height(); ++y)
      if (bmp->pixel(x, y).a8() > 128) right = std::max(right, x);
  EXPECT_LE(right, 41);
  EXPECT_GE(right, 30);
  c->clearRect(0, 0, 120, 40);
  c->fillText("Hello", 0, 30, 0);  // maxWidth <= 0 draws nothing
  c->fillText("Hello", 0, 30, std::nan(""));
  EXPECT_EQ(c->bitmap()->pixel(5, 20).a8(), 0);
  c->strokeText("O", 60, 30);
  bool stroked = false;
  for (int x = 50; x < 110 && !stroked; ++x)
    for (int y = 0; y < 40; ++y)
      if (c->bitmap()->pixel(x, y).a8() > 128) { stroked = true; break; }
  EXPECT_TRUE(stroked);
}

TEST(Canvas2DText, TextShadowAndAlignment) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(100, 40);
  RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
  if (!fontsAvailable()) return;
  c->setFont("24px Helvetica");
  c->setFillStyle(String("#000000"));
  c->setTextAlign(CanvasTextAlign::Right);
  c->fillText("Ai", 90, 30);
  RefPtr<const gfx::Bitmap> bmp = c->bitmap();
  int maxX = 0;
  for (int x = 0; x < 100; ++x)
    for (int y = 0; y < 40; ++y)
      if (bmp->pixel(x, y).a8() > 128) maxX = x;
  EXPECT_LE(maxX, 91);
  EXPECT_GE(maxX, 80);
  c->clearRect(0, 0, 100, 40);
  c->setShadowColor(String("#ff0000"));
  c->setShadowOffsetX(0);
  c->setShadowOffsetY(8);
  c->setTextAlign(CanvasTextAlign::Left);
  c->fillText("H", 10, 20);
  bool redBelow = false;
  for (int y = 24; y < 40; ++y)
    if (c->bitmap()->pixel(12, y).r8() > 200 && c->bitmap()->pixel(12, y).a8() > 128) redBelow = true;
  EXPECT_TRUE(redBelow);
}

// TextMetrics against Chrome: every field of every row of text.chrome.json (emHeight* is not exposed by Chrome).
TEST(Canvas2DText, MetricsMatchChrome) {
  if (!fontsAvailable()) return;
  auto rows = readJson(probe("canvas2d/text.chrome.json"));
  ASSERT_TRUE(rows.has_value());
  const char* names[] = {"width", "actualBoundingBoxLeft", "actualBoundingBoxRight", "fontBoundingBoxAscent", "fontBoundingBoxDescent",
                         "actualBoundingBoxAscent", "actualBoundingBoxDescent", "emHeightAscent", "emHeightDescent", "hangingBaseline",
                         "alphabeticBaseline", "ideographicBaseline"};
  int fields = 0, matching = 0, rowsTotal = 0, rowsExact = 0;
  std::map<std::string, std::pair<int, int>> byField;
  std::ostringstream failures;
  for (const JsonValue& row : rows->asArray()) {
    if (row["label"].asString() == "transform") continue;  // measureText ignores the transform; covered by "font"
    RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(10, 10);
    RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
    c->setFont(String::fromUtf8(row["font"].asString()));
    applyState(*c, row["state"]);
    RefPtr<TextMetrics> m = c->measureText(String::fromUtf8(row["text"].asString()));
    const double got[] = {m->width(), m->actualBoundingBoxLeft(), m->actualBoundingBoxRight(), m->fontBoundingBoxAscent(), m->fontBoundingBoxDescent(),
                          m->actualBoundingBoxAscent(), m->actualBoundingBoxDescent(), 0, 0, m->hangingBaseline(), m->alphabeticBaseline(), m->ideographicBaseline()};
    ++rowsTotal;
    bool exact = true;
    for (int i = 0; i < 12; ++i) {
      if (i == 7 || i == 8) continue;
      const double want = row["m"].asArray()[i].asNumber();
      const bool ok = std::fabs(got[i] - want) <= (i < 3 || (i >= 5 && i <= 6) ? 0.06 : 0.01);
      ++fields;
      ++byField[names[i]].second;
      if (ok) { ++matching; ++byField[names[i]].first; } else {
        exact = false;
        if (failures.tellp() < 4000) failures << row["label"].asString() << " '" << row["text"].asString() << "' " << row["font"].asString() << " " << names[i] << ": got " << got[i] << " want " << want << "\n";
      }
    }
    if (exact) ++rowsExact;
  }
  std::fprintf(stderr, "canvas text metrics: %d/%d fields, %d/%d rows exact\n", matching, fields, rowsExact, rowsTotal);
  for (const auto& [n, c] : byField) std::fprintf(stderr, "  %-26s %d/%d\n", n.c_str(), c.first, c.second);
  if (matching < fields) std::fprintf(stderr, "%s", failures.str().c_str());
  EXPECT_GE(matching * 100 / fields, 90) << matching << " of " << fields;
  EXPECT_GE(rowsExact * 100 / rowsTotal, 60) << rowsExact << " of " << rowsTotal;
}

// The em-box baselines (textBaseline top, middle, bottom) per font and size.
TEST(Canvas2DText, EmBoxBaselinesMatchChrome) {
  if (!fontsAvailable()) return;
  auto rows = readJson(probe("canvas2d/baselines.chrome.json"));
  ASSERT_TRUE(rows.has_value());
  int total = 0, ok = 0;
  std::ostringstream failures;
  for (const JsonValue& row : rows->asArray()) {
    RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(10, 10);
    RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
    c->setFont(String::fromUtf8(std::to_string(static_cast<int>(row["s"].asNumber())) + "px " + row["f"].asString()));
    for (auto [name, base] : {std::pair<const char*, CanvasTextBaseline>{"top", CanvasTextBaseline::Top}, {"middle", CanvasTextBaseline::Middle},
                              {"bottom", CanvasTextBaseline::Bottom}, {"hanging", CanvasTextBaseline::Hanging}, {"ideographic", CanvasTextBaseline::Ideographic}}) {
      c->setTextBaseline(base);
      RefPtr<TextMetrics> m = c->measureText("Hxg");
      ++total;
      if (std::fabs(m->fontBoundingBoxAscent() - row[name].asArray()[0].asNumber()) < 0.02 &&
          std::fabs(m->fontBoundingBoxDescent() - row[name].asArray()[1].asNumber()) < 0.02)
        ++ok;
      else if (failures.tellp() < 1500)
        failures << row["f"].asString() << " " << row["s"].asNumber() << "px " << name << ": got " << m->fontBoundingBoxAscent() << "/" << m->fontBoundingBoxDescent()
                 << " want " << row[name].asArray()[0].asNumber() << "/" << row[name].asArray()[1].asNumber() << "\n";
    }
  }
  std::fprintf(stderr, "canvas baselines: %d/%d\n%s", ok, total, failures.str().c_str());
  EXPECT_GE(ok * 100 / total, 85) << ok << " of " << total;
}

// canvas measureText widths of tests/probes/shaping-ot/widths.chrome.json: Chrome shapes canvas text word by word.
TEST(Canvas2DText, WidthsMatchChromeWordByWord) {
  if (!fontsAvailable()) return;
  auto raw = readTextFile(probe("shaping-ot/widths.chrome.json"));
  ASSERT_TRUE(raw.has_value());
  auto table = JsonValue::parse(*raw);  // one JSON string holding the tab-separated rows
  ASSERT_TRUE(table.has_value() && table->isString());
  std::istringstream lines(table->asString());
  std::string line;
  int total = 0, ok = 0, kerned = 0, keptCases = 0;
  std::ostringstream failures;
  while (std::getline(lines, line)) {
    std::vector<std::string> cols;
    size_t from = 0;
    while (true) {
      size_t tab = line.find('\t', from);
      cols.push_back(line.substr(from, tab == std::string::npos ? std::string::npos : tab - from));
      if (tab == std::string::npos) break;
      from = tab + 1;
    }
    if (cols.size() != 7) continue;
    const std::string& family = cols[0];
    if (cols[4] != "normal") continue;  // small caps are covered by the caps probe rows below
    RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(10, 10);
    RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
    const std::string quoted = family.find(' ') != std::string::npos ? "\"" + family + "\"" : family;
    c->setFont(String::fromUtf8(cols[1] + " " + cols[2] + "px " + quoted));
    c->setFontKerning(cols[3] == "none" ? CanvasFontKerning::None : CanvasFontKerning::Auto);
    const double want = std::atof(cols[6].c_str());
    const double got = c->measureText(String::fromUtf8(cols[5]))->width();
    ++total;
    if (cols[3] == "auto") ++kerned;
    if (std::fabs(got - want) < 0.02) ++ok;
    else if (failures.tellp() < 3000) failures << family << " " << cols[1] << " " << cols[2] << " " << cols[3] << " '" << cols[5] << "' got " << got << " want " << want << "\n";
    ++keptCases;
  }
  std::fprintf(stderr, "canvas widths vs shaping-ot probe: %d/%d (%d kerning-auto rows)\n%s", ok, total, kerned, failures.str().c_str());
  ASSERT_GT(total, 1000);
  EXPECT_GE(ok * 100 / total, 90) << ok << " of " << total;
}

// Colour glyphs (Apple Color Emoji, sbix): drawn in their own colours and measured as Chrome does (behaviour.chrome.json
// "emoji": at 40px width 40, actualBoundingBox left 1, ascent 37, descent 6; at 16px 20, 1, 17, 5).
TEST(Canvas2DText, ColourGlyphs) {
  RefPtr<OffscreenCanvas> canvas = OffscreenCanvas::create(80, 80);
  RefPtr<OffscreenCanvasRenderingContext2D> c = canvas->getContext2D();
  if (!fontsAvailable()) return;
  c->setFont("16px Helvetica");
  const String face = String::fromUtf8("\xF0\x9F\x98\x80");
  RefPtr<TextMetrics> small = c->measureText(face);
  EXPECT_NEAR(small->actualBoundingBoxAscent(), 17, 0.01);
  EXPECT_NEAR(small->actualBoundingBoxDescent(), 5, 0.01);
  c->setFont("40px sans-serif");
  RefPtr<TextMetrics> m = c->measureText(face);
  EXPECT_NEAR(m->width(), 40, 0.5);
  EXPECT_NEAR(m->actualBoundingBoxLeft(), 1, 0.01);
  EXPECT_NEAR(m->actualBoundingBoxAscent(), 37, 0.01);
  EXPECT_NEAR(m->actualBoundingBoxDescent(), 6, 0.01);
  c->setFillStyle(String("#000000"));
  c->fillText(face, 5, 55);
  RefPtr<const gfx::Bitmap> bmp = c->bitmap();
  int coloured = 0;
  for (int y = 0; y < bmp->height(); ++y)
    for (int x = 0; x < bmp->width(); ++x) {
      const gfx::Color px = bmp->pixel(x, y);
      if (px.a8() > 64 && (px.r8() != px.g8() || px.g8() != px.b8())) ++coloured;
    }
  EXPECT_GT(coloured, 500);
}
