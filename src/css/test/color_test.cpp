// css-color tests: <color> parsing and serialization against Chrome 155 (tests/probes/css-color/serialize.chrome.json, made
// by tests/probes/css-color/serialize.js), CSS Color 4/5 vectors, relative colors, color-mix(), computed values and
// untrusted-input sweeps.
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/parser/tokenizer.h"
#include "css/values/color_parser.h"
#include "framework/test.h"

using namespace web;
using namespace web::css;
using Mode = CSSColor::SerializeMode;

namespace {

RefPtr<const CSSColorValue> parse(const std::string& text, bool quirky = false) {
  return parseColorText(String::fromUtf8(text).view(), ParserContext{}, quirky);
}

// The context-free parse (two-argument parseColor): serializes per CSS Color 4 §15 exactly.
RefPtr<const CSSColorValue> parseSpec(const std::string& text) {
  auto tokens = TokenizedText::tokenize(String::fromUtf8(text).view(), TokenizerOptions{});
  TokenRange r = tokens->range();
  auto c = parseColor(r, ParserContext{});
  r.consumeWhitespace();
  return c && r.atEnd() ? c : nullptr;
}
std::string spec(const std::string& text) {
  auto c = parseSpec(text);
  return c ? c->cssText().toUtf8() : "<invalid>";
}
std::string chrome(const std::string& text) {
  auto c = parse(text);
  return c ? c->color().serialize(Mode::Chrome).toUtf8() : "<invalid>";
}
// Computed value, serialized as getComputedStyle does.
std::string computed(const std::string& text, bool dark = false) {
  auto c = parse(text);
  if (!c) return "<invalid>";
  ColorResolveContext ctx;
  ctx.currentColor = gfx::Color::fromRGBA8(1, 2, 3);
  ctx.darkColorScheme = dark;
  return computeColor(c->color(), ctx).serialize(Mode::Chrome).toUtf8();
}
gfx::Color resolved(const std::string& text, gfx::Color current = gfx::Color::black(), bool dark = false) {
  auto c = parse(text);
  if (!c) return gfx::Color(-1, -1, -1, -1);
  ColorResolveContext ctx;
  ctx.currentColor = current;
  ctx.darkColorScheme = dark;
  return resolveColor(c->color(), ctx);
}
bool accepts(const std::string& text) { return parse(text) != nullptr; }

// The rows of a probe in tests/probes/css-color: the file is one JSON string, a line per row, cells separated by tabs.
std::vector<std::vector<std::string>> probeRows(const char* file) {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/css-color/" + file);
  auto json = text ? JsonValue::parse(*text) : std::nullopt;
  if (!json || !json->isString()) return rows;
  std::vector<std::string> cells(1);
  for (char c : json->asString()) {
    if (c == '\n') {
      rows.push_back(std::move(cells));
      cells.assign(1, std::string());
    } else if (c == '\t') {
      cells.emplace_back();
    } else {
      cells.back() += c;
    }
  }
  if (cells.size() > 1) rows.push_back(std::move(cells));
  return rows;
}

// Chrome computes through Skia's matrices, which differ from the exact CSS Color 4 sample-code math by about 3e-4 relative
// (lab(54.29 80.8198 69.8997) against our lab(54.2905 80.8049 69.891) for red) and is off by up to 8e-3 for a98-rgb and
// prophoto-rgb. Numbers compare with that tolerance, everything else exactly.
bool sameColorText(const std::string& a, const std::string& b) {
  auto split = [](const std::string& s, std::string& skeleton, std::vector<double>& nums) {
    for (size_t i = 0; i < s.size();) {
      bool start = std::isdigit(static_cast<unsigned char>(s[i])) ||
                   ((s[i] == '-' || s[i] == '.') && i + 1 < s.size() && (std::isdigit(static_cast<unsigned char>(s[i + 1])) || s[i + 1] == '.'));
      if (start && (i == 0 || !std::isalpha(static_cast<unsigned char>(s[i - 1])) || s[i - 1] == 'e')) {
        char* end = nullptr;
        nums.push_back(std::strtod(s.c_str() + i, &end));
        skeleton += '#';
        i = static_cast<size_t>(end - s.c_str());
      } else {
        skeleton += s[i++];
      }
    }
  };
  std::string sa, sb;
  std::vector<double> na, nb;
  split(a, sa, na);
  split(b, sb, nb);
  if (sa != sb || na.size() != nb.size()) return false;
  bool wide = a.find("a98-rgb") != std::string::npos || a.find("prophoto") != std::string::npos;
  for (size_t i = 0; i < na.size(); ++i)
    if (std::fabs(na[i] - nb[i]) > (wide ? 1e-2 : 2e-4) + 4e-4 * std::fabs(na[i])) return false;
  return true;
}

}  // namespace

