// CSSOM tests: the Chrome round-trip probe (tests/probes/css-cssom-conditional/cssom.js replayed on
// CSSStyleSheet), serializeNumber vectors, insertRule/deleteRule hierarchy checks, the rule mutation APIs
// (selectorText, keyText, MediaList), CSSStyleDeclaration and untrusted-input sweeps.
#include <cstdio>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "base/promise.h"
#include "dom/document.h"
#include "dom/element.h"
#include "css/om/css_style_sheet.h"
#include "css/om/serialize.h"
#include "framework/test.h"

using namespace web;
using namespace web::css;

namespace {

std::string u8(const String& s) { return s.toUtf8(); }
String s16(const std::string& s) { return String::fromUtf8(s); }

RefPtr<CSSStyleSheet> parseSheet(const std::string& text, ParserMode mode = ParserMode::Standards) {
  ParserContext ctx;
  ctx.mode = mode;
  return CSSStyleSheet::createDetached(s16(text).view(), ctx);
}

// The rule at `path` below `sheet` (path [] -> null: the sheet itself).
CSSRule* ruleAt(CSSStyleSheet& sheet, const JsonValue& path, bool& ok) {
  CSSRule* node = nullptr;
  ok = true;
  for (size_t d = 0; d < path.size(); ++d) {
    size_t i = static_cast<size_t>(path[d].asNumber());
    const std::vector<RefPtr<CSSRule>>* list = nullptr;
    if (!node) list = &sheet.rules();
    else if (node->type() == CSSRule::Type::Keyframes) list = &static_cast<CSSKeyframesRule*>(node)->keyframes();
    else if (auto* g = dynamic_cast<CSSGroupingRule*>(node)) list = &g->childRules();
    if (!list || i >= list->size()) { ok = false; return nullptr; }
    node = (*list)[i].get();
  }
  return node;
}

CSSStyleDeclaration* styleOf(CSSRule* r) {
  if (!r) return nullptr;
  if (auto* s = dynamic_cast<CSSStyleRule*>(r)) return s->style();
  if (auto* s = dynamic_cast<CSSDeclarationsRule*>(r)) return s->style();
  if (auto* s = dynamic_cast<CSSPageRule*>(r)) return s->style();
  if (auto* s = dynamic_cast<CSSFontFaceRule*>(r)) return s->style();
  return nullptr;
}

MediaList* mediaOf(CSSStyleSheet& sheet, CSSRule* r) {
  if (!r) return sheet.media();
  if (auto* m = dynamic_cast<CSSMediaRule*>(r)) return m->media();
  if (auto* m = dynamic_cast<CSSImportRule*>(r)) return m->media();
  return nullptr;
}

std::string errName(const ExceptionState& es) {
  if (es.kind() == ExceptionState::Kind::TypeError) return "ERR TypeError";
  return std::string("ERR ") + domExceptionName(es.code());
}

// One probe op; returns what the probe records (the value or "ERR <name>").
std::string runOp(CSSStyleSheet& sheet, const JsonValue& op) {
  bool ok = true;
  CSSRule* node = ruleAt(sheet, op[1], ok);
  if (!ok) return "ERR TypeError";
  const std::string& kind = op[0].asString();
  ExceptionState es;
  auto done = [&](const std::string& v) { return es.hadException() ? errName(es) : v; };
  // JS ToUint32-style conversion of the index argument (the probe passes numbers).
  auto index = [&](size_t i, unsigned fallback, bool& bad) {
    if (op.size() <= i) return fallback;
    double d = op[i].asNumber();
    if (d < 0 || d >= 4294967296.0) { bad = true; return 0u; }
    return static_cast<unsigned>(d);
  };
  if (kind == "ins") {
    bool bad = false;
    unsigned idx = index(3, 0, bad);
    if (bad) { es.throwTypeError("index"); return "ERR IndexSizeError"; }   // WebIDL unsigned long wraps; Chrome: IndexSizeError
    unsigned r = 0;
    if (!node) r = sheet.insertRule(s16(op[2].asString()), idx, es);
    else if (auto* g = dynamic_cast<CSSGroupingRule*>(node)) r = g->insertRule(s16(op[2].asString()), idx, es);
    else return "ERR TypeError";
    return done(std::to_string(r));
  }
  if (kind == "del") {
    unsigned idx = static_cast<unsigned>(op[2].asNumber());
    if (!node) sheet.deleteRule(idx, es);
    else if (auto* g = dynamic_cast<CSSGroupingRule*>(node)) g->deleteRule(idx, es);
    else return "ERR TypeError";
    return done("ok");
  }
  if (kind == "sel") {
    if (auto* s = dynamic_cast<CSSStyleRule*>(node)) { s->setSelectorText(s16(op[2].asString())); return u8(s->selectorText()); }
    if (auto* p = dynamic_cast<CSSPageRule*>(node)) { p->setSelectorText(s16(op[2].asString())); return u8(p->selectorText()); }
    return "ERR TypeError";
  }
  if (kind == "key") {
    auto* k = dynamic_cast<CSSKeyframeRule*>(node);
    if (!k) return "ERR TypeError";
    k->setKeyText(s16(op[2].asString()), es);
    return done(u8(k->keyText()));
  }
  if (kind == "mt" || kind == "am" || kind == "dm") {
    MediaList* m = mediaOf(sheet, node);
    if (!m) return "ERR TypeError";
    String arg = s16(op[2].asString());
    if (kind == "mt") m->setMediaText(arg);
    else if (kind == "am") m->appendMedium(arg);
    else m->deleteMedium(arg, es);
    return done(u8(m->mediaText()));
  }
  if (kind == "prop" || kind == "rm" || kind == "ct") {
    CSSStyleDeclaration* d = styleOf(node);
    if (!d) return "ERR TypeError";
    if (kind == "prop") {
      d->setProperty(s16(op[2].asString()), s16(op[3].asString()), op.size() > 4 ? s16(op[4].asString()) : String(), es);
      return done(u8(d->cssText()));
    }
    if (kind == "rm") { String old = d->removeProperty(s16(op[2].asString()), es); return done(u8(old)); }
    d->setCssText(s16(op[2].asString()), es);
    return done(u8(d->cssText()));
  }
  if (kind == "kfa" || kind == "kfd" || kind == "nm") {
    auto* k = dynamic_cast<CSSKeyframesRule*>(node);
    if (!k) return "ERR TypeError";
    if (kind == "kfa") k->appendRule(s16(op[2].asString()));
    else if (kind == "kfd") k->deleteRule(s16(op[2].asString()));
    else { k->setName(AtomicString(s16(op[2].asString()))); return u8(k->name().string()); }
    return "ok";
  }
  return "?";
}

std::string sheetText(const CSSStyleSheet& sheet) {
  std::string out;
  for (size_t i = 0; i < sheet.rules().size(); ++i) {
    if (i) out += "\n";
    out += u8(sheet.rules()[i]->cssText());
  }
  return out;
}

std::vector<JsonValue> probeLines(const std::string& file) {
  std::vector<JsonValue> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/css-cssom-conditional/" + file);
  if (!text) return rows;
  auto json = JsonValue::parse(*text);
  if (!json || !json->isString()) return rows;
  const std::string& all = json->asString();
  size_t start = 0;
  while (start < all.size()) {
    size_t end = all.find('\n', start);
    if (end == std::string::npos) end = all.size();
    if (auto row = JsonValue::parse(std::string_view(all).substr(start, end - start))) rows.push_back(std::move(*row));
    start = end + 1;
  }
  return rows;
}

}  // namespace

