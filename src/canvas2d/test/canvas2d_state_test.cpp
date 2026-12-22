// The attribute grammar of the 2D context against Chrome 157 (tests/probes/canvas2d/state.chrome.json): colour parsing and
// serialization, the font / filter / letterSpacing getters, invalid assignments.
#include <cmath>
#include <sstream>

#include "base/file.h"
#include "base/json.h"
#include "canvas2d/offscreen_canvas.h"
#include "framework/test.h"

using namespace web;
using namespace web::canvas2d;

namespace {

JsonValue stateProbe() {
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/canvas2d/state.chrome.json");
  auto outer = JsonValue::parse(text ? *text : std::string());
  auto inner = outer && outer->isString() ? JsonValue::parse(outer->asString()) : std::nullopt;
  return inner ? *inner : JsonValue();
}

RefPtr<OffscreenCanvasRenderingContext2D> fresh() {
  static std::vector<RefPtr<OffscreenCanvas>> keepAlive;  // a context refers to its canvas
  keepAlive.push_back(OffscreenCanvas::create(10, 10));
  return keepAlive.back()->getContext2D();
}

template <class F>
void checkTable(const JsonValue& table, const char* what, F&& produce) {
  int total = 0, ok = 0;
  std::ostringstream failures;
  for (const auto& [input, expected] : table.asObject()) {
    ++total;
    const std::string got = produce(input);
    if (got == expected.asString()) ++ok;
    else failures << "  " << what << " '" << input << "': got '" << got << "' want '" << expected.asString() << "'\n";
  }
  EXPECT_EQ(ok, total) << "\n" << failures.str();
}

}  // namespace

TEST(Canvas2DState, ColourSerializationMatchesChrome) {
  JsonValue probe = stateProbe();
  ASSERT_TRUE(probe.isObject());
  checkTable(probe["fill"], "fillStyle", [](const std::string& input) {
    RefPtr<OffscreenCanvasRenderingContext2D> c = fresh();
    c->setFillStyle(String("#123456"));
    c->setFillStyle(String::fromUtf8(input));
    return std::get<String>(c->fillStyle()).toUtf8();
  });
  checkTable(probe["shadow"], "shadowColor", [](const std::string& input) {
    RefPtr<OffscreenCanvasRenderingContext2D> c = fresh();
    c->setShadowColor(String::fromUtf8(input));
    return c->shadowColor().toUtf8();
  });
}

TEST(Canvas2DState, FontGetterMatchesChrome) {
  JsonValue probe = stateProbe();
  ASSERT_TRUE(probe.isObject());
  checkTable(probe["font"], "font", [](const std::string& input) {
    RefPtr<OffscreenCanvasRenderingContext2D> c = fresh();
    c->setFont(String("10px sans-serif"));
    c->setFont(String::fromUtf8(input));
    std::string got = c->font().toUtf8();
    // The probe's canvas was a <canvas> (percentages of 10px); an OffscreenCanvas resolves them to 0 (Chrome:
    // review2.chrome.json "offscreenFonts"). Element percentages are covered by tests/bindings/canvas/text.js.
    if (input == "120% sans-serif") {
      EXPECT_EQ(got, "0px sans-serif");
      got = "12px sans-serif";
    }
    return got;
  });
}

TEST(Canvas2DState, FilterAndSpacingMatchChrome) {
  JsonValue probe = stateProbe();
  ASSERT_TRUE(probe.isObject());
  checkTable(probe["filter"], "filter", [](const std::string& input) {
    RefPtr<OffscreenCanvasRenderingContext2D> c = fresh();
    c->setFilter(String::fromUtf8(input));
    return c->filter().toUtf8();
  });
  checkTable(probe["spacing"], "letterSpacing", [](const std::string& input) {
    RefPtr<OffscreenCanvasRenderingContext2D> c = fresh();
    c->setLetterSpacing(String::fromUtf8(input));
    return c->letterSpacing().toUtf8();
  });
}

TEST(Canvas2DState, NumbersAndDashesMatchChrome) {
  JsonValue probe = stateProbe();
  ASSERT_TRUE(probe.isObject());
  RefPtr<OffscreenCanvasRenderingContext2D> c = fresh();
  const double nan = std::nan(""), inf = HUGE_VAL;
  c->setGlobalAlpha(0.5);
  c->setGlobalAlpha(2);
  c->setGlobalAlpha(-1);
  c->setGlobalAlpha(nan);
  c->setGlobalAlpha(inf);
  EXPECT_EQ(c->globalAlpha(), 0.5);
  c->setLineWidth(0);
  c->setLineWidth(-1);
  c->setLineWidth(nan);
  EXPECT_EQ(c->lineWidth(), 1.0);
  c->setMiterLimit(0);
  EXPECT_EQ(c->miterLimit(), 10.0);
  c->setShadowBlur(-1);
  EXPECT_EQ(c->shadowBlur(), 0.0);
  c->setLineDash({1, 2, 3});
  EXPECT_EQ(c->getLineDash().size(), 6u);
  c->setLineDash({1, nan});
  EXPECT_EQ(c->getLineDash().size(), 6u);
  c->setLineDash(std::vector<double>(100000, 1.0));  // an absurd dash array is ignored, not stored
  EXPECT_EQ(c->getLineDash().size(), 6u);
  const JsonValue& dash = probe["dash"];
  EXPECT_EQ(dash["odd"].asArray().size(), 6u);
}

TEST(Canvas2DState, ColourParsingReportsTheSrgbPaintColour) {
  std::optional<ParsedCanvasColor> p = parseCanvasColor(String("rgba(1, 2, 3, 0.5)"), gfx::Color::black());
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->color.r8(), 1);
  EXPECT_NEAR(p->color.a, 0.5, 0.01);
  p = parseCanvasColor(String("currentcolor"), gfx::Color::fromRGBA8(9, 8, 7, 255));
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->serialized, String("#090807"));
  p = parseCanvasColor(String("color(display-p3 1 0 0)"), gfx::Color::black());
  ASSERT_TRUE(p.has_value());
  EXPECT_EQ(p->serialized, String("color(display-p3 1 0 0)"));
  EXPECT_GT(p->color.r8(), 240);  // gamut-mapped to sRGB for painting
  EXPECT_FALSE(parseCanvasColor(String("red blue"), gfx::Color::black()).has_value());
  EXPECT_FALSE(parseCanvasColor(String(""), gfx::Color::black()).has_value());
}
