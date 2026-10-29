// CSS Syntax §5 parser, serializeNumber, selectors, property parsing,
// conditional rules, CSSOM building and the Blink UA sheets in UserAgent mode.
#include <string>

#include "css/conditional/media_query.h"
#include "css/conditional/supports.h"
#include "css/om/css_style_sheet.h"
#include "css/om/serialize.h"
#include "css/parser/an_plus_b.h"
#include "css/parser/parser.h"
#include "css/parser/tokenizer.h"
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
  const char* rules[] = {"p { color: red; }", "@media screen {\n  a { }\n}", "@layer a.b, c;", "@keyframes x { \n  0%, 50% { opacity: 0; }\n}",
                         "@supports (display: grid) {\n}", "@font-face { font-family: A; src: url(\"a.woff\"); }",
                         "@property --x { syntax: \"<length>\"; inherits: false; initial-value: 0px; }",
                         "@container card (min-width: 400px) {\n}", "@scope (.a) to (.b) {\n}", "@page :first { margin-top: 1in; }",
                         "@function --f(--a <length>: 1px) returns <length> { result: var(--a); }"};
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
  EXPECT_TRUE(parse(PropertyId::MarginTop, u"1__qem") == nullptr);  // UA-only unit: invalid in author style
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

// --- Robustness: stray closers, deep nesting, fuzzing of every entry point (WORKPLAN rule 8). ---

namespace {

String declarations(const char* text) {
  return CSSPropertyValueSet::parseDeclarations(String::fromUtf8(text).view(), ParserContext())->cssText();
}

// Counts what the parser delivers; used to drive the raw entry points.
class CountingHandler final : public ParserHandler {
 public:
  AtRuleBlock startAtRule(StringView, TokenRange, bool, bool) override { return AtRuleBlock::StyleBlock; }
  void endAtRule() override {}
  bool startQualifiedRule(TokenRange, bool) override { ++rules; return true; }
  void endQualifiedRule() override {}
  void declaration(StringView, TokenRange, bool, uint32_t) override { ++decls; }
  int rules = 0, decls = 0;
};

void driveAllEntryPoints(const String& text) {
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(text.view());
  CountingHandler h;
  parseBlockContents(t->range(), h);
  parseDeclarationList(t->range(), h);
  parseRuleList(t->range(), h, true);
  parseRuleList(t->range(), h, false);
  parseSingleRule(t->range(), h);
  parseSingleDeclaration(t->range(), h);
  (void)CSSPropertyValueSet::parseDeclarations(text.view(), ParserContext())->cssText();
  auto set = CSSPropertyValueSet::create(ParserMode::Standards);
  set->setFromString(PropertyId::Color, AtomicString(), text.view(), false, ParserContext());
  set->setFromString(PropertyId::Variable, AtomicString("--x"), text.view(), false, ParserContext());
  (void)parseSelectorList(t->range(), {ParserMode::Standards, nullptr, true, false, true, true});
  (void)MediaQuerySet::parse(text.view())->serialize();
  (void)evaluateSupports(t->range(), ParserContext());
  (void)supportsConditionText(text.view());
}

std::string repeat(const char* s, int n) {
  std::string out;
  for (int i = 0; i < n; ++i) out += s;
  return out;
}

}  // namespace

// CSS Syntax 3 §5.4.4 with a stray top-level '}' (it never closes an enclosing block here, so it is an ordinary
// token). Expected values are Chrome 155's el.style.cssText (tests/probes/w0-css/stray_brace.chrome.json); before
// the fix each of these looped forever.
TEST(CSSParser, StrayBraceInDeclarationLists) {
  EXPECT_EQ(declarations("}"), String(""));
  EXPECT_EQ(declarations("color:red}"), String(""));
  EXPECT_EQ(declarations("color:red} background:blue"), String(""));
  EXPECT_EQ(declarations("color: red; } background: blue"), String("color: red;"));
  EXPECT_EQ(declarations("} color: red"), String(""));
  EXPECT_EQ(declarations("@media x } color: red"), String(""));
  EXPECT_EQ(declarations("a } color: red"), String(""));
  EXPECT_EQ(declarations("color: red; a } color: blue; width: 10px"), String("color: red; width: 10px;"));
  EXPECT_EQ(declarations("color: red; ] width: 10px"), String("color: red;"));
  EXPECT_EQ(declarations("color: red; ) width: 10px"), String("color: red;"));
  for (const char* text : {"}", "a }", "a { } }", "@media x }", "} } }", "--x: { } }"}) {
    RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
    CountingHandler h;
    parseBlockContents(t->range(), h);
    parseRuleList(t->range(), h, true);
    parseDeclarationList(t->range(), h);
  }
}

