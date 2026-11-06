// css-values tests: units, math functions (parse, type, simplify, serialize, evaluate), the value definition
// syntax engine, basic-type consumers and quirks, <position>, <image>, <easing-function>, generic shorthands,
// the Chrome property set, a table test over every enabled property, the Chrome probe
// (tests/probes/css-values/chrome.json, made by tests/probes/css-values/probe.js) and untrusted-input sweeps.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/property_value_set.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/values/calc.h"
#include "css/values/consume.h"
#include "css/values/image_value.h"
#include "css/values/units.h"
#include "css/values/value_grammar.h"
#include "framework/test.h"

using namespace web;
using namespace web::css;

namespace {

// el.style.setProperty(name, value); el.style.getPropertyValue(name).
std::string setGet(const std::string& name, const std::string& value, ParserMode mode = ParserMode::Standards) {
  String n = String::fromUtf8(name);
  PropertyId id = parsablePropertyId(n.view(), mode == ParserMode::UserAgent);
  if (id == PropertyId::Invalid) return "";
  ParserContext ctx;
  ctx.mode = mode;
  auto set = CSSPropertyValueSet::create(mode);
  AtomicString custom(n.view());
  set->setFromString(id, custom, String::fromUtf8(value).view(), false, ctx);
  return (id == PropertyId::Variable ? set->getCustomPropertyValue(custom) : set->getPropertyValue(id)).toUtf8();
}

bool supports(const std::string& name, const std::string& value) {
  return supportsDeclaration(String::fromUtf8(name).view(), String::fromUtf8(value).view());
}

std::vector<std::vector<std::string>> probeRows(const std::string& file) {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/css-values/" + file);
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
    if (cells.size() == 4) rows.push_back(cells);
    start = end + 1;
  }
  return rows;
}

}  // namespace

TEST(CSSValues, ChromeProbe) {
  auto rows = probeRows("chrome.json");
  ASSERT_GE(rows.size(), 300u);
  size_t exact = 0, total = 0;
  for (const auto& row : rows) {
    std::string got = setGet(row[0], row[1]);
    std::string sup = supports(row[0], row[1]) ? "true" : "false";
    total += 2;
    exact += got == row[3];
    exact += sup == row[2];
    if (got != row[3] || sup != row[2])
      std::printf("  mismatch: %s: %s -> supports %s (chrome %s), value \"%s\" (chrome \"%s\")\n", row[0].c_str(),
                  row[1].c_str(), sup.c_str(), row[2].c_str(), got.c_str(), row[3].c_str());
  }
  double pct = 100.0 * double(exact) / double(total);
  std::printf("  css-values probe: %zu/%zu exact (%.2f%%)\n", exact, total, pct);
  // Floor measured by css-values: 746/754 (WORKPLAN: >= 98%). Besides 1__qem (contract request), fit-content() and
  // font-variant-numeric order, the misses are normal forms the props-* packages own: animation-range offsets and
  // an omitted end (`cover`), and url() inside a cursor's image-set().
  EXPECT_GE(pct, 98.9);
}

namespace {

struct ChromeRow { std::string name, initial; bool supported = false, computed = false; };

std::vector<ChromeRow> chromeProperties() {
  std::vector<ChromeRow> out;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/src/css/properties/chrome_properties.json");
  if (!text) return out;
  auto json = JsonValue::parse(*text);
  if (!json) return out;
  const JsonValue& props = json->get("properties");
  if (!props.isArray()) return out;
  for (const JsonValue& p : props.asArray()) {
    ChromeRow r;
    r.name = p.get("name").asString("");
    r.supported = p.get("supported").asBool(false);
    r.computed = p.get("computed").asBool(false);
    r.initial = p.get("initial").asString("");
    out.push_back(r);
  }
  return out;
}

}  // namespace