TEST(CSSOM, ChromeRoundTripProbe) {
  auto rows = probeLines("cssom.chrome.json");
  ASSERT_GE(rows.size(), 150u);
  size_t exact = 0;
  for (const JsonValue& row : rows) {
    RefPtr<CSSStyleSheet> sheet = parseSheet(row[0].asString());
    std::vector<std::string> outcomes;
    for (size_t i = 0; i < row[1].size(); ++i) outcomes.push_back(runOp(*sheet, row[1][i]));
    std::string text = sheetText(*sheet);
    bool same = text == row[3].asString() && outcomes.size() == row[2].size();
    for (size_t i = 0; same && i < outcomes.size(); ++i) same = outcomes[i] == row[2][i].asString();
    if (same) {
      ++exact;
      continue;
    }
    std::string ops = row[1].serialize();
    std::string chromeOutcomes = row[2].serialize();
    std::printf("  mismatch: setup=%s ops=%s\n    chrome: %s | %s\n    ours:   [", row[0].asString().c_str(), ops.c_str(),
                chromeOutcomes.c_str(), row[3].serialize().c_str());
    for (const std::string& o : outcomes) std::printf("\"%s\",", o.c_str());
    std::printf("] | %s\n", JsonValue(text).serialize().c_str());
  }
  double pct = 100.0 * double(exact) / double(rows.size());
  std::printf("  css-cssom round trip: %zu/%zu exact (%.2f%%)\n", exact, rows.size(), pct);
  EXPECT_GE(pct, 98.0);
}

TEST(CSSOM, ChromeNumberVectors) {
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/css-cssom-conditional/numbers.chrome.json");
  ASSERT_TRUE(text.has_value());
  auto json = JsonValue::parse(*text);
  ASSERT_TRUE(json && json->isString());
  const std::string& all = json->asString();
  size_t start = 0, total = 0, exact = 0;
  while (start < all.size()) {
    size_t end = all.find('\n', start);
    if (end == std::string::npos) end = all.size();
    std::string line = all.substr(start, end - start);
    start = end + 1;
    size_t tab = line.find('\t');
    if (tab == std::string::npos) continue;
    std::string in = line.substr(0, tab), want = line.substr(tab + 1);
    std::string suffix = "px";
    if (in.rfind("flex-grow ", 0) == 0) { in = in.substr(10); suffix = ""; }
    String n = serializeNumber(std::strtod(in.c_str(), nullptr));
    ++total;
    if (u8(n) + suffix == want) ++exact;
    else std::printf("  number mismatch: %s -> %s (chrome %s)\n", in.c_str(), u8(n).c_str(), want.c_str());
  }
  ASSERT_GE(total, 40u);
  EXPECT_EQ(exact, total);
}

// ---- sheets, rule accessors and the declaration API --------------------------------------------------------------

namespace {

RefPtr<dom::Element> makeElement(dom::Document& doc, const char* tag) {
  IgnoredExceptionState es;
  return doc.createElement(AtomicString(tag), es);
}

CSSRule* rule(CSSStyleSheet& s, size_t i) { return s.rules().at(i).get(); }

template <class T>
T& as(CSSRule* r) {
  T* t = dynamic_cast<T*>(r);
  if (!t) std::abort();
  return *t;
}

String text(const char* s) { return String::fromUtf8(s); }

}  // namespace

