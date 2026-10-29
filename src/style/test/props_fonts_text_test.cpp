// props-fonts-text tests: the Chrome 156 probe (tests/probes/props-fonts-text/chrome.json, made by probe.js) for parse,
// serialization and computed values of every font, text, inline and decoration property; keyword font sizes in
// standards and quirks mode; FontBuilder, the typed fields and hostile-input sweeps.
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/property_value_set.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/parser/tokenizer.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/computed/computed_style_declaration.h"
#include "style/computed_style.h"
#include "style/font_builder.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::style;

namespace {

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<StyleEngine> engine;
  explicit Page(const String& markup) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(markup.view(), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
  }
  ~Page() {
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element* el(const char* id) const { return doc->getElementById(AtomicString(id)); }
  void setStyle(const char* id, const std::string& css) {
    el(id)->setAttribute(dom::QualifiedName::attribute("style"), AtomicString(String::fromUtf8(css)));
    engine->recalcStyle();
  }
  std::string value(const char* id, const std::string& property) const {
    RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*el(id), String());
    return d->getPropertyValue(String::fromUtf8(property)).toUtf8();
  }
};

std::string readSource(const std::string& rel) {
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/" + rel);
  return text ? *text : std::string();
}

// A probe is one JSON string, a row per line, cells separated by tabs.
std::vector<std::vector<std::string>> probeRows() {
  std::vector<std::vector<std::string>> rows;
  auto json = JsonValue::parse(readSource("tests/probes/props-fonts-text/chrome.json"));
  if (!json || !json->isString()) return rows;
  const std::string all = json->asString();
  size_t start = 0;
  while (start <= all.size()) {
    size_t end = all.find('\n', start);
    if (end == std::string::npos) end = all.size();
    std::string line = all.substr(start, end - start);
    std::vector<std::string> cells;
    size_t s = 0;
    while (true) {
      size_t t = line.find('\t', s);
      cells.push_back(line.substr(s, t == std::string::npos ? std::string::npos : t - s));
      if (t == std::string::npos) break;
      s = t + 1;
    }
    if (cells.size() == 5) rows.push_back(std::move(cells));
    start = end + 1;
  }
  return rows;
}

std::string setGet(const std::string& name, const std::string& value) {
  String n = String::fromUtf8(name);
  css::PropertyId id = css::parsablePropertyId(n.view(), false);
  if (id == css::PropertyId::Invalid) return "";
  css::ParserContext ctx;
  auto set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
  set->setFromString(id, AtomicString(n.view()), String::fromUtf8(value).view(), false, ctx);
  return set->getPropertyValue(id).toUtf8();
}

bool supports(const std::string& name, const std::string& value) {
  return css::supportsDeclaration(String::fromUtf8(name).view(), String::fromUtf8(value).view());
}

struct Tally {
  size_t exact = 0, total = 0;
  double pct() const { return total ? 100.0 * double(exact) / double(total) : 0; }
};

}  // namespace

TEST(PropsFontsText, ChromeProbeParseSerializeComputed) {
  auto rows = probeRows();
  ASSERT_GE(rows.size(), 5000u);
  Page page(String::fromUtf8(readSource("tests/probes/props-fonts-text/probe.html")));
  Tally parse, serialize, computed;
  std::string lastStyle;
  std::vector<std::string> misses[3];
  for (const auto& r : rows) {
    const std::string& kind = r[0];
    if (kind == "parse") {
      std::string got = supports(r[1], r[2]) ? "true" : "false";
      ++parse.total;
      if (got == r[4]) ++parse.exact;
      else misses[0].push_back("parse " + r[1] + ": " + r[2] + " -> " + got + " (chrome " + r[4] + ")");
    } else if (kind == "serialize") {
      std::string got = setGet(r[1], r[2]);
      ++serialize.total;
      if (got == r[4]) ++serialize.exact;
      else misses[1].push_back("serialize " + r[1] + ": " + r[2] + " -> \"" + got + "\" (chrome \"" + r[4] + "\")");
    } else if (kind == "computed") {
      std::string decl = r[1] + ": " + r[2];
      if (decl != lastStyle) {
        page.setStyle("target", decl);
        lastStyle = decl;
      }
      std::string got = page.value("target", r[3]);
      ++computed.total;
      if (got == r[4]) ++computed.exact;
      else misses[2].push_back("computed " + decl + " [" + r[3] + "] -> \"" + got + "\" (chrome \"" + r[4] + "\")");
    }
  }
  std::printf("[props-fonts-text probe] parse %zu/%zu (%.2f%%), serialize %zu/%zu (%.2f%%), computed %zu/%zu (%.2f%%)\n",
              parse.exact, parse.total, parse.pct(), serialize.exact, serialize.total, serialize.pct(), computed.exact,
              computed.total, computed.pct());
  for (const auto& list : misses) {
    for (const auto& m : list) std::printf("  mismatch %s\n", m.c_str());
  }
  // WORKPLAN: >= 98% for each. Floors measured by props-fonts-text (rounded down): 1608/1613, 1601/1613, 2392/2408. The
  // misses are listed above: keyword table gaps (`after-white-space`, `sideways-right`, three dominant-baseline
  // keywords), big integers printed in exponent form by CSSNumericValue (css-values), palette-mix() percentage
  // normalization, the lh unit of font-size and line-height (style-cascade), vertical-align's baseline
  // computed value (css-values' shorthand model) and one colour-mix() float digit (css-color).
  EXPECT_GE(parse.pct(), 99.6);
  EXPECT_GE(serialize.pct(), 99.2);
  EXPECT_GE(computed.pct(), 99.3);
}

