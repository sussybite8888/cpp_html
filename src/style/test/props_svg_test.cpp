// props-svg tests (WORKPLAN §7): the Chrome probe (tests/probes/props-svg, made by probe.js against Chrome 156)
// compares parse (CSS.supports), serialization (el.style) and computed value (getComputedStyle of an element in a
// display:none subtree) of every SVG presentation and geometry property; focused tests of the typed values (SVGPaint,
// dash arrays, paint-order, path data) and hostile-input sweeps.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/property_value_set.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/computed/computed_style_declaration.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "style/types/svg.h"

using namespace web;
using namespace web::style;

namespace {

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<StyleEngine> engine;
  explicit Page(const String& markup) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(markup.view(), url::URL::parse(std::string_view("about:blank")));
    doc->setURL(url::URL::parse(std::string_view("http://probe.test/")));
    engine = std::make_unique<StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
  }
  explicit Page(const char16_t* markup) : Page(String(markup)) {}
  ~Page() {
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element* el(const char* id) const { return doc->getElementById(AtomicString(id)); }
  void setStyle(const char* id, const std::string& css) {
    el(id)->setAttribute(dom::QualifiedName::attribute("style"), AtomicString(String::fromUtf8(css)));
    engine->recalcStyle();
  }
  std::string computed(const char* id, const std::string& property) const {
    RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*el(id), String());
    return d->getPropertyValue(String::fromUtf8(property)).toUtf8();
  }
  const ComputedStyle& style(const char* id) const { return *el(id)->computedStyle(); }
};

// el.style.setProperty(name, value); el.style.getPropertyValue(name).
std::string setGet(const std::string& name, const std::string& value) {
  String n = String::fromUtf8(name);
  css::PropertyId id = css::parsablePropertyId(n.view(), false);
  if (id == css::PropertyId::Invalid) return "";
  css::ParserContext ctx;
  auto set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
  AtomicString custom(n.view());
  set->setFromString(id, custom, String::fromUtf8(value).view(), false, ctx);
  return set->getPropertyValue(id).toUtf8();
}

bool supports(const std::string& name, const std::string& value) {
  return css::supportsDeclaration(String::fromUtf8(name).view(), String::fromUtf8(value).view());
}

std::vector<std::vector<std::string>> probeRows() {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/props-svg/chrome.json");
  if (!text) return rows;
  auto json = JsonValue::parse(*text);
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
    if (cells.size() == 5) rows.push_back(cells);
    start = end + 1;
  }
  return rows;
}

}  // namespace

// The probe: >= 98% exact string matches for each of parse, serialize and computed; every mismatch is listed.
TEST(SVGProbe, ChromeParseSerializeComputed) {
  auto rows = probeRows();
  ASSERT_GE(rows.size(), 900u);
  Page page(u"<!DOCTYPE html><div style='display:none'><div id=c></div></div>");
  size_t okParse = 0, okSer = 0, okComp = 0;
  std::vector<std::string> bad;
  for (const auto& r : rows) {
    const std::string sup = supports(r[0], r[1]) ? "true" : "false";
    const std::string ser = setGet(r[0], r[1]);
    std::string comp;
    if (!r[3].empty() || r[2] == "true") {
      page.setStyle("c", r[0] + ": " + r[1]);
      comp = page.computed("c", r[0]);
    }
    okParse += sup == r[2];
    okSer += ser == r[3];
    okComp += comp == r[4];
    if (sup != r[2]) bad.push_back("parse     " + r[0] + ": " + r[1] + "  chrome=" + r[2] + " ours=" + sup);
    if (ser != r[3]) bad.push_back("serialize " + r[0] + ": " + r[1] + "  chrome=\"" + r[3] + "\" ours=\"" + ser + "\"");
    if (comp != r[4]) bad.push_back("computed  " + r[0] + ": " + r[1] + "  chrome=\"" + r[4] + "\" ours=\"" + comp + "\"");
  }
  const double n = static_cast<double>(rows.size());
  std::printf("[svg probe] %zu rows: parse %zu (%.2f%%), serialize %zu (%.2f%%), computed %zu (%.2f%%)\n", rows.size(),
              okParse, 100.0 * okParse / n, okSer, 100.0 * okSer / n, okComp, 100.0 * okComp / n);
  for (const auto& b : bad) std::printf("  mismatch %s\n", b.c_str());
  // Floors measured on this tree. The only computed misses are `2ex` (the default font's ex height differs from
  // Chrome's by the fonts package: 14.5156px vs 14.3594px).
  EXPECT_GE(100.0 * okParse / n, 100.0);
  EXPECT_GE(100.0 * okSer / n, 100.0);
  EXPECT_GE(100.0 * okComp / n, 99.0);
}



