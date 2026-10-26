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

// ---- focused tests of the specified algorithms ---------------------------------------------------------------------

namespace {

bool mq(const char* query, const MediaEnvironment& env = MediaEnvironment(), MediaQueryResultFlags* flags = nullptr) {
  return MediaQuerySet::parse(s16(query).view())->evaluate(env, flags);
}

std::string mqText(const char* query) { return u8(MediaQuerySet::parse(s16(query).view())->serialize()); }

RefPtr<const ContainerQuery> cq(const char* prelude) {
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(s16(prelude).view());
  return ContainerQuery::parse(t->range(), ParserContext());
}

}  // namespace

TEST(CSSConditional, MediaTypesAndLogic) {
  MediaEnvironment env;
  EXPECT_TRUE(mq("", env));   // an empty list matches
  EXPECT_TRUE(mq("screen"));
  EXPECT_FALSE(mq("print"));
  EXPECT_TRUE(mq("not print"));
  EXPECT_FALSE(mq("not all"));
  EXPECT_FALSE(mq("tv"));          // obsolete types never match
  EXPECT_TRUE(mq("not tv"));
  EXPECT_TRUE(mq("tv, screen"));   // any query of the list
  EXPECT_FALSE(mq("only"));        // malformed: not all
  EXPECT_EQ(mqText("only"), std::string("not all"));
  EXPECT_EQ(mqText("screen and"), std::string("not all"));
  // MQ4 §3.1 three-valued logic: unknown features and <general-enclosed> are neither true nor false.
  EXPECT_FALSE(mq("(unknown)"));
  EXPECT_FALSE(mq("not (unknown)"));
  EXPECT_FALSE(mq("not (unknown) and (color)"));
  EXPECT_TRUE(mq("(unknown) or (color)"));
  EXPECT_FALSE(mq("(unknown) and (color)"));
  EXPECT_TRUE(mq("not ((unknown) and (monochrome))"));   // false and unknown is false
  EXPECT_FALSE(mq("foo(bar)"));
  EXPECT_FALSE(mq("not foo(bar)"));
  EXPECT_EQ(mqText("(foo :  bar)"), std::string("(foo :  bar)"));   // <general-enclosed> keeps its text
  EXPECT_EQ(mqText("(min-width: bogus)"), std::string("(min-width: bogus)"));
  EXPECT_EQ(mqText("screen and (foo"), std::string("screen and (foo"));
  EXPECT_EQ(mqText("( width :1280px"), std::string("(width: 1280px)"));   // a known feature is closed and normalized
  EXPECT_TRUE(mq("(-webkit-min-device-pixel-ratio: 1) and (-webkit-max-device-pixel-ratio: 1)"));
  EXPECT_EQ(mqText("not foo(bar)"), std::string("not foo(bar)"));
  EXPECT_TRUE(mq("screen and (color) and (width > 100px)"));
  EXPECT_EQ(mqText("(min-width: 1px) AND (max-width: 2px)"), std::string("(min-width: 1px) and (max-width: 2px)"));
  // `or` cannot follow a media type, and and/or cannot be mixed without parentheses.
  EXPECT_EQ(mqText("screen or (color)"), std::string("not all"));
  EXPECT_EQ(mqText("(color) and (hover) or (pointer)"), std::string("not all"));
  EXPECT_EQ(mqText("(color) and ((hover) or (pointer))"), std::string("(color) and ((hover) or (pointer))"));
}

