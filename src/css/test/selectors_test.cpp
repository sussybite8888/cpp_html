// css-selectors: the selector parser against Chrome 156 (tests/probes/css-selectors/selectors.chrome.json, made by
// tools/chrome/chrome_ref.mjs --probe tests/probes/css-selectors/selectors.js), a serialization round trip of every
// pseudo-class and pseudo-element, specificity, the stored representation, @page selectors, and truncation /
// corruption sweeps.
#include <iostream>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/css_rule.h"
#include "css/om/css_style_sheet.h"
#include "css/parser/tokenizer.h"
#include "css/selectors/selector_parser.h"
#include "framework/test.h"

using namespace web;
using namespace web::css;

namespace {

// The probe's contexts: "" top level, "nest"/"nest2" nested style rule, "ns" with @namespace ns url(urn:ns),
// "dns" with a default namespace urn:d as well.
struct Context {
  NamespaceMap ns, dns;
  Context() {
    ns.add(AtomicString("ns"), AtomicString("urn:ns"));
    dns.add(AtomicString(), AtomicString("urn:d"));
    dns.add(AtomicString("ns"), AtomicString("urn:ns"));
  }
};
const Context& contexts() {
  static Context c;
  return c;
}

RefPtr<const SelectorList> parseIn(const std::string& entry, ParserMode mode = ParserMode::Standards,
                                   std::string* selectorOut = nullptr) {
  std::string sel = entry;
  bool nested = false;
  const NamespaceMap* map = nullptr;
  for (const char* prefix : {"nest2:", "nest:", "ns:", "dns:"}) {
    std::string p(prefix);
    if (entry.compare(0, p.size(), p) != 0) continue;
    sel = entry.substr(p.size());
    nested = p[0] == 'n' && p[1] == 'e';
    if (p == "ns:") map = &contexts().ns;
    if (p == "dns:") map = &contexts().dns;
    break;
  }
  if (selectorOut) *selectorOut = sel;
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(sel).view());
  return parseSelectorList(t->range(), {mode, map, nested, false, false, true});
}

std::string serialized(const std::string& entry, ParserMode mode = ParserMode::Standards) {
  auto list = parseIn(entry, mode);
  return list ? list->serialize().toUtf8() : std::string("<invalid>");
}

RefPtr<const SelectorList> parse(const char* text, ParserMode mode = ParserMode::Standards, bool nested = false,
                                 const NamespaceMap* map = nullptr) {
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
  return parseSelectorList(t->range(), {mode, map, nested, false, false, true});
}

uint32_t specificity(const char* text) {
  auto l = parse(text);
  return l && l->size() ? l->at(0).specificity : 0xffffffffu;
}

// Probe entries whose mismatch is in An+B parsing (parser/an_plus_b, css-cssom-conditional's package).
// ":nth-child(-2147483648n-2147483649)": the "n-<digits>" unit form overflows int; Chrome rejects it, an_plus_b
// clamps to -2147483647 (the other overflow cases clamp in both).
constexpr size_t kKnownAnPlusBMismatches = 1;

const JsonValue& chrome() {
  static const JsonValue ref = [] {
    auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/css-selectors/selectors.chrome.json");
    if (!text) return JsonValue();
    auto parsed = JsonValue::parse(*text);
    return parsed ? *parsed : JsonValue();
  }();
  return ref;
}

}  // namespace

// CSSStyleRule.selectorText for every probe entry, or the rule dropped (null) when Chrome rejects the selector.
TEST(CSSSelectors, MatchesChromeSelectorText) {
  const JsonValue& ref = chrome();
  ASSERT_GE(ref.size(), 800u);
  size_t matched = 0;
  std::vector<std::string> mismatches;
  for (const auto& [entry, value] : ref.asObject()) {
    std::string want = value.isNull() ? "<invalid>" : value.asString();
    std::string got = serialized(entry);
    if (got == want) {
      ++matched;
    } else {
      mismatches.push_back(entry + " -> " + got + " (Chrome: " + want + ")");
    }
  }
  for (const std::string& m : mismatches) std::cerr << "  mismatch: " << m << "\n";
  // Each remaining mismatch is in An+B (parser/an_plus_b, owned by css-cssom-conditional), listed in the report.
  EXPECT_GE(matched, ref.size() - kKnownAnPlusBMismatches);
  std::cerr << "  " << matched << "/" << ref.size() << " selectors match Chrome\n";
}