// Every input of the probe: acceptance (CSS.supports), the specified value (element.style.color), the computed value in the
// light and the dark scheme. A handful of Chrome behaviors are deliberately not reproduced (listed below).
TEST(CssColorChrome, ProbeParity) {
  auto rows = probeRows("serialize.chrome.json");
  ASSERT_GT(rows.size(), 300u);
  int total = 0, acceptOk = 0, specifiedOk = 0, specifiedTotal = 0, computedOk = 0, computedTotal = 0;
  std::vector<std::string> misses;
  for (const auto& row : rows) {
    ASSERT_EQ(row.size(), 5u);
    const std::string& input = row[0];
    const std::string &specifiedExpected = row[1], &light = row[2], &dark = row[3];
    bool supports = row[4] == "1";
    if (input.find("var(") != std::string::npos) continue;   // var() makes the declaration pending; property parsing owns it
    // CSS-wide keywords are not colors; hashless hex and `1` are quirks-mode only (supports is false).
    if (input == "inherit" || input == "initial" || input == "unset" || input == "revert") continue;
    ++total;
    bool ok = accepts(input) == supports;
    acceptOk += ok;
    if (!ok) misses.push_back("accept " + input + " expected " + (supports ? "valid" : "invalid"));
    if (!supports || !accepts(input)) continue;
    ++specifiedTotal;
    std::string got = chrome(input);
    bool same = sameColorText(got, specifiedExpected);
    specifiedOk += same;
    if (!same) misses.push_back("specified " + input + "\n      expected " + specifiedExpected + "\n      got      " + got);
    ++computedTotal;
    std::string cl = computed(input), cd = computed(input, true);
    bool c = sameColorText(cl, light) && sameColorText(cd, dark.empty() ? light : dark);
    computedOk += c;
    if (!c) misses.push_back("computed " + input + "\n      expected " + light + " | " + dark + "\n      got      " + cl + " | " + cd);
  }
  for (const std::string& m : misses) std::printf("  CssColorChrome miss: %s\n", m.c_str());
  std::printf("  CssColorChrome: accept %d/%d, specified %d/%d, computed %d/%d\n", acceptOk, total, specifiedOk, specifiedTotal,
              computedOk, computedTotal);
  EXPECT_EQ(acceptOk, total);   // Chrome 155 accepts exactly what we accept (var() excluded)
  EXPECT_GE(specifiedOk * 100.0 / specifiedTotal, 98.0);
  EXPECT_GE(computedOk * 100.0 / computedTotal, 98.5);
}

TEST(CssColorChrome, SystemColorsMatchProbe) {
  auto rows = probeRows("system.chrome.json");
  ASSERT_GT(rows.size(), 40u);
  int checked = 0;
  for (const auto& row : rows) {
    ASSERT_EQ(row.size(), 3u);
    if (row[1].empty()) {   // Chrome rejects the name (-webkit-text, -internal-*)
      EXPECT_FALSE(accepts(row[0])) << row[0];
      continue;
    }
    EXPECT_EQ(computed(row[0], false), row[1]) << row[0];
    EXPECT_EQ(computed(row[0], true), row[2]) << row[0];
    ++checked;
  }
  EXPECT_GE(checked, 44);
}

TEST(CssColorSpec, SerializationStyleFollowsTheEntryPoint) {
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(u"#0f08");
  TokenRange engine = t->range(), conformance = t->range();
  // The engine's three-argument parse (property parsing, consume::color) serializes like Chrome ...
  EXPECT_EQ(parseColor(engine, ParserContext{}, false)->cssText(), String("rgba(0, 255, 0, 0.533)"));
  // ... the context-free two-argument parse keeps Color 4's full precision (what the css-parsing-tests corpus expects).
  EXPECT_EQ(parseColor(conformance, ParserContext{})->cssText(), String("rgba(0, 255, 0, 0.533333)"));
  EXPECT_EQ(parse("#0f08")->cssText(), String("rgba(0, 255, 0, 0.533)"));
  EXPECT_EQ(spec("hsl(210 40 50)"), "rgb(76.5, 127.5, 178.5)");
  EXPECT_EQ(chrome("hsl(210 40 50)"), "rgb(77, 128, 179)");
  EXPECT_EQ(spec("lch(50 -10 30)"), "lch(50 -10 30)");     // kept as written
  EXPECT_EQ(chrome("lch(50 -10 30)"), "lch(50 0 30)");     // clamped like Chrome
  EXPECT_EQ(spec("red"), "rgb(255, 0, 0)");
  EXPECT_EQ(chrome("red"), "red");
  // The mode is not part of equality.
  EXPECT_TRUE(parse("#0f08")->color() == parseSpec("#0f08")->color());
}