// Every enabled property parses and serializes a valid value and rejects an invalid one (WORKPLAN css-values).
TEST(CSSValues, EveryEnabledProperty) {
  std::vector<ChromeRow> rows = chromeProperties();
  ASSERT_GT(rows.size(), 600u);
  std::unordered_map<std::string, std::string> chromeInitial;
  for (const auto& r : rows) chromeInitial[r.name] = r.initial;
  size_t checked = 0, failures = 0;
  for (size_t i = 2; i < kPropertyCount; ++i) {
    auto id = static_cast<PropertyId>(i);
    if (!isEnabled(id) || isInternal(id)) continue;
    std::string name(propertyName(id));
    std::vector<std::string> candidates;
    if (!chromeInitial[name].empty()) candidates.push_back(chromeInitial[name]);
    if (propertyMeta(id).initial && *propertyMeta(id).initial && std::string_view(propertyMeta(id).initial).rfind("see ", 0))
      candidates.push_back(propertyMeta(id).initial);   // not "see individual properties"
    for (PropertyId l : longhandsOf(id)) {
      std::string ln(propertyName(l));
      if (!chromeInitial[ln].empty()) candidates.push_back(chromeInitial[ln]);
    }
    for (const char* c : {"none", "auto", "normal", "0", "1", "red", "0px", "12px serif"}) candidates.push_back(c);
    // `all` takes only CSS-wide keywords; every other property must accept a value of its own grammar.
    if (id == PropertyId::All) candidates = {"inherit"};
    std::string valid, got;
    for (const auto& c : candidates) {
      if (id != PropertyId::All && cssWideKeywordFromName(String::fromUtf8(c).view())) continue;
      got = setGet(name, c);
      if (!got.empty() && supports(name, c)) {
        valid = c;
        break;
      }
    }
    ++checked;
    bool ok = !valid.empty();
    // Every <type> and <'property'> the grammar reaches resolves (gen_css_properties.py --check reports the same).
    for (const std::string& ref : grammarForProperty(id)->unresolvedReferences()) {
      std::printf("  %s: unresolved reference %s\n", name.c_str(), ref.c_str());
      ok = false;
    }
    // The serialization round-trips: parsing it again gives the same text.
    if (ok && setGet(name, got) != got) ok = false;
    // Grammatical CSS that no property accepts (block tokens, an unknown function, over-long lists and
    // mismatched component types), so a grammar that accepts anything shows up.
    std::string accepted;
    for (const char* bad : {"{}", "1px }", "foo(1px)", "1px 2px 3px 4px 5px 6px red", "red red red red red red red 1px",
                            "\"x\", 1px", "1px / / 2px", "1px,, 2px", "url(a.png) 1s red 2deg", "-1px -1px -1px -1px -1s"}) {
      if (!setGet(name, bad).empty() || supports(name, bad)) accepted = bad;
    }
    if (!ok || !accepted.empty()) {
      ++failures;
      std::printf("  %s: valid \"%s\" -> \"%s\"%s%s\n", name.c_str(), valid.c_str(), got.c_str(),
                  accepted.empty() ? "" : " invalid value accepted: ", accepted.c_str());
    }
  }
  std::printf("  %zu enabled properties, %zu without a valid round-tripping value\n", checked, failures);
  // Chrome's computed initial values are specified values too: the grammar must accept nearly all of them.
  size_t initials = 0, accepted = 0;
  for (const auto& r : rows) {
    PropertyId id = parsablePropertyId(String::fromUtf8(r.name).view(), false);
    if (!r.computed || r.initial.empty() || id == PropertyId::Invalid || isShorthand(id)) continue;
    ++initials;
    if (supports(r.name, r.initial)) ++accepted;
    else std::printf("  chrome initial rejected: %s: %s\n", r.name.c_str(), r.initial.c_str());
  }
  std::printf("  chrome initial values accepted: %zu/%zu\n", accepted, initials);
  EXPECT_GE(accepted + 1, initials);   // only -webkit-text-orientation: vertical-right (an alias here) is rejected
  EXPECT_EQ(failures, 0u);
}

namespace {

RefPtr<const CSSValue> longhand(const std::string& prop, const std::string& text, ParserMode mode = ParserMode::Standards) {
  ParserContext ctx;
  ctx.mode = mode;
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
  return parseLonghandValue(propertyIdFromName(std::string_view(prop)), t->range(), ctx);
}

std::string calcText(const std::string& text, uint32_t cats, bool anchor = false) {
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
  TokenRange r = t->range();
  CalcParseOptions o{cats, {}, true, anchor, true, anchor};
  auto v = parseMathFunction(r, o, ParserContext{});
  r.consumeWhitespace();
  return v && r.atEnd() ? v->cssText().toUtf8() : "<invalid>";
}

constexpr uint32_t kLen = consume::categoryBit(UnitCategory::Length);
constexpr uint32_t kLenPct = kLen | consume::categoryBit(UnitCategory::Percent);
constexpr uint32_t kNum = consume::categoryBit(UnitCategory::Number);
constexpr uint32_t kAngle = consume::categoryBit(UnitCategory::Angle);

struct TestResolver final : CalcResolver {
  double lengthToPx(double v, Unit u) const override { return u == Unit::Em ? v * 16 : toCanonical(v, u); }
  std::optional<double> percentageBase() const override { return 200; }
  double siblingIndex() const override { return 3; }
};

double evalText(const std::string& text, uint32_t cats) {
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
  TokenRange r = t->range();
  auto v = parseMathFunction(r, {cats, {}, true, false, false, false}, ParserContext{});
  return v ? evaluateCalc(v->root(), TestResolver()) : -12345;
}

}  // namespace

TEST(CSSValues, Units) {
  EXPECT_TRUE(unitFromName(std::string_view("PX")) == Unit::Px);
  EXPECT_TRUE(unitFromName(std::string_view("__qem")) == Unit::QuirkyEm);
  EXPECT_FALSE(unitFromName(std::string_view("pxx")).has_value());
  EXPECT_EQ(unitName(Unit::KHz), std::string_view("khz"));
  EXPECT_NEAR(toCanonical(1, Unit::In), 96, 1e-9);
  EXPECT_NEAR(toCanonical(1, Unit::Turn), 360, 1e-9);
  EXPECT_NEAR(toCanonical(250, Unit::Ms), 0.25, 1e-12);
  EXPECT_NEAR(toCanonical(96, Unit::Dpi), 1, 1e-12);
  EXPECT_FALSE(isAbsolute(Unit::Em));
  EXPECT_TRUE(categoryOf(Unit::Fr) == UnitCategory::Flex);
}