// The same entries through the style sheet builder, exactly as the probe builds them (CSSStyleSheet + nested rules).
TEST(CSSSelectors, SheetRulesMatchChrome) {
  size_t matched = 0, total = 0;
  for (const auto& [entry, value] : chrome().asObject()) {
    std::string sel;
    (void)parseIn(entry, ParserMode::Standards, &sel);
    std::string prefix = entry.substr(0, entry.size() - sel.size());
    std::string text = sel + " {}";
    if (prefix == "nest:") text = ".p { " + sel + " {} }";
    if (prefix == "nest2:") text = ".p { .q { " + sel + " {} } }";
    if (prefix == "ns:") text = "@namespace ns url(urn:ns); " + text;
    if (prefix == "dns:") text = "@namespace url(urn:d); @namespace ns url(urn:ns); " + text;
    ParserContext ctx;
    RefPtr<CSSStyleSheet> sheet = CSSStyleSheet::createDetached(StringView(), ctx);
    buildStyleSheet(*sheet, String::fromUtf8(text).view(), true);
    const CSSRule* rule = nullptr;
    for (const auto& r : sheet->rules()) {
      if (r->type() == CSSRule::Type::Style) { rule = r.get(); break; }
    }
    for (int depth = prefix == "nest:" ? 1 : prefix == "nest2:" ? 2 : 0; depth > 0 && rule; --depth) {
      const auto& kids = static_cast<const CSSStyleRule*>(rule)->childRules();
      rule = kids.empty() ? nullptr : kids[0].get();
    }
    std::string got = rule ? static_cast<const CSSStyleRule*>(rule)->selectorText().toUtf8() : "<invalid>";
    std::string want = value.isNull() ? "<invalid>" : value.asString();
    ++total;
    if (got == want) ++matched;
    else std::cerr << "  sheet mismatch: " << entry << " -> " << got << " (Chrome: " << want << ")\n";
  }
  EXPECT_GE(matched, total - kKnownAnPlusBMismatches);
}

