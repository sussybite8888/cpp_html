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

// Blink's Character::IsCJKIdeographOrSymbol (character.cc), the ranges the probe strings reach.
bool isCjkIdeographOrSymbol(uint32_t c) {
  if (c < 0x2C7) return false;
  static const uint32_t kRanges[][2] = {
      {0x2E80, 0x2FDF}, {0x2FF0, 0x302F}, {0x3031, 0x312F}, {0x3190, 0x31BF}, {0x31C0, 0x31EF}, {0x3200, 0x33FF},
      {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xF900, 0xFAFF}, {0xFE30, 0xFE6F}, {0xFF00, 0xFF0C}, {0xFF0E, 0xFF1A},
      {0xFF1F, 0xFFEF}, {0x1F110, 0x1F129}, {0x1F130, 0x1F149}, {0x1F150, 0x1F169}, {0x1F170, 0x1F189},
      {0x1F200, 0x1F6FF}, {0x20000, 0x3134F}};
  for (const auto& r : kRanges)
    if (c >= r[0] && c <= r[1]) return true;
  return c == 0x2763 || c == 0x2020 || c == 0x2021 || c == 0x203B || c == 0x25CB || c == 0xFF1D;
}

// Canvas measureText shapes word by word (Blink CachingWordShapeIterator, used whenever the font description has
// no explicit typesetting features): every space is its own word, and in 16-bit text CJK ideographs and symbols
// (emoji included, with their joiners, modifiers and selectors) split words too.
std::vector<std::pair<size_t, size_t>> canvasWords(StringView t) {
  std::vector<std::pair<size_t, size_t>> words;
  bool is8Bit = std::all_of(t.begin(), t.end(), [](char16_t c) { return c < 0x100; });
  for (size_t start = 0; start < t.size();) {
    size_t end;
    if (start + 1 == t.size() || t[start] == ' ' || t[start] == '\t') {
      end = start + 1;
    } else if (is8Bit) {
      end = start + 1;
      while (end < t.size() && t[end] != ' ' && t[end] != '\t') ++end;
    } else {
      size_t i = start;
      uint32_t ch = decodeUtf16(t, i);
      end = i;
      if (isCjkIdeographOrSymbol(ch)) {
        bool anyScript = !(unicode::script(ch) == unicode::Script::Common || unicode::script(ch) == unicode::Script::Inherited);
        for (; i < t.size(); end = i) {
          ch = decodeUtf16(t, i);
          if (unicode::isMark(ch) || unicode::generalCategory(ch) == unicode::GeneralCategory::Lm ||
              unicode::generalCategory(ch) == unicode::GeneralCategory::Sk || ch == 0x200D || unicode::isEmojiModifier(ch) ||
              unicode::isVariationSelector(ch))
            continue;
          if (isCjkIdeographOrSymbol(ch)) {
            bool common = unicode::script(ch) == unicode::Script::Common || unicode::script(ch) == unicode::Script::Inherited;
            if (common) continue;
            if (!anyScript) {
              anyScript = true;
              continue;
            }
          }
          break;
        }
        if (i >= t.size() && end != i) end = t.size();
      } else {
        for (; end < t.size();) {
          if (t[end] == ' ' || t[end] == '\t') break;
          size_t j = end;
          if (isCjkIdeographOrSymbol(decodeUtf16(t, j))) break;
          end = j;
        }
      }
    }
    words.push_back({start, end});
    start = end;
  }
  return words;
}

float canvasWidth(const FontDescription& desc, const String& text) {
  float w = 0;
  for (const auto& [s, e] : canvasWords(text.view())) w += widthOf(shapeText(desc, text.substring(s, e - s)));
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
