// Conditional rule tests: Media Queries 5 parsing/evaluation, @supports, @container (size, style() and
// scroll-state() queries), each replayed against Chrome's answers (tests/probes/css-cssom-conditional/conditional.js
// -> conditional.chrome.json) plus focused unit tests of the spec algorithms.
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/conditional/container_query.h"
#include "css/conditional/media_query.h"
#include "css/conditional/supports.h"
#include "css/om/css_style_sheet.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "framework/test.h"

using namespace web;
using namespace web::css;

namespace {

std::string u8(const String& s) { return s.toUtf8(); }
String s16(const std::string& s) { return String::fromUtf8(s); }

std::vector<JsonValue> chromeRows(const char* section) {
  std::vector<JsonValue> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/css-cssom-conditional/conditional.chrome.json");
  if (!text) return rows;
  auto json = JsonValue::parse(*text);
  if (!json) return rows;
  const std::string& all = json->get(section).asString();
  size_t start = 0;
  while (start < all.size()) {
    size_t end = all.find('\n', start);
    if (end == std::string::npos) end = all.size();
    if (auto row = JsonValue::parse(std::string_view(all).substr(start, end - start))) rows.push_back(std::move(*row));
    start = end + 1;
  }
  return rows;
}

// The headless Chrome page the probe ran in: 1280x720, DPR 1, desktop pointer, light scheme.
MediaEnvironment chromeEnvironment() { return MediaEnvironment(); }

bool tokensEqual(TokenRange a, TokenRange b) { return a.trimmed().serialize() == b.trimmed().serialize(); }

}  // namespace

TEST(CSSConditional, ChromeMediaQueries) {
  auto rows = chromeRows("media");
  ASSERT_GE(rows.size(), 150u);
  size_t exactMedia = 0, exactMatches = 0;
  MediaEnvironment env = chromeEnvironment();
  for (const JsonValue& row : rows) {
    RefPtr<const MediaQuerySet> set = MediaQuerySet::parse(s16(row[0].asString()).view());
    std::string media = u8(set->serialize());
    bool matches = set->evaluate(env);
    bool okMedia = media == row[1].asString(), okMatches = matches == row[2].asBool();
    exactMedia += okMedia;
    exactMatches += okMatches;
    if (!okMedia || !okMatches)
      std::printf("  media mismatch: \"%s\" media \"%s\" (chrome \"%s\"), matches %d (chrome %d)\n", row[0].asString().c_str(),
                  media.c_str(), row[1].asString().c_str(), matches, row[2].asBool());
  }
  double pct = 100.0 * double(exactMedia + exactMatches) / double(2 * rows.size());
  std::printf("  media queries: %zu/%zu serialization, %zu/%zu matches (%.2f%%)\n", exactMedia, rows.size(), exactMatches, rows.size(), pct);
  EXPECT_GE(pct, 98.0);
}

TEST(CSSConditional, ChromeSupports) {
  auto rows = chromeRows("supports");
  ASSERT_GE(rows.size(), 150u);
  size_t exact = 0;
  for (const JsonValue& row : rows) {
    const std::string& q = row[0].asString();
    bool got;
    size_t sep = q.find("||");
    if (sep != std::string::npos)
      got = supportsDeclaration(s16(q.substr(0, sep)).view(), s16(q.substr(sep + 2)).view());
    else
      got = supportsConditionText(s16(q).view());
    if (got == row[1].asBool()) ++exact;
    else std::printf("  supports mismatch: \"%s\" -> %d (chrome %d)\n", q.c_str(), got, row[1].asBool());
  }
  double pct = 100.0 * double(exact) / double(rows.size());
  std::printf("  supports: %zu/%zu (%.2f%%)\n", exact, rows.size(), pct);
  EXPECT_GE(pct, 98.0);
}