TEST(CSSValues, CalcTypes) {
  CalcType len = CalcType::forUnit(Unit::Px), pct = CalcType::forUnit(Unit::Percentage);
  CalcType sum = CalcType::add(len, pct);
  EXPECT_TRUE(sum.valid && sum.percentHint == CalcType::kLength);
  EXPECT_TRUE(sum.matches(UnitCategory::Length, true));
  EXPECT_FALSE(sum.matches(UnitCategory::Length, false));
  EXPECT_FALSE(CalcType::add(len, CalcType::forUnit(Unit::Deg)).valid);
  EXPECT_TRUE(CalcType::multiply(len, CalcType::forUnit(Unit::Px).inverted()).isNumber());
  EXPECT_FALSE(CalcType::multiply(len, len).matches(UnitCategory::Length, true));
}

TEST(CSSValues, CalcParseSimplifySerialize) {
  EXPECT_EQ(calcText("calc(10px + 5px)", kLen), "calc(15px)");
  EXPECT_EQ(calcText("calc(10px - 5%)", kLenPct), "calc(-5% + 10px)");
  EXPECT_EQ(calcText("calc(1px - 2 * (2em + 3%))", kLenPct), "calc(-6% - 4em + 1px)");
  EXPECT_EQ(calcText("calc(1em * sibling-index() + 1px)", kLen), "calc(1px + (1em * sibling-index()))");
  EXPECT_EQ(calcText("calc(max(10px, 1em) / 2 + 1px)", kLen), "calc(1px + (0.5 * max(10px, 1em)))");
  EXPECT_EQ(calcText("min(1em, 2em)", kLen), "min(1em, 2em)");
  EXPECT_EQ(calcText("clamp(none, 1em, 10px)", kLen), "min(1em, 10px)");
  EXPECT_EQ(calcText("round(up, 10.5px, 1px)", kLen), "calc(11px)");
  EXPECT_EQ(calcText("round(to-zero, 1em, 1px)", kLen), "round(to-zero, 1em, 1px)");
  EXPECT_EQ(calcText("calc(1px / 0)", kLen), "calc(infinity * 1px)");
  EXPECT_EQ(calcText("calc(-infinity * 1px)", kLen), "calc(-infinity * 1px)");
  EXPECT_EQ(calcText("calc(sin(30deg))", kNum), "calc(0.5)");
  EXPECT_EQ(calcText("calc(cos(0))", kNum), "calc(1)");
  EXPECT_EQ(calcText("atan2(1, 1)", kAngle), "calc(45deg)");
  EXPECT_EQ(calcText("calc(10px / 1px)", kNum), "calc(10px / 1px)");
  EXPECT_EQ(calcText("progress(5px, 0px, 20px)", kNum), "calc(0.25)");
  EXPECT_EQ(calcText("calc-size(auto, size * 2)", kLen), "calc-size(auto, 2 * size)");
  EXPECT_EQ(calcText("anchor(--a 50%, 10px)", kLen, true), "anchor(--a 50%, 10px)");
  EXPECT_EQ(calcText("anchor(top)", kLen), "<invalid>");   // anchor() not allowed here
  // Type errors and syntax errors.
  EXPECT_EQ(calcText("calc(1px + 1)", kLen), "<invalid>");
  EXPECT_EQ(calcText("calc(1px+1px)", kLen), "<invalid>");
  EXPECT_EQ(calcText("calc(1px -1px)", kLen), "<invalid>");
  EXPECT_EQ(calcText("calc(2px * 3px)", kLen), "<invalid>");
  EXPECT_EQ(calcText("sqrt(4px)", kLen), "<invalid>");
  EXPECT_EQ(calcText("calc()", kLen), "<invalid>");
  EXPECT_EQ(calcText("round(10.5px)", kLen), "<invalid>");
  EXPECT_EQ(calcText("calc(1foo)", kLen), "<invalid>");
}

TEST(CSSValues, CalcEvaluate) {
  EXPECT_NEAR(evalText("calc(50% + 1em)", kLenPct), 116, 1e-9);
  EXPECT_NEAR(evalText("calc(sibling-index() * 2px)", kLen), 6, 1e-9);
  EXPECT_NEAR(evalText("clamp(10px, 1em, 12px)", kLen), 12, 1e-9);
  EXPECT_NEAR(evalText("mod(-7px, 3px)", kLen), 2, 1e-9);
  EXPECT_NEAR(evalText("rem(-7px, 3px)", kLen), -1, 1e-9);
  EXPECT_NEAR(evalText("round(down, 1.5em, 10px)", kLen), 20, 1e-9);
  EXPECT_NEAR(evalText("hypot(3em, 4em)", kLen), 80, 1e-9);
  EXPECT_NEAR(evalText("calc(1em * sign(-1em))", kLen), -16, 1e-9);
  EXPECT_TRUE(std::isnan(evalText("calc(1px * (1em - 1em) / (1em - 1em))", kLen)));
}