TEST(CSSOM, SheetOwnershipAndCrossOrigin) {
  RefPtr<dom::Document> doc = dom::Document::createHTML();
  RefPtr<dom::Element> style = makeElement(*doc, "style");
  ParserContext ctx;
  RefPtr<CSSStyleSheet> inlineSheet = CSSStyleSheet::createInline(*style, text("a { color: red }").view(), ctx);
  EXPECT_TRUE(inlineSheet->ownerNode() == style.get());
  EXPECT_TRUE(inlineSheet->href().isNull());
  ExceptionState es;
  ASSERT_TRUE(inlineSheet->cssRules(es) != nullptr);
  EXPECT_EQ(inlineSheet->cssRules(es)->length(), 1u);
  EXPECT_TRUE(inlineSheet->cssRules(es)->item(0) == rule(*inlineSheet, 0));
  EXPECT_TRUE(inlineSheet->cssRules(es)->item(1) == nullptr);
  inlineSheet->setOwnerNode(nullptr);   // the owner element was removed
  EXPECT_TRUE(inlineSheet->ownerNode() == nullptr);

  // A sheet that is not origin-clean hides its rules and refuses mutation (CSSOM §6.1: SecurityError).
  url::URL u = url::URL::parse(std::string_view("https://example.test/a.css"));
  RefPtr<CSSStyleSheet> cross = CSSStyleSheet::createLinked(*style, u, text("a { color: red }").view(), ctx, false);
  ExceptionState es2, es3, es4;
  EXPECT_TRUE(cross->cssRules(es2) == nullptr);
  EXPECT_TRUE(es2.hadException());
  EXPECT_EQ(es2.code(), DOMExceptionCode::SecurityError);
  cross->insertRule(text("b {}"), 0, es3);
  EXPECT_EQ(es3.code(), DOMExceptionCode::SecurityError);
  cross->deleteRule(0, es4);
  EXPECT_EQ(es4.code(), DOMExceptionCode::SecurityError);
  EXPECT_EQ(u8(cross->href()), std::string("https://example.test/a.css"));
}

TEST(CSSOM, ConstructedSheetsAndAdoption) {
  RefPtr<dom::Document> doc = dom::Document::createHTML();
  RefPtr<CSSStyleSheet> sheet = CSSStyleSheet::createConstructed(*doc, String(), text("screen and (min-width: 10px)"), false);
  EXPECT_TRUE(sheet->isConstructed());
  EXPECT_EQ(u8(sheet->media()->mediaText()), std::string("screen and (min-width: 10px)"));
  ExceptionState es;
  sheet->replaceSync(text("@import url(x.css); a { color: red } @namespace n url(u);"), es);
  EXPECT_FALSE(es.hadException());
  ASSERT_EQ(sheet->rules().size(), 1u);   // @import is ignored in a constructed sheet (CSSOM §6.1.2); @namespace is too late
  EXPECT_EQ(rule(*sheet, 0)->type(), CSSRule::Type::Style);
  uint64_t v = sheet->version();
  sheet->replaceSync(text("b {}"), es);
  EXPECT_GT(sheet->version(), v);
  ASSERT_EQ(sheet->rules().size(), 1u);
  ExceptionState imp;
  sheet->insertRule(text("@import url(y.css);"), 0, imp);
  EXPECT_EQ(imp.code(), DOMExceptionCode::SyntaxError);   // "Can't insert @import rules into a constructed stylesheet"
  RefPtr<Promise> p = sheet->replace(text("c {}"));
  EXPECT_EQ(p->state(), Promise::State::Fulfilled);
  EXPECT_EQ(u8(rule(*sheet, 0)->cssText()), std::string("c { }"));
  sheet->setDisabled(true);
  EXPECT_TRUE(sheet->disabled());

  // replace()/replaceSync() exist only on constructed sheets (NotAllowedError).
  RefPtr<CSSStyleSheet> detached = CSSStyleSheet::createDetached(text("a {}").view(), ParserContext());
  ExceptionState not1;
  detached->replaceSync(text("b {}"), not1);
  EXPECT_EQ(not1.code(), DOMExceptionCode::NotAllowedError);
  EXPECT_EQ(detached->replace(text("b {}"))->state(), Promise::State::Rejected);

  // Adopted style sheets must all be constructed in the adopting scope's document.
  RefPtr<dom::Document> other = dom::Document::createHTML();
  AdoptedStyleSheets adopted;
  ExceptionState ok, bad;
  adopted.setSheets({sheet}, *doc, ok);
  EXPECT_FALSE(ok.hadException());
  EXPECT_EQ(adopted.sheets().size(), 1u);
  adopted.setSheets({sheet}, *other, bad);
  EXPECT_EQ(bad.code(), DOMExceptionCode::NotAllowedError);
  ExceptionState bad2;
  adopted.setSheets({detached}, *doc, bad2);
  EXPECT_EQ(bad2.code(), DOMExceptionCode::NotAllowedError);
}