// Every pseudo-class and pseudo-element of pseudo.h, with its argument grammar, serializes back to the input
// (CSSOM §6.7.1). UA mode accepts the UA-only and not-yet-shipped names too.
TEST(CSSSelectors, EveryPseudoRoundTrips) {
  auto classArgs = [](PseudoClass p) -> std::string {
    switch (p) {
      case PseudoClass::Is: return "(a, .b)";
      case PseudoClass::Where: return "(.b > c)";
      case PseudoClass::Not: return "(#c, d e)";
      case PseudoClass::Has: return "(> d, + .e, f)";
      case PseudoClass::WebkitAny: return "(e, .f)";
      case PseudoClass::Dir: return "(rtl)";
      case PseudoClass::Lang: return "(en-US)";
      case PseudoClass::NthChild: return "(2n+1 of .x, y)";
      case PseudoClass::NthLastChild: return "(-n+3)";
      case PseudoClass::NthOfType: return "(2n)";
      case PseudoClass::NthLastOfType: return "(5)";
      case PseudoClass::State: return "(--foo)";
      case PseudoClass::HostFunction: return "(.h)";
      case PseudoClass::HostContext: return "(div.c)";
      case PseudoClass::HeadingFunction: return "(1, 2)";
      case PseudoClass::ActiveViewTransitionType: return "(slide, fade)";
      default: return "(x)";
    }
  };
  size_t classes = 0, elements = 0;
  for (uint16_t i = 0; i < static_cast<uint16_t>(PseudoClass::Unknown); ++i) {
    auto p = static_cast<PseudoClass>(i);
    std::string name(pseudoClassName(p));
    if (p == PseudoClass::PageFirst || p == PseudoClass::PageLeft || p == PseudoClass::PageRight ||
        p == PseudoClass::PageBlank)
      continue;   // @page only (parsePageSelectors)
    std::string text = ":" + name + (isPseudoClassFunctional(p) ? classArgs(p) : "");
    EXPECT_EQ(serialized(text, ParserMode::UserAgent), text);
    EXPECT_EQ(serialized("a" + text + ".z", ParserMode::UserAgent), "a" + text + ".z");
    auto l = parseIn(text, ParserMode::UserAgent);
    ASSERT_TRUE(l) << text;
    EXPECT_TRUE(l->at(0).rightmost->pseudoClass == p) << text;
    ++classes;
  }
  auto elementArgs = [](PseudoElement p) -> std::string {
    switch (p) {
      case PseudoElement::Highlight: return "(hl)";
      case PseudoElement::Part: return "(a b)";
      case PseudoElement::Slotted: return "(.s)";
      case PseudoElement::CueFunction: return "(.c, b)";
      case PseudoElement::ViewTransitionGroup: return "(*.a)";
      case PseudoElement::ViewTransitionImagePair: return "(root)";
      case PseudoElement::ViewTransitionOld: return "(n.c1.c2)";
      case PseudoElement::ScrollButton: return "(block-end)";
      case PseudoElement::Picker: return "(select)";
      default: return "(*)";
    }
  };
  for (uint8_t i = 0; i < static_cast<uint8_t>(PseudoElement::Unknown); ++i) {
    auto p = static_cast<PseudoElement>(i);
    std::string name(pseudoElementName(p));
    if (p == PseudoElement::WebkitCustom) name = "-webkit-datetime-edit";
    if (p == PseudoElement::InternalCustom) name = "-internal-input-suggested";
    std::string text = "::" + name + (isPseudoElementFunctional(p) ? elementArgs(p) : "");
    EXPECT_EQ(serialized(text, ParserMode::UserAgent), text);
    EXPECT_EQ(serialized("x.y" + text, ParserMode::UserAgent), "x.y" + text);
    auto l = parseIn(text, ParserMode::UserAgent);
    ASSERT_TRUE(l) << text;
    EXPECT_TRUE(l->at(0).rightmost->pseudoElement == p) << text;
    ++elements;
  }
  EXPECT_GE(classes, 121u);
  EXPECT_GE(elements, 50u);
  // Lookups are ASCII case-insensitive and respect the mode.
  EXPECT_TRUE(pseudoClassFromName(u"HOVER", false, ParserMode::Standards) == PseudoClass::Hover);
  EXPECT_TRUE(pseudoClassFromName(u"host", true, ParserMode::Standards) == PseudoClass::HostFunction);
  EXPECT_FALSE(pseudoClassFromName(u"-internal-list-box", false, ParserMode::Standards).has_value());
  EXPECT_TRUE(pseudoClassFromName(u"-internal-list-box", false, ParserMode::UserAgent).has_value());
  EXPECT_FALSE(pseudoClassFromName(u"first", false, ParserMode::UserAgent).has_value());
  EXPECT_FALSE(pseudoClassFromName(u"heading", false, ParserMode::Standards).has_value());
  EXPECT_TRUE(pseudoElementFromName(u"-webkit-anything", false, ParserMode::Standards) == PseudoElement::WebkitCustom);
  EXPECT_FALSE(pseudoElementFromName(u"-internal-x", false, ParserMode::Standards).has_value());
  EXPECT_FALSE(pseudoElementFromName(u"-webkit-", false, ParserMode::Standards).has_value());
}

