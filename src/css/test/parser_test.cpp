// CSS Syntax §5 parser, serializeNumber, selectors, property parsing,
// conditional rules, CSSOM building and the Blink UA sheets in UserAgent mode.
#include <string>

#include "css/conditional/media_query.h"
#include "css/conditional/supports.h"
#include "css/om/css_style_sheet.h"
#include "css/om/serialize.h"
#include "css/parser/parser.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/selectors/selector_parser.h"
#include "framework/test.h"

using namespace web;
using namespace web::css;

namespace {

namespace ua {
#include "generated/style/ua_stylesheets.inc"
}

RefPtr<CSSStyleSheet> sheet(const char* text, ParserMode mode = ParserMode::Standards, SheetBuildStats* stats = nullptr) {
  ParserContext ctx;
  ctx.mode = mode;
  RefPtr<CSSStyleSheet> s = CSSStyleSheet::createDetached(StringView(), ctx);
  buildStyleSheet(*s, String::fromUtf8(text).view(), true, stats);
  return s;
}

String selector(const char* text, bool nested = false) {
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
  auto list = parseSelectorList(t->range(), {ParserMode::Standards, nullptr, nested, false, false, true});
  return list ? list->serialize() : String("<invalid>");
}

}  // namespace

TEST(CSSSerialize, NumberVectors) {   // css.md §7, verified against Chrome
  EXPECT_EQ(serializeNumber(33.333333), String("33.3333"));
  EXPECT_EQ(serializeNumber(85.328125), String("85.3281"));
  EXPECT_EQ(serializeNumber(0.707106781), String("0.707107"));
  EXPECT_EQ(serializeNumber(1e-7), String("1e-07"));
  EXPECT_EQ(serializeNumber(123456789), String("1.23457e+08"));
  EXPECT_EQ(serializeNumber(100), String("100"));
  EXPECT_EQ(serializeNumber(-0.0), String("0"));
  EXPECT_EQ(serializeNumber(0.5), String("0.5"));
}

TEST(CSSSerialize, IdentifiersAndStrings) {
  EXPECT_EQ(serializeIdentifier(u"1a"), String("\\31 a"));
  EXPECT_EQ(serializeIdentifier(u"-2"), String("-\\32 "));
  EXPECT_EQ(serializeIdentifier(u"-"), String("\\-"));
  EXPECT_EQ(serializeIdentifier(u"a b"), String("a\\ b"));
  EXPECT_EQ(serializeString(u"a\"b\\\n"), String("\"a\\\"b\\\\\\a \""));
  EXPECT_EQ(serializeURL(u"x.png"), String("url(\"x.png\")"));
}

TEST(CSSParser, NestedRulesAndDeclarations) {
  auto s = sheet(".a { color: red; & .b { color: blue; } top: 1px; @media screen { left: 2px; } }");
  ASSERT_EQ(s->rules().size(), 1u);
  auto* a = static_cast<CSSStyleRule*>(s->rules()[0].get());
  EXPECT_EQ(a->properties().getPropertyValue(PropertyId::Color), String("red"));
  ASSERT_EQ(a->childRules().size(), 3u);
  EXPECT_TRUE(a->childRules()[0]->type() == CSSRule::Type::Style);
  EXPECT_EQ(static_cast<CSSStyleRule*>(a->childRules()[0].get())->selectorText(), String("& .b"));
  EXPECT_TRUE(a->childRules()[1]->type() == CSSRule::Type::NestedDeclarations);
  EXPECT_EQ(a->childRules()[1]->cssText(), String("top: 1px;"));
  auto* media = static_cast<CSSMediaRule*>(a->childRules()[2].get());
  ASSERT_EQ(media->childRules().size(), 1u);
  EXPECT_TRUE(media->childRules()[0]->type() == CSSRule::Type::NestedDeclarations);
}

TEST(CSSParser, RuleSerialization) {
  const char* rules[] = {"p { color: red; }", "@media screen {\n  a { }\n}", "@layer a.b, c;", "@keyframes x {\n  0%, 50% { opacity: 0; }\n}",
                         "@supports (display: grid) {\n}", "@font-face { font-family: \"A\"; src: url(a.woff); }",
                         "@property --x { syntax: \"<length>\"; inherits: false; initial-value: 0px; }",
                         "@container card (min-width: 400px) {\n}", "@scope (.a) to (.b) {\n}", "@page :first { margin-top: 1in; }",
                         "@function --f(--a <length>: 1px) returns <length> {\n  result: var(--a);\n}"};
  for (const char* r : rules) {
    auto s = sheet(r);
    ASSERT_EQ(s->rules().size(), 1u) << r;
    EXPECT_EQ(s->rules()[0]->cssText(), String::fromUtf8(r));
  }
}