TEST(CSSConditional, MediaRangesAndValues) {
  MediaEnvironment env;
  env.viewportWidth = 800;
  env.viewportHeight = 600;
  EXPECT_TRUE(mq("(min-width: 50rem) and (max-width: 50rem)", env));   // rem is the initial 16px in a media query (MQ4 2.6)
  EXPECT_TRUE(mq("(width: 800px)", env));
  EXPECT_TRUE(mq("(min-width: 800px) and (max-width: 800px)", env));
  EXPECT_TRUE(mq("(400px < width < 900px)", env));
  EXPECT_FALSE(mq("(400px < width <= 700px)", env));
  EXPECT_TRUE(mq("(800px <= width)", env));
  EXPECT_TRUE(mq("(width = 50em)", env));   // em resolves against the initial font size (16px)
  EXPECT_TRUE(mq("(width >= 100vw)", env));
  EXPECT_TRUE(mq("(width: calc(400px + 400px))", env));
  EXPECT_TRUE(mq("(min-width: calc(10em * 2 + 1px))", env));
  EXPECT_EQ(mqText("(min-width: calc(10px + 5px))"), std::string("(min-width: calc(15px))"));
  EXPECT_TRUE(mq("(aspect-ratio: 4/3)", env));
  EXPECT_TRUE(mq("(min-aspect-ratio: 1)", env));
  EXPECT_EQ(mqText("(aspect-ratio: 1.5)"), std::string("(aspect-ratio: 1.5 / 1)"));
  EXPECT_EQ(mqText("(aspect-ratio: 0/0)"), std::string("(aspect-ratio: 1 / 0)"));
  EXPECT_TRUE(mq("(orientation: landscape)", env));
  env.viewportWidth = 300;
  EXPECT_TRUE(mq("(orientation: portrait)", env));
  EXPECT_FALSE(mq("(width < 0)", env));
  EXPECT_FALSE(mq("(width: 100)", env));       // a bare number is not a length (except 0)
  EXPECT_TRUE(mq("(min-width: 0)", env));
  EXPECT_FALSE(mq("(width: 1s)", env));        // wrong type
  EXPECT_FALSE(mq("(100px < width > 10px)", env));   // comparisons must point the same way: <general-enclosed>
  EXPECT_FALSE(mq("not (100px < width > 10px)", env));
}

TEST(CSSConditional, MediaFeaturesFollowTheEnvironment) {
  MediaEnvironment env;
  EXPECT_TRUE(mq("(hover) and (pointer: fine) and (any-pointer: fine)", env));
  env.hover = env.anyHover = MediaEnvironment::Hover::None;
  env.pointer = env.anyPointer = MediaEnvironment::Pointer::Coarse;
  EXPECT_FALSE(mq("(hover)", env));
  EXPECT_TRUE(mq("(hover: none) and (pointer: coarse) and (pointer)", env));
  env.colorScheme = MediaEnvironment::ColorScheme::Dark;
  EXPECT_TRUE(mq("(prefers-color-scheme: dark)", env));
  EXPECT_FALSE(mq("(prefers-color-scheme: light)", env));
  env.reducedMotion = true;
  EXPECT_TRUE(mq("(prefers-reduced-motion: reduce) and (prefers-reduced-motion)", env));
  env.contrast = MediaEnvironment::Contrast::More;
  EXPECT_TRUE(mq("(prefers-contrast: more) and (prefers-contrast)", env));
  EXPECT_FALSE(mq("(prefers-contrast: no-preference)", env));
  env.devicePixelRatio = 2;
  EXPECT_TRUE(mq("(resolution: 2dppx) and (min-resolution: 192dpi) and (resolution >= 2x)", env));
  EXPECT_TRUE(mq("(-webkit-device-pixel-ratio: 2) and (-webkit-min-device-pixel-ratio: 1.5)", env));
  EXPECT_TRUE(mq("(color) and (min-color: 8) and (not (monochrome))", env));
  env.print = true;
  EXPECT_TRUE(mq("print and (overflow-block: paged) and (update: none)", env));
  EXPECT_FALSE(mq("screen", env));
  // `scripting` follows the environment (Media Queries 5 §14.1): `none` when scripting is disabled.
  MediaEnvironment noScript;
  noScript.scripting = false;
  EXPECT_TRUE(mq("(scripting: none)", noScript));
  EXPECT_FALSE(mq("(scripting: enabled)", noScript));
  EXPECT_FALSE(mq("(scripting)", noScript));
  EXPECT_TRUE(mq("(scripting: enabled) and (scripting)", MediaEnvironment()));
  // Wide gamuts contain sRGB.
  MediaEnvironment p3;
  p3.gamut = MediaEnvironment::Gamut::P3;
  EXPECT_TRUE(mq("(color-gamut: srgb) and (color-gamut: p3)", p3));
  EXPECT_FALSE(mq("(color-gamut: rec2020)", p3));
  EXPECT_FALSE(mq("(color-gamut: rec2020)"));
  // display-mode, forced-colors, inverted-colors (unshipped in Chrome 155: unknown unless opted in).
  MediaEnvironment e2;
  e2.forcedColors = true;
  EXPECT_TRUE(mq("(forced-colors: active) and (forced-colors)", e2));
  e2.displayMode = MediaEnvironment::DisplayMode::Standalone;
  EXPECT_TRUE(mq("(display-mode: standalone)", e2));
  EXPECT_FALSE(mq("(display-mode: browser)", e2));
}