// Arguments of the not-yet-shipped pseudo-classes (accepted in UA sheets) still follow their grammars.
TEST(CSSSelectors, ExperimentalArgumentGrammars) {
  EXPECT_EQ(serialized(":heading(1,2 , 3)", ParserMode::UserAgent), ":heading(1, 2, 3)");
  EXPECT_EQ(serialized(":heading(1.5)", ParserMode::UserAgent), "<invalid>");
  EXPECT_EQ(serialized(":heading(0)", ParserMode::UserAgent), "<invalid>");
  EXPECT_EQ(serialized(":heading(1,)", ParserMode::UserAgent), "<invalid>");
  EXPECT_EQ(serialized(":heading()", ParserMode::UserAgent), "<invalid>");
  EXPECT_EQ(serialized(":heading(1)", ParserMode::Standards), "<invalid>");
  EXPECT_EQ(serialized(":local-link:target-within:blank", ParserMode::UserAgent), ":local-link:target-within:blank");
  // UA sheets may qualify any pseudo-element (Blink's UA sheets do: ::-webkit-datetime-edit-year-field[disabled]).
  EXPECT_EQ(serialized("input::-webkit-datetime-edit-year-field[disabled]", ParserMode::UserAgent),
            "input::-webkit-datetime-edit-year-field[disabled]");
  EXPECT_EQ(serialized("input::-webkit-datetime-edit-year-field[disabled]"), "<invalid>");
  EXPECT_EQ(serialized("::-internal-reveal.reveal:hover", ParserMode::UserAgent), "::-internal-reveal.reveal:hover");
  EXPECT_EQ(serialized("::before b", ParserMode::UserAgent), "<invalid>");   // still the last compound
}

// Selectors 4 §16 with the :is/:not/:has maximum, :where zero, nth "of S", CSS Scoping's :host()/::slotted().
TEST(CSSSelectors, Specificity) {
  struct Case { const char* sel; uint32_t a, b, c; };
  const Case cases[] = {
      {"*", 0, 0, 0}, {"a", 0, 0, 1}, {".a", 0, 1, 0}, {"#a", 1, 0, 0}, {"[x]", 0, 1, 0}, {":hover", 0, 1, 0},
      {"::before", 0, 0, 1}, {"a::before", 0, 0, 2}, {"#a .b c", 1, 1, 1}, {"a:is(#x, .y)", 1, 0, 1},
      {":where(#x, .y) a", 0, 0, 1}, {":not(.a, #b)", 1, 0, 0}, {":has(> a, .b #c)", 1, 1, 0},
      {":nth-child(2n of #a, .b)", 1, 1, 0}, {":nth-of-type(2n)", 0, 1, 0}, {":host", 0, 1, 0},
      {":host(.a)", 0, 2, 0}, {":host-context(#a)", 1, 1, 0}, {"::slotted(.a)", 0, 1, 1},
      {"::part(a b)", 0, 0, 1}, {"a::part(x):hover", 0, 1, 2}, {":is()", 0, 0, 0}, {"&", 0, 0, 0},
      {":-webkit-any(#a)", 0, 1, 0}, {"input::-webkit-foo:hover", 0, 1, 2}, {"*|*.a", 0, 1, 0},
      {":is(:is(#a, .b), c)", 1, 0, 0}, {"::view-transition-group(*.a)", 0, 0, 1}, {"[a=b i]", 0, 1, 0},
  };
  for (const Case& c : cases) EXPECT_EQ(specificity(c.sel), packSpecificity(c.a, c.b, c.c)) << c.sel;
  // Saturation at 1023 per component.
  std::string many;
  for (int i = 0; i < 1100; ++i) many += ".a";
  EXPECT_EQ(specificity(many.c_str()), packSpecificity(0, 1023, 0));
  // `&` worth the parent's specificity (CSS Nesting 1 §5).
  auto nested = parse(".x:is(&) > b", ParserMode::Standards, true);
  ASSERT_TRUE(nested);
  ComplexSelectorView v = nested->at(0);
  EXPECT_EQ(v.specificity, packSpecificity(0, 1, 1));
  EXPECT_EQ(computeSpecificity(v.rightmost, v.length, packSpecificity(1, 0, 0)), packSpecificity(1, 1, 1));
  auto implicit = parse("b", ParserMode::Standards, true);   // "& b"
  ASSERT_TRUE(implicit);
  EXPECT_EQ(computeSpecificity(implicit->at(0).rightmost, implicit->at(0).length, packSpecificity(0, 2, 0)),
            packSpecificity(0, 2, 1));
  auto list = parse("a, #b, .c");
  ASSERT_TRUE(list);
  EXPECT_EQ(list->maximumSpecificity(), packSpecificity(1, 0, 0));
}

