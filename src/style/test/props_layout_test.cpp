// props-layout tests (WORKPLAN §6): the layout property group against Chrome 156 (tests/probes/props-layout/chrome.json,
// made by tests/probes/props-layout/probe.js): parse acceptance (CSS.supports), specified-value serialization
// (style.getPropertyValue after setProperty) and computed value (getComputedStyle) per row; typed-value tests of the
// grid / flex / alignment / content / counter / quotes / anchor structures; and hostile-input sweeps.
#include <cstdio>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/css_style_sheet.h"
#include "css/parser/tokenizer.h"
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

using namespace web;
using namespace web::style;
using web::css::PropertyId;

namespace {

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<StyleEngine> engine;
  explicit Page(const String& markup) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(markup.view(), url::URL::parse(std::string_view("http://base.test/")));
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
  void update() { engine->recalcStyle(); }
  std::string computed(const char* id, const std::string& property, const char* pseudo = "") const {
    dom::Element* e = el(id);
    if (!e) return "<missing element>";
    return getComputedStyle(*e, String(pseudo))->getPropertyValue(String::fromUtf8(property)).toUtf8();
  }
  // Sets the style attribute to `property: value` and returns the computed value.
  std::string computedFor(const std::string& property, const std::string& value) {
    dom::Element* e = el("t");
    if (!e) return "<missing element>";
    e->setAttribute(dom::QualifiedName::attribute("style"), AtomicString(String::fromUtf8(property + ": " + value)));
    update();
    return computed("t", property);
  }
};

const char16_t* kPage = u"<!DOCTYPE html><html><body style='font-size:16px'><div id='wrap'><div id='t'></div></div></body></html>";

std::string setGet(const std::string& name, const std::string& value) {
  String n = String::fromUtf8(name);
  PropertyId id = css::parsablePropertyId(n.view(), false);
  if (id == PropertyId::Invalid) return "";
  css::ParserContext ctx;
  auto set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
  set->setFromString(id, AtomicString(n.view()), String::fromUtf8(value).view(), false, ctx);
  return set->getPropertyValue(id).toUtf8();
}

bool supports(const std::string& name, const std::string& value) {
  return css::supportsDeclaration(String::fromUtf8(name).view(), String::fromUtf8(value).view());
}

std::vector<std::vector<std::string>> probeRows(const std::string& file) {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/props-layout/" + file);
  if (!text) return rows;
  auto json = JsonValue::parse(*text);
  if (!json || !json->isString()) return rows;
  std::string all = json->asString();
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
    if (cells.size() == 5) {
      // The probe replaced the page's directory in computed values by %BASE%; the test page's base is http://base.test/.
      for (size_t at; (at = cells[4].find("%BASE%")) != std::string::npos;) cells[4].replace(at, 6, "http://base.test/");
      rows.push_back(cells);
    }
    start = end + 1;
  }
  return rows;
}

}  // namespace

TEST(PropsLayout, ChromeProbe) {
  auto rows = probeRows("chrome.json");
  ASSERT_GE(rows.size(), 2000u);
  Page page{String(kPage)};
  size_t parseOk = 0, serOk = 0, compOk = 0, compTotal = 0;
  for (const auto& row : rows) {
    const std::string &prop = row[0], &value = row[1];
    std::string sup = supports(prop, value) ? "true" : "false";
    std::string spec = setGet(prop, value);
    std::string comp;
    if (row[2] == "true") {
      if (prop == "content") {
        Page cp{String::fromUtf8("<!DOCTYPE html><style>#t::before{content:" + value + "}</style><div id='t'></div>")};
        comp = cp.computed("t", prop, "::before");
      } else {
        comp = page.computedFor(prop, value);
      }
      ++compTotal;
      compOk += comp == row[4];
    }
    parseOk += sup == row[2];
    serOk += spec == row[3];
    if (sup != row[2])
      std::printf("  parse mismatch: %s: %s -> supports %s (chrome %s)\n", prop.c_str(), value.c_str(), sup.c_str(),
                  row[2].c_str());
    else if (spec != row[3])
      std::printf("  serialize mismatch: %s: %s -> \"%s\" (chrome \"%s\")\n", prop.c_str(), value.c_str(), spec.c_str(),
                  row[3].c_str());
    if (row[2] == "true" && comp != row[4])
      std::printf("  computed mismatch: %s: %s -> \"%s\" (chrome \"%s\")\n", prop.c_str(), value.c_str(), comp.c_str(),
                  row[4].c_str());
  }
  double pParse = 100.0 * double(parseOk) / double(rows.size());
  double pSer = 100.0 * double(serOk) / double(rows.size());
  double pComp = 100.0 * double(compOk) / double(compTotal);
  std::printf("  props-layout probe: parse %zu/%zu (%.2f%%), serialize %zu/%zu (%.2f%%), computed %zu/%zu (%.2f%%)\n",
              parseOk, rows.size(), pParse, serOk, rows.size(), pSer, compOk, compTotal, pComp);
  EXPECT_GE(pParse, 98.0);
  EXPECT_GE(pSer, 98.0);
  EXPECT_GE(pComp, 98.0);
}