TEST(CSSOM, RuleAccessors) {
  auto s = parseSheet(
      "@charset \"utf-8\"; @import url(a.css) layer(x.y) supports(display:grid) screen;"
      "@namespace svg url(http://www.w3.org/2000/svg);"
      "@layer a, b.c; @layer { p { color: red } } @scope (.a) to (.b) { i { color: red } }"
      "@container card (min-width: 400px) { p { color: red } }"
      "@keyframes k { from { top: 0 } 50% { top: 5px } to { top: 10px } }"
      "@property --p { syntax: '<length>'; inherits: true; initial-value: 4px }"
      "@view-transition { navigation: auto; types: one two }"
      "@page wide:left { margin: 1in; @top-center { content: 'x' } }"
      "@function --f(--a <length>: 1px, --b) returns <number> { --c: 2; result: var(--c) }"
      "p { color: red; & b { width: 1px } height: 2px }");
  ASSERT_EQ(s->rules().size(), 12u);
  auto& imp = as<CSSImportRule>(rule(*s, 0));
  EXPECT_EQ(u8(imp.href()), std::string("a.css"));
  ASSERT_TRUE(imp.layerName().has_value());
  EXPECT_EQ(u8(imp.layerName()->string()), std::string("x.y"));
  EXPECT_EQ(u8(imp.supportsText()), std::string("display:grid"));
  EXPECT_EQ(u8(imp.media()->mediaText()), std::string("screen"));
  EXPECT_TRUE(imp.styleSheet() == nullptr);
  EXPECT_EQ(s->pendingImports().size(), 1u);
  auto& ns = as<CSSNamespaceRule>(rule(*s, 1));
  EXPECT_EQ(u8(ns.prefix().string()), std::string("svg"));
  EXPECT_EQ(u8(ns.namespaceURI().string()), std::string("http://www.w3.org/2000/svg"));
  auto& stmt = as<CSSLayerStatementRule>(rule(*s, 2));
  ASSERT_EQ(stmt.nameList().size(), 2u);
  EXPECT_EQ(u8(stmt.nameList()[1].string()), std::string("b.c"));
  EXPECT_EQ(u8(as<CSSLayerBlockRule>(rule(*s, 3)).name().string()), std::string(""));
  auto& scope = as<CSSScopeRule>(rule(*s, 4));
  ASSERT_TRUE(scope.start() && scope.end());
  EXPECT_EQ(u8(scope.start()->serialize()), std::string(".a"));
  EXPECT_EQ(u8(scope.end()->serialize()), std::string(".b"));
  auto& container = as<CSSContainerRule>(rule(*s, 5));
  EXPECT_EQ(u8(container.containerName()), std::string("card"));
  EXPECT_EQ(u8(container.containerQuery()), std::string("(min-width: 400px)"));
  auto& kf = as<CSSKeyframesRule>(rule(*s, 6));
  EXPECT_EQ(u8(kf.name().string()), std::string("k"));
  ASSERT_EQ(kf.keyframes().size(), 3u);
  ASSERT_TRUE(kf.findRule(text("50%")) != nullptr);
  EXPECT_EQ(u8(kf.findRule(text("TO"))->keyText()), std::string("100%"));
  EXPECT_TRUE(kf.findRule(text("51%")) == nullptr);
  kf.appendRule(text("75% { top: 7px }"));
  kf.appendRule(text("garbage"));   // appendRule ignores what does not parse
  EXPECT_EQ(kf.keyframes().size(), 4u);
  kf.deleteRule(text("from"));
  kf.deleteRule(text("not there"));
  EXPECT_EQ(kf.keyframes().size(), 3u);
  auto& prop = as<CSSPropertyRule>(rule(*s, 7));
  EXPECT_EQ(u8(prop.name().string()), std::string("--p"));
  EXPECT_EQ(u8(prop.syntax()), std::string("<length>"));
  EXPECT_TRUE(prop.inherits());
  EXPECT_EQ(u8(prop.initialValue()), std::string("4px"));
  auto& vt = as<CSSViewTransitionRule>(rule(*s, 8));
  EXPECT_EQ(u8(vt.navigation()), std::string("auto"));
  ASSERT_EQ(vt.types().size(), 2u);
  EXPECT_EQ(u8(vt.types()[1]), std::string("two"));
  auto& page = as<CSSPageRule>(rule(*s, 9));
  EXPECT_EQ(u8(page.selectorText()), std::string("wide:left"));
  ASSERT_EQ(page.childRules().size(), 1u);
  EXPECT_EQ(u8(as<CSSMarginRule>(page.childRules()[0].get()).name().string()), std::string("top-center"));
  EXPECT_EQ(rule(*s, 10)->type(), CSSRule::Type::Function);
  EXPECT_EQ(rule(*s, 11)->type(), CSSRule::Type::Style);
}