namespace {
std::unique_ptr<Page> pageWith(const std::string& css) {
  return std::make_unique<Page>(String::fromUtf8("<!DOCTYPE html><div id=p style=\"" + css + "\"><div id=c></div></div>"));
}
}  // namespace

// SVG 2 §13.2 / Fill and Stroke 3 §3.1: <paint> keeps its URL and fallback; fill and stroke inherit, currentcolor is
// resolved against `color` at paint time.
TEST(SVGTypes, PaintValuesAndInheritance) {
  auto page = pageWith("fill: url(#g) red; stroke: currentcolor; color: blue");
  const ComputedStyle& p = page->style("p");
  EXPECT_TRUE(p.fill().type() == SVGPaint::Type::URIWithColor);
  EXPECT_EQ(p.fill().url().toUtf8(), "#g");
  EXPECT_TRUE(p.stroke().color().isCurrentColor());
  EXPECT_TRUE(p.stroke().type() == SVGPaint::Type::Color);
  const ComputedStyle& c = page->style("c");   // inherited properties
  EXPECT_TRUE(c.fill() == p.fill() && c.stroke() == p.stroke());
  EXPECT_EQ(page->computed("c", "stroke"), "rgb(0, 0, 255)");
  EXPECT_TRUE(pageWith("fill: context-stroke; stroke: url(#a) none")->style("p").fill().type() == SVGPaint::Type::ContextStroke);
  EXPECT_TRUE(pageWith("stroke: url(#a) none")->style("p").stroke().type() == SVGPaint::Type::URIWithNone);
  EXPECT_TRUE(pageWith("")->style("p").fill().color() == StyleColor::absolute(gfx::Color::black()));
  EXPECT_TRUE(pageWith("")->style("p").stroke().isNone());
}

// Properties that do not inherit (SVG 2 §11.x stop-color, Filter Effects flood/lighting, Masking mask-type, geometry).
TEST(SVGTypes, NonInheritedProperties) {
  auto page = pageWith("stop-color: red; flood-color: blue; flood-opacity: 0.5; mask-type: alpha; vector-effect: non-scaling-stroke; cx: 5px; r: 3");
  const ComputedStyle& c = page->style("c");
  EXPECT_TRUE(c.stopColor() == StyleColor::absolute(gfx::Color::black()));
  EXPECT_EQ(c.floodOpacity(), 1.0f);
  EXPECT_TRUE(c.maskType() == EMaskType::Luminance);
  EXPECT_TRUE(c.vectorEffect() == EVectorEffect::None);
  EXPECT_TRUE(c.cx() == Length::fixed(0) && c.r() == Length::fixed(0));
  const ComputedStyle& p = page->style("p");
  EXPECT_TRUE(p.maskType() == EMaskType::Alpha);
  EXPECT_TRUE(p.vectorEffect() == EVectorEffect::NonScalingStroke);
  EXPECT_TRUE(p.cx() == Length::fixed(5) && p.r() == Length::fixed(3));
  EXPECT_EQ(p.floodOpacity(), 0.5f);
  EXPECT_TRUE(page->style("c").lightingColor() == StyleColor::absolute(gfx::Color::white()));
}