TEST(CSSValues, GrammarEngine) {
  auto parse = [](const char* syntax, const char* text) {
    auto g = ValueGrammar::compile(syntax);
    RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
    auto v = g->parse(t->range(), ParserContext{});
    return v ? v->cssText().toUtf8() : std::string("<invalid>");
  };
  EXPECT_EQ(parse("a || b || c", "c a"), "a c");                 // canonical (grammar) order
  EXPECT_EQ(parse("a && b", "b a"), "a b");
  EXPECT_EQ(parse("a && b", "a"), "<invalid>");
  EXPECT_EQ(parse("a && b?", "a"), "a");
  EXPECT_EQ(parse("<length>{2,3}", "1px 2px 3px"), "1px 2px 3px");
  EXPECT_EQ(parse("<length>{2,3}", "1px"), "<invalid>");
  EXPECT_EQ(parse("<length>#", "1px, 2px"), "1px, 2px");
  EXPECT_EQ(parse("<length>#", "1px,"), "<invalid>");
  EXPECT_EQ(parse("<length>#{2}", "1px, 2px, 3px"), "<invalid>");
  EXPECT_EQ(parse("<length> [ / <length> ]?", "1px / 2px"), "1px / 2px");
  EXPECT_EQ(parse("foo( <length> , <length>? )", "foo(1px)"), "foo(1px)");
  EXPECT_EQ(parse("foo( <length> , <length>? )", "FOO(1px, 2px)"), "foo(1px, 2px)");
  EXPECT_EQ(parse("foo( <length> , <length>? )", "foo(1px,)"), "<invalid>");
  EXPECT_EQ(parse("foo( <length>? , <length> )", "foo(, 1px)"), "<invalid>");
  EXPECT_EQ(parse("[ a | b ]!", "a"), "a");
  EXPECT_EQ(parse("[ a? b? ]!", ""), "<invalid>");
  EXPECT_EQ(parse("<integer [1,∞]>", "0"), "<invalid>");
  EXPECT_EQ(parse("<number [0,1]>", "0.5"), "0.5");
  EXPECT_EQ(parse("<position> | <length>", "left 10px"), "left 10px");   // backtracks out of one-value position
  EXPECT_EQ(parse("[ <length> , ]* <ident>", "1px, 2px, auto"), "1px, 2px, auto");
  EXPECT_FALSE(ValueGrammar::compile("[ a | ")->valid());
  // Every enabled property's grammar compiles and refers only to known productions and properties.
  for (size_t i = 2; i < kPropertyCount; ++i) {
    auto id = static_cast<PropertyId>(i);
    if (!isEnabled(id)) continue;
    const ValueGrammar* g = grammarForProperty(id);
    if (!g->syntax().empty() && !g->valid()) std::printf("  does not compile: %s\n", std::string(propertyName(id)).c_str());
    EXPECT_TRUE(g->syntax().empty() || g->valid());
  }
}

TEST(CSSValues, ConsumersAndQuirks) {
  EXPECT_TRUE(longhand("width", "10") == nullptr);
  EXPECT_EQ(longhand("width", "10", ParserMode::Quirks)->cssText(), String("10px"));
  EXPECT_TRUE(longhand("width", "calc(10)", ParserMode::Quirks) == nullptr);   // never inside functions
  EXPECT_TRUE(longhand("line-height", "10", ParserMode::Quirks)->is<CSSNumericValue>());
  EXPECT_EQ(longhand("color", "ff0000", ParserMode::Quirks)->cssText(), String("rgb(255, 0, 0)"));
  EXPECT_TRUE(longhand("color", "ff0000") == nullptr);
  EXPECT_TRUE(longhand("fill", "ff0000", ParserMode::Quirks) == nullptr);   // not a quirky-color property
  EXPECT_TRUE(longhand("margin-top", "1__qem", ParserMode::UserAgent)->is<CSSNumericValue>());
  auto pos = longhand("object-position", "top");
  ASSERT_TRUE(pos && pos->is<CSSPairValue>());
  EXPECT_TRUE(pos->to<CSSPairValue>().first().isKeyword(Keyword::Center));
  EXPECT_EQ(setGet("object-position", "bottom 10px right 20%"), "right 20% bottom 10px");
  EXPECT_EQ(setGet("object-position", "left left"), "");
  EXPECT_EQ(setGet("aspect-ratio", "calc(4 / 2)"), "calc(2) / 1");  // Chrome 156 keeps the math function (props-box-display probe)
  EXPECT_EQ(setGet("aspect-ratio", "calc(1 + 1) / 2"), "calc(2) / 2");
  EXPECT_EQ(setGet("aspect-ratio", "calc(16 / 9)"), "calc(1.77778) / 1");
  EXPECT_EQ(setGet("transition-timing-function", "steps(2, jump-end)"), "steps(2)");
  EXPECT_EQ(setGet("transition-timing-function", "linear(0, 0.3, 1 80%, 1)"), "linear(0 0%, 0.3 40%, 1 80%, 1 100%)");
  EXPECT_EQ(setGet("font-family", "  Foo   Bar , sans-serif"), "\"Foo Bar\", sans-serif");
  EXPECT_EQ(setGet("grid-template-columns", "[a  b] 1fr"), "[a b] 1fr");
  EXPECT_EQ(setGet("width", "anchor-size(width)"), "anchor-size(width)");
  EXPECT_EQ(setGet("clip-path", "path(evenodd, \"M0 0L10,10 20 20a5 5 0 0110 10z\")"),
            "path(evenodd, \"M 0 0 L 10 10 L 20 20 a 5 5 0 0 1 10 10 Z\")");
  EXPECT_EQ(setGet("clip-path", "path(\"L 0 0\")"), "");
  EXPECT_EQ(setGet("color", "anchor-size(width)"), "");
}