TEST(CSSOM, FunctionRuleAndNestedDeclarations) {
  auto s = parseSheet(
      "@function --f(--a <length>: 1px, --b) returns <number> { --c: 2; result: var(--c); @media print { result: 3 } }"
      "p { color: red; & b { width: 1px } height: 2px; top: 1px }");
  ASSERT_EQ(s->rules().size(), 2u);
  auto& fn = as<CSSFunctionRule>(rule(*s, 0));
  EXPECT_EQ(u8(fn.name().string()), std::string("--f"));
  ASSERT_EQ(fn.parameters().size(), 2u);
  EXPECT_EQ(u8(fn.parameters()[0].name.string()), std::string("--a"));
  EXPECT_EQ(u8(fn.parameters()[0].syntax), std::string("<length>"));
  EXPECT_EQ(u8(fn.parameters()[0].defaultValue), std::string("1px"));
  EXPECT_EQ(u8(fn.parameters()[1].syntax), std::string("*"));
  EXPECT_TRUE(fn.parameters()[1].defaultValue.isNull());
  EXPECT_EQ(u8(fn.returnType()), std::string("<number>"));
  ASSERT_EQ(fn.childRules().size(), 2u);
  auto& decls = as<CSSFunctionDeclarations>(fn.childRules()[0].get());
  EXPECT_EQ(u8(decls.result()), std::string("var(--c)"));
  EXPECT_TRUE(decls.properties().findCustom(AtomicString("--c")) != nullptr);
  auto& media = as<CSSMediaRule>(fn.childRules()[1].get());   // conditional rules nest in the body
  ASSERT_EQ(media.childRules().size(), 1u);
  EXPECT_EQ(u8(as<CSSFunctionDeclarations>(media.childRules()[0].get()).result()), std::string("3"));

  auto& style = as<CSSStyleRule>(rule(*s, 1));
  EXPECT_EQ(style.properties().size(), 1u);   // `color` precedes the nested rule
  ASSERT_EQ(style.childRules().size(), 2u);   // `& b` then the CSSNestedDeclarations for height + top
  EXPECT_EQ(style.childRules()[1]->type(), CSSRule::Type::NestedDeclarations);
  EXPECT_EQ(u8(style.childRules()[1]->cssText()), std::string("height: 2px; top: 1px;"));
}

TEST(CSSOM, RuleMutationBumpsVersions) {
  auto s = parseSheet("@media screen { a { color: red } } b { color: blue }");
  uint64_t v0 = s->version();
  ExceptionState es;
  auto& media = as<CSSMediaRule>(rule(*s, 0));
  media.insertRule(text("c { top: 1px }"), 1, es);
  EXPECT_GT(s->version(), v0);
  uint64_t v1 = s->version();
  as<CSSStyleRule>(rule(*s, 1)).style()->setProperty(text("width"), text("5px"), String(), es);
  EXPECT_GT(s->version(), v1);
  uint64_t v2 = s->version();
  as<CSSStyleRule>(rule(*s, 1)).setSelectorText(text("bogus,,"));   // invalid: unchanged, no bump
  EXPECT_EQ(s->version(), v2);
  EXPECT_EQ(u8(as<CSSStyleRule>(rule(*s, 1)).selectorText()), std::string("b"));
  media.media()->appendMedium(text("print"));
  EXPECT_GT(s->version(), v2);
  EXPECT_EQ(u8(media.conditionText()), std::string("screen, print"));
  // Rules know their parents; a removed rule is detached (CSSOM: parentStyleSheet becomes null).
  CSSRule* inner = media.childRules()[0].get();
  EXPECT_TRUE(inner->parentRule() == &media);
  EXPECT_TRUE(inner->parentStyleSheet() == s.get());
  RefPtr<CSSRule> keep = media.childRules()[0];
  media.deleteRule(0, es);
  EXPECT_TRUE(keep->parentRule() == nullptr);
  EXPECT_TRUE(keep->parentStyleSheet() == nullptr);
}

TEST(CSSOM, StyleDeclarationApi) {
  auto s = parseSheet("a { color: red; margin: 1px 2px; --x: 1 }");
  CSSStyleDeclaration* d = as<CSSStyleRule>(rule(*s, 0)).style();
  ExceptionState es;
  EXPECT_EQ(d->length(), 6u);   // color + four margin longhands + --x
  EXPECT_EQ(u8(d->item(0)), std::string("color"));
  EXPECT_EQ(u8(d->item(99)), std::string(""));
  EXPECT_EQ(u8(d->getPropertyValue(text("margin"))), std::string("1px 2px"));
  EXPECT_EQ(u8(d->getPropertyValue(text("MARGIN-TOP"))), std::string("1px"));
  EXPECT_EQ(u8(d->getPropertyValue(text("--x"))), std::string("1"));
  EXPECT_EQ(u8(d->getPropertyValue(text("--X"))), std::string(""));   // custom property names are case-sensitive
  EXPECT_EQ(u8(d->getPropertyValue(text("bogus"))), std::string(""));
  d->setProperty(text("color"), text("blue"), text("important"), es);
  EXPECT_EQ(u8(d->getPropertyPriority(text("color"))), std::string("important"));
  d->setProperty(text("color"), text("green"), text("bogus"), es);   // invalid priority: ignored
  EXPECT_EQ(u8(d->getPropertyValue(text("color"))), std::string("blue"));
  d->setProperty(text("color"), text("not-a-color"), String(), es);   // invalid value: unchanged
  EXPECT_EQ(u8(d->getPropertyValue(text("color"))), std::string("blue"));
  d->setProperty(text("margin"), text("0"), String(), es);
  EXPECT_EQ(u8(d->getPropertyValue(text("margin-left"))), std::string("0px"));
  d->setProperty(text("margin"), String(), String(), es);   // an empty value removes the property
  EXPECT_EQ(u8(d->getPropertyValue(text("margin"))), std::string(""));
  EXPECT_EQ(u8(d->removeProperty(text("--x"), es)), std::string("1"));
  EXPECT_EQ(u8(d->removeProperty(text("--x"), es)), std::string(""));
  d->setCssFloat(text("left"), es);
  EXPECT_EQ(u8(d->cssFloat()), std::string("left"));
  d->setCssText(text("top: 3px; bogus: 1; width: 4px !important"), es);
  EXPECT_EQ(u8(d->cssText()), std::string("top: 3px; width: 4px !important;"));
  EXPECT_TRUE(d->parentRule() == rule(*s, 0));
  EXPECT_EQ(u8(rule(*s, 0)->cssText()), std::string("a { top: 3px; width: 4px !important; }"));
  d->setCssText(String(), es);
  EXPECT_EQ(d->length(), 0u);
}