// Fill and Stroke 3 §4: a negative length from a math function computes to 0; unitless numbers are px; percentages stay.
TEST(SVGTypes, StrokeLengthsAndDashArray) {
  auto page = pageWith("stroke-width: calc(-3px); stroke-dasharray: 4 calc(-1px) 10%, 2em; stroke-dashoffset: -2.5");
  const ComputedStyle& s = page->style("p");
  EXPECT_TRUE(s.strokeWidth() == Length::fixed(0));
  ASSERT_EQ(s.strokeDasharray().size(), 4u);
  EXPECT_TRUE(s.strokeDasharray()[0] == Length::fixed(4));
  EXPECT_TRUE(s.strokeDasharray()[1] == Length::fixed(0));
  EXPECT_TRUE(s.strokeDasharray()[2] == Length::percent(10));
  EXPECT_TRUE(s.strokeDasharray()[3] == Length::fixed(32));
  EXPECT_TRUE(s.strokeDashoffset() == Length::fixed(-2.5f));
  EXPECT_EQ(page->computed("p", "stroke-dasharray"), "4px, 0px, 10%, 32px");
  EXPECT_TRUE(pageWith("stroke-dasharray: none")->style("p").strokeDasharray().empty());
  EXPECT_TRUE(pageWith("stroke-dasharray: 1 -2")->style("p").strokeDasharray().empty());   // invalid: initial
  // inherit
  EXPECT_EQ(page->style("c").strokeDasharray().size(), 4u);
}

// SVG 2 §13.5: the layers painted first are the listed ones, the rest follow in fill, stroke, markers order.
TEST(SVGTypes, PaintOrder) {
  using L = PaintLayer;
  EXPECT_TRUE(pageWith("")->style("p").paintOrder().isNormal());
  PaintOrder a = pageWith("paint-order: markers")->style("p").paintOrder();
  EXPECT_TRUE(!a.isNormal() && a.layers()[0] == L::Markers && a.layers()[1] == L::Fill && a.layers()[2] == L::Stroke);
  PaintOrder b = pageWith("paint-order: stroke markers")->style("p").paintOrder();
  EXPECT_TRUE(b.layers()[0] == L::Stroke && b.layers()[1] == L::Markers && b.layers()[2] == L::Fill);
  PaintOrder c = pageWith("paint-order: fill stroke markers")->style("p").paintOrder();
  EXPECT_TRUE(!c.isNormal() && c.layers()[0] == L::Fill);
  EXPECT_EQ(pageWith("paint-order: stroke fill markers")->computed("p", "paint-order"), "stroke");
  EXPECT_TRUE(pageWith("paint-order: fill fill")->style("p").paintOrder().isNormal());
  EXPECT_TRUE(PaintOrder::fromListed({L::Stroke}) == pageWith("paint-order: stroke")->style("p").paintOrder());
}

// SVG 2 §9.3.9: relative commands become absolute from the current point; closepath returns to the subpath start.
TEST(SVGTypes, PathDataComputedForm) {
  EXPECT_EQ(absolutizePathText(String::fromUtf8("M 10 10 l 5 5 h 5 v -5 z m 1 1 L 0 0")).toUtf8(), "M 10 10 L 15 15 H 20 V 10 Z M 11 11 L 0 0");
  EXPECT_EQ(absolutizePathText(String::fromUtf8("m 1 2 c 1 1 2 2 3 3 a 5 5 0 1 1 10 0")).toUtf8(), "M 1 2 C 2 3 3 4 4 5 A 5 5 0 1 1 14 5");
  EXPECT_EQ(absolutizePathText(String::fromUtf8("M 0 0 q 1 1 2 2 t 3 3 s 1 1 2 2")).toUtf8(), "M 0 0 Q 1 1 2 2 T 5 5 S 6 6 7 7");
  EXPECT_EQ(absolutizePathText(String::fromUtf8("garbage")).toUtf8(), "");
  auto page = pageWith("d: path('M 0 0 h 10 v 10 h -10 z')");
  EXPECT_EQ(page->computed("p", "d"), "path(\"M 0 0 H 10 V 10 H 0 Z\")");
  gfx::Path path = page->style("p").d().toPath();
  EXPECT_TRUE(path.contains({5, 5}));
  EXPECT_TRUE(!path.contains({15, 5}));
  EXPECT_TRUE(pageWith("")->style("p").d().isNone());
  EXPECT_TRUE(page->style("c").d().isNone());   // d does not inherit
}