TEST(CSSValues, Images) {
  EXPECT_EQ(setGet("background-image", "linear-gradient(to right, red 0 50%, blue)"),
            "linear-gradient(to right, red 0px, red 50%, blue)");
  EXPECT_EQ(setGet("background-image", "repeating-radial-gradient(circle closest-corner at 0 0, red, blue 10%)"),
            "repeating-radial-gradient(circle closest-corner at 0px 0px, red, blue 10%)");
  EXPECT_EQ(setGet("background-image", "conic-gradient(in oklch longer hue, red, blue)"),
            "conic-gradient(in oklch longer hue, red, blue)");
  EXPECT_EQ(setGet("background-image", "radial-gradient(circle 10%, red, blue)"), "");
  EXPECT_EQ(setGet("background-image", "linear-gradient(red, 10%)"), "");
  EXPECT_EQ(setGet("background-image", "linear-gradient(red, 10%, 20%, blue)"), "");
  EXPECT_EQ(setGet("background-image", "image-set(\"a.png\" 2x, url(b.png) 192dpi)"),
            "image-set(url(\"a.png\") 2x, url(\"b.png\") 192dpi)");
  EXPECT_EQ(setGet("background-image", "element(#a)"), "");
  EXPECT_EQ(setGet("background-image", "-webkit-gradient(linear, left top, right bottom, color-stop(0.2, red))"),
            "-webkit-gradient(linear, 0% 0%, 100% 100%, color-stop(0.2, red))");
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(u"linear-gradient(45deg, red, blue 30%)");
  TokenRange r = t->range();
  auto g = parseGradient(r, ParserContext{});
  ASSERT_TRUE(g && g->is<CSSGradientValue>());
  EXPECT_EQ(g->to<CSSGradientValue>().data().stops.size(), 2u);
}

TEST(CSSValues, GenericShorthands) {
  ParserContext ctx;
  auto set = CSSPropertyValueSet::parseDeclarations(u"border: 2px dashed; transition: opacity 1s, color; gap: 3px", ctx);
  EXPECT_EQ(set->getPropertyValue(PropertyId::BorderRightWidth), String("2px"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::BorderBottomStyle), String("dashed"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::Border), String("2px dashed"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::TransitionDuration), String("1s, 0s"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::Transition), String("opacity 1s, color"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::ColumnGap), String("3px"));
  EXPECT_EQ(setGet("border-radius", "1px 2px / 3px"), "1px 2px / 3px");
  EXPECT_EQ(setGet("border-top-left-radius", "1px 3px"), "1px 3px");
  EXPECT_EQ(setGet("margin-inline", "1px 1px"), "1px");
  EXPECT_EQ(setGet("outline", "1px solid red"), "red solid 1px");
  EXPECT_EQ(setGet("all", "unset"), "unset");
  EXPECT_EQ(setGet("margin", "1px var(--a)"), "1px var(--a)");
  EXPECT_EQ(setGet("--x", "  a  {b}  "), "a  {b}");
  EXPECT_EQ(setGet("border", "1px 2px solid"), "");
  EXPECT_GT(longhandsOf(PropertyId::All).size(), 400u);
  // Longhands to shorthand: the text expands back to the same longhands, or is empty (Chrome 156 results).
  auto shorthandOf = [](const char16_t* css, PropertyId shorthand) {
    return CSSPropertyValueSet::parseDeclarations(css, ParserContext{})->getPropertyValue(shorthand).toUtf8();
  };
  EXPECT_EQ(shorthandOf(u"alignment-baseline: central; baseline-shift: 3px", PropertyId::VerticalAlign), "");
  EXPECT_EQ(shorthandOf(u"vertical-align: middle; baseline-shift: 2px", PropertyId::VerticalAlign), "");
  EXPECT_EQ(shorthandOf(u"alignment-baseline: auto; baseline-shift: 0px", PropertyId::VerticalAlign), "");
  EXPECT_EQ(shorthandOf(u"vertical-align: sub", PropertyId::VerticalAlign), "sub");
  EXPECT_EQ(shorthandOf(u"container-name: a; container-type: size", PropertyId::Container), "a / size");
  EXPECT_EQ(shorthandOf(u"container-name: a; container-type: normal", PropertyId::Container), "a");
  EXPECT_EQ(shorthandOf(u"container: none / size", PropertyId::ContainerType), "size");
  EXPECT_EQ(shorthandOf(u"marker-start: url(#a); marker-mid: none; marker-end: none", PropertyId::Marker), "");
  EXPECT_EQ(shorthandOf(u"marker: url(#a)", PropertyId::Marker), "url(\"#a\")");
  EXPECT_EQ(shorthandOf(u"offset-distance: 10px; offset-position: normal; offset-path: none; offset-rotate: auto; "
                        u"offset-anchor: auto", PropertyId::Offset), "none 10px");
  EXPECT_EQ(shorthandOf(u"grid-row-start: 1; grid-row-end: 2", PropertyId::GridRow), "1 / 2");
  EXPECT_EQ(shorthandOf(u"grid-row: span 2 / a", PropertyId::GridRow), "span 2 / a");
  EXPECT_NE(shorthandOf(u"grid-row: 1", PropertyId::GridRowEnd), "1");   // grid-row-end stays auto
  EXPECT_EQ(shorthandOf(u"marker: url(#a)", PropertyId::MarkerEnd), "url(\"#a\")");
  EXPECT_EQ(shorthandOf(u"grid-row: a", PropertyId::GridRowEnd), "a");
  EXPECT_EQ(shorthandOf(u"grid-area: 1 / 2 / 3 / 4", PropertyId::GridArea), "1 / 2 / 3 / 4");
  EXPECT_EQ(shorthandOf(u"place-items: first baseline legacy left", PropertyId::PlaceItems), "baseline legacy left");
  EXPECT_EQ(setGet("grid-column-start", "span 2"), "span 2");
  EXPECT_EQ(setGet("grid-column-start", "a 2"), "2 a");
  EXPECT_EQ(setGet("grid-column-start", "span a 2"), "span 2 a");
  EXPECT_EQ(setGet("align-self", "first baseline"), "baseline");
  EXPECT_EQ(setGet("align-self", "last baseline"), "last baseline");
}