TEST(CSSParser, ErrorRecovery) {
  // CSS Syntax §5.4.3: a stray '}' at top level joins the next prelude, so "} e" is an invalid selector.
  auto s = sheet("a{x:1} @unknown foo; b{color:red;;color:bogus!important} c{--v: {a} b; d: {x}} } e{f:g");
  ASSERT_EQ(s->rules().size(), 3u);
  auto* c = static_cast<CSSStyleRule*>(s->rules()[2].get());
  ASSERT_TRUE(c->properties().findCustom(AtomicString("--v")));
  EXPECT_EQ(c->properties().getCustomPropertyValue(AtomicString("--v")), String("{a} b"));
  EXPECT_EQ(sheet("x{")->rules().size(), 1u);
}

TEST(CSSParser, ImportAndNamespaceOrdering) {
  auto s = sheet("@import 'a.css' layer(x) supports(display: grid) screen; @namespace svg url(http://www.w3.org/2000/svg);"
                 " p {} @import 'late.css'; @namespace late url(x);");
  ASSERT_EQ(s->rules().size(), 3u);
  EXPECT_EQ(s->rules()[0]->cssText(), String("@import url(\"a.css\") layer(x) supports(display: grid) screen;"));
  EXPECT_EQ(s->rules()[1]->cssText(), String("@namespace svg url(\"http://www.w3.org/2000/svg\");"));
  EXPECT_EQ(s->pendingImports().size(), 1u);
}

TEST(CSSSelectors, ParseAndSerialize) {
  EXPECT_EQ(selector("div > p.a#b[c][d=\"e\" i]"), String("div > p.a#b[c][d=\"e\" i]"));
  EXPECT_EQ(selector("a:hover::before , *.x ~ y + z"), String("a:hover::before, .x ~ y + z"));
  EXPECT_EQ(selector(":is(a, :bogus, b) :not(.c):nth-child(2n+1 of .d)"), String(":is(a, b) :not(.c):nth-child(2n+1 of .d)"));
  EXPECT_EQ(selector(":has(> img, + p)"), String(":has(> img, + p)"));
  EXPECT_EQ(selector("a::before b"), String("<invalid>"));
  EXPECT_EQ(selector("a:-internal-list-box"), String("<invalid>"));   // UA-only
  EXPECT_EQ(selector("> .x", true), String("& > .x"));
  EXPECT_EQ(selector("input::-webkit-inner-spin-button"), String("input::-webkit-inner-spin-button"));
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(u"#a .b c");
  auto list = parseSelectorList(t->range(), {ParserMode::Standards, nullptr, false, false, false, true});
  ASSERT_TRUE(list);
  EXPECT_EQ(list->at(0).specificity, packSpecificity(1, 1, 1));
  RefPtr<const TokenizedText> anbText = TokenizedText::tokenize(u"-n+ 3");
  TokenRange anb = anbText->range();
  auto nth = parseAnPlusB(anb);
  ASSERT_TRUE(nth);
  EXPECT_EQ(nth->a, -1);
  EXPECT_EQ(nth->b, 3);
}

TEST(CSSProperties, RegistryAndLonghandStub) {
  EXPECT_TRUE(propertyIdFromName("-webkit-flex-basis") == PropertyId::FlexBasis);
  EXPECT_TRUE(propertyIdFromName("--x") == PropertyId::Variable);
  EXPECT_TRUE(isEnabled(PropertyId::Display));
  auto parse = [](PropertyId id, const char16_t* text, ParserMode mode = ParserMode::Standards) {
    ParserContext ctx;
    ctx.mode = mode;
    RefPtr<const TokenizedText> t = TokenizedText::tokenize(text);
    return parseLonghandValue(id, t->range(), ctx);
  };
  auto v = parse(PropertyId::Display, u" Block ");
  ASSERT_TRUE(v);
  EXPECT_TRUE(v->isKeyword(Keyword::Block));
  EXPECT_TRUE(parse(PropertyId::Width, u"inherit")->kind() == CSSValue::Kind::CSSWide);
  EXPECT_EQ(parse(PropertyId::Width, u"12.5px")->cssText(), String("12.5px"));
  EXPECT_EQ(parse(PropertyId::Color, u"#0f08")->cssText(), String("rgba(0, 255, 0, 0.533)"));
  EXPECT_TRUE(parse(PropertyId::Width, u"calc(1px + var(--x))")->to<CSSUnparsedValue>().hasReferences());
  EXPECT_TRUE(parse(PropertyId::MarginTop, u"1__qem") ->kind() == CSSValue::Kind::Unparsed);
  EXPECT_TRUE(parse(PropertyId::MarginTop, u"1__qem", ParserMode::UserAgent)->to<CSSNumericValue>().unit() == Unit::QuirkyEm);
  auto autoBase = parse(PropertyId::Color, u"-internal-auto-base(red, blue)", ParserMode::UserAgent);
  ASSERT_TRUE(autoBase && autoBase->kind() == CSSValue::Kind::Function);
  EXPECT_EQ(autoBase->cssText(), String("-internal-auto-base(red, blue)"));
}