TEST(CSSOM, MediaListApi) {
  auto s = parseSheet("@media screen and (min-width: 1px), print { a {} }");
  MediaList* ml = as<CSSMediaRule>(rule(*s, 0)).media();
  EXPECT_EQ(ml->length(), 2u);
  EXPECT_EQ(u8(ml->item(0)), std::string("screen and (min-width: 1px)"));
  EXPECT_EQ(u8(ml->item(1)), std::string("print"));
  EXPECT_TRUE(ml->item(2).isNull());
  ml->setMediaText(text("tv, (color)"));
  EXPECT_EQ(u8(ml->mediaText()), std::string("tv, (color)"));
  ml->appendMedium(text("TV"));   // already present (by serialization): nothing happens
  EXPECT_EQ(ml->length(), 2u);
  ml->appendMedium(text("tv, print"));   // not a single medium: ignored
  EXPECT_EQ(ml->length(), 2u);
  ExceptionState es;
  ml->deleteMedium(text("(color)"), es);
  EXPECT_FALSE(es.hadException());
  ml->deleteMedium(text("print"), es);
  EXPECT_EQ(es.code(), DOMExceptionCode::NotFoundError);
  ml->setMediaText(String());
  EXPECT_EQ(ml->length(), 0u);
  EXPECT_EQ(u8(as<CSSMediaRule>(rule(*s, 0)).cssText()), std::string("@media  {\n  a { }\n}"));
  // A MediaList whose owner died reads as empty and ignores writes.
  RefPtr<MediaList> orphan;
  {
    auto t = parseSheet("@media print { a {} }");
    orphan = as<CSSMediaRule>(rule(*t, 0)).media();
  }
  EXPECT_EQ(orphan->length(), 0u);
  orphan->appendMedium(text("screen"));
  EXPECT_EQ(orphan->length(), 0u);
}

TEST(CSSOM, InsertDeleteRuleErrors) {
  auto s = parseSheet("@import url(a.css); @namespace n url(u); a { color: red } @media print { b {} }");
  ExceptionState e1, e2, e3, e4, e5, e6;
  s->insertRule(text("c {}"), 0, e1);   // a style rule may not precede @import/@namespace
  EXPECT_EQ(e1.code(), DOMExceptionCode::HierarchyRequestError);
  s->insertRule(text("c {}"), 99, e2);
  EXPECT_EQ(e2.code(), DOMExceptionCode::IndexSizeError);
  s->insertRule(text("@namespace m url(v);"), 4, e3);   // other rules exist after the namespace block
  EXPECT_EQ(e3.code(), DOMExceptionCode::InvalidStateError);
  s->deleteRule(1, e4);   // deleting @namespace while style rules exist
  EXPECT_EQ(e4.code(), DOMExceptionCode::InvalidStateError);
  s->deleteRule(42, e5);
  EXPECT_EQ(e5.code(), DOMExceptionCode::IndexSizeError);
  s->insertRule(text("@media print { x {} } trailing"), 2, e6);
  EXPECT_EQ(e6.code(), DOMExceptionCode::SyntaxError);
  ExceptionState ok;
  EXPECT_EQ(s->insertRule(text("  /* c */ d { top: 1px } "), 2, ok), 2u);
  EXPECT_FALSE(ok.hadException());
  EXPECT_EQ(u8(rule(*s, 2)->cssText()), std::string("d { top: 1px; }"));
  // insertRule into a nested style rule: only nested-capable rules, never @import / declarations.
  auto& style = as<CSSStyleRule>(rule(*s, 3));
  ExceptionState n1, n2, n3, n4;
  EXPECT_EQ(style.insertRule(text("& em { top: 2px }"), 0, n1), 0u);
  style.insertRule(text("@import url(z.css);"), 0, n2);
  EXPECT_EQ(n2.code(), DOMExceptionCode::HierarchyRequestError);
  // Declarations become a CSSNestedDeclarations rule; text that is neither a rule nor a declaration is a SyntaxError.
  EXPECT_EQ(style.insertRule(text("top: 3px"), 1, n3), 1u);
  EXPECT_FALSE(n3.hadException());
  style.insertRule(text("bogus: 3px"), 0, n4);
  EXPECT_EQ(n4.code(), DOMExceptionCode::SyntaxError);
  EXPECT_EQ(u8(style.cssText()), std::string("a {\n  color: red;\n  & em { top: 2px; }\n  top: 3px;\n}"));
}