// Every generic shorthand's serialization of longhands set one at a time re-parses to the same longhands.
TEST(CSSValues, ShorthandSerializationRoundTrips) {
  const char* pool[] = {"none", "auto", "normal", "0", "1", "2", "red", "10px", "50%", "1s", "hidden", "solid", "a",
                        "--a", "x", "block", "center", "url(\"a.png\")", "inset", "10deg", "start", "wrap", "column"};
  size_t checked = 0, failures = 0;
  for (size_t i = 2; i < kPropertyCount; ++i) {
    auto sh = static_cast<PropertyId>(i);
    if (!isEnabled(sh) || isInternal(sh) || !isShorthand(sh) || sh == PropertyId::All) continue;
    std::span<const PropertyId> longhands = longhandsOf(sh);
    if (longhands.size() > 8) continue;
    for (size_t k = 0; k < longhands.size(); ++k) {
      for (const char* value : pool) {
        std::string css;
        for (size_t j = 0; j < longhands.size(); ++j) {
          RefPtr<const CSSValue> init = initialValueOf(longhands[j]);
          std::string v = j == k ? value : init ? init->cssText().toUtf8() : "";
          if (!v.empty()) css += std::string(propertyName(longhands[j])) + ": " + v + "; ";
        }
        auto set = CSSPropertyValueSet::parseDeclarations(String::fromUtf8(css).view(), ParserContext{});
        String text = set->getPropertyValue(sh);
        if (text.isEmpty()) continue;
        ++checked;
        auto again = CSSPropertyValueSet::create(ParserMode::Standards);
        again->setFromString(sh, AtomicString(), text.view(), false, ParserContext{});
        for (PropertyId l : longhands) {
          String a = set->getPropertyValue(l), b = again->getPropertyValue(l);
          RefPtr<const CSSValue> init = initialValueOf(l);
          if (a.isEmpty() && init) a = init->cssText();
          if (b == String("initial") && init) b = init->cssText();
          if (a == b) continue;
          ++failures;
          std::printf("  %s: \"%s\" from {%s} sets %s to \"%s\", not \"%s\"\n", std::string(propertyName(sh)).c_str(),
                      text.toUtf8().c_str(), css.c_str(), std::string(propertyName(l)).c_str(), b.toUtf8().c_str(),
                      a.toUtf8().c_str());
          break;
        }
      }
    }
  }
  std::printf("  shorthand serializations checked: %zu, not round-tripping: %zu\n", checked, failures);
  EXPECT_GT(checked, 300u);
  EXPECT_EQ(failures, 0u);
}

// Blink's math-function limits: 100 nested functions or parentheses parse, 101 do not; terms are unlimited.
TEST(CSSValues, CalcLimits) {
  auto nest = [](int n, const std::string& open, const std::string& close) {
    std::string s;
    for (int i = 0; i < n; ++i) s += open;
    s += "1px";
    for (int i = 0; i < n; ++i) s += close;
    return s;
  };
  EXPECT_TRUE(supports("width", nest(100, "calc(", ")")));
  EXPECT_FALSE(supports("width", nest(101, "calc(", ")")));
  EXPECT_TRUE(supports("width", "calc" + nest(100, "(", ")")));
  EXPECT_FALSE(supports("width", "calc" + nest(101, "(", ")")));
  EXPECT_TRUE(supports("width", nest(100, "min(", ")")));
  EXPECT_FALSE(supports("width", nest(101, "min(", ")")));
  std::string plus = "calc(1px", times = "calc(1px", args = "min(1px";
  for (int i = 1; i < 5000; ++i) {
    plus += " + 1px";
    times += " * 1";
    args += ", 1px";
  }
  EXPECT_EQ(setGet("width", plus + ")"), "calc(5000px)");
  EXPECT_EQ(setGet("width", times + ")"), "calc(1px)");
  EXPECT_EQ(setGet("width", args + ")"), "calc(1px)");
  for (int i = 5000; i < 20000; ++i) plus += " + 1em";
  EXPECT_EQ(setGet("width", plus + ")"), "calc(15000em + 5000px)");
}