// Chrome's cascade order for selectors of known specificity (tests/probes/css-selectors/specificity.chrome.json):
// :-webkit-any() counts one pseudo-class, a top-level & counts nothing.
TEST(CSSSelectors, SpecificityMatchesChromeCascade) {
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/css-selectors/specificity.chrome.json");
  ASSERT_TRUE(text.has_value());
  auto ref = JsonValue::parse(*text);
  ASSERT_TRUE(ref.has_value());
  ASSERT_GE(ref->size(), 20u);
  for (const auto& [key, value] : ref->asObject()) {
    size_t vs = key.find(" vs ");
    ASSERT_NE(vs, std::string::npos);
    std::string s = key.substr(0, vs), r = key.substr(vs + 4);
    uint32_t a = specificity(s.c_str()), b = specificity(r.c_str());
    ASSERT_NE(a, 0xffffffffu) << s;
    ASSERT_NE(b, 0xffffffffu) << r;
    EXPECT_EQ(std::string(a > b ? "S" : "R"), value.asString()) << key;
  }
}

// The stored form documented in selector.h.
TEST(CSSSelectors, Representation) {
  {
    auto l = parse("div > p.A#b[Href=\"x\" i]");
    ASSERT_TRUE(l);
    ComplexSelectorView v = l->at(0);
    ASSERT_EQ(v.length, 5u);
    EXPECT_TRUE(v.rightmost[0].match == SelectorMatch::AttributeEquals);
    EXPECT_EQ(v.rightmost[0].name, AtomicString("Href"));
    EXPECT_EQ(v.rightmost[0].lowerName, AtomicString("href"));
    EXPECT_TRUE(v.rightmost[0].namespaceURI.isEmpty() && !v.rightmost[0].namespaceURI.isNull());
    EXPECT_TRUE(v.rightmost[0].attributeCase == AttributeCase::Insensitive);
    EXPECT_TRUE(v.rightmost[1].match == SelectorMatch::Id);
    EXPECT_EQ(v.rightmost[2].value, AtomicString("A"));
    EXPECT_TRUE(v.rightmost[3].match == SelectorMatch::Tag && v.rightmost[3].relation == Combinator::Child);
    EXPECT_TRUE(v.rightmost[4].match == SelectorMatch::Tag && v.rightmost[4].isLastInComplex);
    EXPECT_TRUE(v.rightmost[0].relation == Combinator::SubSelector);
  }
  {
    // Shadow-crossing pseudo-elements split the compound (implicit universal when nothing precedes).
    auto l = parse("a:hover::part(x y):focus, ::slotted(b)::before, input::placeholder");
    ASSERT_TRUE(l);
    ComplexSelectorView v = l->at(0);
    ASSERT_EQ(v.length, 4u);
    EXPECT_TRUE(v.rightmost[0].pseudoClass == PseudoClass::Focus);
    EXPECT_TRUE(v.rightmost[1].pseudoElement == PseudoElement::Part);
    EXPECT_TRUE(v.rightmost[1].relation == Combinator::ShadowPseudo);
    EXPECT_EQ(v.rightmost[1].identList.size(), 2u);
    EXPECT_TRUE(v.rightmost[2].pseudoClass == PseudoClass::Hover);
    EXPECT_TRUE(v.rightmost[3].match == SelectorMatch::Tag);
    ComplexSelectorView w = l->at(1);
    ASSERT_EQ(w.length, 3u);
    EXPECT_TRUE(w.rightmost[0].pseudoElement == PseudoElement::Before);
    EXPECT_TRUE(w.rightmost[1].pseudoElement == PseudoElement::Slotted && w.rightmost[1].relation == Combinator::ShadowPseudo);
    EXPECT_TRUE(w.rightmost[2].match == SelectorMatch::Universal);
    EXPECT_EQ(w.rightmost[1].argument->serialize(), String("b"));
    EXPECT_TRUE(l->at(2).rightmost[0].relation == Combinator::ShadowPseudo);
    EXPECT_EQ(l->serialize(), String("a:hover::part(x y):focus, ::slotted(b)::before, input::placeholder"));
  }
  {
    // :has() arguments carry relative combinators on their leftmost entry.
    auto l = parse(":has(> a b, c, ~ d)");
    ASSERT_TRUE(l);
    const SelectorList& arg = *l->at(0).rightmost->argument;
    ASSERT_EQ(arg.size(), 3u);
    EXPECT_TRUE(arg.at(0).rightmost[1].relation == Combinator::RelativeChild);
    EXPECT_TRUE(arg.at(0).rightmost[0].relation == Combinator::Descendant);
    EXPECT_TRUE(arg.at(1).rightmost[0].relation == Combinator::RelativeDescendant);
    EXPECT_TRUE(arg.at(2).rightmost[0].relation == Combinator::RelativeSubsequentSibling);
  }
  {
    // Nested rules get an explicit leading & (CSS Nesting 1 §3.1).
    auto l = parse("> a, b &, + c", ParserMode::Standards, true);
    ASSERT_TRUE(l);
    EXPECT_EQ(l->serialize(), String("& > a, b &, & + c"));
    EXPECT_TRUE(l->hasNesting());
    EXPECT_TRUE(l->at(0).rightmost[1].match == SelectorMatch::Nesting);
    EXPECT_TRUE(l->at(0).rightmost[0].relation == Combinator::Child);
  }
  {
    // Namespaces: default namespace on implicit universals, prefixes resolved to URIs.
    const NamespaceMap& m = contexts().dns;
    auto l = parse(".x, ns|a, *|b, |c, [ns|y], [*|z], :host(.h)", ParserMode::Standards, false, &m);
    ASSERT_TRUE(l);
    EXPECT_EQ(l->serialize(), String(".x, ns|a, *|b, |c, [ns|y], [*|z], :host(.h)"));
    EXPECT_TRUE(l->at(0).rightmost[1].match == SelectorMatch::Universal);
    EXPECT_EQ(l->at(0).rightmost[1].namespaceURI, AtomicString("urn:d"));
    EXPECT_EQ(l->at(1).rightmost[0].namespaceURI, AtomicString("urn:ns"));
    EXPECT_TRUE(l->at(2).rightmost[0].namespaceURI.isNull());
    EXPECT_TRUE(l->at(3).rightmost[0].namespaceURI.isEmpty() && !l->at(3).rightmost[0].namespaceURI.isNull());
    EXPECT_EQ(l->at(4).rightmost[0].namespaceURI, AtomicString("urn:ns"));
    EXPECT_TRUE(l->at(5).rightmost[0].namespaceURI.isNull());
    EXPECT_EQ(l->at(5).rightmost[1].namespaceURI, AtomicString("urn:d"));   // the compound's implicit universal
    EXPECT_EQ(l->at(6).rightmost[0].argument->at(0).length, 1u);   // no implicit universal inside :host()
    auto bad = parse("svg|a", ParserMode::Standards, false, &m);
    EXPECT_FALSE(bad);
  }
  {
    auto l = parse(":nth-last-child(-2n+3 of .a)");
    ASSERT_TRUE(l);
    const NthData& n = *l->at(0).rightmost->nth;
    EXPECT_EQ(n.a, -2);
    EXPECT_EQ(n.b, 3);
    ASSERT_TRUE(n.of);
    EXPECT_EQ(n.of->serialize(), String(".a"));
    auto vt = parse("::view-transition-old(*.a.b)");
    ASSERT_TRUE(vt);
    EXPECT_EQ(vt->at(0).rightmost->value, AtomicString("*"));
    EXPECT_EQ(vt->at(0).rightmost->identList.size(), 2u);
    auto empty = parse(":is(:bogus)");
    ASSERT_TRUE(empty);
    EXPECT_TRUE(empty->at(0).rightmost->argument->empty());
  }
  // The top-level list is never forgiving unless the caller asks.
  EXPECT_FALSE(parse("a, :bogus"));
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(u"a, :bogus, b");
  auto forgiving = parseSelectorList(t->range(), {ParserMode::Standards, nullptr, false, false, true, true});
  ASSERT_TRUE(forgiving);
  EXPECT_EQ(forgiving->serialize(), String("a, b"));
  RefPtr<const TokenizedText> t2 = TokenizedText::tokenize(u"> a, b::before");
  EXPECT_FALSE(parseSelectorList(t2->range(), {ParserMode::Standards, nullptr, false, true, false, true}) == nullptr);
  EXPECT_TRUE(parseSelectorList(t2->range(), {ParserMode::Standards, nullptr, false, false, false, false}) == nullptr);
}