TEST(CssColorSpec, HexAndNamed) {
  EXPECT_EQ(spec("#f00"), "rgb(255, 0, 0)");
  EXPECT_EQ(spec("#F00A"), "rgba(255, 0, 0, 0.666667)");
  EXPECT_EQ(spec("#12345678"), "rgba(18, 52, 86, 0.470588)");
  EXPECT_EQ(chrome("#F00A"), "rgba(255, 0, 0, 0.667)");
  EXPECT_EQ(spec("RebeccaPurple"), "rgb(102, 51, 153)");
  EXPECT_EQ(chrome("RebeccaPurple"), "rebeccapurple");
  EXPECT_EQ(chrome("transparent"), "transparent");
  EXPECT_EQ(spec("transparent"), "rgba(0, 0, 0, 0)");
  EXPECT_EQ(spec("currentColor"), "currentcolor");
  EXPECT_FALSE(accepts("#12"));
  EXPECT_FALSE(accepts("#12345"));
  EXPECT_FALSE(accepts("#ggg"));
  EXPECT_FALSE(accepts("redd"));
  EXPECT_FALSE(accepts("red blue"));
  EXPECT_TRUE(parse("ff0000", true) != nullptr);
  EXPECT_FALSE(accepts("ff0000"));
  EXPECT_EQ(parse("123", true)->color().serialize(Mode::Chrome), String("rgb(17, 34, 51)"));
}

TEST(CssColorSpec, RgbSyntax) {
  EXPECT_EQ(chrome("rgb(255 0 0 / 50%)"), "rgba(255, 0, 0, 0.5)");
  EXPECT_EQ(chrome("rgba(255, 0, 0, 0.5)"), "rgba(255, 0, 0, 0.5)");
  EXPECT_EQ(chrome("rgb(100%, 0%, 0%)"), "rgb(255, 0, 0)");
  EXPECT_EQ(chrome("rgb(1.5, 2.5, 3.5)"), "rgb(2, 3, 4)");
  EXPECT_EQ(chrome("rgb(300 -5 0)"), "rgb(255, 0, 0)");
  EXPECT_EQ(chrome("rgb(none 0 0)"), "rgb(0, 0, 0)");
  EXPECT_EQ(chrome("rgb(calc(100 + 155) 0 0)"), "rgb(255, 0, 0)");
  EXPECT_EQ(chrome("rgb(min(300, 255) 0 0)"), "rgb(255, 0, 0)");
  EXPECT_EQ(spec("rgb(0.5 127.5 254.5)"), "rgb(0.5, 127.5, 254.5)");
  EXPECT_FALSE(accepts("rgb(100%, 0, 0)"));       // legacy syntax: numbers and percentages do not mix
  EXPECT_FALSE(accepts("rgb(255, none, 0)"));      // legacy syntax: no none
  EXPECT_FALSE(accepts("rgb(255, 0, 0 / 0.5)"));   // commas and slash do not mix
  EXPECT_FALSE(accepts("rgb(255 0, 0)"));
  EXPECT_FALSE(accepts("rgb(255,0,0,)"));
  EXPECT_FALSE(accepts("rgb(1px 2 3)"));
  EXPECT_FALSE(accepts("rgb(1deg 2 3)"));
  EXPECT_FALSE(accepts("rgb()"));
  EXPECT_FALSE(accepts("rgb(1 2)"));
  EXPECT_FALSE(accepts("rgb(1 2 3 4)"));
  EXPECT_EQ(chrome("RGB(1 2 3)"), "rgb(1, 2, 3)");
  EXPECT_EQ(chrome("rgb(1 2 3/0.5)"), "rgba(1, 2, 3, 0.5)");
}

