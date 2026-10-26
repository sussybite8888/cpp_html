// CSSOM tests: the Chrome round-trip probe (tests/probes/css-cssom-conditional/cssom.js replayed on
// CSSStyleSheet), serializeNumber vectors, insertRule/deleteRule hierarchy checks, the rule mutation APIs
// (selectorText, keyText, MediaList), CSSStyleDeclaration and untrusted-input sweeps.
#include <cstdio>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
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