TEST(PropsFontsText, KeywordFontSizesEqualChrome) {
  auto rows = probeRows();
  Page std_(String::fromUtf8(readSource("tests/probes/props-fonts-text/probe.html")));
  Page quirks(String(u"<html><body><div id=\"m\"><div id=\"t\"></div></div></body></html>"));
  size_t exact = 0, total = 0;
  for (const auto& r : rows) {
    std::string got;
    if (r[0] == "keysize") {
      std_.setStyle("plaintarget", "font-family: " + r[3] + "; font-size: " + r[2]);
      got = std_.value("plaintarget", "font-size");
    } else if (r[0] == "quirks") {
      quirks.setStyle("t", "font-family: " + r[3] + "; font-size: " + r[2]);
      got = quirks.value("t", "font-size");
    } else if (r[0] == "keyinherit") {
      std::string parent = r[2] == "large" ? "font-size: large" : r[2] == "20px" ? "font-size: 20px"
                                                                                : "font-size: 150%; font-family: monospace";
      std_.setStyle("plain", parent);
      std_.setStyle("plaintarget", "font-family: " + r[3]);
      got = std_.value("plaintarget", "font-size");
      std_.setStyle("plain", "");
    } else {
      continue;
    }
    ++total;
    if (got == r[4]) ++exact;
    else std::printf("  mismatch %s %s %s [%s] -> %s (chrome %s)\n", r[0].c_str(), r[1].c_str(), r[2].c_str(), r[3].c_str(),
                     got.c_str(), r[4].c_str());
  }
  std::printf("[props-fonts-text keyword sizes] %zu/%zu\n", exact, total);
  ASSERT_GE(total, 500u);
  EXPECT_EQ(exact, total);
}

// --- FontBuilder and the typed fields -------------------------------------------------------------------------------

namespace {

const ComputedStyle& styleOf(Page& page, const char* id) {
  dom::Element* e = page.el(id);
  EXPECT_TRUE(e && e->computedStyle());
  return e && e->computedStyle() ? *e->computedStyle() : *ComputedStyle::initialStyle();
}

}  // namespace

// Blink FontSizeFunctions: the 13 px (fixed font) and 16 px (default font) rows of both tables, checked against
// Chrome 156 by the probe; the keyword sizes are monotonic in every row.
TEST(PropsFontsText, KeywordSizeTables) {
  using css::Keyword;
  const Keyword kws[] = {Keyword::XxSmall, Keyword::XSmall, Keyword::Small, Keyword::Medium,
                         Keyword::Large, Keyword::XLarge, Keyword::XxLarge, Keyword::XxxLarge};
  const float strict16[] = {9, 10, 13, 16, 18, 24, 32, 48}, strict13[] = {9, 10, 12, 13, 16, 20, 26, 39};
  const float quirks13[] = {9, 9, 10, 13, 16, 20, 26, 40};
  for (int i = 0; i < 8; ++i) {
    EXPECT_EQ(FontBuilder::keywordSize(kws[i], false, dom::DocumentMode::NoQuirks), strict16[i]);
    EXPECT_EQ(FontBuilder::keywordSize(kws[i], false, dom::DocumentMode::Quirks), strict16[i]);
    EXPECT_EQ(FontBuilder::keywordSize(kws[i], true, dom::DocumentMode::NoQuirks), strict13[i]);
    EXPECT_EQ(FontBuilder::keywordSize(kws[i], true, dom::DocumentMode::Quirks), quirks13[i]);
  }
  EXPECT_TRUE(FontBuilder::isMonospaceOnly({String("monospace")}));
  EXPECT_FALSE(FontBuilder::isMonospaceOnly({String("monospace"), String("serif")}));
  EXPECT_FALSE(FontBuilder::isMonospaceOnly({String("Menlo")}));
}