// CSS Syntax 3 §8.2 <declaration-value>, as Chrome 155 applies it to setProperty()
// (tests/probes/w0-css/declaration_value.chrome.json).
TEST(CSSProperties, DeclarationValueValidity) {
  ParserContext ctx;
  auto set = CSSPropertyValueSet::create(ParserMode::Standards);
  auto custom = [&](const char* v) { return set->setFromString(PropertyId::Variable, AtomicString("--x"), String::fromUtf8(v).view(), false, ctx); };
  auto color = [&](const char* v) { return set->setFromString(PropertyId::Color, AtomicString(), String::fromUtf8(v).view(), false, ctx); };
  EXPECT_FALSE(color("red }"));
  EXPECT_FALSE(color("red )"));
  EXPECT_FALSE(color("red ]"));
  EXPECT_FALSE(color("red !important"));
  EXPECT_TRUE(color("red"));
  EXPECT_TRUE(custom("{a;b}"));
  EXPECT_TRUE(custom("{a!important}"));
  EXPECT_TRUE(custom("(a;b)"));
  EXPECT_TRUE(custom("[a!b]"));
  EXPECT_FALSE(custom("a }"));
  EXPECT_FALSE(custom("[a)]"));
  EXPECT_FALSE(custom("{a)b}"));
  EXPECT_FALSE(custom("(a \"b\n)"));
  EXPECT_FALSE(custom("url(a b)"));
  EXPECT_FALSE(custom("a;b"));
  EXPECT_FALSE(custom("a ! b"));
  EXPECT_EQ(declarations("--x: a!b; --y: {a!b}; --z: (a;b)"), String("--y: {a!b}; --z: (a;b);"));
  EXPECT_TRUE(supportsDeclaration(u"--x", u"{a}"));
  EXPECT_FALSE(supportsDeclaration(u"color", u"red }"));
}

// ARCHITECTURE.md §2.4 recursion caps: selector arguments 64, media/supports/container conditions 256. Each of
// these overflowed the stack before the caps.
TEST(CSSParser, DeepNestingNeverOverflows) {
  auto rulesOf = [](const std::string& text) { return sheet(text.c_str())->rules().size(); };
  for (const char* fn : {":is(", ":not(", ":where(", ":host(", ":nth-child(1 of ", "::slotted("}) {
    EXPECT_EQ(rulesOf(repeat(fn, 10000) + "a" + repeat(")", 10000) + " {}"), 0u) << fn;
  }
  EXPECT_EQ(rulesOf(repeat(":is(", 64) + "a" + repeat(")", 64) + " {}"), 1u);
  EXPECT_EQ(rulesOf(repeat(":is(", 65) + "a" + repeat(")", 65) + " {}"), 0u);   // dropped, not forgiven
  EXPECT_EQ(rulesOf(":is(a, " + repeat(":is(", 65) + "a" + repeat(")", 65) + ") {}"), 0u);
  {
    std::string deep = repeat(":not(", 100000);
    RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(deep.c_str()).view());
    EXPECT_TRUE(parseSelectorList(t->range(), {ParserMode::Standards, nullptr, false, false, false, true}) == nullptr);
  }
  const int d = 30000;
  EXPECT_EQ(rulesOf("@media " + repeat("(", d) + "width" + repeat(")", d) + " { a {} }"), 1u);
  EXPECT_EQ(rulesOf("@media " + repeat("(not ", d) + "(width)" + repeat(")", d) + " { a {} }"), 1u);
  EXPECT_EQ(rulesOf("@supports " + repeat("(", d) + "color: red" + repeat(")", d) + " { a {} }"), 1u);
  EXPECT_EQ(rulesOf("@supports " + repeat("not (", d) + "color: red" + repeat(")", d) + " { a {} }"), 1u);
  EXPECT_EQ(rulesOf("@container " + repeat("(", d) + "width > 0px" + repeat(")", d) + " { a {} }"), 1u);
  EXPECT_EQ(rulesOf("@import \"a\" " + repeat("(", d) + ";"), 1u);
  EXPECT_EQ(rulesOf("@media " + repeat("(", d)), 0u);   // @media needs a block
  // Shallow conditions still evaluate; at the cap the innermost level becomes <general-enclosed>.
  MediaEnvironment env;
  EXPECT_TRUE(MediaQuerySet::parse(String::fromUtf8((repeat("(", 200) + "min-width: 1px" + repeat(")", 200)).c_str()).view())->evaluate(env));
  EXPECT_FALSE(MediaQuerySet::parse(String::fromUtf8((repeat("(", 300) + "min-width: 1px" + repeat(")", 300)).c_str()).view())->evaluate(env));
  EXPECT_TRUE(supportsConditionText(String::fromUtf8((repeat("(", 200) + "color: red" + repeat(")", 200)).c_str()).view()));
  // Deep {} nesting (kMaxBlockNesting) and deep blocks inside values.
  EXPECT_EQ(rulesOf(repeat("a{", 100000)), 1u);
  EXPECT_EQ(rulesOf("a { --x: " + repeat("(", 100000) + "}"), 1u);
  driveAllEntryPoints(String::fromUtf8((repeat("(", 100000) + repeat("[", 1000) + repeat("{", 1000)).c_str()));
}