TEST(CSSConditional, UnshippedMediaFeaturesNeedOptIn) {
  MediaEnvironment env;
  EXPECT_FALSE(mq("(prefers-reduced-data: no-preference)", env));
  EXPECT_FALSE(mq("(scan: progressive)", env));
  EXPECT_FALSE(mq("(inverted-colors: none)", env));
  env.unshippedFeatures = true;
  EXPECT_TRUE(mq("(prefers-reduced-data: no-preference)", env));
  EXPECT_FALSE(mq("(prefers-reduced-data)", env));
  EXPECT_TRUE(mq("(scan: progressive) and (scan)", env));
  EXPECT_TRUE(mq("(inverted-colors: none) and (not (inverted-colors))", env));
  env.reducedData = true;
  env.scan = MediaEnvironment::Scan::Interlace;
  env.invertedColors = true;
  EXPECT_TRUE(mq("(prefers-reduced-data: reduce) and (prefers-reduced-data)", env));
  EXPECT_TRUE(mq("(scan: interlace)", env));
  EXPECT_TRUE(mq("(inverted-colors: inverted) and (inverted-colors)", env));
}

TEST(CSSConditional, MediaResultFlagsReportWhatWasRead) {
  MediaQueryResultFlags flags;
  EXPECT_TRUE(mq("(min-width: 10px)", MediaEnvironment(), &flags));
  EXPECT_TRUE(flags.viewport);
  EXPECT_FALSE(flags.device);
  MediaQueryResultFlags f2;
  mq("(min-resolution: 1dppx)", MediaEnvironment(), &f2);
  EXPECT_TRUE(f2.device);
  MediaQueryResultFlags f3;
  mq("(prefers-color-scheme: dark)", MediaEnvironment(), &f3);
  EXPECT_TRUE(f3.preferences);
  EXPECT_FALSE(f3.viewport);
}

TEST(CSSConditional, SupportsConditions) {
  EXPECT_TRUE(supportsConditionText(u"(display: grid)"));
  EXPECT_TRUE(supportsConditionText(u"display: grid"));   // CSS.supports(decl) wraps a bare declaration
  EXPECT_FALSE(supportsConditionText(u"(display: bogus)"));
  EXPECT_TRUE(supportsConditionText(u"not (display: bogus)"));
  EXPECT_TRUE(supportsConditionText(u"(display: grid) and (color: red)"));
  EXPECT_FALSE(supportsConditionText(u"(display: grid) and (color: nope)"));
  EXPECT_TRUE(supportsConditionText(u"(display: grid) or (color: nope)"));
  EXPECT_FALSE(supportsConditionText(u"(display: grid) and (color: red) or (width: 1px)"));   // mixing needs parentheses
  EXPECT_TRUE(supportsConditionText(u"((display: grid) and (color: red)) or (width: bogus)"));
  EXPECT_TRUE(supportsConditionText(u"selector(a > b)"));
  EXPECT_TRUE(supportsConditionText(u"selector(:is(a, b) ~ c)"));
  EXPECT_FALSE(supportsConditionText(u"selector(a, b)"));       // one complex selector only
  EXPECT_FALSE(supportsConditionText(u"selector(:bogus)"));
  EXPECT_TRUE(supportsConditionText(u"selector(::before)"));
  EXPECT_TRUE(supportsConditionText(u"font-tech(variations) and font-format(woff2)"));
  EXPECT_FALSE(supportsConditionText(u"font-tech(bogus)"));
  EXPECT_FALSE(supportsConditionText(u"font-format(bogus)"));
  EXPECT_FALSE(supportsConditionText(u"unknown-function(x)"));   // <general-enclosed> is false
  EXPECT_TRUE(supportsConditionText(u"not unknown-function(x)"));
  EXPECT_TRUE(supportsConditionText(u"(--custom: anything goes)"));
  EXPECT_TRUE(supportsConditionText(u"(color: red !important)"));   // the priority is allowed (Conditional 3 §6)
  EXPECT_FALSE(supportsConditionText(u""));
  EXPECT_TRUE(supportsConditionText(u"(display: grid"));   // EOF closes the open block
}