TEST(CssColorSpec, HslHwb) {
  EXPECT_EQ(chrome("hsl(120, 100%, 50%)"), "rgb(0, 255, 0)");
  EXPECT_EQ(chrome("hsl(0.5turn 100% 50%)"), "rgb(0, 255, 255)");
  EXPECT_EQ(chrome("hsl(2rad 50% 50%)"), "rgb(75, 191, 64)");
  EXPECT_EQ(chrome("hsl(-120 100% 50%)"), "rgb(0, 0, 255)");
  EXPECT_EQ(chrome("hsl(120 -50% 50%)"), "rgb(128, 128, 128)");
  EXPECT_FALSE(accepts("hsl(120, 100, 50)"));   // legacy hsl needs percentages
  EXPECT_FALSE(accepts("hsl(120deg, 100%)"));
  EXPECT_EQ(chrome("hwb(120 10% 20%)"), "rgb(26, 204, 26)");
  EXPECT_EQ(chrome("hwb(0 100% 100%)"), "rgb(128, 128, 128)");
  EXPECT_FALSE(accepts("hwb(120, 0%, 0%)"));
  EXPECT_EQ(spec("hsl(none 100 44 / 1)"), "rgb(224.4, 0, 0)");
}

TEST(CssColorSpec, LabFamilyAndColorFunction) {
  EXPECT_EQ(chrome("lab(110 0 0)"), "lab(100 0 0)");
  EXPECT_EQ(spec("lab(110 0 0)"), "lab(110 0 0)");     // the corpus keeps out-of-range lightness
  EXPECT_EQ(chrome("lch(50% 80 -30)"), "lch(50 80 330)");
  EXPECT_EQ(chrome("lch(50% -10 30)"), "lch(50 0 30)");
  EXPECT_EQ(chrome("oklab(1.5 0 0)"), "oklab(1 0 0)");
  EXPECT_EQ(chrome("oklch(70% 0.1 120 / 20%)"), "oklch(0.7 0.1 120 / 0.2)");
  EXPECT_EQ(chrome("lab(none 40 59.5)"), "lab(none 40 59.5)");
  EXPECT_EQ(chrome("color(srgb 1.5 -0.5 0)"), "color(srgb 1.5 -0.5 0)");
  EXPECT_EQ(chrome("color(xyz 0.5 0.25 0.125)"), "color(xyz-d65 0.5 0.25 0.125)");
  EXPECT_EQ(chrome("color(SRGB 1 0 0)"), "color(srgb 1 0 0)");
  EXPECT_EQ(chrome("color(srgb 0.1234567 0.7654321 0.5)"), "color(srgb 0.123457 0.765432 0.5)");
  EXPECT_FALSE(accepts("color(srgb 1 0)"));
  EXPECT_FALSE(accepts("color(foo 1 0 0)"));
  EXPECT_FALSE(accepts("color(--custom 1 0 0)"));
  EXPECT_FALSE(accepts("device-cmyk(0 0 0 0)"));
  EXPECT_FALSE(accepts("color(srgb, 1, 0, 0)"));
}

TEST(CssColorSpec, MathInComponents) {
  EXPECT_EQ(chrome("rgb(calc(50% * 2) 0 0)"), "rgb(255, 0, 0)");
  EXPECT_EQ(chrome("rgb(0 0 0 / calc(0.25 * 2))"), "rgba(0, 0, 0, 0.5)");
  EXPECT_EQ(chrome("hsl(calc(60 * 2) 100% 50%)"), "rgb(0, 255, 0)");
  EXPECT_EQ(chrome("lab(calc(25 * 2) 0 0)"), "lab(50 0 0)");
  EXPECT_EQ(chrome("lch(50 10 calc(1turn / 4))"), "lch(50 10 90)");
  EXPECT_EQ(chrome("color(srgb clamp(0, 2, 1) round(up, 0.2, 0.5) pow(2, 3))"), "color(srgb 1 0.5 8)");
  EXPECT_EQ(chrome("color(srgb calc(pi - pi) sin(90deg) cos(0))"), "color(srgb 0 1 1)");
  EXPECT_EQ(chrome("color(srgb calc(NaN) 0 0)"), "color(srgb 0 0 0)");
  EXPECT_FALSE(accepts("rgb(calc(1px) 2 3)"));
  EXPECT_FALSE(accepts("rgb(calc(1 + 50%) 2 3)"));
  EXPECT_FALSE(accepts("rgb(calc(1+2) 2 3)"));   // + needs whitespace
  EXPECT_FALSE(accepts("rgb(calc(1 / 0px) 2 3)"));
  EXPECT_FALSE(accepts("rgb(sqrt(1px) 2 3)"));
  EXPECT_FALSE(accepts("rgb(foo(1) 2 3)"));
  EXPECT_FALSE(accepts("rgb(calc() 2 3)"));
}