// vertical-align takes Chrome's values (CSS 2.1 plus -webkit-baseline-middle) and places them in the
// alignment-baseline / baseline-shift longhands; baseline-source stays independent, as in Chrome.
TEST(CSSValues, VerticalAlign) {
  for (const char* v : {"text-top", "text-bottom", "-webkit-baseline-middle", "middle", "sub", "super", "top",
                        "bottom", "baseline", "10px", "-10%", "calc(1px + 1em)"}) {
    EXPECT_EQ(setGet("vertical-align", v), std::string(v) == "calc(1px + 1em)" ? "calc(1em + 1px)" : v);
    EXPECT_TRUE(supports("vertical-align", v));
  }
  for (const char* v : {"first", "last middle", "middle 10px", "central", "center", "auto", "alphabetic", "hanging"})
    EXPECT_FALSE(supports("vertical-align", v));
  ParserContext ctx;
  auto set = CSSPropertyValueSet::parseDeclarations(u"baseline-source: last; vertical-align: text-top", ctx);
  EXPECT_EQ(set->getPropertyValue(PropertyId::AlignmentBaseline), String("text-top"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::BaselineSource), String("last"));
  set = CSSPropertyValueSet::parseDeclarations(u"vertical-align: 3px", ctx);
  EXPECT_EQ(set->getPropertyValue(PropertyId::BaselineShift), String("3px"));
  EXPECT_EQ(set->getPropertyValue(PropertyId::VerticalAlign), String("3px"));
}

// Long lists are matched iteratively: thousands of items stay valid (box-shadow pixel art, long transforms).
TEST(CSSValues, LongLists) {
  auto repeat = [](const std::string& item, const std::string& sep, int n) {
    std::string out;
    for (int i = 0; i < n; ++i) out += (i ? sep : "") + item;
    return out;
  };
  std::string shadows = repeat("red 1px 2px 0px 0px", ", ", 1000);
  EXPECT_EQ(setGet("box-shadow", shadows), shadows);
  std::string transforms = repeat("rotate(1deg)", " ", 500);
  EXPECT_EQ(setGet("transform", transforms), transforms);
  std::string tracks = repeat("[a] 1fr", " ", 500);
  EXPECT_EQ(setGet("grid-template-columns", tracks), tracks);
  std::string images = repeat("url(\"a.png\")", ", ", 1000);
  EXPECT_EQ(setGet("background-image", images), images);
  std::string families = repeat("a", ", ", 2000);
  EXPECT_EQ(setGet("font-family", families), families);
  // A list whose greedy reading fails still backtracks: the last item belongs to the trailing <line-names>.
  EXPECT_EQ(setGet("grid-template-columns", "[a] 1fr [b] 2fr [c]"), "[a] 1fr [b] 2fr [c]");
  EXPECT_EQ(setGet("margin", "1px 2px 3px 4px 5px"), "");
  // A long list whose greedy reading fails falls back to the bounded search and is rejected, not slow or a crash.
  EXPECT_EQ(setGet("grid-template-columns", repeat("[a] 1fr", " ", 3000) + " red"), "");
  EXPECT_EQ(setGet("box-shadow", repeat("1px 1px", ", ", 3000) + ", 1s"), "");
  EXPECT_EQ(setGet("transform", repeat("scale(1) translate(1px)", " ", 2000) + " x"), "");
}

TEST(CSSValues, ChromePropertySet) {
  EXPECT_TRUE(isEnabled(PropertyId::FontWidth));            // shipped as font-stretch
  EXPECT_TRUE(parsablePropertyId(u"font-stretch", false) == PropertyId::FontWidth);
  EXPECT_FALSE(isShorthand(PropertyId::BoxShadow));         // a longhand in Chrome
  EXPECT_TRUE(parsablePropertyId(u"app-region", false) != PropertyId::Invalid);
  EXPECT_TRUE(parsablePropertyId(u"-internal-forced-color", false) == PropertyId::Invalid);
  EXPECT_TRUE(parsablePropertyId(u"-internal-forced-color", true) != PropertyId::Invalid);
  EXPECT_TRUE(parsablePropertyId(u"text-align-all", false) == PropertyId::Invalid);   // not shipped by Chrome
}