TEST(CSSConditional, SupportsAtRulePreludes) {
  // @supports preludes that do not match <supports-condition> drop the rule; valid ones keep it with the text.
  auto s = CSSStyleSheet::createDetached(
      s16("@supports (display: grid) { a { top: 1px } } @supports not (display: grid) { b {} } @supports bogus { c {} } "
          "@supports (display: grid) or (a: b) and (c: d) { d {} } @supports selector(a) { e {} }")
          .view(),
      ParserContext());
  ASSERT_EQ(s->rules().size(), 3u);
  auto* first = dynamic_cast<CSSSupportsRule*>(s->rules()[0].get());
  ASSERT_TRUE(first != nullptr);
  EXPECT_TRUE(first->matches());
  EXPECT_EQ(u8(first->conditionText()), std::string("(display: grid)"));
  EXPECT_FALSE(dynamic_cast<CSSSupportsRule*>(s->rules()[1].get())->matches());
  EXPECT_TRUE(dynamic_cast<CSSSupportsRule*>(s->rules()[2].get())->matches());
}

TEST(CSSConditional, BlinkFeatureOnlyInUserAgentSheets) {
  ParserContext author, ua;
  ua.mode = ParserMode::UserAgent;
  auto eval = [&](const char* c, const ParserContext& ctx) {
    RefPtr<const TokenizedText> t = TokenizedText::tokenize(s16(c).view());
    return evaluateSupports(t->range(), ctx);
  };
  EXPECT_FALSE(eval("blink-feature(CSSAnchorPositioning)", author));
  EXPECT_FALSE(eval("blink-feature(NoSuchFeatureEver)", ua));
  EXPECT_FALSE(eval("blink-feature(a b)", ua));
  EXPECT_TRUE(eval("not blink-feature(NoSuchFeatureEver)", ua));
  // The @supports rule sees the sheet's mode.
  ParserContext uaCtx;
  uaCtx.mode = ParserMode::UserAgent;
  auto s = CSSStyleSheet::createDetached(s16("@supports not blink-feature(NoSuchFeatureEver) { a { top: 1px } }").view(), uaCtx);
  ASSERT_EQ(s->rules().size(), 1u);
  EXPECT_TRUE(dynamic_cast<CSSSupportsRule*>(s->rules()[0].get())->matches());
}

TEST(CSSConditional, ContainerPreludes) {
  EXPECT_TRUE(cq("(min-width: 1px)") != nullptr);
  EXPECT_EQ(u8(cq("card (min-width: 1px)")->name().string()), std::string("card"));
  EXPECT_TRUE(cq("card") != nullptr);   // a name alone matches any container
  EXPECT_TRUE(cq("") == nullptr);
  for (const char* reserved : {"none (width > 1px)", "and (width > 1px)", "or (width > 1px)", "initial (width > 1px)", "default"})
    EXPECT_TRUE(cq(reserved) == nullptr) << reserved;
  EXPECT_TRUE(cq("a b") == nullptr);
  EXPECT_TRUE(cq("not (width > 1px)") != nullptr);
  EXPECT_TRUE(cq("(width > 1px) and (height > 1px)")->requiredAxes() == (ContainerQuery::kWidth | ContainerQuery::kHeight));
  EXPECT_TRUE(cq("(inline-size > 1px)")->requiredAxes() == ContainerQuery::kInline);
  EXPECT_TRUE(cq("(aspect-ratio > 1)")->requiredAxes() == (ContainerQuery::kWidth | ContainerQuery::kHeight));
  EXPECT_TRUE(cq("style(--a: b)")->needsStyle());
  EXPECT_FALSE(cq("style(--a: b)")->needsScrollState());
  EXPECT_TRUE(cq("scroll-state(stuck: top)")->needsScrollState());
  EXPECT_TRUE(cq("(width > 1px) or scroll-state(snapped: x)")->needsScrollState());
  // Unknown functions and malformed style()/scroll-state() queries stay in the prelude as <general-enclosed>.
  EXPECT_EQ(u8(cq("scroll-state(bogus: x)")->serialize()), std::string("scroll-state(bogus: x)"));
  EXPECT_FALSE(cq("scroll-state(bogus: x)")->evaluate(ContainerInfo()));
  EXPECT_FALSE(cq("not scroll-state(bogus: x)")->evaluate(ContainerInfo()));
}