TEST(CssColorSpec, RelativeColors) {
  EXPECT_TRUE(sameColorText(computed("rgb(from red r g b)"), "color(srgb 1 0 0)")) << computed("rgb(from red r g b)");
  EXPECT_TRUE(sameColorText(computed("rgb(from #123456 r g 255)"), "color(srgb 0.0705882 0.203922 1)")) << computed("rgb(from #123456 r g 255)");
  EXPECT_TRUE(sameColorText(computed("rgb(from red calc(r / 2) calc(g + 100) b)"), "color(srgb 0.5 0.392157 0)")) << computed("rgb(from red calc(r / 2) calc(g + 100) b)");
  EXPECT_TRUE(sameColorText(computed("hsl(from red calc(h + 120) s l)"), "color(srgb 0 1 0)")) << computed("hsl(from red calc(h + 120) s l)");
  EXPECT_TRUE(sameColorText(computed("hsl(from blue h 50 50)"), "color(srgb 0.25 0.25 0.75)")) << computed("hsl(from blue h 50 50)");
  EXPECT_TRUE(sameColorText(computed("lab(from red l a b)"), "lab(54.29 80.8198 69.8997)")) << computed("lab(from red l a b)");
  EXPECT_TRUE(sameColorText(computed("oklch(from red l c calc(h + 180))"), "oklch(0.627966 0.257704 209.235)")) << computed("oklch(from red l c calc(h + 180))");
  EXPECT_TRUE(sameColorText(computed("color(from red display-p3 r g b)"), "color(display-p3 0.91753 0.200241 0.138502)")) << computed("color(from red display-p3 r g b)");
  EXPECT_TRUE(sameColorText(computed("rgb(from color(display-p3 1 0 0) r g b)"), "color(srgb 1.09302 -0.22669 -0.150073)")) << computed("rgb(from color(display-p3 1 0 0) r g b)");
  EXPECT_TRUE(sameColorText(computed("rgb(from currentcolor r g b)"), "color(srgb 0.00392157 0.00784314 0.0117647)")) << computed("rgb(from currentcolor r g b)");
  EXPECT_TRUE(sameColorText(computed("rgb(from red none g b)"), "color(srgb none 0 0)")) << computed("rgb(from red none g b)");
  EXPECT_TRUE(sameColorText(computed("rgb(from rgb(10 20 30 / 0.5) calc(r + 10) g b / alpha)"), "color(srgb 0.0784314 0.0784314 0.117647 / 0.5)")) << computed("rgb(from rgb(10 20 30 / 0.5) calc(r + 10) g b / alpha)");
  EXPECT_EQ(chrome("rgb(from red r g b / alpha)"), "rgb(from red r g b / alpha)");
  EXPECT_EQ(chrome("color(from red xyz x y z)"), "color(from red xyz-d65 x y z)");
  EXPECT_FALSE(accepts("rgb(from red h s l)"));
  EXPECT_FALSE(accepts("hsl(from red r g b)"));
  EXPECT_FALSE(accepts("rgb(from red r g)"));
  EXPECT_FALSE(accepts("rgb(from red)"));
  EXPECT_FALSE(accepts("rgb(from r g b)"));
  EXPECT_FALSE(accepts("rgb(from red r, g, b)"));
  EXPECT_FALSE(accepts("rgb(from red r g b q)"));
  EXPECT_FALSE(accepts("color(from red r g b)"));   // the space is required
}