TEST(PropsFontsText, CascadeFillsTheFontDescription) {
  Page page(String(u"<!DOCTYPE html><div id=a style=\"font: italic 600 18px/1.5 'Helvetica Neue', Arial, serif; "
                   u"font-stretch: 75%; font-variant: small-caps oldstyle-nums jis78 super; font-kerning: none; "
                   u"font-feature-settings: 'liga' 0, 'ss01'; font-variation-settings: 'wght' 450; "
                   u"font-optical-sizing: none; font-synthesis: style; font-size-adjust: 0.5\">"
                   u"<span id=b style=\"font-weight: bolder; font-size: larger; font-style: oblique 20deg\">x</span>"
                   u"<span id=c style=\"font-family: monospace\">y</span></div>"));
  const fonts::FontDescription& d = styleOf(page, "a").fontDescription();
  ASSERT_EQ(d.families.size(), 3u);
  EXPECT_EQ(d.families[0], String("Helvetica Neue"));
  EXPECT_EQ(d.families[2], String("serif"));
  EXPECT_EQ(d.computedSize, 18.0f);
  EXPECT_EQ(d.weight, 600);
  EXPECT_EQ(d.width, 75.0f);
  EXPECT_TRUE(d.style == fonts::FontStyle::Italic);
  EXPECT_TRUE(d.variantCaps == fonts::FontVariantCaps::SmallCaps);
  EXPECT_TRUE(d.variantNumeric.figure == fonts::FontVariantNumeric::Figure::Oldstyle);
  EXPECT_TRUE(d.variantEastAsian.variant == fonts::FontVariantEastAsian::Variant::Jis78);
  EXPECT_TRUE(d.variantPosition == fonts::FontVariantPosition::Super);
  EXPECT_TRUE(d.kerning == fonts::FontKerning::None);
  ASSERT_EQ(d.featureSettings.size(), 2u);
  EXPECT_EQ(d.featureSettings[0].tag, 0x6C696761u);  // "liga"
  EXPECT_EQ(d.featureSettings[0].value, 0u);
  EXPECT_EQ(d.featureSettings[1].value, 1u);
  ASSERT_EQ(d.variations.size(), 1u);
  EXPECT_EQ(d.variations[0].second, 450.0f);
  EXPECT_TRUE(d.opticalSizing == fonts::FontOpticalSizing::None);
  EXPECT_FALSE(d.synthesizeBold);
  EXPECT_TRUE(d.synthesizeItalic);
  EXPECT_FALSE(d.synthesisSmallCaps);
  ASSERT_TRUE(d.fontSizeAdjust.has_value());
  EXPECT_EQ(*d.fontSizeAdjust, 0.5f);
  EXPECT_EQ(styleOf(page, "a").lineHeight().value(), 150.0f);  // a number: inherited as the number
  // Inherited, then changed: bolder from 600 is 900, larger is 1.2x, oblique takes its angle.
  const fonts::FontDescription& b = styleOf(page, "b").fontDescription();
  EXPECT_EQ(b.weight, 900);
  EXPECT_NEAR(b.computedSize, 21.6f, 0.01f);
  EXPECT_TRUE(b.style == fonts::FontStyle::Oblique);
  EXPECT_EQ(b.obliqueAngle, 20.0f);
  EXPECT_EQ(b.width, 75.0f);  // font-stretch inherits
  // An absolute size (18px) ignores the generic-monospace re-basing.
  EXPECT_EQ(styleOf(page, "c").fontDescription().computedSize, 18.0f);
}

TEST(PropsFontsText, AbsoluteSizesIgnoreTheMonospaceSwitch) {
  Page page(String(u"<!DOCTYPE html><div id=a style=\"font-size: 20px\"><p id=b style=\"font-family: monospace\"></p></div>"
                   u"<div id=c style=\"font-size: large\"><p id=d style=\"font-family: monospace\"></p></div>"));
  EXPECT_EQ(styleOf(page, "b").fontDescription().computedSize, 20.0f);   // absolute: kept
  EXPECT_EQ(styleOf(page, "d").fontDescription().computedSize, 16.0f);   // keyword `large` of the 13 px base
  EXPECT_EQ(styleOf(page, "c").fontDescription().computedSize, 18.0f);
}