TEST(CSSOM, DescriptorsAreValidatedAndNormalized) {
  auto s = parseSheet(
      "@font-face { font-family: 'My Font'; src: local(Foo), url(a.woff2) format(woff2) tech(variations); unicode-range: u+4??, U+0025-00ff;"
      " font-weight: 200 900; font-style: oblique 0.05turn; font-stretch: 75% 125%; font-display: swap; size-adjust: 110%; bogus: 1;"
      " ascent-override: 10px; font-feature-settings: 'liga' on, 'kern' 0 }"
      "@counter-style c { symbols: a b 'c'; system: fixed 3; range: infinite 5; pad: 2 '0'; suffix: ') ' }"
      "@counter-style decimal { system: cyclic } @counter-style bad { range: 5 1; system: bogus }"
      "@font-palette-values --p { override-colors: 1 red, 0 #00f; base-palette: dark; font-family: A, B }");
  ASSERT_EQ(s->rules().size(), 4u);   // @counter-style decimal is dropped
  EXPECT_EQ(u8(rule(*s, 0)->cssText()),
            std::string("@font-face { font-family: \"My Font\"; src: local(\"Foo\"), url(\"a.woff2\") format(\"woff2\") tech(variations); "
                        "unicode-range: U+400-4FF, U+25-FF; font-weight: 200 900; font-style: oblique 0.05turn; font-stretch: 75% 125%; "
                        "font-display: swap; size-adjust: 110%; font-feature-settings: \"liga\", \"kern\" 0; }"));
  EXPECT_EQ(u8(rule(*s, 1)->cssText()),
            std::string("@counter-style c { system: fixed 3; symbols: a b \"c\"; suffix: \") \"; pad: 2 \"0\"; range: infinite 5; }"));
  EXPECT_EQ(u8(rule(*s, 2)->cssText()), std::string("@counter-style bad { }"));
  EXPECT_EQ(u8(rule(*s, 3)->cssText()),
            std::string("@font-palette-values --p { font-family: A, B; base-palette: dark; override-colors: 1 red, 0 rgb(0, 0, 255); }"));
}

TEST(CSSOM, FontFaceSrcKeepsValidComponents) {
  // CSS Fonts 4 4.3.1: a component with an unknown format()/tech() or a stray token is dropped; the descriptor is invalid
  // only when none is left. Expected strings captured from Chrome 157 (tests/probes/font-src/probe.js).
  const char* cases[][2] = {
      {R"(url(a.woff2) format("woff2 supports variations"), url(b.woff2) format("woff2-variations"))", R"(@font-face { font-family: T; src: url("b.woff2") format("woff2-variations"); })"},
      {R"(url(a.woff2) format("woff2-variations"))", R"(@font-face { font-family: T; src: url("a.woff2") format("woff2-variations"); })"},
      {R"(url(a) format(bogus))", R"(@font-face { font-family: T; })"},
      {R"(url(a) format("bogus"))", R"(@font-face { font-family: T; })"},
      {R"(url(a) format(bogus), url(b))", R"(@font-face { font-family: T; src: url("b"); })"},
      {R"(url(a) tech(bogus), url(b))", R"(@font-face { font-family: T; src: url("b"); })"},
      {R"(url(a) tech(variations, bogus))", R"(@font-face { font-family: T; })"},
      {R"(url(a) tech(bogus))", R"(@font-face { font-family: T; })"},
      {R"(url(a) format("woff2") tech(bogus), local(x))", R"(@font-face { font-family: T; src: local("x"); })"},
      {R"(url(a) bogus, url(b))", R"(@font-face { font-family: T; src: url("b"); })"},
      {R"(url(a), bogus, url(b))", R"(@font-face { font-family: T; src: url("a"), url("b"); })"},
      {R"(url(a), local(), url(b))", R"(@font-face { font-family: T; src: url("a"), url("b"); })"},
      {R"(url(a), url(b) format(woff2) format(woff))", R"(@font-face { font-family: T; src: url("a"); })"},
      {R"(url(a) format(woff) tech(variations) tech(palettes), url(b))", R"(@font-face { font-family: T; src: url("b"); })"},
      {R"(bogus)", R"(@font-face { font-family: T; })"},
      {R"(url(a) format(1))", R"(@font-face { font-family: T; })"},
      {R"(url(a) format(WOFF2), url(b) format("WOFF2"))", R"(@font-face { font-family: T; src: url("a") format("woff2"), url("b") format("WOFF2"); })"},
      {R"(, url(a),)", R"(@font-face { font-family: T; src: url("a"); })"},
  };
  for (auto& c : cases) {
    auto s = parseSheet(std::string("@font-face { font-family: T; src: ") + c[0] + "; }");
    ASSERT_EQ(s->rules().size(), 1u) << c[0];
    EXPECT_EQ(u8(rule(*s, 0)->cssText()), std::string(c[1])) << c[0];
  }
}

TEST(CSSOM, PropertyRegistrationValidity) {
  const char* valid[] = {"@property --a { syntax: '<length>'; inherits: false; initial-value: 4px }",
                         "@property --a { syntax: '*'; inherits: true }",
                         "@property --a { syntax: '<length>#'; inherits: false; initial-value: 1px, 2px }",
                         "@property --a { syntax: 'a | b'; inherits: false; initial-value: b }",
                         "@property --a { syntax: '<color>'; inherits: false; initial-value: currentcolor }"};
  const char* invalid[] = {"@property --a { syntax: '<length>'; inherits: false }",                       // initial-value missing
                          "@property --a { syntax: '<length>'; inherits: false; initial-value: 1em }",     // not computationally independent
                          "@property --a { syntax: '<length>'; inherits: false; initial-value: red }",     // wrong type
                          "@property --a { syntax: '<length> <number>'; inherits: false; initial-value: 1px 1 }",
                          "@property --a { syntax: '<length>'; initial-value: 1px }",                       // inherits missing
                          "@property --a { syntax: <length>; inherits: false; initial-value: 1px }",        // not a string
                          "@property a { syntax: '*'; inherits: false }",                                   // not a dashed name
                          "@property --a { syntax: 'FOO'; inherits: false; initial-value: foo }"};
  for (const char* v : valid) EXPECT_EQ(parseSheet(v)->rules().size(), 1u) << v;
  for (const char* v : invalid) EXPECT_EQ(parseSheet(v)->rules().size(), 0u) << v;
}