// Untrusted input: truncations and corruptions of valid values never crash and stay bounded.
TEST(CSSValues, HostileInputSweep) {
  const char* seeds[] = {
      "calc(1px + (2em * min(3%, max(4px, clamp(1px, 2px, 3px)))) / 2)", "linear-gradient(to left top in oklch longer hue, red 1px 2px, 30%, blue)",
      "radial-gradient(circle closest-side at left 10px top 20px, red, blue)", "image-set(\"a\" 1x type(\"x\"), url(b) 2dppx)",
      "-webkit-gradient(radial, 1 2, 3, 4 5, 6, from(red), color-stop(0.5, blue))", "shape(nonzero from 0 0, arc to 1px 1px of 2px cw large rotate 3deg, close)",
      "polygon(evenodd, 1px 2px, 3% 4%)", "inset(1px 2px round 3px / 4px)", "linear(0, 0.5 20% 30%, 1)",
      "repeat(auto-fill, [a] minmax(1px, 1fr) [b])", "anchor(--a top, anchor(--b bottom, 1px))", "calc-size(calc-size(auto, size), size + 1px)"};
  const char* props[] = {"width", "background-image", "clip-path", "transition-timing-function", "grid-template-columns",
                         "left", "transform", "border-radius", "font", "transition", "background", "mask"};
  const char* junk[] = {"(", ")", ",", "/", "calc(", "[", "\"", "{", "!", "-", "+", "1e400px", "\\", "#", "%"};
  size_t runs = 0;
  for (const char* seed : seeds) {
    std::string s(seed);
    for (size_t cut = 0; cut <= s.size(); ++cut) {
      for (const char* p : props) {
        setGet(p, s.substr(0, cut));
        ++runs;
      }
      for (const char* j : junk) setGet("width", s.substr(0, cut) + j + s.substr(cut));
    }
  }
  // Deep nesting and long lists are bounded (the matcher's step budget, calc depth).
  std::string deep;
  for (int i = 0; i < 2000; ++i) deep += "calc(";
  deep += "1px";
  EXPECT_EQ(setGet("width", deep), "");
  std::string many;
  for (int i = 0; i < 3000; ++i) many += "a b c d e f g h i j ";
  setGet("animation", many);
  setGet("grid-template-areas", many);
  std::string longList = "a";
  for (int i = 0; i < 100000; ++i) longList += ", a";
  EXPECT_EQ(setGet("will-change", longList), "");   // over the matcher's step budget: rejected, not a crash
  std::string shortList = "a";
  for (int i = 0; i < 200; ++i) shortList += ", a";
  EXPECT_EQ(setGet("will-change", shortList), shortList);
  EXPECT_GT(runs, 1000u);
}

// The UA sheets' declarations all parse (a dropped UA declaration changes every page).
TEST(CSSValues, UserAgentSheetDeclarations) {
  size_t total = 0, failed = 0;
  for (const char* file : {"html.css", "quirks.css", "forced_colors.css"}) {
    auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/third_party/chromium-ua/" + file);
    ASSERT_TRUE(text.has_value());
    std::string s;
    for (size_t i = 0; i < text->size(); ++i) {   // strip comments
      if (text->compare(i, 2, "/*") == 0) {
        size_t e = text->find("*/", i + 2);
        if (e == std::string::npos) break;
        i = e + 1;
        continue;
      }
      s += (*text)[i];
    }
    // Innermost blocks hold declarations: split them at ';' and the first ':'.
    for (size_t open = s.find('{'); open != std::string::npos; open = s.find('{', open + 1)) {
      size_t close = s.find('}', open);
      size_t next = s.find('{', open + 1);
      if (close == std::string::npos || (next != std::string::npos && next < close)) continue;
      std::string body = s.substr(open + 1, close - open - 1);
      size_t start = 0;
      while (start < body.size()) {
        size_t semi = body.find(';', start);
        if (semi == std::string::npos) semi = body.size();
        std::string decl = body.substr(start, semi - start);
        start = semi + 1;
        size_t colon = decl.find(':');
        if (colon == std::string::npos) continue;
        auto trim = [](std::string x) {
          while (!x.empty() && std::isspace(static_cast<unsigned char>(x.front()))) x.erase(x.begin());
          while (!x.empty() && std::isspace(static_cast<unsigned char>(x.back()))) x.pop_back();
          return x;
        };
        std::string name = trim(decl.substr(0, colon)), value = trim(decl.substr(colon + 1));
        size_t bang = value.find("!important");
        if (bang != std::string::npos) value = trim(value.substr(0, bang));
        // html.css keeps one `-internal-auto-base(x !important, y)` that Chrome rejects too (its comment says so).
        if (name.empty() || value.empty() || name.find(' ') != std::string::npos || std::count(value.begin(), value.end(), '(') != std::count(value.begin(), value.end(), ')'))
          continue;
        ParserContext ua;
        ua.mode = ParserMode::UserAgent;
        PropertyId id = parsablePropertyId(String::fromUtf8(name).view(), true);
        if (id == PropertyId::Invalid) continue;
        std::vector<CSSPropertyValue> out;
        RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(value).view());
        ++total;
        if (!parseDeclarationValue(id, AtomicString(String::fromUtf8(name).view()), t->range(), false, ua, out)) {
          ++failed;
          std::printf("  UA declaration rejected (%s): %s: %s\n", file, name.c_str(), value.c_str());
        }
      }
    }
  }
  std::printf("  UA declarations: %zu, rejected %zu\n", total, failed);
  EXPECT_GT(total, 500u);
  EXPECT_EQ(failed, 0u);
}