TEST(CSSConditional, ContainerSizeQueries) {
  ContainerInfo size;
  size.width = 300;
  size.height = 200;
  size.inlineSize = 300;
  size.blockSize = 200;
  EXPECT_TRUE(cq("(width: 300px)")->evaluate(size));
  EXPECT_TRUE(cq("(100px < width < 400px) and (height >= 200px)")->evaluate(size));
  EXPECT_TRUE(cq("(aspect-ratio: 3/2)")->evaluate(size));
  EXPECT_TRUE(cq("(orientation: landscape)")->evaluate(size));
  EXPECT_TRUE(cq("(orientation)")->evaluate(size));
  size.fontSizePx = 10;
  size.rootFontSizePx = 20;
  EXPECT_TRUE(cq("(width > 29em) and (width < 31em)")->evaluate(size));   // em: the container's font, rem: the root's
  EXPECT_TRUE(cq("(width > 14rem) and (width < 16rem)")->evaluate(size));
  size.viewportWidth = 600;
  EXPECT_TRUE(cq("(width = 50vw)")->evaluate(size));
  // An inline-size container has no block axis: height and block-size are unknown, even under `not`.
  ContainerInfo inlineOnly;
  inlineOnly.width = 300;
  inlineOnly.inlineSize = 300;
  EXPECT_TRUE(cq("(inline-size > 100px)")->evaluate(inlineOnly));
  EXPECT_FALSE(cq("(height > 100px)")->evaluate(inlineOnly));
  EXPECT_FALSE(cq("not (height > 100px)")->evaluate(inlineOnly));
  EXPECT_FALSE(cq("(aspect-ratio > 0)")->evaluate(inlineOnly));
  EXPECT_TRUE(cq("(height > 100px) or (width > 100px)")->evaluate(inlineOnly));
  // A container without size containment answers nothing.
  EXPECT_FALSE(cq("(width > 0px)")->evaluate(ContainerInfo()));
  // A name-only query always matches its container.
  EXPECT_TRUE(cq("card")->evaluate(ContainerInfo()));
}

TEST(CSSConditional, ContainerStyleQueries) {
  ContainerInfo info;
  std::map<std::string, std::string> props = {{"--a", "1"}, {"--b", "x y"}};
  info.styleQuery = [&](const AtomicString& name, TokenRange value) {
    auto it = props.find(name.string().toUtf8());
    if (it == props.end()) return false;
    return value.atEnd() || value.trimmed().serialize() == s16(it->second);
  };
  EXPECT_TRUE(cq("style(--a: 1)")->evaluate(info));
  EXPECT_TRUE(cq("style(--a)")->evaluate(info));
  EXPECT_FALSE(cq("style(--c)")->evaluate(info));
  EXPECT_FALSE(cq("style(--a: 2)")->evaluate(info));
  EXPECT_TRUE(cq("style(--b: x y)")->evaluate(info));
  EXPECT_TRUE(cq("style(--a: 1) and style(--b: x y)")->evaluate(info));
  EXPECT_TRUE(cq("style(--a: 2) or style(--b: x y)")->evaluate(info));
  EXPECT_TRUE(cq("style((--a: 1) and (--b: x y))")->evaluate(info));
  EXPECT_TRUE(cq("style(not (--a: 2))")->evaluate(info));
  EXPECT_FALSE(cq("not style(--a: 1)")->evaluate(info));
  EXPECT_TRUE(cq("style(--a: 1 !important)")->evaluate(info));   // the flag is dropped
  EXPECT_EQ(u8(cq("style(--a:1 !important)")->serialize()), std::string("style(--a: 1)"));
  EXPECT_FALSE(cq("style(color: red)")->evaluate(info));         // only custom properties (Chrome 155)
  EXPECT_FALSE(cq("style(--a: 1; --b: 2)")->evaluate(info));     // malformed: <general-enclosed>
  EXPECT_FALSE(cq("style(--a: 1)")->evaluate(ContainerInfo()));  // no callback: nothing matches
  EXPECT_TRUE(cq("(width > 1px) or style(--a: 1)")->evaluate(info));
}

