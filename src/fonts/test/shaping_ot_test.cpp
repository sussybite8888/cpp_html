// shaping-ot tests: the OpenType engine on hand-built GSUB/GPOS/GDEF tables, system fonts against Chrome
// (canvas measureText widths, DOM Range widths inside ligatures and vertical inline sizes captured with
// chrome_ref.mjs --probe into tests/probes/shaping-ot/) and against hb-shape glyph by glyph when it exists,
// itemization (scripts, brackets, orientation, emoji, fonts), ShapeResult caret/hit-test splitting and
// corruption sweeps over real layout tables.
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <unistd.h>

#include "base/file.h"
#include "base/json.h"
#include "base/utf.h"
#include "fonts/font.h"
#include "fonts/font_data.h"
#include "fonts/opentype/sfnt.h"
#include "fonts/shaper.h"
#include "fonts/shaping/emoji.h"
#include "fonts/shaping/ot_apply.h"
#include "fonts/shaping/ot_layout.h"
#include "fonts/shaping/ot_shape.h"
#include "fonts/shaping/script_data.h"
#include "framework/test.h"
#include "unicode/properties.h"

using namespace web;
using namespace web::fonts;

namespace {

// --- Chrome probes ---------------------------------------------------------------------------------------

std::vector<std::vector<std::string>> probeRows(const char* file) {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/shaping-ot/" + file);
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

FontDescription describe(const std::string& family, int weight, float size) {
  FontDescription d;
  d.families = {String::fromUtf8(family)};
  d.weight = weight;
  d.specifiedSize = d.computedSize = size;
  return d;
}

FontVariantCaps capsFrom(const std::string& v) {
  if (v == "small-caps") return FontVariantCaps::SmallCaps;
  if (v == "all-small-caps") return FontVariantCaps::AllSmallCaps;
  if (v == "petite-caps") return FontVariantCaps::PetiteCaps;
  if (v == "all-petite-caps") return FontVariantCaps::AllPetiteCaps;
  if (v == "unicase") return FontVariantCaps::Unicase;
  if (v == "titling-caps") return FontVariantCaps::TitlingCaps;
  return FontVariantCaps::Normal;
}

// Itemizes and shapes `text` the way layout and canvas do; returns the shaped runs.
std::vector<ShapeResult> shapeText(const FontDescription& desc, const String& text, const ItemizeOptions& io = {}) {
  RefPtr<FontList> list = FontCache::instance().fontList(desc, nullptr);
  std::vector<uint8_t> levels(text.length(), 0);
  std::vector<ShapeResult> out;
  for (const Run& run : itemize(text.view(), levels, *list, io)) {
    const Font& font = run.font ? *run.font : list->primaryFont();
    ShapeOptions o = shapeOptionsFor(desc, run.script, run.direction, run.orientation);
    out.push_back(shape(font, text.view(), run.start, run.end, o));
  }
  return out;
}

float widthOf(const std::vector<ShapeResult>& runs) {
  float w = 0;
  for (const ShapeResult& r : runs) w += r.width;
  return w;
}

float floor64(float x) { return std::floor(x * 64.f + 1e-3f) / 64.f; }

float canvasWidth(const FontDescription& desc, const String& text) {
  float w = 0;
  for (const auto& [s, e] : wordShapingRanges(text.view())) w += widthOf(shapeText(desc, text.substring(s, e - s)));
  return w;
}

}  // namespace

TEST(ShapingOT, ChromeMeasureTextWidths) {
  auto rows = probeRows("widths.chrome.json");
  ASSERT_OR_RETURN(!rows.empty());
  int compared = 0, failures = 0;
  std::map<std::string, std::pair<int, int>> perFamily;
  for (const auto& row : rows) {
    if (row.size() != 7) continue;
    FontDescription d = describe(row[0], std::stoi(row[1]), std::stof(row[2]));
    if (row[3] == "none") d.kerning = FontKerning::None;
    d.variantCaps = capsFrom(row[4]);
    String text = String::fromUtf8(row[5]);
    float ours = canvasWidth(d, text);
    double chrome = std::stod(row[6]);
    ++compared;
    auto& fam = perFamily[row[0]];
    ++fam.first;
    if (std::fabs(ours - chrome) > 0.01) {
      ++failures;
      ++fam.second;
      if (failures <= 40)
        std::printf("  %s %s %spx kern=%s caps=%s '%s': ours %.4f, Chrome %.4f\n", row[0].c_str(), row[1].c_str(),
                    row[2].c_str(), row[3].c_str(), row[4].c_str(), row[5].c_str(), ours, chrome);
    }
  }
  for (const auto& [family, counts] : perFamily)
    if (counts.second) std::printf("  %-22s %d of %d rows differ\n", family.c_str(), counts.second, counts.first);
  std::printf("  measureText: %d of %d probe rows equal Chrome within 0.01 px\n", compared - failures, compared);
  EXPECT_GE(compared, 1600);
  EXPECT_EQ(failures, 0);
}

// --- hb-shape comparisons ------------------------------------------------------------------------------------

namespace {

std::string hbShapePath() {
  for (const char* p : {"/opt/homebrew/bin/hb-shape", "/usr/local/bin/hb-shape", "/usr/bin/hb-shape"})
    if (access(p, X_OK) == 0) return p;
  return {};
}

// Runs hb-shape over `lines` (one buffer per line) at size = upem; one JSON array per line.
std::vector<std::string> hbShape(const std::string& hb, const std::string& path, int index, int upem,
                                 const std::vector<std::string>& lines, const std::string& extra) {
  std::vector<std::string> out;
  char dir[] = "/tmp/shaping_ot_hbXXXXXX";
  if (hb.empty() || !mkdtemp(dir)) return out;
  std::string textFile = std::string(dir) + "/lines.txt";
  if (FILE* tf = std::fopen(textFile.c_str(), "w")) {
    for (const std::string& w : lines) std::fprintf(tf, "%s\n", w.c_str());
    std::fclose(tf);
    std::string cmd = hb + " --font-file='" + path + "' --face-index=" + std::to_string(index) + " --font-size=" +
                      std::to_string(upem) + " --font-ptem=" + std::to_string(upem) + " --language=en-US --output-format=json --no-glyph-names --show-flags " +
                      extra + " --text-file='" + textFile + "' 2>/dev/null";
    if (FILE* pipe = popen(cmd.c_str(), "r")) {
      std::string line;
      for (int c; (c = std::fgetc(pipe)) != EOF;) {
        if (c == '\n') out.push_back(std::move(line)), line.clear();
        else line.push_back(static_cast<char>(c));
      }
      pclose(pipe);
    }
    std::remove(textFile.c_str());
  }
  rmdir(dir);
  return out;
}

unicode::Script guessScript(StringView v) {
  for (size_t i = 0; i < v.size();) {
    unicode::Script s = unicode::script(decodeUtf16(v, i));
    if (s != unicode::Script::Common && s != unicode::Script::Inherited && s != unicode::Script::Unknown) return s;
  }
  return unicode::Script::Common;
}

// Compares our shaping of `utf8` at size = upem with one hb-shape JSON line: glyphs, clusters (code point
// indices), advances and offsets within 1 font unit, and the unsafe-to-break flag of each cluster's first glyph.
bool sameAsHb(const RefPtr<FontData>& data, const std::string& utf8, const std::string& json, const ShapeOptions& base,
              std::string* detail) {
  auto expected = JsonValue::parse(json);
  if (!expected || !expected->isArray()) return false;
  String text = String::fromUtf8(utf8);
  ShapeOptions o = base;
  o.script = guessScript(text.view());
  RefPtr<Font> font = FontCache::instance().font(data, static_cast<float>(data->unitsPerEm()), FontSynthesis());
  ShapeResult r = shape(*font, text.view(), 0, text.length(), o);
  std::vector<uint32_t> cp(text.length() + 1, 0);
  StringView v = text.view();
  for (size_t i = 0, n = 0; i < v.size(); ++n) {
    size_t at = i;
    decodeUtf16(v, i);
    for (size_t u = at; u < i; ++u) cp[u] = static_cast<uint32_t>(n);
  }
  bool vertical = o.orientation == GlyphOrientation::VerticalUpright;
  bool same = expected->size() == r.glyphs.size();
  for (size_t g = 0; same && g < r.glyphs.size(); ++g) {
    const JsonValue& e = (*expected)[g];
    const ShapedGlyph& s = r.glyphs[g];
    double ax = vertical ? 0 : s.advance, ay = vertical ? -s.advance : 0;
    double dx = vertical ? s.offset.x - s.verticalOrigin.x : s.offset.x;
    double dy = vertical ? -s.offset.y - s.verticalOrigin.y : -s.offset.y;
    same = e["g"].asInt() == s.glyph && static_cast<uint32_t>(e["cl"].asInt()) == cp[s.cluster] &&
           std::fabs(e["ax"].asNumber() - ax) <= 1.01 && std::fabs(e["ay"].asNumber() - ay) <= 1.01 &&
           std::fabs(e["dx"].asNumber() - dx) <= 1.01 && std::fabs(e["dy"].asNumber() - dy) <= 1.01;
    bool clusterStart = g == 0 || (*expected)[g - 1]["cl"].asInt() != e["cl"].asInt();
    if (same && clusterStart && r.direction == gfx::TextDirection::Ltr && !vertical)
      same = ((e["fl"].asInt() & 1) == 0) == s.safeToBreakBefore;
  }
  if (!same && detail) {
    char buf[112];
    for (const ShapedGlyph& s : r.glyphs) {
      std::snprintf(buf, sizeof buf, " [g%u cl%u ax%.1f dx%.1f dy%.1f %s]", s.glyph, cp[s.cluster], s.advance, s.offset.x,
                    -s.offset.y, s.safeToBreakBefore ? "safe" : "unsafe");
      *detail += buf;
    }
  }
  return same;
}

struct HbCase {
  const char* path;
  int index;
  const char* hbOptions;  // extra hb-shape arguments (features, direction, variations)
  std::vector<Feature> features;
  GlyphOrientation orientation;
  std::vector<std::string> texts;
  const char* language = "";
  bool rtl = false;
};

std::vector<Feature> parseFeatures(const std::string& list) {
  std::vector<Feature> out;
  size_t at = 0;
  while (at < list.size()) {
    size_t end = list.find(',', at);
    std::string f = list.substr(at, end == std::string::npos ? std::string::npos : end - at);
    uint32_t value = 1;
    if (!f.empty() && f[0] == '-') value = 0, f = f.substr(1);
    size_t eq = f.find('=');
    if (eq != std::string::npos) value = static_cast<uint32_t>(std::stoul(f.substr(eq + 1))), f = f.substr(0, eq);
    if (f.size() == 4) out.push_back({makeTag(f[0], f[1], f[2], f[3]), value});
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return out;
}

}  // namespace

TEST(ShapingOT, SystemFontsMatchHbShapeGlyphs) {
  std::string hb = hbShapePath();
  if (hb.empty()) return;  // hb-shape is optional on the machine
  const std::vector<std::string> latin = {
      "AVATAR", "To Wa", "Typography", "WAVE Yo LT P.", "office fluffy ffi ffl", "Hamburgefonstiv",
      "The quick brown fox jumps over the lazy dog.", "0123456789 1/2 3\u20444", "\u201cQuoted\u201d \u2018s\u2019",
      "\u00e9 e\u0301 a\u0308\u0301 o\u0323\u0302 n\u0303", "Ti\u1ebfng Vi\u1ec7t", "\u0395\u03bb\u03bb\u03b7\u03bd\u03b9\u03ba\u03ac",
      "\u0420\u0443\u0441\u0441\u043a\u0438\u0439", "x\u2003y\u2009z\u00a0w\u202fv\u2007u", "f\u200ci f\u200di",
      "fi\u00adne", "A\u0338 \u00bd \u2116 \u2122", "\u0130stanbul \u0131", "q\u034f\u0301 a\u034f\u0323\u0301",
      "\u2011-\u2010", "(a) [b] {c}"};
  const std::vector<std::string> cjk = {"\u65e5\u672c\u8a9e\u306e\u30c6\u30ad\u30b9\u30c8", "\u7e26\u66f8\u304d\u3001\u300c\u304b\u304e\u300d\u3002",
                                        "\u30fc\u30ab\u30fc\uff01\uff1f", "ABC123", "\u3042\u3044\u3046 \u4e2d\u6587"};
  const std::vector<std::string> scripts = {
      "\u0540\u0561\u0575\u0565\u0580\u0565\u0576 \u0587 \ufb13", "\u10e5\u10d0\u10e0\u10d7\u10e3\u10da\u10d8 \u1c90\u1c91",
      "\u1403\u14c4\u1483\u144e\u1450\u1466", "\u2c81\u2c83\u2c85\u2c87 \u2cef", "\u2c00\u2c01\u2c02\u2c03",
      "\U000104b0\U000104b1\U000104d8\U000104d9\u0301", "\ua4d0\ua4d1\ua4d2\ua4f8", "\u1c5a\u1c5b\u1c5f\u1c5e\u1c78",
      "\ua500\ua501\ua502", "\U00010300\U00010301\U00010302",
      "\u12a0\u121b\u122d\u129b \u1361\u1362", "a\u0300\u0316\u0301 \u01c4 \u0237\u0302"};
  const std::string sup = "/System/Library/Fonts/Supplemental/";
  std::vector<HbCase> cases = {
      {"Georgia.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Arial.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Arial.ttf", 0, "--features=-kern", {{makeTag('k', 'e', 'r', 'n'), 0}}, GlyphOrientation::Horizontal, latin},
      {"Times New Roman.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Times New Roman Italic.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Verdana.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Trebuchet MS.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Tahoma.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Courier New.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Impact.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Luminari.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Chalkduster.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"Comic Sans MS.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/Avenir.ttc", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/Avenir.ttc", 6, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/SFNS.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/SFNS.ttf", 0, "--features=smcp,c2sc,onum,ss01", {{makeTag('s', 'm', 'c', 'p'), 1},
       {makeTag('c', '2', 's', 'c'), 1}, {makeTag('o', 'n', 'u', 'm'), 1}, {makeTag('s', 's', '0', '1'), 1}},
       GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/SFNS.ttf", 0, "--features=frac,-liga", {{makeTag('f', 'r', 'a', 'c'), 1},
       {makeTag('l', 'i', 'g', 'a'), 0}}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/NewYork.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/Hiragino Sans GB.ttc", 0, "", {}, GlyphOrientation::Horizontal, cjk},
      {"/System/Library/Fonts/Hiragino Sans GB.ttc", 0, "--direction=ttb", {}, GlyphOrientation::VerticalUpright, cjk},
      {"/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc", 0, "", {}, GlyphOrientation::Horizontal, cjk},
      {"/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc", 0, "--direction=ttb", {}, GlyphOrientation::VerticalUpright, cjk},
      {"/System/Library/Fonts/ヒラギノ明朝 ProN.ttc", 0, "--direction=ttb", {}, GlyphOrientation::VerticalUpright, cjk},
      {"/System/Library/Fonts/ヒラギノ角ゴシック W3.ttc", 0, "--features=palt,halt", parseFeatures("palt,halt"),
       GlyphOrientation::Horizontal, cjk},
      {"/System/Library/Fonts/SFNS.ttf", 0, "--features=case,zero,tnum,ss06,cv01,subs,ordn",
       parseFeatures("case,zero,tnum,ss06,cv01,subs,ordn"), GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/SFNS.ttf", 0, "--variations=wght=700,opsz=28", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/SFNS.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin, "tr"},
      {"/System/Library/Fonts/SFNS.ttf", 0, "--direction=rtl", {}, GlyphOrientation::Horizontal, latin, "", true},
      {"/System/Library/Fonts/SFNSItalic.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/SFNSMono.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/SFCompact.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/Avenir Next.ttc", 0, "--features=smcp,onum,dlig", parseFeatures("smcp,onum,dlig"),
       GlyphOrientation::Horizontal, latin},
      {"Arial Unicode.ttf", 0, "", {}, GlyphOrientation::Horizontal, latin},
      {"/System/Library/Fonts/SFArmenian.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"/System/Library/Fonts/SFGeorgian.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"/System/Library/Fonts/NotoSansArmenian.ttc", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"NotoSansCanadianAboriginal-Regular.otf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"NotoSansCoptic-Regular.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"NotoSansGlagolitic-Regular.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"NotoSansOsage-Regular.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"NotoSansLisu-Regular.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"NotoSansOlChiki-Regular.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"NotoSansVai-Regular.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"NotoSansOldItalic-Regular.ttf", 0, "", {}, GlyphOrientation::Horizontal, scripts},
      {"Kefa.ttc", 0, "", {}, GlyphOrientation::Horizontal, scripts},
  };
  int compared = 0, failures = 0;
  for (const HbCase& c : cases) {
    std::string path = c.path[0] == '/' ? c.path : sup + c.path;
    RefPtr<FontData> data = FontData::loadFromFile(path, c.index);
    if (!data) continue;
    std::vector<std::string> lines;
    for (const std::string& t : c.texts) lines.push_back(String::fromUtf8(t).toUtf8());
    if (std::string(c.hbOptions).find("--variations=") != std::string::npos) {
      std::vector<std::pair<uint32_t, float>> coords;  // "wght=700,opsz=28"
      std::string v = std::string(c.hbOptions).substr(std::string(c.hbOptions).find('=') + 1);
      for (const Feature& f : parseFeatures(v)) coords.push_back({f.tag, static_cast<float>(f.value)});
      data = data->instance(coords);
    }
    std::string extra = c.hbOptions;
    if (*c.language) extra += std::string(" --language=") + c.language;
    auto expected = hbShape(hb, path, c.index, data->unitsPerEm(), lines, extra);
    if (expected.size() != lines.size()) continue;
    ShapeOptions o;
    o.orientation = c.orientation;
    o.features = c.features;
    o.textSpacingTrim = false;  // Blink's HanKerning is not part of HarfBuzz
    o.language = String(c.language);
    if (c.rtl) o.direction = gfx::TextDirection::Rtl;
    for (size_t i = 0; i < lines.size(); ++i) {
      ++compared;
      std::string detail;
      if (!sameAsHb(data, lines[i], expected[i], o, &detail) && ++failures <= 25)
        std::printf("  %s#%d %s '%s'\n    hb   %s\n    ours%s\n", c.path, c.index, c.hbOptions, lines[i].c_str(),
                    expected[i].c_str(), detail.c_str());
    }
  }
  std::printf("  hb-shape: %d of %d runs identical\n", compared - failures, compared);
  EXPECT_GE(compared, 300);
  EXPECT_EQ(failures, 0);
}

// --- DOM geometry: ligature carets and vertical text -----------------------------------------------------

namespace {

// The inline position of the caret before `offset` across the itemized runs of a text (layout's view).
float caretPosition(const std::vector<ShapeResult>& runs, size_t offset) {
  float x = 0;
  for (const ShapeResult& r : runs) {
    if (offset < r.textEnd || &r == &runs.back()) return x + r.positionForOffset(offset);
    x += r.width;
  }
  return x;
}

}  // namespace

TEST(ShapingOT, LigatureRangeWidthsMatchChrome) {
  auto rows = probeRows("ranges.chrome.json");
  ASSERT_OR_RETURN(!rows.empty());
  int compared = 0, failures = 0;
  for (const auto& row : rows) {
    if (row.size() != 7 || (row[0] != "range" && row[0] != "span")) continue;
    FontDescription d = describe(row[1], 400, std::stof(row[2]));
    String text = String::fromUtf8(row[3]);
    auto runs = shapeText(d, text);
    size_t start = std::stoul(row[4]), end = std::stoul(row[5]);
    // Chrome's DOM geometry is in LayoutUnits (1/64 px): range edges are floored, text boxes too.
    float ours = floor64(caretPosition(runs, end)) - floor64(caretPosition(runs, start));
    double chrome = std::stod(row[6]);
    ++compared;
    if (std::fabs(ours - chrome) > 1.0 / 64 + 1e-4 && ++failures <= 20)
      std::printf("  %s %s '%s' [%zu,%zu): ours %.5f, Chrome %.5f\n", row[0].c_str(), row[1].c_str(), row[3].c_str(),
                  start, end, ours, chrome);
  }
  std::printf("  ranges: %d of %d DOM widths equal Chrome within one LayoutUnit\n", compared - failures, compared);
  EXPECT_GE(compared, 70);
  EXPECT_EQ(failures, 0);
}

TEST(ShapingOT, VerticalInlineSizesMatchChrome) {
  auto rows = probeRows("ranges.chrome.json");
  int compared = 0, failures = 0;
  for (const auto& row : rows) {
    if (row.size() != 6 || row[0] != "vertical") continue;
    FontDescription d = describe(row[1], 400, std::stof(row[2]));
    ItemizeOptions io;
    io.vertical = true;
    io.textOrientation = row[3] == "upright" ? gfx::TextOrientation::Upright
                         : row[3] == "sideways" ? gfx::TextOrientation::Sideways
                                                : gfx::TextOrientation::Mixed;
    float ours = widthOf(shapeText(d, String::fromUtf8(row[4]), io));
    double chrome = std::stod(row[5]);
    ++compared;
    if (std::fabs(floor64(ours) - chrome) > 1.0 / 64 + 1e-4 && ++failures <= 20)
      std::printf("  %s %s '%s': ours %.5f, Chrome %.5f\n", row[1].c_str(), row[3].c_str(), row[4].c_str(), ours, chrome);
  }
  std::printf("  vertical: %d of %d inline sizes equal Chrome within one LayoutUnit\n", compared - failures, compared);
  EXPECT_EQ(compared, 36);
  EXPECT_LE(failures, 6);  // text-spacing-trim (Blink HanKerning) is not applied: see the shaping-ot report
}

// --- Hand-built GSUB / GPOS / GDEF tables ------------------------------------------------------------------

namespace {

using namespace web::fonts::ot;

struct W {
  std::vector<uint8_t> d;
  W& u16(unsigned v) { return d.push_back(static_cast<uint8_t>(v >> 8)), d.push_back(static_cast<uint8_t>(v)), *this; }
  W& i16(int v) { return u16(static_cast<unsigned>(v) & 0xFFFF); }
  W& u32(uint32_t v) { return u16(v >> 16).u16(v & 0xFFFF); }
  W& list(std::initializer_list<unsigned> v) {
    for (unsigned x : v) u16(x);
    return *this;
  }
  size_t size() const { return d.size(); }
  // Appends `c` and points the Offset16 at `field` (relative to this table) at it.
  W& child(size_t field, const W& c) {
    d[field] = static_cast<uint8_t>(d.size() >> 8);
    d[field + 1] = static_cast<uint8_t>(d.size());
    d.insert(d.end(), c.d.begin(), c.d.end());
    return *this;
  }
  W& child32(size_t field, const W& c) {
    for (int i = 0; i < 4; ++i) d[field + i] = static_cast<uint8_t>(d.size() >> (24 - 8 * i));
    d.insert(d.end(), c.d.begin(), c.d.end());
    return *this;
  }
};

W coverage(std::initializer_list<unsigned> glyphs) {
  W w;
  w.u16(1).u16(static_cast<unsigned>(glyphs.size()));
  for (unsigned g : glyphs) w.u16(g);
  return w;
}
W classDef(std::initializer_list<std::pair<unsigned, unsigned>> classes) {  // format 2, one range per glyph
  W w;
  w.u16(2).u16(static_cast<unsigned>(classes.size()));
  for (auto [g, k] : classes) w.u16(g).u16(g).u16(k);
  return w;
}
// Lookup: type, flag, subtables (and the mark filtering set when the flag asks for it).
struct LookupSpec {
  unsigned type, flag;
  std::vector<W> subtables;
  unsigned markSet = 0;
};
W lookup(const LookupSpec& l) {
  W w;
  w.u16(l.type).u16(l.flag).u16(static_cast<unsigned>(l.subtables.size()));
  for (size_t i = 0; i < l.subtables.size(); ++i) w.u16(0);
  if (l.flag & 0x10) w.u16(l.markSet);
  for (size_t i = 0; i < l.subtables.size(); ++i) w.child(6 + 2 * i, l.subtables[i]);
  return w;
}
// A GSUB/GPOS table with only a LookupList (enough for applyLookupForTesting).
std::vector<uint8_t> layoutTable(const std::vector<LookupSpec>& lookups) {
  W list;
  list.u16(static_cast<unsigned>(lookups.size()));
  for (size_t i = 0; i < lookups.size(); ++i) list.u16(0);
  for (size_t i = 0; i < lookups.size(); ++i) list.child(2 + 2 * i, lookup(lookups[i]));
  W t;
  t.u32(0x00010000).u16(0).u16(0).u16(0);
  t.child(8, list);
  return t.d;
}
// GDEF 1.2: glyph classes, mark attachment classes, mark glyph sets.
std::vector<uint8_t> gdefTable(std::initializer_list<std::pair<unsigned, unsigned>> classes,
                               std::initializer_list<std::pair<unsigned, unsigned>> attach = {},
                               std::vector<W> markSets = {}) {
  W t;
  t.u32(0x00010002).u16(0).u16(0).u16(0).u16(0).u16(0);
  t.child(4, classDef(classes));
  if (attach.size()) t.child(10, classDef(attach));
  if (!markSets.empty()) {
    W sets;
    sets.u16(1).u16(static_cast<unsigned>(markSets.size()));
    size_t at = 4 + 4 * markSets.size();
    for (const W& s : markSets) sets.u32(static_cast<uint32_t>(at)), at += s.size();
    for (const W& s : markSets) sets.d.insert(sets.d.end(), s.d.begin(), s.d.end());
    t.child(12, sets);
  }
  return t.d;
}

// A face whose layout tables are replaced by hand-built ones (the glyph data is Georgia's, any font would do).
struct Lab {
  RefPtr<FontData> data;
  RefPtr<Font> font;
  std::unique_ptr<Face> face;
  FontScale scale;
  std::vector<uint8_t> gsubBytes, gposBytes, gdefBytes;
  bool ok() const { return face != nullptr; }
  Lab(std::vector<uint8_t> gsub, std::vector<uint8_t> gpos = {}, std::vector<uint8_t> gdef = {})
      : gsubBytes(std::move(gsub)), gposBytes(std::move(gpos)), gdefBytes(std::move(gdef)) {
    data = FontData::loadFromFile("/System/Library/Fonts/Supplemental/Georgia.ttf");
    if (!data) return;
    font = FontCache::instance().font(data, static_cast<float>(data->unitsPerEm()), FontSynthesis());
    face = std::make_unique<Face>(data);
    face->gsub = LayoutTable();
    face->gpos = LayoutTable();
    face->gdef = Gdef();
    if (!gsubBytes.empty()) face->gsub.init(ByteSpan(gsubBytes));
    if (!gposBytes.empty()) face->gpos.init(ByteSpan(gposBytes));
    if (!gdefBytes.empty()) face->gdef.init(ByteSpan(gdefBytes), gsubBytes.size(), gposBytes.size());
    scale.init(*face, *font);
  }
  Buffer buffer(std::initializer_list<uint32_t> glyphs, Direction dir = Direction::Ltr) const {
    Buffer b;
    b.direction = dir;
    uint32_t cluster = 0;
    for (uint32_t g : glyphs) {
      GlyphInfo info;
      info.codepoint = g;
      info.cluster = cluster++;
      info.mask = ~0u;
      info.glyphProps = face->gdef.glyphProps(g);
      b.info.push_back(info);
    }
    b.enter();
    b.clearPositions();
    for (unsigned i = 0; i < b.len(); ++i) b.pos[i].xAdvance = int64_t{500} << 16;  // 16.16 at size = upem
    return b;
  }
  void run(unsigned table, Buffer& b, unsigned lookupIndex, uint32_t mask = ~0u) const {
    applyLookupForTesting(table, *face, scale, b, lookupIndex, mask);
  }
};

std::vector<uint32_t> glyphsOf(const Buffer& b) {
  std::vector<uint32_t> g;
  for (const GlyphInfo& i : b.info) g.push_back(i.codepoint);
  return g;
}
std::vector<uint32_t> clustersOf(const Buffer& b) {
  std::vector<uint32_t> c;
  for (const GlyphInfo& i : b.info) c.push_back(i.cluster);
  return c;
}
using V = std::vector<uint32_t>;

}  // namespace

TEST(OtLayout, CoverageAndClassDefFormats) {
  W c2;
  c2.u16(2).u16(2).list({10, 12, 0}).list({20, 20, 3});
  Table t2(c2.d.data(), c2.size());
  EXPECT_EQ(coverageIndex(t2, 11), 1u);
  EXPECT_EQ(coverageIndex(t2, 20), 3u);
  EXPECT_EQ(coverageIndex(t2, 13), kNotCovered);
  W c1 = coverage({3, 7, 9});
  EXPECT_EQ(coverageIndex(Table(c1.d.data(), c1.size()), 7), 1u);
  EXPECT_EQ(coverageIndex(Table(c1.d.data(), c1.size()), 8), kNotCovered);
  W k1;
  k1.u16(1).u16(5).u16(3).list({1, 2, 3});
  EXPECT_EQ(classOf(Table(k1.d.data(), k1.size()), 6), 2u);
  EXPECT_EQ(classOf(Table(k1.d.data(), k1.size()), 8), 0u);
  W k2 = classDef({{40, 4}});
  EXPECT_EQ(classOf(Table(k2.d.data(), k2.size()), 40), 4u);
  // Truncated tables read as empty.
  EXPECT_EQ(coverageIndex(Table(c1.d.data(), 5), 7), kNotCovered);
}

TEST(OtLayout, SingleMultipleAlternateLigature) {
  W single1 = W().u16(1).u16(0).i16(5);
  single1.child(2, coverage({10}));
  W single2 = W().u16(2).u16(0).u16(1).u16(99);
  single2.child(2, coverage({11}));
  W seq = W().u16(3).list({20, 21, 22});
  W multiple = W().u16(1).u16(0).u16(2).u16(0).u16(0);
  multiple.child(2, coverage({12, 13})).child(6, seq).child(8, W().u16(0));  // 13 -> nothing (deletes)
  W alts = W().u16(3).list({30, 31, 32});
  W alternate = W().u16(1).u16(0).u16(1).u16(0);
  alternate.child(2, coverage({14})).child(6, alts);
  W ffi = W().u16(50).u16(3).list({40, 41});  // 40 40 41 -> 50
  W ff = W().u16(51).u16(2).list({40});       // 40 40 -> 51
  W set = W().u16(2).u16(0).u16(0);
  set.child(2, ffi).child(4, ff);
  W liga = W().u16(1).u16(0).u16(1).u16(0);
  liga.child(2, coverage({40})).child(6, set);
  Lab lab(layoutTable({{1, 0, {single1, single2}}, {2, 0, {multiple}}, {3, 0, {alternate}}, {4, 8, {liga}}}),
          {}, gdefTable({{40, 1}, {41, 1}, {50, 2}, {51, 2}, {60, 3}}));
  ASSERT_OR_RETURN(lab.ok());
  Buffer b = lab.buffer({10, 11, 12});
  lab.run(0, b, 0);
  EXPECT_EQ(glyphsOf(b), (V{15, 99, 12}));
  EXPECT_TRUE(isSubstituted(b.info[0]));
  b = lab.buffer({1, 12, 13, 2});
  lab.run(0, b, 1);
  EXPECT_EQ(glyphsOf(b), (V{1, 20, 21, 22, 2}));
  EXPECT_EQ(clustersOf(b), (V{0, 1, 1, 1, 3}));  // the deleted glyph's cluster disappears (no backward merge)
  EXPECT_TRUE(isMultiplied(b.info[2]));
  EXPECT_EQ(ligComp(b.info[2]), 1u);
  // The alternate index is the feature value under the lookup mask (bits 4-7 hold 2 here).
  b = lab.buffer({14});
  b.info[0].mask = 2u << 4;
  lab.run(0, b, 2, 0xF0);
  EXPECT_EQ(glyphsOf(b), (V{31}));
  // Ligatures: longest listed first wins; a mark in between (IgnoreMarks) is skipped and gets the component.
  b = lab.buffer({40, 60, 40, 41, 7});
  lab.run(0, b, 3);
  EXPECT_EQ(glyphsOf(b), (V{50, 60, 7}));
  EXPECT_EQ(clustersOf(b), (V{0, 0, 4}));
  EXPECT_TRUE(isLigature(b.info[0]));
  EXPECT_EQ(ligId(b.info[1]), ligId(b.info[0]));
  EXPECT_EQ(ligComp(b.info[1]), 1u);
  EXPECT_EQ(ligNumComps(b.info[0]), 3u);
  b = lab.buffer({40, 40, 9});
  lab.run(0, b, 3);
  EXPECT_EQ(glyphsOf(b), (V{51, 9}));
}

TEST(OtLayout, ContextsChainsReverseAndExtension) {
  // Lookup 0: single 1 -> 2 (used through contexts). Lookup 1: context format 3 [1][5] -> lookup 0 at index 0.
  W single = W().u16(1).u16(0).i16(1);
  single.child(2, coverage({1}));
  W ctx3 = W().u16(3).u16(2).u16(1).u16(0).u16(0).u16(0).u16(0);
  ctx3.child(6, coverage({1})).child(8, coverage({5}));
  // Lookup 2: chained format 3: backtrack [7], input [1], lookahead [8] -> lookup 0.
  W chain3 = W().u16(3).u16(1).u16(0).u16(1).u16(0).u16(1).u16(0).u16(1).u16(0).u16(0);
  chain3.child(4, coverage({7})).child(8, coverage({1})).child(12, coverage({8}));
  // Lookup 3: context format 2 by class: class 1 = {1}, class 2 = {5}; rule class 1, 2 -> lookup 0 at index 0.
  W rule = W().u16(2).u16(1).u16(2).u16(0).u16(0);
  W ruleSet = W().u16(1).u16(0);
  ruleSet.child(2, rule);
  W ctx2 = W().u16(2).u16(0).u16(0).u16(2).u16(0).u16(0);
  ctx2.child(2, coverage({1})).child(4, classDef({{1, 1}, {5, 2}})).child(10, ruleSet);
  // Lookup 4: reverse chaining: 3 -> 30 when followed by [3 or 4]; applied from the end.
  W reverse = W().u16(1).u16(0).u16(0).u16(1).u16(0).u16(1).u16(30);
  reverse.child(2, coverage({3})).child(8, coverage({3, 4}));
  // Lookup 5: extension wrapping the single substitution.
  W ext = W().u16(1).u16(1).u32(8);
  ext.d.insert(ext.d.end(), single.d.begin(), single.d.end());
  // Lookup 6: a context that recurses into itself (must stop at the nesting limit).
  W loop = W().u16(3).u16(1).u16(1).u16(0).u16(0).u16(6);
  loop.child(6, coverage({1}));
  Lab lab(layoutTable({{1, 0, {single}}, {5, 0, {ctx3}}, {6, 0, {chain3}}, {5, 0, {ctx2}}, {8, 0, {reverse}},
                       {7, 0, {ext}}, {5, 0, {loop}}}));
  ASSERT_OR_RETURN(lab.ok());
  Buffer b = lab.buffer({1, 5, 1, 6});
  lab.run(0, b, 1);
  EXPECT_EQ(glyphsOf(b), (V{2, 5, 1, 6}));
  EXPECT_TRUE(b.info[1].mask & kUnsafeToBreak);  // the matched context is unsafe to break inside
  b = lab.buffer({7, 1, 8, 1, 8});
  lab.run(0, b, 2);
  EXPECT_EQ(glyphsOf(b), (V{7, 2, 8, 1, 8}));
  b = lab.buffer({1, 5, 1, 9});
  lab.run(0, b, 3);
  EXPECT_EQ(glyphsOf(b), (V{2, 5, 1, 9}));
  b = lab.buffer({3, 3, 3, 9});
  lab.run(0, b, 4);
  EXPECT_EQ(glyphsOf(b), (V{3, 30, 3, 9}));  // right to left, in place: the first 3 then sees 30 after it
  b = lab.buffer({1});
  lab.run(0, b, 5);
  EXPECT_EQ(glyphsOf(b), (V{2}));
  b = lab.buffer({1, 1, 1});
  lab.run(0, b, 6);
  EXPECT_EQ(b.len(), 3u);
}

TEST(OtLayout, PairCursiveAndMarkPositioning) {
  // Pair format 1: 10 + 11 -> first xAdvance -50, second xPlacement 20.
  W pairSet = W().u16(1).u16(11).i16(-50).i16(20);
  W pair1 = W().u16(1).u16(0).u16(0x0004).u16(0x0001).u16(1).u16(0);
  pair1.child(2, coverage({10})).child(10, pairSet);
  // Pair format 2: class 1 {12} x class 1 {13}: first xAdvance -30.
  W pair2 = W().u16(2).u16(0).u16(0x0004).u16(0).u16(0).u16(0).u16(2).u16(2).list({0, 0, 0, static_cast<unsigned>(-30) & 0xFFFF});
  pair2.child(2, coverage({12})).child(8, classDef({{12, 1}})).child(10, classDef({{13, 1}}));
  // Cursive: 20 exits at (400, 100), 21 enters at (50, 0).
  auto anchor = [](int x, int y) { return W().u16(1).i16(x).i16(y); };
  W cursive = W().u16(1).u16(0).u16(2).u16(0).u16(0).u16(0).u16(0);
  cursive.child(2, coverage({20, 21})).child(8, anchor(400, 100)).child(10, anchor(50, 0));
  // Mark-to-base: mark 60 (class 0, anchor 100,700) on base 30 (anchor 250,600).
  W markArray = W().u16(1).u16(0).u16(0);
  markArray.child(4, anchor(100, 700));
  W baseArray = W().u16(1).u16(0);
  baseArray.child(2, anchor(250, 600));
  W markBase = W().u16(1).u16(0).u16(0).u16(1).u16(0).u16(0);
  markBase.child(2, coverage({60})).child(4, coverage({30})).child(8, markArray).child(10, baseArray);
  // Mark-to-ligature: ligature 40 with two components (anchors at x 100 and 600).
  W attach = W().u16(2).u16(0).u16(0);
  attach.child(2, anchor(100, 500)).child(4, anchor(600, 500));
  W ligArray = W().u16(1).u16(0);
  ligArray.child(2, attach);
  W markLig = W().u16(1).u16(0).u16(0).u16(1).u16(0).u16(0);
  markLig.child(2, coverage({60})).child(4, coverage({40})).child(8, markArray).child(10, ligArray);
  // Mark-to-mark: mark 61 on mark 60 (60's mark2 anchor at 100, 900).
  W mark1Array = W().u16(1).u16(0).u16(0);
  mark1Array.child(4, anchor(100, 0));
  W mark2Array = W().u16(1).u16(0);
  mark2Array.child(2, anchor(100, 900));
  W markMark = W().u16(1).u16(0).u16(0).u16(1).u16(0).u16(0);
  markMark.child(2, coverage({61})).child(4, coverage({60})).child(8, mark1Array).child(10, mark2Array);
  Lab lab({}, layoutTable({{2, 0, {pair1, pair2}}, {3, 0, {cursive}}, {4, 0, {markBase}}, {5, 0, {markLig}}, {6, 0, {markMark}}}),
          gdefTable({{30, 1}, {40, 2}, {60, 3}, {61, 3}}));
  ASSERT_OR_RETURN(lab.ok());
  auto px = [](int64_t v) { return static_cast<int>(v >> 16); };  // FontScale positions are 16.16 at size = upem
  Buffer b = lab.buffer({10, 11, 12, 13});
  lab.run(1, b, 0);
  EXPECT_EQ(px(b.pos[0].xAdvance), 450);
  EXPECT_EQ(px(b.pos[1].xOffset), 20);
  EXPECT_EQ(px(b.pos[2].xAdvance), 470);
  EXPECT_TRUE(b.info[1].mask & kUnsafeToBreak);
  b = lab.buffer({20, 21});
  lab.run(1, b, 1);
  EXPECT_EQ(px(b.pos[0].xAdvance), 400);  // exit x
  EXPECT_EQ(px(b.pos[1].xAdvance), 450);  // advance minus entry x
  EXPECT_EQ(px(b.pos[1].xOffset), -50);
  propagateAttachmentOffsets(b);
  EXPECT_EQ(px(b.pos[1].yOffset), 100);  // the child follows the parent's exit height
  b = lab.buffer({30, 60});
  lab.run(1, b, 2);
  propagateAttachmentOffsets(b);
  EXPECT_EQ(px(b.pos[1].xOffset), 150 - 500);  // anchor delta, minus the base advance (mark follows the base)
  EXPECT_EQ(px(b.pos[1].yOffset), -100);
  b = lab.buffer({40, 60});
  setLigPropsForLigature(b.info[0], 1, 2);
  setLigPropsForMark(b.info[1], 1, 1);  // attached to the first component
  lab.run(1, b, 3);
  EXPECT_EQ(px(b.pos[1].xOffset), 0);
  setLigPropsForMark(b.info[1], 0, 0);  // not part of the ligature: the last component
  b.pos[1] = GlyphPos();
  b.pos[1].xAdvance = int64_t{500} << 16;
  lab.run(1, b, 3);
  EXPECT_EQ(px(b.pos[1].xOffset), 500);
  b = lab.buffer({30, 60, 61});
  lab.run(1, b, 4);
  EXPECT_EQ(px(b.pos[2].yOffset), 900);
  EXPECT_EQ(b.pos[2].attachChain, -1);
}

TEST(OtLayout, MarkFilteringSetsAndAttachmentClasses) {
  // Ligature 1 + 2 -> 9 with a mark between: lookup flag selects which marks are skipped.
  W lig = W().u16(9).u16(2).list({2});
  W set = W().u16(1).u16(0);
  set.child(2, lig);
  W liga = W().u16(1).u16(0).u16(1).u16(0);
  liga.child(2, coverage({1})).child(6, set);
  Lab lab(layoutTable({{4, 0x10, {liga}, 0}, {4, 0x0100, {liga}}}), {},
          gdefTable({{1, 1}, {2, 1}, {60, 3}, {61, 3}}, {{60, 1}, {61, 2}}, {coverage({60})}));
  ASSERT_OR_RETURN(lab.ok());
  Buffer b = lab.buffer({1, 61, 2});  // mark 61 is outside filtering set 0: it is skipped
  lab.run(0, b, 0);
  EXPECT_EQ(glyphsOf(b), (V{9, 61}));
  b = lab.buffer({1, 60, 2});  // mark 60 is in the set: it blocks the ligature
  lab.run(0, b, 0);
  EXPECT_EQ(glyphsOf(b), (V{1, 60, 2}));
  b = lab.buffer({1, 61, 2});  // attachment type 1: marks of class 2 are skipped
  lab.run(0, b, 1);
  EXPECT_EQ(glyphsOf(b), (V{9, 61}));
  b = lab.buffer({1, 60, 2});
  lab.run(0, b, 1);
  EXPECT_EQ(glyphsOf(b), (V{1, 60, 2}));
}

TEST(OtLayout, ScriptLanguageFeatureSelectionAndVariations) {
  W single = W().u16(1).u16(0).i16(1);
  single.child(2, coverage({1}));
  auto langSys = [](std::initializer_list<unsigned> features) {
    W l = W().u16(0).u16(0xFFFF).u16(static_cast<unsigned>(features.size()));
    for (unsigned f : features) l.u16(f);
    return l;
  };
  W latn = W().u16(0).u16(1).u32(makeTag('T', 'R', 'K', ' ')).u16(0);
  latn.child(0, langSys({1, 2})).child(8, langSys({1, 3}));
  W dflt = W().u16(0).u16(0);
  dflt.child(0, langSys({0}));
  W scripts = W().u16(2).u32(makeTag('D', 'F', 'L', 'T')).u16(0).u32(makeTag('l', 'a', 't', 'n')).u16(0);
  scripts.child(6, dflt).child(12, latn);
  auto feature = [](std::initializer_list<unsigned> lookups) {
    W f = W().u16(0).u16(static_cast<unsigned>(lookups.size()));
    for (unsigned l : lookups) f.u16(l);
    return f;
  };
  W features = W().u16(4);
  for (const char* t : {"liga", "liga", "locl", "locl"}) features.u32(makeTag(t[0], t[1], t[2], t[3])).u16(0);
  features.child(6, feature({0})).child(12, feature({1})).child(18, feature({2})).child(24, feature({3}));
  W lookups = W().u16(5).u16(0).u16(0).u16(0).u16(0).u16(0);
  for (size_t i = 0; i < 5; ++i) lookups.child(2 + 2 * i, lookup({1, 0, {single}}));
  // FeatureVariations: when axis 0 >= 0.5, feature 1 (latn liga) uses lookup 4 instead.
  W condition = W().u16(1).u16(0).i16(8192).i16(16384);
  W conditionSet = W().u16(1).u32(0);
  conditionSet.child32(2, condition);
  W subst = W().u16(1).u16(0).u16(1).u16(1).u32(0);
  subst.child32(8, feature({4}));
  W variations = W().u16(1).u16(0).u32(1).u32(0).u32(0);
  variations.child32(8, conditionSet).child32(12, subst);
  W gsub = W().u32(0x00010001).u16(0).u16(0).u16(0).u32(0);
  gsub.child(4, scripts).child(6, features).child(8, lookups).child32(10, variations);
  Lab lab(gsub.d);
  ASSERT_OR_RETURN(lab.ok());
  auto compile = [&](unicode::Script script, const char* language, std::vector<int> coords) {
    lab.face->coords = coords;
    std::vector<uint32_t> st = scriptTags(script), lt = languageTags(String(language).view());
    MapBuilder mb(*lab.face, st.data(), static_cast<unsigned>(st.size()), lt.data(), static_cast<unsigned>(lt.size()));
    mb.enableFeature(tagOf("liga"));
    mb.enableFeature(tagOf("locl"));
    mb.addFeature(tagOf("frac"));  // not in the font: no bits
    Map m;
    unsigned variationsIndex[2] = {lab.face->gsub.findVariationsIndex(coords), kNoIndex};
    mb.compile(m, variationsIndex);
    std::vector<unsigned> out;
    for (const auto& l : m.lookups[0]) out.push_back(l.index);
    return std::make_pair(out, m);
  };
  auto [latin, m1] = compile(unicode::Script::Latin, "en", {});
  EXPECT_EQ(latin, (std::vector<unsigned>{1, 2}));
  EXPECT_TRUE(m1.foundScript[0]);
  EXPECT_EQ(m1.chosenScript[0], makeTag('l', 'a', 't', 'n'));
  EXPECT_EQ(m1.mask(tagOf("frac")), 0u);
  EXPECT_EQ(m1.mask(tagOf("liga")), 1u << 31);  // global features with value 1 share the global bit
  auto [turkish, m2] = compile(unicode::Script::Latin, "tr-TR", {});
  EXPECT_EQ(turkish, (std::vector<unsigned>{1, 3}));
  auto [greek, m3] = compile(unicode::Script::Greek, "", {});  // no grek: DFLT
  EXPECT_EQ(greek, (std::vector<unsigned>{0}));
  EXPECT_FALSE(m3.foundScript[0]);
  auto [varied, m4] = compile(unicode::Script::Latin, "en", {12000});
  EXPECT_EQ(varied, (std::vector<unsigned>{2, 4}));
  auto [outside, m5] = compile(unicode::Script::Latin, "en", {4000});
  EXPECT_EQ(outside, (std::vector<unsigned>{1, 2}));
}

TEST(OtLayout, ScriptAndLanguageTags) {
  EXPECT_EQ(scriptTags(unicode::Script::Latin), (std::vector<uint32_t>{tagOf("latn")}));
  EXPECT_EQ(scriptTags(unicode::Script::Devanagari), (std::vector<uint32_t>{tagOf("dev3"), tagOf("dev2"), tagOf("deva")}));
  EXPECT_EQ(scriptTags(unicode::Script::Myanmar), (std::vector<uint32_t>{tagOf("mym2"), tagOf("mymr")}));
  EXPECT_EQ(scriptTags(unicode::Script::Hiragana), (std::vector<uint32_t>{tagOf("kana")}));
  EXPECT_EQ(scriptTags(unicode::Script::Lao), (std::vector<uint32_t>{tagOf("lao ")}));
  EXPECT_EQ(scriptTags(unicode::Script::Common), (std::vector<uint32_t>{tagOf("zyyy")}));
  EXPECT_EQ(isoScriptTag(unicode::Script::Seal), tagOf("Seal"));
  EXPECT_EQ(languageTags(u"en-US"), (std::vector<uint32_t>{tagOf("ENG ")}));
  EXPECT_EQ(languageTags(u"zh-Hant"), (std::vector<uint32_t>{tagOf("ZHT ")}));
  EXPECT_EQ(languageTags(u"zh-HK"), (std::vector<uint32_t>{tagOf("ZHH "), tagOf("ZHTM")}));
  EXPECT_EQ(languageTags(u"zh"), (std::vector<uint32_t>{tagOf("ZHS ")}));
  EXPECT_EQ(languageTags(u"hy"), (std::vector<uint32_t>{tagOf("HYE0"), tagOf("HYE ")}));
  EXPECT_EQ(languageTags(u"haw"), (std::vector<uint32_t>{tagOf("HAW ")}));
  EXPECT_TRUE(languageTags(u"").empty());
  EXPECT_TRUE(languageTags(u"x9").empty());
}

// --- Itemization and emoji segmentation ----------------------------------------------------------------------

namespace {

struct RunText {
  std::string text;
  unicode::Script script;
};

std::vector<RunText> scriptRuns(const char* utf8, const std::string& family = "Hiragino Sans") {
  String text = String::fromUtf8(utf8);
  RefPtr<FontList> list = FontCache::instance().fontList(describe(family, 400, 16), nullptr);
  std::vector<uint8_t> levels(text.length(), 0);
  std::vector<RunText> out;
  for (const Run& r : itemize(text.view(), levels, *list, {})) {
    std::string t = text.substring(r.start, r.end - r.start).toUtf8();
    if (!out.empty() && out.back().script == r.script) out.back().text += t;  // font changes are not script runs
    else out.push_back({t, r.script});
  }
  return out;
}

std::string describeRuns(const std::vector<RunText>& runs) {
  std::string s;
  for (const RunText& r : runs) {
    uint32_t tag = ot::isoScriptTag(r.script);
    s += "[" + r.text + "|" + std::string{char(tag >> 24), char(tag >> 16), char(tag >> 8), char(tag)} + "]";
  }
  return s;
}

std::string emojiRuns(const char* utf8, FontVariantEmoji variant = FontVariantEmoji::Normal) {
  String text = String::fromUtf8(utf8);
  std::string s;
  size_t start = 0;
  for (const EmojiSegment& e : emojiSegments(text.view(), variant)) {
    s += (e.emoji ? "E(" : "T(") + text.substring(start, e.end - start).toUtf8() + ")";
    start = e.end;
  }
  return s;
}

}  // namespace

TEST(Itemize, ScriptRunsFollowBlink) {
  EXPECT_EQ(describeRuns(scriptRuns("abc def")), "[abc def|Latn]");
  EXPECT_EQ(describeRuns(scriptRuns("  123 !")), "[  123 !|Zyyy]");  // an all-Common run stays Common
  EXPECT_EQ(describeRuns(scriptRuns("12 abc")), "[12 abc|Latn]");    // leading Common joins the next script
  EXPECT_EQ(describeRuns(scriptRuns("e\xcc\x81 \xce\xb1\xce\xb2")), "[e\xcc\x81 |Latn][\xce\xb1\xce\xb2|Grek]");
  // Brackets close with the script of their opening bracket (Blink ScriptRunIterator).
  EXPECT_EQ(describeRuns(scriptRuns("\xe6\x97\xa5\xe6\x9c\xac(abc)")),
            "[\xe6\x97\xa5\xe6\x9c\xac(|Hani][abc|Latn][)|Hani]");
  EXPECT_EQ(describeRuns(scriptRuns("abc(\xe6\x97\xa5)d")), "[abc(|Latn][\xe6\x97\xa5|Hani][)d|Latn]");
  // Script_Extensions: the prolonged sound mark (Hira Kana) continues either kana run.
  EXPECT_EQ(describeRuns(scriptRuns("\xe3\x81\x82\xe3\x83\xbc\xe3\x81\x84")), "[\xe3\x81\x82\xe3\x83\xbc\xe3\x81\x84|Hira]");
  EXPECT_EQ(describeRuns(scriptRuns("\xe3\x82\xab\xe3\x83\xbc\xe3\x81\x82")), "[\xe3\x82\xab\xe3\x83\xbc|Kana][\xe3\x81\x82|Hira]");
  EXPECT_EQ(describeRuns(scriptRuns("\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x81\xae\xe3\x83\x86")),
            "[\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e|Hani][\xe3\x81\xae|Hira][\xe3\x83\x86|Kana]");
  // Script_Extensions data: U+0964 DEVANAGARI DANDA belongs to many Indic scripts, U+30FC to the kana.
  unicode::Script buf[32];
  unsigned n = scriptsOf(0x30FC, buf, 32);
  ASSERT_EQ(n, 3u);
  EXPECT_EQ(static_cast<int>(buf[0]), static_cast<int>(unicode::Script::Common));
  EXPECT_GT(scriptsOf(0x0964, buf, 32), 5u);
  EXPECT_EQ(scriptsOf('a', buf, 32), 1u);
  EXPECT_TRUE(isUprightInMixedVertical(0x65E5));
  EXPECT_TRUE(isUprightInMixedVertical(0x3001));  // Tu
  EXPECT_FALSE(isUprightInMixedVertical('A'));
  EXPECT_TRUE(isUprightInMixedVertical(0x30FC));  // Tr: rotated glyph, laid out upright
  EXPECT_FALSE(isUprightInMixedVertical(0x2014));
}

TEST(Itemize, LevelsOrientationSmallCapsAndFonts) {
  RefPtr<FontList> list = FontCache::instance().fontList(describe("Helvetica", 400, 16), nullptr);
  String text = String::fromUtf8("ab\xe6\x97\xa5\xe6\x9c\xac" "cd\xf0\x9f\x91\x8d" "e");
  std::vector<uint8_t> levels(text.length(), 0);
  levels[1] = 1;
  auto runs = itemize(text.view(), levels, *list, {});
  ASSERT_OR_RETURN(runs.size() >= 6u);
  EXPECT_EQ(runs[0].end, 1u);
  EXPECT_EQ(static_cast<int>(runs[1].direction), static_cast<int>(gfx::TextDirection::Rtl));
  for (const Run& r : runs) {
    String piece = text.substring(r.start, r.end - r.start);
    size_t i = 0;
    uint32_t cp = decodeUtf16(piece.view(), i);
    EXPECT_TRUE(r.font && r.font->data().hasGlyphFor(cp));  // every run's font covers its text
    if (cp == 0x1F44D) {
      EXPECT_TRUE(r.font->data().styleInfo().isColor);
    }
  }
  EXPECT_EQ(runs.back().start + 1, text.length());
  // Space characters the font lacks stay with it (HarfBuzz's space fallback), as Blink keeps them.
  RefPtr<FontList> georgia = FontCache::instance().fontList(describe("Georgia", 400, 16), nullptr);
  String spaces = String::fromUtf8("x\xe2\x80\x83y\xe2\x80\x8a" "z");
  EXPECT_EQ(itemize(spaces.view(), std::vector<uint8_t>(spaces.length(), 0), *georgia, {}).size(), 1u);
  // Vertical: mixed splits upright CJK from sideways Latin; grapheme extenders follow their base.
  String mixed = String::fromUtf8("\xe6\x97\xa5" "Ab\xe6\x97\xa5");
  ItemizeOptions v;
  v.vertical = true;
  auto vr = itemize(mixed.view(), std::vector<uint8_t>(mixed.length(), 0), *list, v);
  ASSERT_OR_RETURN(vr.size() == 3u);
  EXPECT_EQ(static_cast<int>(vr[0].orientation), static_cast<int>(GlyphOrientation::VerticalUpright));
  EXPECT_EQ(static_cast<int>(vr[1].orientation), static_cast<int>(GlyphOrientation::VerticalRotated));
  EXPECT_EQ(vr[1].end - vr[1].start, 2u);
  v.textOrientation = gfx::TextOrientation::Upright;
  for (const Run& r : itemize(mixed.view(), std::vector<uint8_t>(mixed.length(), 0), *list, v))
    EXPECT_EQ(static_cast<int>(r.orientation), static_cast<int>(GlyphOrientation::VerticalUpright));
  // Small caps: case runs split.
  ItemizeOptions caps;
  caps.smallCaps = true;
  String hello(u"Helló");
  auto cr = itemize(hello.view(), std::vector<uint8_t>(hello.length(), 0), *list, caps);
  ASSERT_OR_RETURN(cr.size() == 2u);
  EXPECT_EQ(cr[0].end, 1u);
  EXPECT_EQ(cr[1].end, hello.length());  // the combining mark stays with its lowercase base
  EXPECT_TRUE(itemize(StringView(), {}, *list, {}).empty());
}

TEST(Itemize, CanvasWordShapingRanges) {
  auto words = [](const char* utf8) {
    String text = String::fromUtf8(utf8);
    std::string s;
    for (const auto& [a, b] : wordShapingRanges(text.view())) s += "[" + text.substring(a, b - a).toUtf8() + "]";
    return s;
  };
  EXPECT_EQ(words("To Wa  x"), "[To][ ][Wa][ ][ ][x]");
  EXPECT_EQ(words("ab\t\xc3\xa9"), "[ab][\t][\xc3\xa9]");
  // 16-bit text: ideographs split, Common punctuation and kana marks stay with the preceding ideograph.
  EXPECT_EQ(words("\xe7\xb8\xa6\xe6\x9b\xb8\xe3\x81\x8d\xe3\x80\x81\xe3\x80\x8c\xe3\x81\x8b"),
            "[\xe7\xb8\xa6][\xe6\x9b\xb8][\xe3\x81\x8d\xe3\x80\x81\xe3\x80\x8c][\xe3\x81\x8b]");
  EXPECT_EQ(words("a\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd" "b"), "[a][\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd][b]");
  EXPECT_TRUE(wordShapingRanges(StringView()).empty());
}

TEST(Emoji, PresentationSegments) {
  EXPECT_EQ(emojiRuns("a\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd" "b"), "T(a)E(\xf0\x9f\x91\x8d\xf0\x9f\x8f\xbd)T(b)");
  EXPECT_EQ(emojiRuns("\xe2\x98\xba"), "T(\xe2\x98\xba)");                          // text default
  EXPECT_EQ(emojiRuns("\xe2\x98\xba\xef\xb8\x8f"), "E(\xe2\x98\xba\xef\xb8\x8f)");  // VS16
  EXPECT_EQ(emojiRuns("\xf0\x9f\x98\x80\xef\xb8\x8e"), "T(\xf0\x9f\x98\x80\xef\xb8\x8e)");  // VS15 wins over the emoji
  EXPECT_EQ(emojiRuns("#\xef\xb8\x8f\xe2\x83\xa3" "1"), "E(#\xef\xb8\x8f\xe2\x83\xa3)T(1)");
  EXPECT_EQ(emojiRuns("\xf0\x9f\x87\xaf\xf0\x9f\x87\xb5"), "E(\xf0\x9f\x87\xaf\xf0\x9f\x87\xb5)");
  EXPECT_EQ(emojiRuns("\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7"),
            "E(\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7)");
  // Tag sequence (England flag) and a lone modifier (text, as Blink's scanner has it).
  EXPECT_EQ(emojiRuns("\xf0\x9f\x8f\xb4\xf3\xa0\x81\xa7\xf3\xa0\x81\xa2\xf3\xa0\x81\xa5\xf3\xa0\x81\xae\xf3\xa0\x81\xa7\xf3\xa0\x81\xbf"),
            "E(\xf0\x9f\x8f\xb4\xf3\xa0\x81\xa7\xf3\xa0\x81\xa2\xf3\xa0\x81\xa5\xf3\xa0\x81\xae\xf3\xa0\x81\xa7\xf3\xa0\x81\xbf)");
  EXPECT_EQ(emojiRuns("\xf0\x9f\x8f\xbd"), "T(\xf0\x9f\x8f\xbd)");
  // font-variant-emoji.
  EXPECT_EQ(emojiRuns("\xe2\x98\xba", FontVariantEmoji::Emoji), "E(\xe2\x98\xba)");
  EXPECT_EQ(emojiRuns("\xf0\x9f\x98\x80", FontVariantEmoji::Text), "T(\xf0\x9f\x98\x80)");
  EXPECT_EQ(static_cast<int>(emojiCategory(0x20E3)), static_cast<int>(EmojiCategory::CombiningEnclosingKeycap));
  EXPECT_EQ(emojiRuns(""), "");
}

// --- shape(): options, results and accessors -------------------------------------------------------------------

TEST(Shape, OptionsCapsLigaturesAndAuthorFeatures) {
  FontDescription d;
  d.variantCaps = FontVariantCaps::Unicase;
  d.featureSettings = {{makeTag('l', 'i', 'g', 'a'), 1}};
  d.textRendering = TextRendering::OptimizeSpeed;
  ShapeOptions o = shapeOptionsFor(d, unicode::Script::Latin, gfx::TextDirection::Ltr, GlyphOrientation::Horizontal);
  EXPECT_EQ(static_cast<int>(o.caps), static_cast<int>(FontVariantCaps::Unicase));
  EXPECT_TRUE(o.smallCaps);
  EXPECT_EQ(o.authorFeatureCount, 1u);
  std::vector<Feature> f = ot::userFeaturesFor(o);
  // optimizeSpeed turns liga off, the author's liga turns it back on (it comes last).
  EXPECT_EQ(f.back().tag, makeTag('l', 'i', 'g', 'a'));
  EXPECT_EQ(f.back().value, 1u);
  o.letterSpacing = true;
  f = ot::userFeaturesFor(o);
  EXPECT_EQ(f.back().value, 1u);  // letter-spacing disables ligatures before the author features
  EXPECT_EQ(f[f.size() - 2].tag, makeTag('h', 'l', 'i', 'g'));
  d.variantCaps = FontVariantCaps::TitlingCaps;
  EXPECT_FALSE(shapeOptionsFor(d, unicode::Script::Latin, gfx::TextDirection::Ltr, GlyphOrientation::Horizontal).smallCaps);
}

TEST(Shape, LigaturesSmallCapsEmojiAndClusters) {
  RefPtr<FontList> sf = FontCache::instance().fontList(describe("Times", 400, 16), nullptr);
  const Font& font = sf->primaryFont();
  String office(u"office");
  ShapeOptions o;
  o.script = unicode::Script::Latin;
  ShapeResult lig = shape(font, office.view(), 0, office.length(), o);
  o.letterSpacing = true;
  ShapeResult spaced = shape(font, office.view(), 0, office.length(), o);
  EXPECT_LT(lig.glyphs.size(), spaced.glyphs.size());
  EXPECT_EQ(spaced.glyphs.size(), 6u);
  // Synthesized small caps take a second, smaller font; clusters stay absolute and monotonic.
  RefPtr<FontList> georgia = FontCache::instance().fontList(describe("Georgia", 400, 16), nullptr);
  String text(u"xxAbc");
  ShapeOptions caps;
  caps.caps = FontVariantCaps::SmallCaps;
  caps.smallCaps = true;
  ShapeResult r = shape(georgia->primaryFont(), text.view(), 2, 5, caps);
  ASSERT_EQ(r.glyphs.size(), 3u);
  EXPECT_EQ(r.glyphs[0].cluster, 2u);
  EXPECT_EQ(r.glyphs[2].cluster, 4u);
  ASSERT_EQ(r.usedFonts().size(), 2u);
  EXPECT_NEAR(r.usedFonts()[1]->size(), 11.f, 1e-4);
  EXPECT_EQ(r.glyphs[1].glyph, georgia->primaryFont().data().glyphForCodePoint('B'));
  // RTL runs come out reversed with decreasing clusters.
  ShapeOptions rtl;
  rtl.direction = gfx::TextDirection::Rtl;
  ShapeResult back = shape(font, office.view(), 0, office.length(), rtl);
  for (size_t i = 1; i < back.glyphs.size(); ++i) EXPECT_GE(back.glyphs[i - 1].cluster, back.glyphs[i].cluster);
  // Apple Color Emoji advances as CoreText reports them; a tab shapes as a space.
  RefPtr<FontList> emoji = FontCache::instance().fontList(describe("Apple Color Emoji", 400, 16), nullptr);
  String thumbs = String::fromUtf8("\xf0\x9f\x91\x8d");
  EXPECT_NEAR(shape(emoji->primaryFont(), thumbs.view(), 0, thumbs.length(), {}).width, 20.f, 1e-4);
  String tab(u"a\tb"), space(u"a b");
  EXPECT_NEAR(shape(font, tab.view(), 0, 3, {}).width, shape(font, space.view(), 0, 3, {}).width, 1e-4);
  EXPECT_TRUE(shape(font, tab.view(), 3, 9, {}).glyphs.empty());
}

TEST(Shape, CaretAndHitTestingSplitLigaturesPerGrapheme) {
  ShapeResult r;
  r.textStart = 0;
  r.textEnd = 4;
  auto glyph = [](uint32_t cluster, float advance, uint32_t starts) {
    ShapedGlyph g{1, advance, gfx::Point(), cluster, true};
    g.graphemeStarts = starts;
    return g;
  };
  r.glyphs = {glyph(0, 10, 0), glyph(1, 20, 0b10), glyph(3, 10, 0)};  // the middle glyph covers two graphemes
  r.width = 40;
  EXPECT_NEAR(r.positionForOffset(0), 0, 1e-4);
  EXPECT_NEAR(r.positionForOffset(2), 20, 1e-4);
  EXPECT_NEAR(r.positionForOffset(3), 30, 1e-4);
  EXPECT_NEAR(r.positionForOffset(4), 40, 1e-4);
  EXPECT_EQ(r.offsetForPosition(14), 1u);
  EXPECT_EQ(r.offsetForPosition(16), 2u);
  EXPECT_EQ(r.offsetForPosition(26), 3u);
  EXPECT_EQ(r.offsetForPosition(99), 4u);
  EXPECT_EQ(r.safeBreakOffsets(), (std::vector<size_t>{0, 1, 3}));
  r.direction = gfx::TextDirection::Rtl;
  r.glyphs = {glyph(3, 10, 0), glyph(1, 20, 0b10), glyph(0, 10, 0)};
  EXPECT_NEAR(r.positionForOffset(0), 40, 1e-4);
  EXPECT_NEAR(r.positionForOffset(2), 20, 1e-4);
  EXPECT_NEAR(r.positionForOffset(4), 0, 1e-4);
  EXPECT_EQ(r.offsetForPosition(14), 3u);  // nearer the left edge of grapheme [2, 3), its logical end
  EXPECT_EQ(r.offsetForPosition(24), 2u);
  EXPECT_EQ(r.offsetForPosition(36), 0u);
  // Real ligature: Times "fi" covers two graphemes.
  RefPtr<FontList> times = FontCache::instance().fontList(describe("Times", 400, 16), nullptr);
  String fi(u"fi");
  ShapeResult t = shape(times->primaryFont(), fi.view(), 0, 2, {});
  ASSERT_OR_RETURN(t.glyphs.size() == 1u);
  EXPECT_EQ(t.glyphs[0].graphemeStarts, 0b10u);
  EXPECT_NEAR(t.positionForOffset(1), t.width / 2, 1e-4);
}

// --- Hostile input -----------------------------------------------------------------------------------------------

TEST(ShapingOT, RandomLayoutTablesNeverCrash) {
  std::mt19937 rng(1234);
  int runs = 0;
  for (int round = 0; round < 60; ++round) {
    std::vector<uint8_t> tables[2];
    for (auto& t : tables) {
      t.resize(200 + rng() % 600);
      for (uint8_t& byte : t) byte = static_cast<uint8_t>(rng() % 4 ? rng() % 8 : rng());  // small values: plausible offsets
      t[0] = 0, t[1] = 1, t[2] = 0, t[3] = 0, t[8] = 0, t[9] = 10;  // header with a LookupList at 10
    }
    std::vector<uint8_t> gdef = gdefTable({{1, 1}, {2, 3}, {3, 2}});
    Lab lab(tables[0], tables[1], gdef);
    if (!lab.ok()) return;
    for (unsigned table = 0; table < 2; ++table)
      for (unsigned l = 0; l < 8; ++l) {
        Buffer b = lab.buffer({1, 2, 3, 4, 5, 1, 2, 0, 7});
        lab.run(table, b, l);
        EXPECT_LE(b.len(), 16384u);
        ++runs;
      }
  }
  std::printf("  random tables: %d lookup applications\n", runs);
}

TEST(ShapingOT, CorruptedSystemFontTablesNeverCrash) {
  std::mt19937 rng(99);
  int shaped = 0;
  const char* paths[] = {"/System/Library/Fonts/Supplemental/Georgia.ttf", "/System/Library/Fonts/Supplemental/Trebuchet MS.ttf",
                         "/System/Library/Fonts/Supplemental/NotoSansCanadianAboriginal-Regular.otf"};
  for (const char* path : paths) {
    auto bytes = readFile(path);
    if (!bytes) continue;
    auto dir = opentype::SfntDirectory::parse(ByteSpan(bytes->data(), bytes->size()), 0);
    if (!dir) continue;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    for (const char* t : {"GSUB", "GPOS", "GDEF"})
      for (const auto& e : dir->entries())
        if (e.tag == makeTag(t[0], t[1], t[2], t[3]) && e.length) ranges.push_back({e.offset, e.length});
    if (ranges.empty()) continue;
    for (int round = 0; round < 40; ++round) {
      Bytes copy(bytes->begin(), bytes->end());
      for (int k = 0; k < 24; ++k) {
        auto [off, len] = ranges[rng() % ranges.size()];
        copy[off + rng() % len] = static_cast<uint8_t>(rng());
      }
      RefPtr<FontData> data = FontData::loadFromMemory(SharedBuffer::create(std::move(copy)));
      if (!data) continue;
      RefPtr<Font> font = FontCache::instance().font(data, 16, FontSynthesis());
      for (const char16_t* t : {u"office AVATAR", u"ẹ́ 1⁄2", u"ᐃᓄᒃ fi"}) {
        String text(t);
        ShapeResult r = shape(*font, text.view(), 0, text.length(), {});
        EXPECT_TRUE(std::isfinite(r.width));
        ++shaped;
      }
    }
  }
  std::printf("  corruption sweep: %d shaping runs\n", shaped);
}

TEST(ShapingOT, CssFeatureMappingMatchesChromeLayout) {
  auto rows = probeRows("css.chrome.json");
  ASSERT_OR_RETURN(!rows.empty());
  int compared = 0, failures = 0;
  for (const auto& row : rows) {
    if (row.size() != 5) continue;
    FontDescription d = describe(row[0], 400, std::stof(row[1]));
    const std::string& css = row[2];
    auto tag = [](const char* t) { return makeTag(t[0], t[1], t[2], t[3]); };
    bool trim = true;
    if (css == "font-variant-ligatures: no-common-ligatures") d.variantLigatures.common = FontVariantLigatures::State::Disabled;
    if (css == "font-feature-settings: \"liga\" 0") d.featureSettings = {{tag("liga"), 0}};
    if (css == "text-rendering: optimizeSpeed") d.textRendering = TextRendering::OptimizeSpeed;
    if (css == "font-kerning: none") d.kerning = FontKerning::None;
    if (css == "font-kerning: normal") d.kerning = FontKerning::Normal;
    if (css == "font-variant-numeric: oldstyle-nums tabular-nums") {
      d.variantNumeric.figure = FontVariantNumeric::Figure::Oldstyle;
      d.variantNumeric.spacing = FontVariantNumeric::Spacing::Tabular;
    }
    if (css == "font-variant-numeric: diagonal-fractions") d.variantNumeric.fraction = FontVariantNumeric::Fraction::Diagonal;
    if (css == "font-variant-numeric: lining-nums") d.variantNumeric.figure = FontVariantNumeric::Figure::Lining;
    if (css == "font-variant-caps: small-caps") d.variantCaps = FontVariantCaps::SmallCaps;
    if (css == "font-variant-caps: all-small-caps") d.variantCaps = FontVariantCaps::AllSmallCaps;
    if (css == "font-feature-settings: \"ss01\", \"cv01\"") d.featureSettings = {{tag("ss01"), 1}, {tag("cv01"), 1}};
    if (css == "font-variant-position: super") d.variantPosition = FontVariantPosition::Super;
    if (css == "font-feature-settings: \"palt\"") d.featureSettings = {{tag("palt"), 1}};
    if (css == "text-spacing-trim: space-all") trim = false;
    // Layout shapes each itemized run whole (no word cache).
    String text = String::fromUtf8(row[3]);
    RefPtr<FontList> list = FontCache::instance().fontList(d, nullptr);
    std::vector<uint8_t> levels(text.length(), 0);
    float ours = 0;
    for (const Run& run : itemize(text.view(), levels, *list, {})) {
      ShapeOptions o = shapeOptionsFor(d, run.script, run.direction, run.orientation);
      o.textSpacingTrim = trim;
      ours += shape(run.font ? *run.font : list->primaryFont(), text.view(), run.start, run.end, o).width;
    }
    double chrome = std::stod(row[4]);
    ++compared;
    if (std::fabs(floor64(ours) - chrome) > 1.0 / 64 + 1e-4 && ++failures <= 20)
      std::printf("  %s {%s} '%s': ours %.5f, Chrome %.5f\n", row[0].c_str(), css.c_str(), row[3].c_str(), ours, chrome);
  }
  std::printf("  CSS features: %d of %d span widths equal Chrome within one LayoutUnit\n", compared - failures, compared);
  EXPECT_EQ(compared, 19);
  EXPECT_EQ(failures, 0);
}