// CSS Paged Media 3 §4.2.
TEST(CSSSelectors, PageSelectors) {
  auto page = [](const char* text) -> std::string {
    RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
    auto l = parsePageSelectors(t->range());
    return l ? l->serialize().toUtf8() : std::string("<invalid>");
  };
  EXPECT_EQ(page(":first"), ":first");
  EXPECT_EQ(page("Name:LEFT:first, :right"), "Name:left:first, :right");
  EXPECT_EQ(page(""), "");
  EXPECT_EQ(page("a :first"), "<invalid>");
  EXPECT_EQ(page(":hover"), "<invalid>");
  EXPECT_EQ(page(": first"), "<invalid>");
  EXPECT_EQ(page("a b"), "<invalid>");
  EXPECT_EQ(page("a,"), "<invalid>");
  RefPtr<const TokenizedText> t = TokenizedText::tokenize(u"name:first:left");
  auto l = parsePageSelectors(t->range());
  ASSERT_TRUE(l);
  EXPECT_EQ(l->at(0).specificity, packSpecificity(1, 1, 1));
}

// Serialization is a fixed point: parsing what we serialize gives the same text back.
TEST(CSSSelectors, SerializationIsStable) {
  size_t checked = 0;
  for (const auto& [entry, value] : chrome().asObject()) {
    std::string sel;
    auto first = parseIn(entry, ParserMode::Standards, &sel);
    if (!first) continue;
    std::string text = first->serialize().toUtf8();
    std::string prefix = entry.substr(0, entry.size() - sel.size());
    if (prefix == "nest:" || prefix == "nest2:") prefix = "nest:";
    EXPECT_EQ(serialized(prefix + text), text) << entry;
    ++checked;
  }
  EXPECT_GE(checked, 500u);
}