TEST(PropsFontsText, MathDepthAndFontSizeMath) {
  Page page(String(u"<!DOCTYPE html><div style=\"font-size: 20px\"><span id=a style=\"math-depth: add(2); font-size: math\"></span>"
                   u"<span id=b style=\"math-style: compact\"><span id=c style=\"math-depth: auto-add\"></span></span></div>"));
  EXPECT_EQ(styleOf(page, "a").mathDepth(), 2);
  EXPECT_NEAR(styleOf(page, "a").fontDescription().computedSize, 20 * 0.71f * 0.71f, 0.01f);
  EXPECT_EQ(styleOf(page, "c").mathDepth(), 1);  // auto-add under a compact parent adds one level
}

TEST(PropsFontsText, TypedTextFields) {
  Page page(String(u"<!DOCTYPE html><div id=a style=\"font-size: 10px; text-indent: 2em hanging each-line; tab-size: 3; "
                   u"letter-spacing: 0.5em; word-spacing: 4px; text-transform: uppercase; white-space: pre-line; "
                   u"text-align: -webkit-center; text-align-last: justify; text-shadow: 1px 2px 3px red, blue 4px 5px; "
                   u"text-decoration: underline overline dotted green 2px; text-underline-position: under left; "
                   u"text-emphasis: open triangle blue; -webkit-text-stroke: 2px red; hyphenate-limit-chars: 6 2; "
                   u"text-wrap: balance; word-break: break-all; overflow-wrap: anywhere; text-overflow: ellipsis; "
                   u"-webkit-line-clamp: 3; initial-letter: 3 2; text-box: trim-start cap alphabetic\">x</div>"));
  const ComputedStyle& s = styleOf(page, "a");
  EXPECT_EQ(s.textIndent().length.value(), 20.0f);
  EXPECT_TRUE(s.textIndent().hanging && s.textIndent().eachLine);
  EXPECT_EQ(s.tabSize().value, 3.0f);
  EXPECT_FALSE(s.tabSize().isLength);
  EXPECT_EQ(s.letterSpacing().value(), 5.0f);
  EXPECT_EQ(s.wordSpacing().value(), 4.0f);
  EXPECT_TRUE(s.textTransform() == ETextTransform::Uppercase);
  EXPECT_TRUE(s.whiteSpaceCollapse() == EWhiteSpaceCollapse::PreserveBreaks);
  EXPECT_TRUE(s.textWrapMode() == ETextWrapMode::Wrap);
  EXPECT_TRUE(s.textAlign() == ETextAlign::WebkitCenter);
  EXPECT_TRUE(s.textAlignLast() == ETextAlignLast::Justify);
  ASSERT_EQ(s.textShadow().shadows().size(), 2u);
  EXPECT_EQ(s.textShadow().shadows()[0].blur, 3.0f);
  EXPECT_EQ(s.textShadow().shadows()[1].x, 4.0f);
  EXPECT_TRUE(s.textShadow().shadows()[0].color.isAbsolute());
  EXPECT_EQ(s.textDecorationLine(), AppliedTextDecoration::kUnderline | AppliedTextDecoration::kOverline);
  EXPECT_TRUE(s.textDecorationStyle() == ETextDecorationStyle::Dotted);
  EXPECT_EQ(s.textDecorationThickness().length.value(), 2.0f);
  EXPECT_TRUE(s.textUnderlinePosition().under && s.textUnderlinePosition().left);
  EXPECT_TRUE(s.textEmphasisStyle().open);
  EXPECT_TRUE(s.textEmphasisStyle().mark == TextEmphasisStyle::Mark::Triangle);
  EXPECT_EQ(s.webkitTextStrokeWidth(), 2.0f);
  EXPECT_EQ(s.hyphenateLimitChars().total, 6);
  EXPECT_EQ(s.hyphenateLimitChars().before, 2);
  EXPECT_EQ(s.hyphenateLimitChars().after, 0);
  EXPECT_TRUE(s.textWrapStyle() == ETextWrapStyle::Balance);
  EXPECT_TRUE(s.wordBreak() == EWordBreak::BreakAll);
  EXPECT_TRUE(s.overflowWrap() == EOverflowWrap::Anywhere);
  EXPECT_TRUE(s.textOverflow() == ETextOverflow::Ellipsis);
  EXPECT_EQ(s.lineClamp(), 3);
  EXPECT_EQ(s.initialLetter().size, 3.0f);
  EXPECT_EQ(s.initialLetter().sink, 2);
  EXPECT_TRUE(s.textBoxTrim() == ETextBoxTrim::TrimStart);
  EXPECT_TRUE(s.textBoxEdge().over == TextBoxEdge::Edge::Cap);
}