TEST(CSSOM, HostileRuleTextNeverCrashes) {
  // Truncations and byte corruptions of rule text through every insertRule context, plus a few degenerate shapes.
  const char* seeds[] = {
      "@media (min-width: calc(1px + 2px)) and (not (color)) { a { b { color: red } width: 1px } }",
      "@font-face { src: url(a) format(woff2) tech(variations), local('x'); unicode-range: U+0-7F }",
      "@property --x { syntax: '<length>#|a'; inherits: true; initial-value: 1px, 2px }",
      "@function --f(--a type(<length>): 1px) returns <length> { result: var(--a); @media print { result: 1px } }",
      "@container n (width > 1px) and scroll-state(stuck: top) and style(--a: b) { a {} }",
      "@keyframes k { from { top: 0 } cover 50% { top: 1px } } @page :first { margin: 1px; @top-left { content: 'a' } }",
      "@font-feature-values A, B { @styleset { x: 1 2 } @swash { y: 3 } } @layer a.b, c; @scope (.a) to (.b) { p {} }"};
  for (const char* seed : seeds) {
    std::string base(seed);
    for (size_t cut = 0; cut <= base.size(); ++cut) {
      std::string cutText = base.substr(0, cut);
      auto sheet = parseSheet(cutText);
      ExceptionState es;
      sheet->insertRule(s16(cutText), 0, es);
      if (!sheet->rules().empty()) sheet->rules()[0]->cssText();
      for (size_t j = 0; j < 3 && !sheet->rules().empty(); ++j) {
        if (auto* g = dynamic_cast<CSSGroupingRule*>(sheet->rules()[0].get())) {
          ExceptionState e2;
          g->insertRule(s16(base.substr(cut)), 0, e2);
        }
      }
    }
    for (size_t i = 0; i < base.size(); i += 3) {
      std::string corrupt = base;
      corrupt[i] = "{};:()\"'\\/*,@!"[i % 15];
      auto sheet = parseSheet(corrupt);
      for (const RefPtr<CSSRule>& r : sheet->rules()) r->cssText();
    }
  }
  std::string deep;
  for (int i = 0; i < 400; ++i) deep += "@media screen { a { & ";
  auto sheet = parseSheet(deep);
  for (const RefPtr<CSSRule>& r : sheet->rules()) r->cssText();
  std::string many = "@media all { ";
  for (int i = 0; i < 2000; ++i) many += "a" + std::to_string(i) + " { color: red } ";
  many += "}";
  EXPECT_EQ(as<CSSGroupingRule>(rule(*parseSheet(many), 0)).childRules().size(), 2000u);
  SUCCEED();
}

TEST(CSSOM, FontFaceStyleDeclarationOverDescriptors) {
  auto s = parseSheet("@font-face { font-family: A; src: url(a.woff2); font-weight: 400 }");
  auto& face = as<CSSFontFaceRule>(rule(*s, 0));
  CSSStyleDeclaration* d = face.style();
  ExceptionState es;
  EXPECT_EQ(d->length(), 3u);
  EXPECT_EQ(u8(d->item(1)), std::string("src"));
  EXPECT_EQ(u8(d->getPropertyValue(text("FONT-FAMILY"))), std::string("A"));
  d->setProperty(text("font-display"), text("swap"), String(), es);
  d->setProperty(text("font-display"), text("bogus"), String(), es);   // invalid: unchanged
  d->setProperty(text("font-weight"), text("700"), String(), es);       // a rewrite moves the descriptor to the end
  EXPECT_EQ(u8(face.cssText()), std::string("@font-face { font-family: A; src: url(\"a.woff2\"); font-display: swap; font-weight: 700; }"));
  EXPECT_EQ(u8(d->removeProperty(text("src"), es)), std::string("url(\"a.woff2\")"));
  d->setCssText(text("font-family: B; unicode-range: u+30-39; junk: 1"), es);
  EXPECT_EQ(u8(face.cssText()), std::string("@font-face { font-family: B; unicode-range: U+30-39; }"));
  EXPECT_TRUE(d->parentRule() == &face);
  // A declaration that outlives its rule reads as empty and ignores writes.
  RefPtr<CSSStyleDeclaration> orphan;
  {
    auto t = parseSheet("@font-face { font-family: A }");
    orphan = as<CSSFontFaceRule>(rule(*t, 0)).style();
  }
  EXPECT_EQ(orphan->length(), 0u);
  orphan->setProperty(text("font-family"), text("B"), String(), es);
  EXPECT_EQ(u8(orphan->cssText()), std::string(""));
  auto c = parseSheet("@counter-style x { system: fixed 2; symbols: a b; speak-as: words }");
  auto& counter = as<CSSCounterStyleRule>(rule(*c, 0));
  EXPECT_EQ(u8(counter.system()), std::string("fixed 2"));
  EXPECT_EQ(u8(counter.symbols()), std::string("a b"));
  EXPECT_EQ(u8(counter.speakAs()), std::string("words"));
  EXPECT_EQ(u8(counter.suffix()), std::string(""));
}