TEST(CSSConditional, ScrollStateMapsLogicalValuesToPhysicalEdges) {
  using E = ContainerInfo;
  ContainerInfo info;   // horizontal-tb, ltr
  info.scrollState.stuckEdges = E::kTop | E::kLeft;
  EXPECT_TRUE(cq("scroll-state(stuck: top)")->evaluate(info));
  EXPECT_TRUE(cq("scroll-state(stuck: left)")->evaluate(info));
  EXPECT_FALSE(cq("scroll-state(stuck: bottom)")->evaluate(info));
  EXPECT_TRUE(cq("scroll-state(stuck: block-start)")->evaluate(info));
  EXPECT_TRUE(cq("scroll-state(stuck: inline-start)")->evaluate(info));
  EXPECT_FALSE(cq("scroll-state(stuck: inline-end)")->evaluate(info));
  EXPECT_FALSE(cq("scroll-state(stuck: none)")->evaluate(info));
  EXPECT_TRUE(cq("scroll-state(stuck)")->evaluate(info));
  info.direction = gfx::TextDirection::Rtl;   // inline-start is now the right edge
  EXPECT_FALSE(cq("scroll-state(stuck: inline-start)")->evaluate(info));
  info.scrollState.stuckEdges = E::kRight;
  EXPECT_TRUE(cq("scroll-state(stuck: inline-start)")->evaluate(info));
  info.direction = gfx::TextDirection::Ltr;
  info.writingMode = gfx::WritingMode::VerticalRl;   // block-start is the right edge, inline-start the top
  EXPECT_TRUE(cq("scroll-state(stuck: block-start)")->evaluate(info));
  info.writingMode = gfx::WritingMode::VerticalLr;   // block-start is the left edge
  EXPECT_FALSE(cq("scroll-state(stuck: block-start)")->evaluate(info));
  EXPECT_TRUE(cq("scroll-state(stuck: block-end)")->evaluate(info));
  // scrollable: pair values match either edge of the axis.
  ContainerInfo sc;
  sc.scrollState.scrollableEdges = E::kBottom;
  EXPECT_TRUE(cq("scroll-state(scrollable: y)")->evaluate(sc));
  EXPECT_TRUE(cq("scroll-state(scrollable: block)")->evaluate(sc));
  EXPECT_FALSE(cq("scroll-state(scrollable: x)")->evaluate(sc));
  EXPECT_FALSE(cq("scroll-state(scrollable: inline)")->evaluate(sc));
  EXPECT_TRUE(cq("scroll-state(scrollable: bottom) and (not scroll-state(scrollable: top))")->evaluate(sc));
  sc.writingMode = gfx::WritingMode::VerticalRl;   // block runs along x, inline along y
  EXPECT_TRUE(cq("scroll-state(scrollable: inline)")->evaluate(sc));
  EXPECT_FALSE(cq("scroll-state(scrollable: block)")->evaluate(sc));
  {
    ContainerInfo lg;   // horizontal-tb ltr, scrollable towards the bottom and right: the logical edges are accepted and mapped
    lg.scrollState.scrollableEdges = E::kBottom | E::kRight;
    EXPECT_TRUE(cq("scroll-state(scrollable: block-end)")->evaluate(lg));
    EXPECT_TRUE(cq("scroll-state(scrollable: inline-end)")->evaluate(lg));
    EXPECT_FALSE(cq("scroll-state(scrollable: block-start)")->evaluate(lg));
    EXPECT_FALSE(cq("scroll-state(scrollable: inline-start)")->evaluate(lg));
  }
  EXPECT_TRUE(cq("scroll-state(scrollable: none)")->evaluate(ContainerInfo()));
  // snapped and scrolled.
  ContainerInfo snap;
  snap.scrollState.snappedAxes = E::kSnapX;
  EXPECT_TRUE(cq("scroll-state(snapped: x)")->evaluate(snap));
  EXPECT_FALSE(cq("scroll-state(snapped: y)")->evaluate(snap));
  EXPECT_TRUE(cq("scroll-state(snapped: inline)")->evaluate(snap));
  EXPECT_FALSE(cq("scroll-state(snapped: both)")->evaluate(snap));
  snap.scrollState.snappedAxes = E::kSnapX | E::kSnapY;
  EXPECT_TRUE(cq("scroll-state(snapped: both)")->evaluate(snap));
  EXPECT_FALSE(cq("scroll-state(snapped: none)")->evaluate(snap));
  ContainerInfo scrolled;
  scrolled.scrollState.scrolledDirection = E::kBottom;
  EXPECT_TRUE(cq("scroll-state(scrolled: bottom)")->evaluate(scrolled));
  EXPECT_TRUE(cq("scroll-state(scrolled: y)")->evaluate(scrolled));
  EXPECT_TRUE(cq("scroll-state(scrolled: block-end)")->evaluate(scrolled));
  EXPECT_FALSE(cq("scroll-state(scrolled: none)")->evaluate(scrolled));
  EXPECT_TRUE(cq("scroll-state(scrolled: none)")->evaluate(ContainerInfo()));
  // Invalid values and features make the function <general-enclosed>.
  EXPECT_FALSE(cq("scroll-state(stuck: x)")->evaluate(info));
  EXPECT_EQ(u8(cq("scroll-state(stuck:top)")->serialize()), std::string("scroll-state(stuck: top)"));
  EXPECT_EQ(u8(cq("scroll-state((stuck:top) and (snapped:x))")->serialize()), std::string("scroll-state((stuck: top) and (snapped: x))"));
}