TEST(CssColorSpec, ColorMix) {
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, red, blue)"), "color(srgb 0.5 0 0.5)")) << computed("color-mix(in srgb, red, blue)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, red 25%, blue)"), "color(srgb 0.25 0 0.75)")) << computed("color-mix(in srgb, red 25%, blue)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, red 25%, blue 25%)"), "color(srgb 0.5 0 0.5 / 0.5)")) << computed("color-mix(in srgb, red 25%, blue 25%)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, red 60%, blue 60%)"), "color(srgb 0.5 0 0.5)")) << computed("color-mix(in srgb, red 60%, blue 60%)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, red 0%, blue 0%)"), "color(srgb 0.5 0 0.5 / 0)")) << computed("color-mix(in srgb, red 0%, blue 0%)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, red, blue 0%)"), "color(srgb 1 0 0)")) << computed("color-mix(in srgb, red, blue 0%)");
  EXPECT_TRUE(sameColorText(computed("color-mix(red, blue)"), "oklab(0.539974 0.0962086 -0.0928316)")) << computed("color-mix(red, blue)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in lab, red, blue)"), "lab(41.9277 74.5607 -21.0676)")) << computed("color-mix(in lab, red, blue)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in hsl, red, blue)"), "color(srgb 1 0 1)")) << computed("color-mix(in hsl, red, blue)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in hsl longer hue, red, blue)"), "color(srgb 0 1 0)")) << computed("color-mix(in hsl longer hue, red, blue)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in oklch, oklch(0.5 0.2 350), oklch(0.5 0.2 10))"), "oklch(0.5 0.2 0)")) << computed("color-mix(in oklch, oklch(0.5 0.2 350), oklch(0.5 0.2 10))");
  EXPECT_TRUE(sameColorText(computed("color-mix(in oklch longer hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))"), "oklch(0.5 0.2 180)")) << computed("color-mix(in oklch longer hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))");
  EXPECT_TRUE(sameColorText(computed("color-mix(in oklch increasing hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))"), "oklch(0.5 0.2 0)")) << computed("color-mix(in oklch increasing hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))");
  EXPECT_TRUE(sameColorText(computed("color-mix(in oklch decreasing hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))"), "oklch(0.5 0.2 180)")) << computed("color-mix(in oklch decreasing hue, oklch(0.5 0.2 350), oklch(0.5 0.2 10))");
  EXPECT_TRUE(sameColorText(computed("color-mix(in lch, lch(50 50 none), lch(50 50 100))"), "lch(50 50 100)")) << computed("color-mix(in lch, lch(50 50 none), lch(50 50 100))");
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, transparent, red)"), "color(srgb 1 0 0 / 0.5)")) << computed("color-mix(in srgb, transparent, red)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, currentcolor, red)"), "color(srgb 0.501961 0.00392157 0.00588235)")) << computed("color-mix(in srgb, currentcolor, red)");
  EXPECT_TRUE(sameColorText(computed("color-mix(in srgb, red, color-mix(in srgb, blue, lime))"), "color(srgb 0.5 0.25 0.25)")) << computed("color-mix(in srgb, red, color-mix(in srgb, blue, lime))");
  EXPECT_TRUE(sameColorText(computed("color-mix(in xyz, red, blue)"), "color(xyz-d65 0.296439 0.142411 0.484861)")) << computed("color-mix(in xyz, red, blue)");
  EXPECT_EQ(chrome("color-mix(in srgb, red 25%, blue)"), "color-mix(in srgb, red 25%, blue 75%)");
  EXPECT_EQ(chrome("color-mix(in srgb, red, blue 50%)"), "color-mix(in srgb, red, blue)");
  EXPECT_EQ(chrome("color-mix(in oklab, red, blue)"), "color-mix(red, blue)");
  EXPECT_EQ(chrome("color-mix(in hsl shorter hue, red, blue)"), "color-mix(in hsl, red, blue)");
  EXPECT_EQ(chrome("color-mix(in srgb, red 30%, 70% blue)"), "color-mix(in srgb, red 30%, blue 70%)");
  EXPECT_FALSE(accepts("color-mix(in srgb, red 150%, blue)"));
  EXPECT_FALSE(accepts("color-mix(in srgb, red -10%, blue)"));
  EXPECT_FALSE(accepts("color-mix(in srgb red, blue)"));
  EXPECT_FALSE(accepts("color-mix(in srgb shorter hue, red, blue)"));   // hue method only for polar spaces
  EXPECT_FALSE(accepts("color-mix(in foo, red, blue)"));
  EXPECT_FALSE(accepts("color-mix(in srgb, red)"));
  EXPECT_FALSE(accepts("color-mix(in srgb, red 10% 20%, blue)"));
}