TEST(PropsFontsText, ColorAndCurrentColorInheritance) {
  Page page(String(u"<!DOCTYPE html><div id=a style=\"color: rgb(1, 2, 3)\"><p id=b style=\"color: currentcolor\"></p>"
                   u"<p id=c style=\"color: color-mix(in srgb, currentcolor, white)\"></p>"
                   u"<p id=d style=\"color: red; text-decoration-color: currentcolor; -webkit-text-fill-color: currentcolor\"></p></div>"));
  // CSS Color 4 §4.4: currentcolor as the value of `color` is the inherited color.
  EXPECT_EQ(page.value("b", "color"), "rgb(1, 2, 3)");
  EXPECT_EQ(page.value("c", "color").rfind("color(srgb ", 0), 0u);  // a mix keeps its computed form
  EXPECT_TRUE(styleOf(page, "c").color().isAbsolute());
  EXPECT_EQ(page.value("d", "text-decoration-color"), "rgb(255, 0, 0)");
  EXPECT_EQ(page.value("d", "-webkit-text-fill-color"), "rgb(255, 0, 0)");
}

TEST(PropsFontsText, FontShorthandRoundTrips) {
  css::ParserContext ctx;
  auto set = css::CSSPropertyValueSet::parseDeclarations(u"font: italic small-caps 700 condensed 12px/1.4 \"A B\", serif", ctx);
  EXPECT_EQ(set->getPropertyValue(css::PropertyId::Font), String("italic small-caps 700 condensed 12px / 1.4 \"A B\", serif"));
  EXPECT_EQ(set->getPropertyValue(css::PropertyId::FontVariantCaps), String("small-caps"));
  EXPECT_EQ(set->getPropertyValue(css::PropertyId::LineHeight), String("1.4"));
  // A longhand the shorthand cannot express empties it.
  set = css::CSSPropertyValueSet::parseDeclarations(u"font: 12px serif; font-kerning: none", ctx);
  EXPECT_TRUE(set->getPropertyValue(css::PropertyId::Font).isEmpty());
  set = css::CSSPropertyValueSet::parseDeclarations(u"font: caption; font-size: 20px", ctx);
  EXPECT_TRUE(set->getPropertyValue(css::PropertyId::Font).isEmpty());
  set = css::CSSPropertyValueSet::parseDeclarations(u"font: caption", ctx);
  EXPECT_EQ(set->getPropertyValue(css::PropertyId::Font), String("caption"));
  set = css::CSSPropertyValueSet::parseDeclarations(u"font: inherit", ctx);
  EXPECT_EQ(set->getPropertyValue(css::PropertyId::Font), String("inherit"));
  EXPECT_EQ(set->getPropertyValue(css::PropertyId::FontSize), String("inherit"));
  // font-variant: canonical longhand order; none only alone.
  set = css::CSSPropertyValueSet::parseDeclarations(u"font-variant: ruby jis78 ordinal small-caps", ctx);
  EXPECT_EQ(set->getPropertyValue(css::PropertyId::FontVariant), String("small-caps ordinal jis78 ruby"));
}

// --- untrusted input -----------------------------------------------------------------------------------------------

// Truncations and single-character corruptions of every probe value go through the parser, the serializer and the
// cascade without crashing (the property parsers consume tokens from arbitrary text).
TEST(PropsFontsText, HostileValuesNeverCrash) {
  auto rows = probeRows();
  ASSERT_GE(rows.size(), 5000u);
  std::set<std::pair<std::string, std::string>> cases;
  for (const auto& r : rows) {
    if (r[0] == "parse") cases.insert({r[1], r[2]});
  }
  const char corrupt[] = {'(', ')', '"', '\\', ',', '/', ' ', ';', '!', '-', '9', 'x', '\''};
  Page page(String(u"<!DOCTYPE html><div id=a><p id=b></p></div>"));
  size_t runs = 0, accepted = 0;
  for (const auto& [prop, value] : cases) {
    std::vector<std::string> variants;
    for (size_t n = 0; n < value.size(); ++n) variants.push_back(value.substr(0, n));
    for (size_t i = 0; i < value.size(); i += 2) {
      for (char c : corrupt) {
        std::string v = value;
        v[i] = c;
        variants.push_back(v);
      }
    }
    for (const std::string& v : variants) {
      ++runs;
      if (supports(prop, v)) ++accepted;
      (void)setGet(prop, v);
    }
  }
  // Every accepted hostile value also survives the cascade (a sample: the declaration is applied to a styled element).
  size_t applied = 0;
  for (const auto& [prop, value] : cases) {
    if (++applied % 7) continue;
    std::string v = value.size() > 3 ? value.substr(0, value.size() - 1) : value;
    page.setStyle("b", prop + ": " + v);
    (void)page.value("b", prop);
  }
  std::printf("[props-fonts-text hostile] %zu variants, %zu accepted\n", runs, accepted);
  EXPECT_GE(runs, 50000u);
}