// Truncation and corruption sweeps over every parser entry point, not only buildStyleSheet.
TEST(CSSParser, FuzzedInputsNeverHang) {
  const std::string seeds[] = {
      "color: red; background: url(a.png) no-repeat; --x: {a;b}; margin: 1px 2px !important; @media (x) { a {} }",
      "a:is(.b, #c > d)::before { color: red; & .e { width: calc(1px + 2%) } } @supports not (x: y) { b {} }",
      "screen and (min-width: 100px), print and (400px <= width <= 700px), not all and (monochrome)",
      "@import \"x.css\" layer(a) supports(display: grid) (width > 0); @namespace svg url(http://x); svg|a {}",
  };
  const char inserts[] = "}{)(][;:!@\"'\\/*,<>=&|~^$ \n";
  uint32_t rng = 12345;
  auto next = [&]() { return rng = rng * 1664525u + 1013904223u; };
  for (const std::string& seed : seeds) {
    for (size_t cut = 0; cut <= seed.size(); ++cut) driveAllEntryPoints(String::fromUtf8(seed.substr(0, cut).c_str()));
    for (int i = 0; i < 600; ++i) {
      std::string s = seed;
      int edits = 1 + next() % 4;
      for (int e = 0; e < edits; ++e) {
        size_t at = next() % (s.size() + 1);
        switch (next() % 3) {
          case 0: s.insert(at, 1, inserts[next() % (sizeof(inserts) - 1)]); break;
          case 1: if (at < s.size()) s.erase(at, 1); break;
          default: if (at < s.size()) s[at] = inserts[next() % (sizeof(inserts) - 1)]; break;
        }
      }
      driveAllEntryPoints(String::fromUtf8(s.c_str()));
    }
  }
}

// ---- the CSS Syntax 3 §5 entry points, observed through a recording handler -----------------------------------------

namespace {

class Recorder final : public ParserHandler {
 public:
  AtRuleBlock startAtRule(StringView name, TokenRange prelude, bool hasBlock, bool nested) override {
    log += "@" + String(name).toUtf8() + "(" + prelude.trimmed().serialize().toUtf8() + ")" + (hasBlock ? "{" : ";") + (nested ? "n" : "") + " ";
    return hasBlock ? AtRuleBlock::StyleBlock : AtRuleBlock::Ignore;
  }
  void endAtRule() override { log += "/@ "; }
  bool startQualifiedRule(TokenRange prelude, bool nested) override {
    log += "[" + prelude.trimmed().serialize().toUtf8() + "]" + (nested ? "n" : "") + " ";
    return true;
  }
  void endQualifiedRule() override { log += "/[] "; }
  void declaration(StringView name, TokenRange value, bool important, uint32_t) override {
    log += String(name).toUtf8() + ":" + value.serialize().toUtf8() + (important ? "!" : "") + " ";
  }
  std::string log;
};

std::string recorded(const char* css, void (*run)(TokenRange, ParserHandler&)) {
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(css).view());
  Recorder r;
  run(t->range(), r);
  return r.log;
}

}  // namespace