TEST(CSSProperties, ShorthandsAndDeclarationBlocks) {
  ParserContext ctx;
  auto set = CSSPropertyValueSet::parseDeclarations(u"margin: 1px 2px; border: 3px solid; color: red !important; color: blue", ctx);
  EXPECT_EQ(set->getPropertyValue(PropertyId::MarginLeft), String("2px"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::Margin), String("1px 2px"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::BorderLeftStyle), String("solid"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::Color), String("red"));
  EXPECT_TRUE(set->isImportant(PropertyId::Color));
  EXPECT_FALSE(set->setFromString(PropertyId::Display, AtomicString(), u"block; x", false, ctx));
  EXPECT_TRUE(set->setFromString(PropertyId::Padding, AtomicString(), u"inherit", false, ctx));
  EXPECT_EQ(set->getPropertyValue(PropertyId::Padding), String("inherit"));
  EXPECT_TRUE(supportsDeclaration(u"display", u"flex"));
  EXPECT_FALSE(supportsDeclaration(u"not-a-property", u"1"));
}

TEST(CSSConditional, MediaQueries) {
  MediaEnvironment env;   // 1280x720 screen, light
  auto eval = [&](const char16_t* q) { return MediaQuerySet::parse(q)->evaluate(env); };
  EXPECT_TRUE(eval(u"screen and (min-width: 800px)"));
  EXPECT_FALSE(eval(u"print"));
  EXPECT_TRUE(eval(u"not print"));
  EXPECT_TRUE(eval(u"(400px <= width <= 1300px) and (orientation: landscape)"));
  EXPECT_FALSE(eval(u"(max-width: 50em)"));
  EXPECT_TRUE(eval(u"(prefers-color-scheme: light), (bogus-feature)"));
  EXPECT_FALSE(eval(u"(bogus-feature)"));
  EXPECT_TRUE(eval(u""));
  EXPECT_EQ(MediaQuerySet::parse(u"SCREEN  and (MIN-WIDTH:100px), ,")->serialize(),
            String("screen and (min-width: 100px), not all, not all"));
}

TEST(CSSConditional, SupportsAndBlinkFeatures) {
  ParserContext ua;
  ua.mode = ParserMode::UserAgent;
  auto check = [](const char16_t* text, const ParserContext& ctx) {
    return evaluateSupports(TokenizedText::tokenize(text)->range(), ctx);
  };
  EXPECT_TRUE(check(u"(display: grid) and (not (bogus: 1))", ParserContext()));
  EXPECT_TRUE(check(u"selector(a > b)", ParserContext()));
  EXPECT_FALSE(check(u"blink-feature(OverlayProperty)", ParserContext()));   // UA sheets only
  EXPECT_TRUE(blinkFeatureEnabled(u"OverlayProperty"));                     // "stable" at the 155 branch
  EXPECT_TRUE(check(u"blink-feature(OverlayProperty)", ua));
  EXPECT_FALSE(check(u"blink-feature(MenuElements)", ua));                  // "experimental"
  EXPECT_TRUE(supportsConditionText(u"color: red"));
}

// WORKPLAN w0-css acceptance: every Blink UA sheet parses in UserAgent mode with no rule dropped.
TEST(CSSUserAgent, BlinkSheetsParseWithoutDroppedRules) {
  for (size_t i = 0; i < ua::kUAStyleSheetCount; ++i) {
    SheetBuildStats stats;
    auto s = sheet(ua::kUAStyleSheets[i].text, ParserMode::UserAgent, &stats);
    std::string detail;
    for (const String& d : stats.dropped) detail += d.toUtf8() + "\n";
    // Only rules inside @supports blink-feature(X) blocks for features off at the 155 branch may drop.
    EXPECT_EQ(stats.droppedRules, stats.droppedInFalseSupports) << ua::kUAStyleSheets[i].name << ":\n" << detail;
    if (getenv("CSS_UA_VERBOSE")) std::printf("%s", detail.c_str());
    EXPECT_GT(s->rules().size(), 0u) << ua::kUAStyleSheets[i].name;
    std::printf("ua sheet %s: %u rules, %u dropped (%u gated off by blink-feature), %u declarations, %u dropped\n",
                ua::kUAStyleSheets[i].name, stats.rules, stats.droppedRules, stats.droppedInFalseSupports,
                stats.declarations, stats.droppedDeclarations);
  }
}

TEST(CSSUserAgent, TruncatedAndCorruptSheetsNeverCrash) {
  std::string html;
  for (size_t i = 0; i < ua::kUAStyleSheetCount; ++i)
    if (std::string(ua::kUAStyleSheets[i].name) == "html") html = ua::kUAStyleSheets[i].text;
  ASSERT_FALSE(html.empty());
  for (size_t cut = 0; cut < html.size(); cut += 97) {
    std::string t = html.substr(0, cut);
    t += "}{@media (\"\\";
    t += html.substr(cut, 400);
    auto s = sheet(t.c_str(), ParserMode::UserAgent);
    (void)s->rules().size();
  }
}