// Long and deeply nested values stay linear and bounded (a few thousand items, not millions).
TEST(PropsFontsText, LongListsAreBounded) {
  std::string families;
  for (int i = 0; i < 2000; ++i) families += (i ? ", f" : "f") + std::to_string(i);
  EXPECT_FALSE(setGet("font-family", families).empty());
  std::string features;
  for (int i = 0; i < 2000; ++i) features += std::string(i ? ", \"" : "\"") + "k" + std::string(1, char('a' + i % 26)) + std::string(1, char('a' + (i / 26) % 26)) + std::string(1, char('a' + (i / 676) % 26)) + "\" " + std::to_string(i % 3);
  EXPECT_FALSE(setGet("font-feature-settings", features).empty());
  std::string shadows;
  for (int i = 0; i < 2000; ++i) shadows += std::string(i ? ", " : "") + "1px 2px 3px red";
  EXPECT_FALSE(setGet("text-shadow", shadows).empty());
  std::string nested = "calc(";
  for (int i = 0; i < 300; ++i) nested += "(";
  nested += "1px";
  for (int i = 0; i < 300; ++i) nested += ")";
  nested += ")";
  (void)setGet("font-size", nested);
  (void)setGet("letter-spacing", nested);
  Page page(String(u"<!DOCTYPE html><div id=a></div>"));
  page.setStyle("a", "font-family: " + families + "; text-shadow: " + shadows + "; font-feature-settings: " + features);
  EXPECT_EQ(styleOf(page, "a").fontFamilyList().entries.size(), 2000u);
  EXPECT_EQ(styleOf(page, "a").textShadow().shadows().size(), 2000u);
}

// getComputedStyle of the shorthands (CSSOM §9 serializes them from their longhands' computed values), as Chrome 156
// prints them for the probe page's #parent / #target.
TEST(PropsFontsText, ComputedShorthandsEqualChrome) {
  Page page(String::fromUtf8(readSource("tests/probes/props-fonts-text/probe.html")));
  EXPECT_EQ(page.value("parent", "font"), "italic 700 20px / 30px Georgia, serif");
  EXPECT_EQ(page.value("parent", "font-variant"), "normal");
  EXPECT_EQ(page.value("parent", "font-synthesis"), "weight style small-caps");
  EXPECT_EQ(page.value("parent", "text-wrap"), "wrap");
  EXPECT_EQ(page.value("parent", "white-space"), "normal");
  EXPECT_EQ(page.value("parent", "text-emphasis"), "none rgb(10, 20, 30)");
  EXPECT_EQ(page.value("parent", "-webkit-text-stroke"), "0px rgb(10, 20, 30)");
  EXPECT_EQ(page.value("parent", "text-box"), "normal");
  EXPECT_EQ(page.value("parent", "text-align"), "center");
  const std::pair<const char*, const char*> cases[] = {
      {"font: 12px serif", "12px serif"},
      {"font-variant: small-caps", "small-caps"},
      {"text-decoration: underline red", "underline rgb(255, 0, 0)"},
      {"font-weight: 400; font-size: 12px", "italic 12px / 30px Georgia, serif"},
      {"white-space: pre", "pre"},
      {"text-wrap: balance", "balance"},
      {"vertical-align: sub", "sub"},
      {"vertical-align: 5px", "5px"},
      {"text-box: trim-both cap alphabetic", "cap alphabetic"},
      {"text-emphasis: dot red", "dot rgb(255, 0, 0)"},
  };
  for (const auto& [decl, expected] : cases) {
    page.setStyle("target", decl);
    std::string d(decl);
    std::string property = d.substr(0, d.find(':'));
    if (property == "font-weight") property = "font";
    EXPECT_EQ(page.value("target", property), expected) << decl;
  }
}