namespace {

// The container the probe built: a size / inline-size / scroll-state container with the declared custom properties.
struct ProbeContainer {
  std::string type = "size";
  bool vertical = false;
  double fontSize = 16;
  std::map<std::string, std::string> custom;
  bool scrollable = false;
};

ProbeContainer parseExtra(const std::string& extra) {
  ProbeContainer c;
  size_t pos = 0;
  while (pos < extra.size()) {
    size_t end = extra.find(';', pos);
    if (end == std::string::npos) end = extra.size();
    std::string decl = extra.substr(pos, end - pos);
    pos = end + 1;
    size_t colon = decl.find(':');
    if (colon == std::string::npos) continue;
    std::string name = decl.substr(0, colon), value = decl.substr(colon + 1);
    auto trim = [](std::string s) {
      while (!s.empty() && s.front() == ' ') s.erase(s.begin());
      while (!s.empty() && s.back() == ' ') s.pop_back();
      return s;
    };
    name = trim(name);
    value = trim(value);
    if (name == "container-type") c.type = value;
    else if (name == "writing-mode") c.vertical = value.rfind("vertical", 0) == 0;
    else if (name == "font-size") c.fontSize = std::stod(value);
    else if (name == "overflow") c.scrollable = true;
    else if (name.rfind("--", 0) == 0) c.custom[name] = value;
  }
  return c;
}

ContainerInfo makeInfo(const ProbeContainer& pc, double w, double h) {
  ContainerInfo info;
  info.horizontalWritingMode = !pc.vertical;
  info.writingMode = pc.vertical ? gfx::WritingMode::VerticalRl : gfx::WritingMode::HorizontalTb;
  info.fontSizePx = pc.fontSize;
  if (pc.type == "size") {
    info.width = w;
    info.height = h;
    info.inlineSize = pc.vertical ? h : w;
    info.blockSize = pc.vertical ? w : h;
  } else if (pc.type == "inline-size") {
    info.inlineSize = pc.vertical ? h : w;
    if (pc.vertical) info.height = h; else info.width = w;
  }
  if (pc.scrollable)
    info.scrollState.scrollableEdges = pc.vertical ? (ContainerInfo::kBottom | ContainerInfo::kLeft) : (ContainerInfo::kBottom | ContainerInfo::kRight);
  const auto custom = pc.custom;
  info.styleQuery = [custom](const AtomicString& name, TokenRange value) {
    auto it = custom.find(name.string().toUtf8());
    if (it == custom.end()) return false;
    if (value.atEnd()) return true;   // style(--x): the property is set
    RefPtr<const TokenizedText> declared = TokenizedText::tokenize(s16(it->second).view());
    return tokensEqual(declared->range(), value);
  };
  return info;
}

}  // namespace

TEST(CSSConditional, ChromeContainerQueries) {
  auto rows = chromeRows("container");
  ASSERT_GE(rows.size(), 100u);
  size_t exact = 0, serExact = 0, serTotal = 0;
  ParserContext ctx;
  for (const JsonValue& row : rows) {
    const std::string& query = row[0].asString();
    bool sticky = row[1].isString();
    ProbeContainer pc;
    ContainerInfo info;
    if (sticky) {
      pc.type = "scroll-state";
      info = makeInfo(pc, 0, 0);
      if (row[2].asInt() >= 50) info.scrollState.stuckEdges = ContainerInfo::kTop;
    } else {
      pc = parseExtra(row[3].asString());
      info = makeInfo(pc, row[1].asNumber(), row[2].asNumber());
    }
    RefPtr<const TokenizedText> tokens = TokenizedText::tokenize(s16(query).view());
    RefPtr<const ContainerQuery> q = ContainerQuery::parse(tokens->range(), ctx);
    bool got = q && q->evaluate(info);
    if (got == row[4].asBool()) ++exact;
    else std::printf("  container mismatch: %s (%s, %gx%g, %s) -> %d (chrome %d)\n", query.c_str(), sticky ? "sticky" : "box",
                     row[1].asNumber(), row[2].asNumber(), row[3].asString().c_str(), got, row[4].asBool());
    if (!sticky) {
      // Serialization: "@container <q> {" is what Chrome's cssText printed.
      const std::string& css = row[5].asString();
      size_t brace = css.find(" {\n");
      std::string chromeCond = css.substr(11, brace == std::string::npos ? std::string::npos : brace - 11);
      std::string ours = q ? u8(q->serialize()) : "<invalid>";
      ++serTotal;
      if (ours == chromeCond) ++serExact;
      else std::printf("  container serialization: \"%s\" -> \"%s\" (chrome \"%s\")\n", query.c_str(), ours.c_str(), chromeCond.c_str());
    }
  }
  double pct = 100.0 * double(exact) / double(rows.size());
  std::printf("  container queries: %zu/%zu evaluate, %zu/%zu serialize\n", exact, rows.size(), serExact, serTotal);
  EXPECT_GE(pct, 98.0);
  EXPECT_GE(100.0 * double(serExact) / double(serTotal), 98.0);
}
