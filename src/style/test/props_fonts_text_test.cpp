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
  Tally parse, serialize, computed, keysize, quirks, inherit, math;
  Page quirksPage(String(u"<html><body><div id=\"m\"><div id=\"t\"></div></div></body></html>"));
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
  EXPECT_GE(parse.pct(), 98.0);
  EXPECT_GE(serialize.pct(), 98.0);
  EXPECT_GE(computed.pct(), 98.0);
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