TEST(CSSParser, EntryPointsFollowSyntax3) {
  EXPECT_EQ(recorded("a{b:c}", [](TokenRange r, ParserHandler& h) { EXPECT_TRUE(parseSingleRule(r, h)); }), "[a] b:c /[] ");
  EXPECT_EQ(recorded(" a{b:c} d{}", [](TokenRange r, ParserHandler& h) { EXPECT_FALSE(parseSingleRule(r, h)); }), "");   // two rules
  EXPECT_EQ(recorded("", [](TokenRange r, ParserHandler& h) { EXPECT_FALSE(parseSingleRule(r, h)); }), "");
  EXPECT_EQ(recorded("a b", [](TokenRange r, ParserHandler& h) { EXPECT_FALSE(parseSingleRule(r, h)); }), "");        // no block
  EXPECT_EQ(recorded("@x y;", [](TokenRange r, ParserHandler& h) { EXPECT_TRUE(parseSingleRule(r, h)); }), "@x(y); /@ ");
  EXPECT_EQ(recorded("color : red !important", [](TokenRange r, ParserHandler& h) { EXPECT_TRUE(parseSingleDeclaration(r, h)); }), "color:red! ");
  EXPECT_EQ(recorded("color: red; width: 1px", [](TokenRange r, ParserHandler& h) { EXPECT_TRUE(parseSingleDeclaration(r, h)); }), "color:red; width: 1px ");
  EXPECT_EQ(recorded("a b", [](TokenRange r, ParserHandler& h) { EXPECT_FALSE(parseSingleDeclaration(r, h)); }), "");
  // Declaration lists skip what is not a declaration up to the next ';'.
  EXPECT_EQ(recorded("a:b; ;; c d; e:f !IMPORTANT; g:h ! important", parseDeclarationList), "a:b e:f! g:h! ");
  // Block contents also take nested rules and at-rules (the nested flag is set).
  EXPECT_EQ(recorded("a:b; &:hover{c:d} @media x{e:f} g:h", parseBlockContents), "a:b [&:hover]n c:d /[] @media(x){n e:f /@ g:h ");
  // Rule lists: qualified rules, at-rules, no declarations at the top.
  EXPECT_EQ(recorded("@a; b{} @c{d{}}", [](TokenRange r, ParserHandler& h) { parseRuleList(r, h, false); }), "@a(); /@ [b] /[] @c(){ [d] /[] /@ ");
}

TEST(CSSParser, SheetLevelRecovery) {
  // CDO/CDC are ignored at the top level, an unterminated block ends at EOF, @charset is only a hint.
  auto s = sheet("<!-- a{b:c} --> @charset \"x\"; d{e:f");
  ASSERT_EQ(s->rules().size(), 2u);
  EXPECT_EQ(s->rules()[1]->cssText(), String("d { }"));   // `e:f` is not a property
  // A rule inside an unknown at-rule block is skipped as a whole.
  EXPECT_EQ(sheet("@unknown { a { b: c } } p { color: red }")->rules().size(), 1u);
  // An escaped at-keyword is still that at-rule.
  EXPECT_EQ(sheet("@\\6d edia screen { a { color: red } }")->rules().size(), 1u);
  // !important with comments and case variants.
  auto imp = sheet("a { color: red ! /*c*/ IMPORTANT; width: 1px!important }");
  EXPECT_EQ(imp->rules()[0]->cssText(), String("a { color: red !important; width: 1px !important; }"));
  // Custom property values keep their tokens verbatim, including braces and semicolons inside blocks.
  auto cp = sheet("a { --x: {;} [;] (;) ; --y: 1 }");
  EXPECT_EQ(cp->rules()[0]->cssText(), String("a { --x: {;} [;] (;); --y: 1; }"));
}

TEST(CSSParser, AnPlusBGrammar) {
  struct Case { const char* text; bool ok; int a, b; };
  const Case cases[] = {{"odd", true, 2, 1}, {"EVEN", true, 2, 0}, {"2n+1", true, 2, 1}, {"-n+3", true, -1, 3}, {"n", true, 1, 0},
                        {"+n", true, 1, 0}, {"3", true, 0, 3}, {"-3", true, 0, -3}, {"2n - 1", true, 2, -1}, {"2n-1", true, 2, -1},
                        {"+ n", false, 0, 0}, {"2 n", false, 0, 0}, {"n- 1", true, 1, -1}, {"1n+ 2", true, 1, 2}, {"2n+ -1", false, 0, 0},
                        {"-n-1", true, -1, -1}, {"n+", false, 0, 0}, {"3.5", false, 0, 0}, {"2.5n", false, 0, 0}, {"", false, 0, 0}};
  for (const Case& c : cases) {
    RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(c.text).view());
    TokenRange r = t->range();
    auto nth = parseAnPlusB(r);
    r.consumeWhitespace();
    bool ok = nth && r.atEnd();
    EXPECT_EQ(ok, c.ok) << c.text;
    if (ok && c.ok) {
      EXPECT_EQ(nth->a, c.a) << c.text;
      EXPECT_EQ(nth->b, c.b) << c.text;
    }
  }
  NthData nth{2, 1, nullptr};
  EXPECT_TRUE(nth.matchesIndex(1));
  EXPECT_TRUE(nth.matchesIndex(5));
  EXPECT_FALSE(nth.matchesIndex(4));
  NthData down{-1, 3, nullptr};
  EXPECT_TRUE(down.matchesIndex(3) && down.matchesIndex(1));
  EXPECT_FALSE(down.matchesIndex(4));
}