TEST(CSSConditional, HostilePreludesNeverCrash) {
  const char* seeds[] = {
      "screen and (min-width: calc(1px + 2em)) and (not (color)) or (width >= 100px) , print",
      "(400px <= width <= 700px) and (aspect-ratio: 16 / 9) and foo(bar [ baz )",
      "card, side (width > calc(10px * 2)) and style(--a: b !important) and scroll-state((stuck: top) or (snapped: x))",
      "not ((display: grid) and (selector(a > b) or font-tech(variations)))",
      "(display: grid) and ((color: red) or (width: calc(1px + 2px))) and font-format(woff2) and blink-feature(x)"};
  ContainerInfo info;
  info.width = 100;
  info.height = 50;
  info.scrollState.stuckEdges = ContainerInfo::kTop;
  info.styleQuery = [](const AtomicString&, TokenRange) { return true; };
  for (const char* seed : seeds) {
    std::string base(seed);
    for (size_t cut = 0; cut <= base.size(); ++cut) {
      std::string text = base.substr(0, cut);
      MediaQuerySet::parse(s16(text).view())->evaluate(MediaEnvironment());
      MediaQuerySet::parse(s16(text).view())->serialize();
      supportsConditionText(s16(text).view());
      if (auto q = cq(text.c_str())) {
        q->evaluate(info);
        q->serialize();
      }
    }
    for (size_t i = 0; i < base.size(); ++i) {
      std::string corrupt = base;
      corrupt[i] = "(){}[]:;,'\"/*!<>=@-+. \\"[i % 21];
      MediaQuerySet::parse(s16(corrupt).view())->evaluate(MediaEnvironment());
      supportsConditionText(s16(corrupt).view());
      if (auto q = cq(corrupt.c_str())) q->evaluate(info);
    }
  }
  // Very deep parentheses are <general-enclosed> beyond the nesting cap instead of overflowing the stack.
  std::string deep;
  for (int i = 0; i < 5000; ++i) deep += "(";
  deep += "color";
  for (int i = 0; i < 5000; ++i) deep += ")";
  EXPECT_FALSE(mq(deep.c_str()));
  EXPECT_FALSE(supportsConditionText(s16(deep).view()));
  EXPECT_TRUE(cq(deep.c_str()) != nullptr);
  std::string longList;
  for (int i = 0; i < 3000; ++i) longList += "tv, ";
  longList += "screen";
  EXPECT_TRUE(mq(longList.c_str()));
}