TEST(CssColorSpec, LightDarkSystemContrast) {
  EXPECT_EQ(computed("light-dark(red, blue)"), "rgb(255, 0, 0)");
  EXPECT_EQ(computed("light-dark(red, blue)", true), "rgb(0, 0, 255)");
  EXPECT_EQ(computed("light-dark(currentcolor, canvas)"), "rgb(1, 2, 3)");
  EXPECT_EQ(computed("light-dark(currentcolor, canvas)", true), "rgb(18, 18, 18)");
  EXPECT_EQ(computed("light-dark(light-dark(red, blue), green)", true), "rgb(0, 128, 0)");
  EXPECT_EQ(chrome("light-dark(rgb(1 2 3), #fff)"), "light-dark(rgb(1, 2, 3), rgb(255, 255, 255))");
  EXPECT_FALSE(accepts("light-dark(red)"));
  EXPECT_FALSE(accepts("light-dark(red, blue, green)"));
  EXPECT_FALSE(accepts("light-dark(1, 2)"));
  EXPECT_EQ(computed("contrast-color(white)"), "rgb(0, 0, 0)");
  EXPECT_EQ(computed("contrast-color(#777)"), "rgb(0, 0, 0)");
  EXPECT_EQ(computed("contrast-color(blue)"), "rgb(255, 255, 255)");
  EXPECT_EQ(chrome("contrast-color(#777)"), "contrast-color(rgb(119, 119, 119))");
  EXPECT_EQ(chrome("CanvasText"), "canvastext");
  EXPECT_EQ(computed("Highlight"), "rgba(128, 188, 254, 0.6)");
}

TEST(CssColorResolve, UnresolvedFormsAndContext) {
  auto cur = parse("color-mix(in srgb, currentcolor, white)");
  ASSERT_TRUE(cur != nullptr);
  EXPECT_TRUE(colorDependsOnContext(cur->color()));
  EXPECT_FALSE(colorDependsOnContext(parse("color-mix(in srgb, red, white)")->color()));
  EXPECT_TRUE(colorDependsOnContext(parse("light-dark(red, blue)")->color()));
  EXPECT_FALSE(colorDependsOnContext(parse("rgb(from red r g b)")->color()));
  EXPECT_TRUE(colorDependsOnContext(parse("rgb(from currentcolor r g b)")->color()));
  gfx::Color c = resolved("color-mix(in srgb, currentcolor, white)", gfx::Color::fromRGBA8(0, 0, 0));
  EXPECT_NEAR(c.r, 0.5, 1e-6);
  EXPECT_EQ(resolved("light-dark(red, blue)", gfx::Color::black(), true), gfx::Color(0, 0, 1, 1));
  // A custom system palette (forced colors) wins over the built-in one.
  auto sys = parse("canvastext");
  ColorResolveContext ctx;
  ctx.systemColor = [](Keyword, bool) { return std::optional<gfx::Color>(gfx::Color(1, 1, 0, 1)); };
  EXPECT_EQ(resolveColor(sys->color(), ctx), gfx::Color(1, 1, 0, 1));
}

TEST(CssColorResolve, GamutMapsWideColors) {
  gfx::Color p3 = resolved("color(display-p3 1 0 0)");
  EXPECT_TRUE(p3.r >= 0 && p3.r <= 1 && p3.g >= 0 && p3.g <= 1 && p3.b >= 0 && p3.b <= 1);
  EXPECT_GT(p3.r, 0.9f);   // still strongly red after chroma reduction
  gfx::Color in = resolved("color(display-p3 0.5 0.5 0.5)");
  EXPECT_NEAR(in.r, 0.5, 0.01);   // gray stays gray
  EXPECT_NEAR(in.g, in.r, 1e-3);
  gfx::Color lab = resolved("lab(54.29 80.8 69.9)");
  EXPECT_NEAR(lab.r, 1, 0.01);
  EXPECT_NEAR(lab.g, 0, 0.02);
  EXPECT_EQ(resolved("oklch(1 0.3 120)"), gfx::Color::white());      // L >= 1 is white
  EXPECT_EQ(resolved("oklch(0 0.3 120)"), gfx::Color::black());
  gfx::Color none = resolved("rgb(from red none g b)");
  EXPECT_EQ(none.r, 0);
  EXPECT_EQ(resolved("rgb(1 2 3 / none)").a, 0);
}

TEST(CssColorSpec, LegacyFlag) {
  for (const char* legacy : {"red", "#123", "rgb(1 2 3)", "hsl(1 2% 3%)", "hwb(1 2% 3%)", "currentcolor", "canvas", "transparent",
                              "light-dark(red, #fff)"})
    EXPECT_TRUE(parse(legacy)->color().isLegacy()) << legacy;
  for (const char* modern : {"lab(1 2 3)", "oklch(1 0 0)", "color(srgb 1 0 0)", "color-mix(in srgb, red, blue)", "rgb(from red r g b)",
                              "contrast-color(red)", "light-dark(red, lab(1 2 3))"})
    EXPECT_FALSE(parse(modern)->color().isLegacy()) << modern;
}