// Chrome 156: `d` rejects data with an error anywhere; implicit commands are written out.
TEST(SVGTypes, PathDataParsing) {
  EXPECT_EQ(setGet("d", "path('M 1 2 3 4 L 5 6 7 8')"), "path(\"M 1 2 L 3 4 L 5 6 L 7 8\")");
  EXPECT_EQ(setGet("d", "path('m1,2 3,4')"), "path(\"m 1 2 l 3 4\")");
  EXPECT_EQ(setGet("d", "path('M0 0a1 1 0 11 5 5')"), "path(\"M 0 0 a 1 1 0 1 1 5 5\")");
  EXPECT_EQ(setGet("d", "path('M 0 0 Z 1 1')"), "");
  EXPECT_EQ(setGet("d", "path('M 0x10 0')"), "");
  EXPECT_EQ(setGet("d", "path('M 0 0 inf')"), "");
  EXPECT_EQ(setGet("d", "path('M 1e999 0')"), "");
  EXPECT_EQ(setGet("d", "path('')"), "none");
  EXPECT_EQ(setGet("d", "path('M 0 0', evenodd)"), "");
}

// Style differences drive invalidation: paint-only for colors, layout for geometry (bounding boxes).
TEST(SVGTypes, StyleDifference) {
  auto a = pageWith("fill: red"), b = pageWith("fill: blue"), c = pageWith("stroke-width: 3"), d = pageWith("x: 3px");
  StyleDifference fill = a->style("p").diff(b->style("p"));
  EXPECT_TRUE(fill.paint && !fill.layout);
  StyleDifference width = pageWith("")->style("p").diff(c->style("p"));
  EXPECT_TRUE(width.layout);
  EXPECT_TRUE(pageWith("")->style("p").diff(d->style("p")).layout);
}

// Hostile input never crashes and never yields a value the typed fields cannot hold.
TEST(SVGTypes, HostileInputs) {
  const std::string path = "M 10 20 L 30 40 C 1 2 3 4 5 6 Q 1 2 3 4 A 5 5 0 1 0 9 9 H 3 V 4 S 1 2 3 4 T 5 6 Z m 1 2 l 3 4";
  for (size_t n = 0; n <= path.size(); ++n) {   // truncation sweep
    std::string v = "path('" + path.substr(0, n) + "')";
    setGet("d", v);
    supports("d", v);
  }
  std::string corrupt = path;
  for (size_t k = 0; k < corrupt.size(); ++k) {   // corruption sweep
    std::string t = corrupt;
    t[k] = "x.,-+e1 \n0Zz"[k % 12];
    setGet("d", "path('" + t + "')");
  }
  std::string big = "path('M 0 0" + std::string(20000, 'L') + "')";
  setGet("d", big);
  std::string many = "stroke-dasharray";
  std::string list;
  for (int i = 0; i < 12000; ++i) list += "1,";
  EXPECT_EQ(setGet(many, list + "1"), "");   // over the item budget
  auto page = pageWith("stroke-dasharray: 1e400px 1; stroke-width: calc(infinity * 1px); cx: calc(NaN * 1px)");
  const ComputedStyle& s = page->style("p");
  EXPECT_TRUE(s.strokeWidth().isFixed() && s.strokeWidth().value() > 3e7f);
  EXPECT_TRUE(s.cx() == Length::fixed(0));
  EXPECT_EQ(pageWith("fill: url()")->computed("p", "fill"), "url(\"\")");
}