// Truncations and single-byte corruptions of every probe selector, in every context and mode, never crash, and
// whatever parses serializes.
TEST(CSSSelectors, TruncatedAndCorruptSelectorsNeverCrash) {
  const char corrupt[] = {'(', ')', '[', ']', ':', ',', '|', '*', '\\', '"', '&', '>', ' ', '.', '#', '\0'};
  size_t parsed = 0, total = 0;
  auto drive = [&](const std::string& text) {
    for (ParserMode mode : {ParserMode::Standards, ParserMode::UserAgent, ParserMode::Quirks}) {
      for (const char* ctx : {"", "nest:", "dns:"}) {
        auto l = parseIn(ctx + text, mode);
        ++total;
        if (l) {
          ++parsed;
          (void)l->serialize();
          for (size_t i = 0; i < l->size(); ++i) EXPECT_GT(l->at(i).length, 0u);
        }
      }
    }
    RefPtr<const TokenizedText> t = TokenizedText::tokenize(String::fromUtf8(text).view());
    (void)parsePageSelectors(t->range());
  };
  for (const auto& [entry, value] : chrome().asObject()) {
    std::string sel;
    (void)parseIn(entry, ParserMode::Standards, &sel);
    for (size_t n = 0; n < sel.size(); ++n) drive(sel.substr(0, n));
    for (size_t i = 0; i < sel.size(); i += 3) {
      std::string s = sel;
      s[i] = corrupt[(i / 3) % (sizeof(corrupt) - 1)];
      drive(s);
    }
  }
  EXPECT_GT(parsed, 1000u);
  EXPECT_GT(total, 20000u);
  // Deep and wide inputs stay bounded (the 64-deep argument cap; ARCHITECTURE.md §2.4).
  std::string deep;
  for (int i = 0; i < 2000; ++i) deep += ":is(:not(::slotted(:host(:nth-child(1 of ";
  EXPECT_FALSE(parse(deep.c_str()));
  std::string wide;
  for (int i = 0; i < 5000; ++i) wide += ":is(a, b):where(.c) ";
  wide += "x";
  auto w = parse(wide.c_str());
  ASSERT_TRUE(w);
  EXPECT_EQ(w->at(0).length, 10001u);
}