TEST(CssColorSpec, EqualityAndCssText) {
  EXPECT_TRUE(parse("color-mix(in srgb, red, blue)")->color() == parse("color-mix(in srgb , red , blue)")->color());
  EXPECT_FALSE(parse("color-mix(in srgb, red, blue)")->color() == parse("color-mix(in lab, red, blue)")->color());
  EXPECT_TRUE(parse("rgb(from red r g b)")->color() == parse("rgb(from red r g b)")->color());
  EXPECT_FALSE(parse("rgb(from red r g b)")->color() == parse("rgb(from red g r b)")->color());
  EXPECT_EQ(parse("lab(50% 40 59.5)")->cssText(), String("lab(50 40 59.5)"));
  EXPECT_TRUE(parse("red")->equals(*parse("RED")));
}

// Untrusted input: every prefix and several corruptions of every probe input parse (or fail) without crashing, and deep
// nesting is bounded.
TEST(CssColorFuzz, TruncationAndCorruptionSweep) {
  auto rows = probeRows("serialize.chrome.json");
  ASSERT_GT(rows.size(), 300u);
  const char junk[] = {'(', ')', ',', '/', ' ', '%', '-', 'e', '"', '\\', '#', '1', 'x'};
  size_t parsed = 0, runs = 0;
  for (const auto& row : rows) {
    const std::string& s = row[0];
    for (size_t n = 0; n <= s.size(); ++n) {
      auto c = parse(s.substr(0, n), n % 2 == 0);
      parsed += c != nullptr;
      if (c) (void)c->color().serialize(Mode::Chrome), (void)c->color().serialize(Mode::Spec);
      ++runs;
    }
    for (size_t i = 0; i < s.size(); ++i) {
      for (char j : junk) {
        std::string t = s;
        t[i] = j;
        auto c = parse(t);
        if (c) {
          ColorResolveContext ctx;
          (void)resolveColor(c->color(), ctx);
          (void)c->color().serialize(Mode::Chrome);
        }
        ++runs;
      }
    }
  }
  EXPECT_GT(runs, 20000u);
  EXPECT_GT(parsed, 100u);
}

TEST(CssColorFuzz, DeepNestingAndHugeValues) {
  std::string deepMix = "red";
  for (int i = 0; i < 200; ++i) deepMix = "color-mix(in srgb, " + deepMix + ", blue)";
  EXPECT_FALSE(accepts(deepMix));   // nesting is capped
  std::string shallow = "red";
  for (int i = 0; i < 10; ++i) shallow = "color-mix(in srgb, " + shallow + ", blue)";
  auto c = parse(shallow);
  ASSERT_TRUE(c != nullptr);
  ColorResolveContext ctx;
  (void)resolveColor(c->color(), ctx);
  std::string deepCalc = "1";
  for (int i = 0; i < 500; ++i) deepCalc = "(" + deepCalc + " + 1)";
  EXPECT_FALSE(accepts("rgb(calc(" + deepCalc + ") 0 0)"));
  std::string longChain = "1";
  for (int i = 0; i < 20000; ++i) longChain += " + 1";   // a left-deep tree would overflow a recursive evaluator
  EXPECT_FALSE(accepts("rgb(calc(" + longChain + ") 0 0)"));
  std::string okChain = "1";
  for (int i = 0; i < 100; ++i) okChain += " + 1";
  EXPECT_EQ(chrome("color(srgb calc(" + okChain + ") 0 0)"), "color(srgb 101 0 0)");
  std::string wide = "rgb(" + std::string(300, '9') + " 0 0)";   // 1e300 clamps instead of overflowing
  EXPECT_EQ(chrome(wide), "rgb(255, 0, 0)");
  EXPECT_EQ(chrome("color(srgb 1e308 -1e308 0)").substr(0, 11), "color(srgb ");
  EXPECT_EQ(chrome("rgb(calc(1 / 0) 0 0)"), "rgb(255, 0, 0)");
  EXPECT_EQ(chrome("rgb(calc(infinity) calc(-infinity) calc(NaN))"), "rgb(255, 0, 0)");
  std::string relDeep = "red";
  for (int i = 0; i < 60; ++i) relDeep = "rgb(from " + relDeep + " r g b)";
  EXPECT_FALSE(accepts(relDeep));
}
