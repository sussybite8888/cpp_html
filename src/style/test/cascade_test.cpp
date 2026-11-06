// style-cascade unit tests (WORKPLAN §6): cascade order (origins x importance x context x inline x layers x scope x
// specificity x order), revert / revert-layer / revert-rule, var() / if() / attr() / env() / @function edge cases and
// cycles, registered properties, nesting, @scope, @layer, @starting-style, sheet collection (media, disabled,
// alternate, adoptedStyleSheets), pseudo styles, StyleAdjuster rules, units, the matched-properties cache,
// inheritance of every inherited property via the registry, the getComputedStyle Chrome probe
// (tests/probes/style-cascade) and the enumeration order, and hostile-input sweeps.
#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "base/file.h"
#include "base/json.h"
#include "css/om/css_style_sheet.h"
#include "css/parser/tokenizer.h"
#include "css/properties/property_parser.h"
#include "css/properties/property_registry.h"
#include "css/selectors/selector_parser.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/character_data.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/builder/style_builder.h"
#include "style/cascade.h"
#include "style/computed/computed_style_declaration.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"
#include "style/fonts/font_face.h"
#include "style/fonts/font_face_set.h"
#include "style/matched_properties_cache.h"
#include "style/rule_set.h"
#include "style/style_adjuster.h"
#include "style/style_engine.h"
#include "style/ua_stylesheets.h"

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
  explicit Page(const char16_t* markup) : Page(String(markup)) {}
  ~Page() {
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element* el(const char* id) const { return doc->getElementById(AtomicString(id)); }
  std::string value(const char* id, const char* property, const char* pseudo = "") const {
    dom::Element* e = el(id);
    if (!e) return "<missing element>";
    RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*e, String(pseudo));
    return d->getPropertyValue(String(property)).toUtf8();
  }
  void update() { engine->recalcStyle(); }
};

std::vector<std::vector<std::string>> chromeRows(const char* file = "chrome.json") {
  std::vector<std::vector<std::string>> rows;
  auto text = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/style-cascade/" + file);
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

std::vector<std::string> split(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t start = 0;
  while (true) {
    size_t i = s.find(sep, start);
    out.push_back(s.substr(start, i == std::string::npos ? std::string::npos : i - start));
    if (i == std::string::npos) break;
    start = i + 1;
  }
  return out;
}

CascadePriority prio(CascadeOrigin origin, bool important, uint16_t layer = CascadePriority::kUnlayered,
                     bool isInline = false, uint16_t context = 0xFFFF, uint32_t position = 0,
                     uint16_t scopeDistance = CascadePriority::kUnscoped) {
  return CascadePriority::make(origin, important, context, isInline, false, false, layer, scopeDistance, position);
}

}  // namespace

// --- CascadePriority: the style.md §4 encoding --------------------------------------------------------------------

TEST(CascadeOrder, OriginsAndImportance) {
  using O = CascadeOrigin;
  // Cascade 5 §6.2: UA < User < Author < Animation < !Author < !User < !UA < Transition.
  const std::vector<CascadePriority> order = {prio(O::UserAgent, false), prio(O::User, false), prio(O::Author, false),
                                              prio(O::Animation, false), prio(O::Author, true), prio(O::User, true),
                                              prio(O::UserAgent, true), prio(O::Transition, false)};
  for (size_t i = 0; i + 1 < order.size(); ++i) EXPECT_TRUE(order[i] < order[i + 1]) << i;
  EXPECT_TRUE(prio(O::PresentationalHint, false, 0) < prio(O::Author, false, 1));
  EXPECT_TRUE(prio(O::PresentationalHint, false).origin() == O::Author);
  EXPECT_TRUE(prio(O::UserAgent, true).isImportant());
  EXPECT_FALSE(prio(O::Animation, false).isImportant());
  EXPECT_TRUE(prio(O::Transition, false).origin() == O::Transition);
}

TEST(CascadeOrder, LayeredImportantBeatsUnlayeredImportantWhichBeatsInlineNormal) {
  CascadePriority layeredImportant = prio(CascadeOrigin::Author, true, 1);
  CascadePriority unlayeredImportant = prio(CascadeOrigin::Author, true);
  CascadePriority inlineNormal = prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, true);
  EXPECT_TRUE(unlayeredImportant < layeredImportant);
  EXPECT_TRUE(inlineNormal < unlayeredImportant);
  // Normal declarations: later layers win, unlayered beats every layer, inline beats all rules.
  EXPECT_TRUE(prio(CascadeOrigin::Author, false, 1, false, 0xFFFF, 900) < prio(CascadeOrigin::Author, false, 2));
  EXPECT_TRUE(prio(CascadeOrigin::Author, false, 2, false, 0xFFFF, 900) < prio(CascadeOrigin::Author, false));
  EXPECT_TRUE(prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, false, 0xFFFF, 900) < inlineNormal);
  // Important: earlier layers win; inline important beats rule important of the same context.
  EXPECT_TRUE(prio(CascadeOrigin::Author, true, 2) < prio(CascadeOrigin::Author, true, 1));
  EXPECT_TRUE(unlayeredImportant < prio(CascadeOrigin::Author, true, CascadePriority::kUnlayered, true));
}

TEST(CascadeOrder, ShadowContextsInvertForImportant) {
  const uint16_t outer = CascadePriority::treeContextOrderForDepth(0);
  const uint16_t inner = CascadePriority::treeContextOrderForDepth(1);
  // Cascade 5 §6.1 Context: the outer context wins for normal declarations, the inner one for important ones.
  EXPECT_TRUE(prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, false, inner) <
              prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, false, outer));
  EXPECT_TRUE(prio(CascadeOrigin::Author, true, CascadePriority::kUnlayered, false, outer) <
              prio(CascadeOrigin::Author, true, CascadePriority::kUnlayered, false, inner));
  // Context outranks layers and inline style.
  EXPECT_TRUE(prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, true, inner) <
              prio(CascadeOrigin::Author, false, 1, false, outer));
}

TEST(CascadeOrder, ScopeProximityAndPositionEncoding) {
  // The encoding keeps proximity (nearer wins, unscoped lowest) above position; the resolver folds proximity into
  // position below specificity, as Chrome does (Cascade.ScopeProximityAndLimits).
  EXPECT_TRUE(prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, false, 0xFFFF, 5, 3) <
              prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, false, 0xFFFF, 1, 1));
  EXPECT_TRUE(prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, false, 0xFFFF, 9) <
              prio(CascadeOrigin::Author, false, CascadePriority::kUnlayered, false, 0xFFFF, 0, 40));
  EXPECT_TRUE(prio(CascadeOrigin::Author, false, 1, false, 0xFFFF, 1) < prio(CascadeOrigin::Author, false, 1, false, 0xFFFF, 2));
  CascadePriority a = prio(CascadeOrigin::Author, false, 3);
  CascadePriority b = prio(CascadeOrigin::Author, false, 3, false, 0xFFFF, 7, 2);
  EXPECT_EQ(a.layerKey(), b.layerKey());
  EXPECT_NE(a.layerKey(), prio(CascadeOrigin::Author, false, 4).layerKey());
}

// --- the cascade end to end ---------------------------------------------------------------------------------------

TEST(Cascade, ImportanceLayersAndInlineStyle) {
  Page p(u"<!DOCTYPE html><style>"
         u"@layer base, theme;"
         u"@layer theme { #a { color: rgb(1, 0, 0) !important; margin-left: 1px } }"
         u"@layer base { #a { color: rgb(2, 0, 0) !important; margin-left: 2px; margin-right: 2px } }"
         u"#a { color: rgb(3, 0, 0) !important; margin-left: 3px }"
         u"#a.x.y { margin-top: 9px } div { margin-top: 1px !important }"
         u"#b { color: rgb(5, 0, 0) !important } @layer l { #b { margin-left: 7px !important } }"
         u"</style><div id=a class='x y' style='color: rgb(4, 0, 0); margin-left: 4px; margin-right: 4px !important'></div>"
         u"<div id=b style='color: rgb(6, 0, 0) !important; margin-left: 8px'></div>");
  // A layered !important declaration (the earliest layer) beats an unlayered !important one, which beats inline
  // normal style.
  EXPECT_EQ(p.value("a", "color"), "rgb(2, 0, 0)");
  // Inline normal style beats every rule's normal declaration, whatever its specificity or layer.
  EXPECT_EQ(p.value("a", "margin-left"), "4px");
  EXPECT_EQ(p.value("a", "margin-right"), "4px");
  EXPECT_EQ(p.value("a", "margin-top"), "1px");  // importance beats specificity
  // Inline !important beats rule !important of the same context; a layered !important rule beats inline normal.
  EXPECT_EQ(p.value("b", "color"), "rgb(6, 0, 0)");
  EXPECT_EQ(p.value("b", "margin-left"), "7px");
}

TEST(Cascade, SpecificityThenOrderOfAppearance) {
  Page p(u"<!DOCTYPE html><style>"
         u"#a { margin-left: 1px } .c { margin-left: 2px } div { margin-left: 3px }"
         u".c { margin-top: 1px } .d { margin-top: 2px } .c { margin-top: 3px }"
         u":is(#a, .c) { margin-right: 5px } #a.c { margin-right: 6px } :where(#a) { margin-bottom: 7px } div { margin-bottom: 8px }"
         u"</style><div id=a class='c d'></div>");
  EXPECT_EQ(p.value("a", "margin-left"), "1px");
  EXPECT_EQ(p.value("a", "margin-top"), "3px");
  EXPECT_EQ(p.value("a", "margin-right"), "6px");
  EXPECT_EQ(p.value("a", "margin-bottom"), "8px");  // :where() has no specificity
}

TEST(Cascade, LayerOrderingNestedAnonymousAndStatements) {
  // Cascade 5 §6.4.3: sublayers come before their parent's own declarations; anonymous layers are unique.
  Page p(u"<!DOCTYPE html><style>"
         u"@layer a { #x { margin-left: 1px; margin-top: 1px !important } @layer b { #x { margin-left: 2px; margin-top: 2px !important } } }"
         u"@layer { #x { margin-right: 3px } } @layer { #x { margin-right: 4px } }"
         u"@layer c.d { #x { padding-left: 5px } } @layer c { #x { padding-left: 6px } }"
         u"</style><div id=x></div>");
  EXPECT_EQ(p.value("x", "margin-left"), "1px");   // a's own declarations beat a.b
  EXPECT_EQ(p.value("x", "margin-top"), "2px");    // ... and a.b wins for important ones
  EXPECT_EQ(p.value("x", "margin-right"), "4px");  // the later anonymous layer
  EXPECT_EQ(p.value("x", "padding-left"), "6px");
  CascadeLayerMap layers;
  uint32_t a = layers.declarePath(CascadeLayerMap::kRoot, AtomicString("a"));
  uint32_t ab = layers.declarePath(CascadeLayerMap::kRoot, AtomicString("a.b"));
  uint32_t anon = layers.declareAnonymous(CascadeLayerMap::kRoot);
  uint32_t z = layers.declarePath(CascadeLayerMap::kRoot, AtomicString("z"));
  layers.finalize();
  EXPECT_LT(layers.orderOf(ab), layers.orderOf(a));
  EXPECT_LT(layers.orderOf(a), layers.orderOf(anon));
  EXPECT_LT(layers.orderOf(anon), layers.orderOf(z));
  EXPECT_EQ(layers.orderOf(CascadeLayerMap::kRoot), CascadePriority::kUnlayered);
  EXPECT_EQ(layers.fullName(ab).toUtf8(), "a.b");
  EXPECT_EQ(layers.declarePath(CascadeLayerMap::kRoot, AtomicString("a.b")), ab);
}

TEST(Cascade, RevertRevertLayerAndRevertRule) {
  Page p(u"<!DOCTYPE html><style>"
         u"@layer base { #a { margin-left: 5px; color: rgb(1, 1, 1) } }"
         u"#a { margin-left: revert-layer; display: revert; color: revert }"
         u"#b { display: inline } #b { display: revert-rule } #b2 { display: inline; display: revert-rule }"
         u"span#c { display: revert } #c { display: block }"
         u"@layer x { #d { margin-top: 3px !important } } @layer y { #d { margin-top: revert-layer !important } }"
         u"</style><div id=a></div><div id=b></div><div id=b2></div><span id=c></span><div id=d></div>");
  EXPECT_EQ(p.value("a", "margin-left"), "5px");     // the previous layer's value
  EXPECT_EQ(p.value("a", "display"), "block");       // the UA's value (html.css div)
  EXPECT_EQ(p.value("a", "color"), "rgb(0, 0, 0)");  // revert in the author origin: inherited (the UA has none)
  EXPECT_EQ(p.value("b", "display"), "inline");      // revert-rule: the next rule down (CSS Cascade 6)
  EXPECT_EQ(p.value("b2", "display"), "block");      // the block's own earlier declaration is gone: the UA rule
  EXPECT_EQ(p.value("c", "display"), "inline");      // revert: span has no UA display
  EXPECT_EQ(p.value("d", "margin-top"), "3px");      // an important revert-layer rolls back to layer x
}

TEST(Cascade, ScopeProximityAndLimits) {
  // Chrome 156 (and Cascade 6 since 2023): specificity beats scope proximity, which beats order of appearance.
  Page p(u"<!DOCTYPE html><style>"
         u"@scope (.a) { p { margin-left: 1px } } @scope (.b) { p { margin-left: 2px } }"
         u"@scope (.c) { p { margin-top: 3px } } .c p.x { margin-top: 4px }"
         u"@scope (.d) to (.e) { p { margin-right: 5px } }"
         u"@scope (.f) { :scope { margin-left: 6px } .f { margin-left: 7px } }"
         u"@scope (.g) { & .h { margin-left: 8px } } .g .h { margin-left: 9px }"
         u"</style>"
         u"<div class=b><div class=a><p id=p1></p></div></div><div class=a><div class=b><p id=p2></p></div></div>"
         u"<div class=c><p id=p3 class=x></p></div>"
         u"<div class=d><div class=e><p id=p4></p></div><p id=p5></p></div>"
         u"<div class=f id=f></div><div class=g><span class=h id=h></span></div>");
  EXPECT_EQ(p.value("p1", "margin-left"), "1px");  // .a is the nearer root
  EXPECT_EQ(p.value("p2", "margin-left"), "2px");
  EXPECT_EQ(p.value("p3", "margin-top"), "4px");   // higher specificity outside any scope wins
  EXPECT_EQ(p.value("p4", "margin-right"), "0px"); // beyond the scoping limit
  EXPECT_EQ(p.value("p5", "margin-right"), "5px");
  EXPECT_EQ(p.value("f", "margin-left"), "6px");   // :scope matches the root; `.f` alone needs a descendant
  EXPECT_EQ(p.value("h", "margin-left"), "9px");   // `&` in a scope body has no specificity (Chrome)
}

TEST(Cascade, NestingExpansion) {
  Page p(u"<!DOCTYPE html><style>"
         u".a { margin-left: 1px; .b { margin-left: 2px; &:hover, & + .c { margin-top: 99px } } & > .c { margin-left: 3px } }"
         u".a { @media (min-width: 1px) { margin-right: 4px; .b { margin-right: 5px } } margin-bottom: 6px }"
         u"#x.a { .b & { padding-left: 7px } }"
         u"</style><div class=a id=a><div class=b id=b></div><div class=c id=c></div></div>"
         u"<div class=b><div class=a id=x></div></div>");
  EXPECT_EQ(p.value("a", "margin-left"), "1px");
  EXPECT_EQ(p.value("b", "margin-left"), "2px");
  EXPECT_EQ(p.value("c", "margin-left"), "3px");
  EXPECT_EQ(p.value("b", "margin-top"), "0px");
  EXPECT_EQ(p.value("a", "margin-right"), "4px");  // nested declarations inside @media apply to the parent
  EXPECT_EQ(p.value("b", "margin-right"), "5px");
  EXPECT_EQ(p.value("a", "margin-bottom"), "6px");
  EXPECT_EQ(p.value("x", "padding-left"), "7px");
  // The rewrite: `&` becomes :is(<parent>) and contributes the parent's specificity (CSS Nesting 1 §5).
  RefPtr<const css::TokenizedText> parentTokens = css::TokenizedText::tokenize(u"#p, .q");
  RefPtr<const css::TokenizedText> childTokens = css::TokenizedText::tokenize(u"& .r");
  css::SelectorParserContext top{css::ParserMode::Standards, nullptr, false, false, false, true};
  css::SelectorParserContext nested{css::ParserMode::Standards, nullptr, true, false, false, true};
  auto parent = css::parseSelectorList(parentTokens->range(), top);
  auto child = css::parseSelectorList(childTokens->range(), nested);
  ASSERT_TRUE(parent && child);
  auto expanded = expandNestingSelectors(*child, parent.get());
  ASSERT_TRUE(expanded);
  EXPECT_FALSE(expanded->hasNesting());
  EXPECT_EQ(expanded->at(0).specificity, css::packSpecificity(1, 1, 0));
  EXPECT_EQ(expanded->serialize().toUtf8(), ":is(#p, .q) .r");
}

TEST(Cascade, StartingStyleIsOnlyForTransitions) {
  Page p(u"<!DOCTYPE html><style>#a { margin-left: 1px } @starting-style { #a { margin-left: 2px } }</style><div id=a></div>");
  EXPECT_EQ(p.value("a", "margin-left"), "1px");
  MatchResult with;
  bool any = false;
  p.engine->resolver().matchAllRules(*p.el("a"), dom::PseudoKey(), with, any, nullptr, true);
  MatchResult without;
  p.engine->resolver().matchAllRules(*p.el("a"), dom::PseudoKey(), without, any, nullptr, false);
  EXPECT_EQ(with.declarations.size(), without.declarations.size() + 1);
}

TEST(Cascade, LogicalPropertiesMapByWritingMode) {
  Page p(u"<!DOCTYPE html><style>"
         u"#a { direction: rtl; margin-inline-start: 1px; padding-block-start: 2px; inset-inline-end: 3px; inline-size: 4px }"
         u"#b { writing-mode: vertical-rl; margin-inline-start: 5px; margin-block-start: 6px; block-size: 7px }"
         u"#c { margin-left: 1px; margin-inline-start: 8px; margin-right: 9px }"
         u"#d { margin-inline-start: 10px } #d { margin-left: 11px }"
         u"</style><div id=a></div><div id=b></div><div id=c></div><div id=d></div>");
  EXPECT_EQ(p.value("a", "margin-right"), "1px");
  EXPECT_EQ(p.value("a", "padding-top"), "2px");
  EXPECT_EQ(p.value("a", "left"), "3px");
  EXPECT_EQ(p.value("a", "width"), "4px");
  EXPECT_EQ(p.value("a", "margin-inline-start"), "1px");
  EXPECT_EQ(p.value("b", "margin-top"), "5px");
  EXPECT_EQ(p.value("b", "margin-right"), "6px");
  EXPECT_EQ(p.value("b", "width"), "7px");
  EXPECT_EQ(p.value("c", "margin-left"), "8px");  // the later of a logical / physical pair wins
  EXPECT_EQ(p.value("d", "margin-left"), "11px");
  WritingDirectionMode wm{gfx::WritingMode::VerticalLr, gfx::TextDirection::Rtl};
  EXPECT_TRUE(logicalToPhysical(css::PropertyId::MarginInlineStart, wm) == css::PropertyId::MarginBottom);
  EXPECT_TRUE(logicalToPhysical(css::PropertyId::BorderStartEndRadius, WritingDirectionMode{}) ==
              css::PropertyId::BorderTopRightRadius);
  // Every flow-relative longhand maps to a physical one in every writing mode.
  size_t mapped = 0;
  for (size_t i = 2; i < css::kPropertyCount; ++i) {
    auto id = static_cast<css::PropertyId>(i);
    if (!css::propertyMeta(id).logical || css::isShorthand(id) || !css::isEnabled(id)) continue;
    std::string name(css::propertyName(id));
    if (name.find("inline") == std::string::npos && name.find("block") == std::string::npos &&
        name.find("-start") == std::string::npos && name.find("-end") == std::string::npos) {
      continue;  // physical members of a logical group
    }
    for (gfx::WritingMode m : {gfx::WritingMode::HorizontalTb, gfx::WritingMode::VerticalRl, gfx::WritingMode::SidewaysLr}) {
      css::PropertyId physical = logicalToPhysical(id, WritingDirectionMode{m, gfx::TextDirection::Ltr});
      EXPECT_TRUE(physical != id) << name;
    }
    ++mapped;
  }
  EXPECT_GT(mapped, 30u);
}

// --- custom properties and substitution ---------------------------------------------------------------------------

TEST(Variables, SubstitutionFallbackAndCycles) {
  Page p(u"<!DOCTYPE html><style>"
         u"#a { --x: 10px; --y: var(--x) var(--x); --z: var(--nope, 3px); --sp:   a   b  ;"
         u"  margin-left: var(--x); margin-right: var(--nope, var(--x)); padding-left: calc(var(--x) * 2);"
         u"  padding-top: var(--nope); width: var(--y) }"
         u"#c { --a: var(--b, 1); --b: var(--a, 2); --c: var(--a, 3); --d: var(--self); --self: var(--self, 4) }"
         u"#k { --one: 1; --unit: px; width: calc(var(--one) * 5px); height: var(--one)var(--unit) }"
         u"#i { --w: initial; --h: inherit; --u: unset } #ip { --h: 7; --u: 8; --w: 9 }"
         u"</style><div id=a></div><div id=c></div><div id=k></div><div id=ip><div id=i></div></div>");
  EXPECT_EQ(p.value("a", "--x"), "10px");
  EXPECT_EQ(p.value("a", "--y"), "10px 10px");
  EXPECT_EQ(p.value("a", "--z"), "3px");
  EXPECT_EQ(p.value("a", "--sp"), "a   b");
  EXPECT_EQ(p.value("a", "margin-left"), "10px");
  EXPECT_EQ(p.value("a", "margin-right"), "10px");
  EXPECT_EQ(p.value("a", "padding-left"), "20px");
  EXPECT_EQ(p.value("a", "padding-top"), "0px");  // invalid at computed-value time: unset
  EXPECT_EQ(p.value("a", "width"), "auto");       // "10px 10px" is not a width
  // CSS Variables 1 §2.3: every property in a cycle is invalid (fallbacks do not rescue it); a reference to a cyclic
  // property from outside the cycle uses its fallback.
  EXPECT_EQ(p.value("c", "--a"), "");
  EXPECT_EQ(p.value("c", "--b"), "");
  EXPECT_EQ(p.value("c", "--c"), "3");
  EXPECT_EQ(p.value("c", "--d"), "");
  EXPECT_EQ(p.value("c", "--self"), "");
  EXPECT_EQ(p.value("k", "width"), "5px");
  EXPECT_EQ(p.value("k", "height"), "auto");  // `1` then `px` stay two tokens: not a dimension
  EXPECT_EQ(p.value("i", "--w"), "");
  EXPECT_EQ(p.value("i", "--h"), "7");
  EXPECT_EQ(p.value("i", "--u"), "8");
}

TEST(Variables, ShorthandsWithReferencesAreReparsed) {
  Page p(u"<!DOCTYPE html><style>#a { --m: 1px 2px; margin: var(--m); --b: 3px solid; border-top: var(--b) rgb(1, 2, 3) }"
         u"#b { margin: var(--nope) }</style><div id=a></div><div id=b style='margin-left: 5px'></div>");
  EXPECT_EQ(p.value("a", "margin-top"), "1px");
  EXPECT_EQ(p.value("a", "margin-right"), "2px");
  EXPECT_EQ(p.value("a", "margin-left"), "2px");
  EXPECT_EQ(p.value("a", "border-top-width"), "3px");
  EXPECT_EQ(p.value("a", "border-top-color"), "rgb(1, 2, 3)");
  EXPECT_EQ(p.value("b", "margin-top"), "0px");
  EXPECT_EQ(p.value("b", "margin-left"), "5px");  // inline style still wins over the invalid shorthand
}

TEST(Variables, IfAttrEnvAndCustomFunctions) {
  Page p(u"<!DOCTYPE html><style>"
         u"@function --dbl(--v <length>: 2px) returns <length> { result: calc(var(--v) * 2); }"
         u"@function --loc(--a) { --t: var(--a) var(--a); result: var(--t); }"
         u"@function --rec(--a) { result: --rec(var(--a)); }"
         u"@function --mq() { result: one; @media (min-width: 1px) { result: two; } }"
         u"@function --outer() { result: --dbl(3px); }"
         u"#f { --a: --dbl(5px); --b: --dbl(); --c: --dbl(red); --d: --loc(x); --e: --rec(1); --g: --mq(); --h: --outer();"
         u"  width: --dbl(7px); --i: --undefined() }"
         u"#i { --q: 1; --x: if(style(--q: 1): yes; else: no); --y: if(media(print): p; media(min-width: 1px): s; else: e);"
         u"  --z: if(supports(display: grid): g; else: n); --n: if(not media(print): c); --m: if(media(print): q);"
         u"  margin-left: 1px if(media(print): 2px); --and: if(media(min-width: 1px) and supports(color: red): both; else: no) }"
         u"#t { --s: attr(data-s); --l: attr(data-l type(<length>)); --u: attr(data-n px); --f: attr(data-missing, fb);"
         u"  --e: attr(data-missing); width: attr(data-l type(<length>)); height: attr(data-s type(<length>), 9px) }"
         u"#e { --a: env(safe-area-inset-top); --b: env(nope); --c: env(nope, 5px); margin-left: env(safe-area-inset-left, 9px);"
         u"  --k: env(keyboard-inset-height); --t: env(preferred-text-scale); --w: env(titlebar-area-x, 2px);"
         u"  --cs: env(SAFE-AREA-INSET-TOP, 3px); --seg: env(viewport-segment-width 0 0, 4px) }"
         u"</style><div id=f></div><div id=i></div><div id=t data-s=hi data-l=12px data-n=7></div><div id=e></div>");
  EXPECT_EQ(p.value("f", "--a"), "10px");
  EXPECT_EQ(p.value("f", "--b"), "4px");   // the default
  EXPECT_EQ(p.value("f", "--c"), "4px");   // a typed argument that does not match takes the default (Chrome)
  EXPECT_EQ(p.value("f", "--d"), "x x");
  EXPECT_EQ(p.value("f", "--e"), "");      // recursion is a cycle
  EXPECT_EQ(p.value("f", "--g"), "two");   // conditional rules in the body
  EXPECT_EQ(p.value("f", "--h"), "6px");
  EXPECT_EQ(p.value("f", "width"), "14px");
  EXPECT_EQ(p.value("f", "--i"), "");
  EXPECT_EQ(p.value("i", "--x"), "yes");
  EXPECT_EQ(p.value("i", "--y"), "s");
  EXPECT_EQ(p.value("i", "--z"), "g");
  EXPECT_EQ(p.value("i", "--n"), "");      // a media type is unknown, and so is `not` unknown
  EXPECT_EQ(p.value("i", "--m"), "");      // no true branch: guaranteed-invalid
  EXPECT_EQ(p.value("i", "margin-left"), "0px");
  EXPECT_EQ(p.value("i", "--and"), "both");
  EXPECT_EQ(p.value("t", "--s"), "\"hi\"");
  EXPECT_EQ(p.value("t", "--l"), "12px");
  EXPECT_EQ(p.value("t", "--u"), "7px");
  EXPECT_EQ(p.value("t", "--f"), "fb");
  EXPECT_EQ(p.value("t", "--e"), "''");
  EXPECT_EQ(p.value("t", "width"), "12px");
  EXPECT_EQ(p.value("t", "height"), "9px");
  EXPECT_EQ(p.value("e", "--a"), "0px");
  EXPECT_EQ(p.value("e", "--b"), "");
  EXPECT_EQ(p.value("e", "--c"), "5px");
  // Chrome 156 (no window-controls overlay, no viewport segments): names are case-sensitive.
  EXPECT_EQ(p.value("e", "--k"), "0px");
  EXPECT_EQ(p.value("e", "--t"), "1");
  EXPECT_EQ(p.value("e", "--w"), "2px");
  EXPECT_EQ(p.value("e", "--cs"), "3px");
  EXPECT_EQ(p.value("e", "--seg"), "4px");
  EXPECT_EQ(p.value("e", "margin-left"), "0px");
  // attr() makes the style depend on the attributes: a change restyles the element.
  p.el("t")->setAttribute(dom::QualifiedName::attribute("data-l"), AtomicString("20px"));
  EXPECT_EQ(p.value("t", "width"), "20px");
}

TEST(Variables, ExponentialSubstitutionIsBounded) {
  // Each level doubles the token count; past the substitution cap the value is invalid instead of using unbounded
  // memory (Blink caps substitution output too).
  String css = String(u"#a { --v0: xxxxxxxxxxxxxxxx;");
  for (int i = 1; i <= 30; ++i) {
    css = css + String(" --v") + String::number(i) + String(": var(--v") + String::number(i - 1) + String(") var(--v") +
          String::number(i - 1) + String(");");
  }
  css = css + String(" margin-left: var(--v30, 3px) }");
  Page p(String(u"<!DOCTYPE html><style>") + css + String(u"</style><div id=a></div>"));
  EXPECT_EQ(p.value("a", "--v1"), "xxxxxxxxxxxxxxxx xxxxxxxxxxxxxxxx");
  EXPECT_EQ(p.value("a", "--v30"), "");
  EXPECT_EQ(p.value("a", "margin-left"), "3px");  // the guaranteed-invalid --v30 takes the fallback
}

TEST(Variables, RegisteredPropertiesParseComputeAndInherit) {
  Page p(u"<!DOCTYPE html><style>"
         u"@property --len { syntax: '<length>'; inherits: true; initial-value: 4px }"
         u"@property --col { syntax: '<color>'; inherits: false; initial-value: rgb(1, 2, 3) }"
         u"@property --any { syntax: '*'; inherits: false }"
         u"@property --em { syntax: '<length>'; inherits: false; initial-value: 0px }"
         u"#a { --len: 2em; letter-spacing: var(--len); --col: blue; font-size: 10px }"
         u"#b { --len: red; --col: 12px } #c { --em: 2em; font-size: var(--em) }"
         u"</style><div id=a><div id=ac></div></div><div id=b></div><div id=c></div>");
  EXPECT_EQ(p.value("a", "--len"), "20px");          // computed with the element's own font size
  EXPECT_EQ(p.value("a", "letter-spacing"), "20px");
  EXPECT_EQ(p.value("a", "--col"), "rgb(0, 0, 255)");
  EXPECT_EQ(p.value("ac", "--len"), "20px");         // inherits: true
  EXPECT_EQ(p.value("ac", "--col"), "rgb(1, 2, 3)"); // inherits: false: the initial value
  EXPECT_EQ(p.value("b", "--len"), "4px");           // invalid: unset (inherited -> the initial value)
  EXPECT_EQ(p.value("b", "--col"), "rgb(1, 2, 3)");
  // Properties and Values 1 §2.5: font-size: var(--em) with --em in em units is a cycle: both are invalid.
  EXPECT_EQ(p.value("c", "--em"), "0px");
  EXPECT_EQ(p.value("c", "font-size"), "16px");
  // CSS.registerProperty: validation errors and precedence over @property.
  ExceptionState es;
  PropertyRegistration bad;
  bad.name = AtomicString("nodash");
  bad.syntax = String("<length>");
  p.engine->registerProperty(bad, es);
  EXPECT_TRUE(es.hadException());
  ExceptionState es2;
  PropertyRegistration noInitial;
  noInitial.name = AtomicString("--ni");
  noInitial.syntax = String("<length>");
  p.engine->registerProperty(noInitial, es2);
  EXPECT_TRUE(es2.hadException());
  ExceptionState es3;
  PropertyRegistration ok;
  ok.name = AtomicString("--col");
  ok.syntax = String("<length>");
  ok.inherits = true;
  RefPtr<const css::TokenizedText> t = css::TokenizedText::tokenize(u"7px");
  ok.initialValue = css::parseCustomPropertyValue(t->range(), css::ParserContext());
  p.engine->registerProperty(ok, es3);
  EXPECT_FALSE(es3.hadException());
  ExceptionState es4;
  p.engine->registerProperty(ok, es4);
  EXPECT_TRUE(es4.hadException());           // InvalidModificationError: registered twice
  EXPECT_EQ(p.value("b", "--col"), "12px");  // the JS registration wins over @property
  EXPECT_EQ(p.value("ac", "--col"), "7px");  // ... and inherits (#a's "blue" is invalid: unset = the initial value)
}

// --- sheets ---------------------------------------------------------------------------------------------------------

TEST(StyleSheets, MediaDisabledAlternateAndAdopted) {
  Page p(u"<!DOCTYPE html><style>#a { margin-left: 1px }</style><style media=print>#a { margin-left: 2px }</style>"
         u"<style title=main>#a { margin-top: 3px }</style><style title=other>#a { margin-top: 4px }</style>"
         u"<style id=s2>#a { margin-right: 5px }</style><div id=a></div>");
  EXPECT_EQ(p.value("a", "margin-left"), "1px");
  EXPECT_EQ(p.value("a", "margin-top"), "3px");  // only the preferred style sheet set applies
  EXPECT_EQ(p.value("a", "margin-right"), "5px");
  EXPECT_EQ(p.engine->styleSheetsFor(*p.doc).length(), 5u);  // document.styleSheets lists all of them
  css::CSSStyleSheet* last = p.engine->styleSheetsFor(*p.doc).item(4);
  ASSERT_TRUE(last);
  last->setDisabled(true);
  EXPECT_EQ(p.value("a", "margin-right"), "0px");
  // adoptedStyleSheets follow the owner-node sheets (CSSOM §6.2).
  RefPtr<css::CSSStyleSheet> adopted = css::CSSStyleSheet::createConstructed(*p.doc, String(), String(), false);
  ExceptionState es;
  adopted->replaceSync(String("#a { margin-left: 6px; padding-left: 7px }"), es);
  RefPtr<css::AdoptedStyleSheets> list = makeRef<css::AdoptedStyleSheets>();
  list->setSheets({adopted}, *p.doc, es);
  p.doc->setAdoptedStyleSheetsData(list);
  p.doc->setStyleSheetsDirty(true);
  EXPECT_EQ(p.value("a", "margin-left"), "6px");
  EXPECT_EQ(p.value("a", "padding-left"), "7px");
  EXPECT_EQ(p.engine->styleSheetsFor(*p.doc).length(), 5u);
  // Editing a <style> element's text re-parses its sheet.
  ExceptionState es2;
  p.el("s2")->setTextContent(String("#a { margin-bottom: 8px }"), es2);
  EXPECT_EQ(p.value("a", "margin-bottom"), "8px");
}

TEST(StyleSheets, ShadowTreeScopesAndContexts) {
  Page p(u"<!DOCTYPE html><style>#host { margin-left: 1px; margin-top: 1px !important } .in { margin-left: 50px }</style>"
         u"<div id=host></div>");
  dom::Element* host = p.el("host");
  ExceptionState es;
  RefPtr<dom::ShadowRoot> root = host->attachShadow(dom::ShadowRootInit{}, es);
  ASSERT_TRUE(root);
  RefPtr<dom::Element> style = p.doc->createElement(AtomicString("style"), es);
  style->setTextContent(String(".in { margin-left: 2px } :host { margin-left: 3px; margin-top: 3px !important }"), es);
  root->appendChild(*style, es);
  RefPtr<dom::Element> inner = p.doc->createElement(AtomicString("div"), es);
  inner->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("in"));
  root->appendChild(*inner, es);
  p.update();
  // Document rules do not reach into the shadow tree; the tree's own sheet does.
  ASSERT_TRUE(inner->computedStyle());
  EXPECT_TRUE(inner->computedStyle()->marginLeft() == Length::fixed(2));
  EXPECT_EQ(StyleEngine::shadowDepth(*root), 1);
  ASSERT_TRUE(p.engine->authorRules(*root));
  EXPECT_EQ(p.engine->authorRules(*root)->hostRules().size(), 1u);
  // Cascade 5 §6.1: the outer (document) context wins for normal declarations, the inner (:host) one for important
  // declarations.
  EXPECT_EQ(p.value("host", "margin-left"), "1px");
  EXPECT_EQ(p.value("host", "margin-top"), "3px");
}

// --- pseudo-elements --------------------------------------------------------------------------------------------

TEST(PseudoElements, GeneratedContentMarkerAndHighlightInheritance) {
  Page p(u"<!DOCTYPE html><style>:root { color: rgb(1, 2, 3) } #b::before { content: 'x'; margin-left: 1em }"
         u"#n::after { content: none } div.s::selection { color: rgb(0, 128, 0); background-color: rgb(255, 255, 0) }"
         u"li::marker { color: rgb(8, 8, 8) }"
         u"::highlight(hl) { color: rgb(4, 4, 4) }</style>"
         u"<div id=b style='font-size: 10px'></div><div id=n></div><div class=s id=s><p style='color: rgb(9, 0, 0)'><span id=ss>t</span></p></div>"
         u"<div style='color: rgb(4, 5, 6)'><span id=o>o</span></div>"
         u"<ul><li id=li>i</li><li id=i style='list-style-position: inside'>j</li></ul><span id=hl>h</span>");
  ASSERT_TRUE(p.el("b")->pseudoElementStyle(dom::PseudoKey(dom::PseudoId::Before)));
  EXPECT_FALSE(p.el("n")->pseudoElementStyle(dom::PseudoKey(dom::PseudoId::After)));
  EXPECT_EQ(p.value("b", "margin-left", "::before"), "10px");
  EXPECT_EQ(p.value("b", "content", "::before"), "\"x\"");
  EXPECT_EQ(p.value("n", "content", "::after"), "none");
  EXPECT_EQ(p.value("b", "content", "::after"), "none");  // normal computes to none on ::before/::after
  EXPECT_EQ(p.value("b", "display", "::before"), "inline");
  // CSS Pseudo 4 §3.5 as Chrome 156 ships it: a highlight passes down from the nearest ancestor with highlight rules
  // (all of its properties); without any, the pseudo inherits from the originating element.
  EXPECT_EQ(p.value("s", "color", "::selection"), "rgb(0, 128, 0)");
  EXPECT_EQ(p.value("ss", "color", "::selection"), "rgb(0, 128, 0)");
  EXPECT_EQ(p.value("ss", "background-color", "::selection"), "rgb(255, 255, 0)");
  EXPECT_EQ(p.value("b", "color", "::selection"), "rgb(1, 2, 3)");
  EXPECT_EQ(p.value("o", "color", "::selection"), "rgb(4, 5, 6)");
  EXPECT_EQ(p.value("hl", "color", "::highlight(hl)"), "rgb(4, 4, 4)");
  EXPECT_EQ(p.value("hl", "color", "::highlight(other)"), "rgb(1, 2, 3)");
  // ::marker: outside markers are inline-block, inside ones inline (Chrome).
  EXPECT_EQ(p.value("li", "display", "::marker"), "inline-block");
  EXPECT_EQ(p.value("i", "display", "::marker"), "inline");
  EXPECT_EQ(p.value("li", "color", "::marker"), "rgb(8, 8, 8)");
  ASSERT_TRUE(p.el("li")->pseudoElementStyle(dom::PseudoKey(dom::PseudoId::Marker)));
}

TEST(PseudoElements, GetComputedStylePseudoArgumentParsing) {
  struct Case {
    const char* text;
    bool valid;
    dom::PseudoId id;
  };
  // Chrome 156 (tests/probes/style-cascade semantics): legacy names work without colons, ::name needs a supported
  // pseudo-element, anything else gives an empty declaration.
  const Case cases[] = {{"", true, dom::PseudoId::None}, {"before", true, dom::PseudoId::Before},
                        {":before", true, dom::PseudoId::Before}, {"::BEFORE", true, dom::PseudoId::Before},
                        {"::before ", false, dom::PseudoId::None}, {" ::before", true, dom::PseudoId::None},
                        {"marker", true, dom::PseudoId::None}, {":marker", false, dom::PseudoId::None},
                        {"::marker", true, dom::PseudoId::Marker}, {":garbage", false, dom::PseudoId::None},
                        {"::garbage", false, dom::PseudoId::None}, {"::highlight", false, dom::PseudoId::None},
                        {"::highlight(x)", true, dom::PseudoId::Highlight}, {"::slotted(span)", false, dom::PseudoId::None},
                        {"::part(x)", false, dom::PseudoId::None}, {"::before::marker", false, dom::PseudoId::None},
                        {":hover", false, dom::PseudoId::None}, {"::cue", true, dom::PseudoId::None},
                        {"::picker(select)", true, dom::PseudoId::Picker}, {"first-line", true, dom::PseudoId::FirstLine}};
  for (const Case& c : cases) {
    auto key = parseComputedStylePseudo(String(c.text));
    EXPECT_EQ(key.has_value(), c.valid) << c.text;
    if (key && c.valid) {
      EXPECT_TRUE(key->id == c.id) << c.text;
    }
  }
  Page p(u"<!DOCTYPE html><div id=a></div>");
  RefPtr<css::CSSStyleDeclaration> empty = getComputedStyle(*p.el("a"), String(":garbage"));
  EXPECT_EQ(empty->length(), 0u);
  EXPECT_EQ(empty->getPropertyValue(String("color")).toUtf8(), "");
}

// --- StyleAdjuster -----------------------------------------------------------------------------------------------

TEST(StyleAdjuster, BlockificationContentsAndPositioning) {
  Page p(u"<!DOCTYPE html><style>html { display: inline } #f { float: left; display: inline-table }"
         u"#abs { position: absolute; float: right; display: inline-flex } #flex { display: flex } #c { display: contents }"
         u"img { display: contents } #gi { display: inline-grid } legend { display: inline }</style>"
         u"<span id=f></span><span id=abs></span><div id=flex><span id=item></span><span id=c><span id=cc></span></span></div>"
         u"<img id=img><fieldset><legend id=lg>l</legend></fieldset><div style='display: grid'><span id=gi></span></div>");
  EXPECT_EQ(getComputedStyle(*p.doc->documentElement(), String())->getPropertyValue(String("display")).toUtf8(), "block");
  EXPECT_EQ(p.value("f", "display"), "table");
  EXPECT_EQ(p.value("abs", "display"), "flex");
  EXPECT_EQ(p.value("abs", "float"), "none");     // CSS 2.1 §9.7
  EXPECT_EQ(p.value("item", "display"), "block"); // flex item
  EXPECT_EQ(p.value("c", "display"), "contents");
  EXPECT_EQ(p.value("cc", "display"), "block");   // a flex item through display: contents
  EXPECT_EQ(p.value("img", "display"), "none");   // display: contents on an unusual element
  EXPECT_EQ(p.value("gi", "display"), "grid");
  EXPECT_EQ(p.value("lg", "display"), "block");   // the rendered legend
  EXPECT_TRUE(blockifiedDisplay(EDisplay::InlineBlock) == EDisplay::Block);
  EXPECT_TRUE(blockifiedDisplay(EDisplay::Contents) == EDisplay::Contents);
  // Stacking contexts forced by the adjuster: flex and grid items with a z-index.
  EXPECT_FALSE(p.el("item")->computedStyle()->establishesStackingContext());
  Page z(u"<!DOCTYPE html><div style='display: flex'><span id=i style='z-index: 1'></span></div><span id=s style='z-index: 1'></span>");
  EXPECT_TRUE(z.el("i")->computedStyle()->establishesStackingContext());
  EXPECT_FALSE(z.el("s")->computedStyle()->establishesStackingContext());
}

TEST(StyleAdjuster, OverflowAndBorderWidths) {
  Page p(u"<!DOCTYPE html><div id=a style='overflow-x: scroll; overflow-y: visible; border-top-width: 5px; "
         u"border-left: 2px solid; outline-width: 4px; filter: blur(1px)'></div>");
  EXPECT_EQ(p.value("a", "overflow-y"), "auto");
  EXPECT_EQ(p.value("a", "border-top-width"), "0px");
  EXPECT_EQ(p.value("a", "border-left-width"), "2px");
  EXPECT_EQ(p.value("a", "outline-width"), "4px");  // Chrome keeps it with outline-style: none
  ASSERT_TRUE(p.el("a")->computedStyle());
  EXPECT_TRUE(p.el("a")->computedStyle()->establishesStackingContext());  // filter
}

// --- units and computed values -------------------------------------------------------------------------------------

TEST(ComputedValues, LengthUnitsZoomAndCalc) {
  Page p(u"<!DOCTYPE html><style>html { font-size: 10px } #a { font-size: 20px; width: 2em; height: 3rem; "
         u"margin-left: 10vw; margin-top: 10vh; margin-right: 1vmin; margin-bottom: 1vmax; padding-left: 1in; "
         u"padding-top: 2.54cm; padding-right: 12pt; padding-bottom: 1pc; min-width: calc(100% - 2em); "
         u"max-width: calc(1px + 2px) } #z { zoom: 2; width: 10px; margin-left: 1em; font-size: 10px }</style>"
         u"<div id=a></div><div id=z></div>");
  EXPECT_EQ(p.value("a", "width"), "40px");
  EXPECT_EQ(p.value("a", "height"), "30px");
  EXPECT_EQ(p.value("a", "margin-left"), "128px");
  EXPECT_EQ(p.value("a", "margin-top"), "72px");
  EXPECT_EQ(p.value("a", "margin-right"), "7.2px");
  EXPECT_EQ(p.value("a", "margin-bottom"), "12.8px");
  EXPECT_EQ(p.value("a", "padding-left"), "96px");
  EXPECT_EQ(p.value("a", "padding-top"), "96px");
  EXPECT_EQ(p.value("a", "padding-right"), "16px");
  EXPECT_EQ(p.value("a", "padding-bottom"), "16px");
  EXPECT_EQ(p.value("a", "min-width"), "calc(100% - 40px)");
  EXPECT_EQ(p.value("a", "max-width"), "3px");
  // CSS Viewport 1 §3: lengths are zoomed internally and reported unzoomed.
  EXPECT_EQ(p.value("z", "width"), "10px");
  EXPECT_EQ(p.value("z", "margin-left"), "10px");
  ASSERT_TRUE(p.el("z")->computedStyle());
  EXPECT_EQ(p.el("z")->computedStyle()->effectiveZoom(), 2.0f);
  EXPECT_TRUE(p.el("z")->computedStyle()->width() == Length::fixed(20));
}

TEST(ComputedValues, ColorsKeepTheirSpaceAndResolveCurrentColor) {
  Page p(u"<!DOCTYPE html><style>#a { color: rgb(0, 0, 255); background-color: lab(50% 20 30); "
         u"border: 1px solid color-mix(in srgb, currentcolor 50%, rgb(255, 0, 0)); outline-color: currentcolor; "
         u"accent-color: currentcolor; text-emphasis-color: light-dark(rgb(1, 1, 1), rgb(2, 2, 2)) }</style><div id=a></div>");
  EXPECT_EQ(p.value("a", "background-color"), "lab(50 20 30)");
  EXPECT_EQ(p.value("a", "border-top-color"), "color(srgb 0.5 0 0.5)");
  EXPECT_EQ(p.value("a", "outline-color"), "rgb(0, 0, 255)");
  EXPECT_EQ(p.value("a", "accent-color"), "rgb(0, 0, 255)");
  EXPECT_EQ(p.value("a", "text-emphasis-color"), "rgb(1, 1, 1)");
  ASSERT_TRUE(p.el("a")->computedStyle());
  const StyleColor& border = p.el("a")->computedStyle()->borderTopColor();
  EXPECT_TRUE(border.isUnresolved());
  gfx::Color used = border.resolve(gfx::Color::fromRGBA8(0, 0, 255));
  EXPECT_NEAR(used.r, 0.5f, 0.01f);
  EXPECT_NEAR(used.b, 0.5f, 0.01f);
  // Paint's used colors, typed field or not: currentcolor and mixes over it resolve against `color`.
  const ComputedStyle& style = *p.el("a")->computedStyle();
  EXPECT_EQ(style.visitedDependentColor(css::PropertyId::OutlineColor).toRGBA32(), 0x0000FFFFu);
  EXPECT_EQ(style.visitedDependentColor(css::PropertyId::TextEmphasisColor).toRGBA32(), 0x010101FFu);
  EXPECT_EQ(style.visitedDependentColor(css::PropertyId::BorderTopColor).toRGBA32(), 0x800080FFu);
  EXPECT_EQ(style.visitedDependentColor(css::PropertyId::TextDecorationColor).toRGBA32(), 0x0000FFFFu);  // initial
}

TEST(ComputedValues, InternalAutoBaseFollowsAppearance) {
  // ARCHITECTURE.md §15: -internal-auto-base(a, b) is a UA-only value resolved after `appearance`.
  Page p(u"<!DOCTYPE html><div id=a></div>");
  css::ParserContext ua;
  ua.mode = css::ParserMode::UserAgent;
  for (const char* appearance : {"auto", "base-select"}) {
    RefPtr<css::CSSPropertyValueSet> set = css::CSSPropertyValueSet::parseDeclarations(
        String(u"display: -internal-auto-base(inline-block, flex); margin: -internal-auto-base(1px, 2px)").view(), ua);
    String text = String("appearance: ") + String(appearance);
    RefPtr<css::CSSPropertyValueSet> author = css::CSSPropertyValueSet::parseDeclarations(text.view(), css::ParserContext());
    MatchResult result;
    result.addMatched(*set, CascadeOrigin::UserAgent);
    result.addMatched(*author, CascadeOrigin::Author);
    StyleResolverState state(*p.engine, *p.el("a"), dom::PseudoKey(), p.doc->body()->computedStyle().get(), nullptr);
    StyleCascade cascade(state);
    cascade.addMatchResult(result);
    cascade.apply();
    const bool base = std::string(appearance) == "base-select";
    EXPECT_TRUE(state.style().display() == (base ? EDisplay::Flex : EDisplay::InlineBlock)) << appearance;
    EXPECT_TRUE(state.style().marginTop() == Length::fixed(base ? 2 : 1)) << appearance;
  }
}

// --- the matched-properties cache --------------------------------------------------------------------------------

TEST(MatchedPropertiesCache, SiblingsShareTheCascadeAndExplicitInheritanceDoesNot) {
  Page p(u"<!DOCTYPE html><style>.c { margin-left: 3px; color: rgb(1, 2, 3) } .i { width: inherit }</style>"
         u"<div style='width: 5px'><p class=c id=a></p><p class=c id=b></p><p class=i id=x></p><p class=i id=y></p></div>");
  ASSERT_TRUE(p.el("a")->computedStyle() && p.el("b")->computedStyle());
  EXPECT_GE(p.engine->resolver().cache().hits(), 1u);
  EXPECT_TRUE(p.el("a")->computedStyle()->marginLeft() == p.el("b")->computedStyle()->marginLeft());
  EXPECT_TRUE(p.el("x")->computedStyle()->hasExplicitInheritance());
  EXPECT_FALSE(MatchedPropertiesCache::isCacheable(*p.el("x")->computedStyle()));
  EXPECT_EQ(p.value("y", "width"), "5px");
  p.doc->setStyleSheetsDirty(true);  // a changed sheet clears the cache
  p.update();
  EXPECT_EQ(p.value("a", "margin-left"), "3px");
  // sibling-index() depends on the element's position: siblings with equal matches must not share the result.
  Page s(u"<!DOCTYPE html><style>p { margin-left: calc(sibling-index() * 1px); order: sibling-count() }</style>"
         u"<div><p id=p1></p><p id=p2></p><p id=p3></p></div>");
  EXPECT_EQ(s.value("p1", "margin-left"), "1px");
  EXPECT_EQ(s.value("p3", "margin-left"), "3px");
  EXPECT_EQ(s.value("p2", "order"), "3");
}

TEST(StyleSheets, ImportedSheetsWithLayerAndConditions) {
  // CSS Cascade 5 §2.1: an imported sheet applies in its layer when its media and supports() conditions hold (the
  // fetch itself is html-elements-core's; here the imported sheet is attached directly).
  Page p(u"<!DOCTYPE html><style id=s>@import url(a.css) layer(lib); @import url(b.css) print; "
         u"@import url(c.css) supports(display: nonsense); #x { margin-top: 3px }</style><div id=x></div>");
  css::CSSStyleSheet* sheet = p.engine->styleSheetsFor(*p.doc).item(0);
  ASSERT_TRUE(sheet && sheet->rules().size() >= 4);
  const char* texts[] = {"#x { margin-left: 1px; margin-top: 1px }", "#x { margin-right: 2px }", "#x { padding-left: 4px }"};
  for (size_t i = 0; i < 3; ++i) {
    auto& import = static_cast<css::CSSImportRule&>(*sheet->rules()[i]);
    import.setStyleSheet(css::CSSStyleSheet::createImported(import, url::URL::parse(std::string_view("about:blank")),
                                                            String(texts[i]).view(), true));
  }
  sheet->didMutate();
  EXPECT_EQ(p.value("x", "margin-left"), "1px");
  EXPECT_EQ(p.value("x", "margin-top"), "3px");   // the layered import loses to unlayered rules
  EXPECT_EQ(p.value("x", "margin-right"), "0px"); // print media
  EXPECT_EQ(p.value("x", "padding-left"), "0px"); // supports() false
}

// --- inheritance of every inherited property via the registry ----------------------------------------------------

TEST(Inheritance, EveryInheritedPropertyInheritsAndNoOtherDoes) {
  // A parent style with a sentinel generic value for every longhand without a typed field: the child (no rule
  // matches <x-child>) keeps the sentinel exactly for the properties the registry marks inherited; typed inherited
  // fields share the parent's groups.
  Page p(u"<!DOCTYPE html><x-parent id=p><x-child id=c></x-child></x-parent>");
  ComputedStyleBuilder parent(*p.el("p")->computedStyle());
  size_t generic = 0, typed = 0;
  for (size_t i = 2; i < css::kPropertyCount; ++i) {
    auto id = static_cast<css::PropertyId>(i);
    if (css::isShorthand(id)) continue;
    if (builder::generatedApplier(id)) {
      ++typed;
      continue;
    }
    ++generic;
    parent.setGenericValue(id, css::CSSCustomIdentValue::create(AtomicString("sentinel")));
  }
  std::shared_ptr<const ComputedStyle> parentStyle = parent.build();
  StyleRecalcContext ctx;
  std::shared_ptr<const ComputedStyle> child =
      p.engine->resolver().resolveStyle(*p.el("c"), ctx, parentStyle.get(), parentStyle.get());
  ASSERT_TRUE(child);
  size_t checked = 0;
  for (size_t i = 2; i < css::kPropertyCount; ++i) {
    auto id = static_cast<css::PropertyId>(i);
    if (css::isShorthand(id)) continue;
    const bool inherited = css::isInherited(id);
    if (builder::generatedApplier(id)) {
      bool hasField = false;
      bool equal = propertyFieldsEqual(id, *child, *parentStyle, hasField);
      if (hasField && inherited) {
        EXPECT_TRUE(equal) << css::propertyName(id);
      }
      continue;
    }
    const css::CSSValue* v = child->genericValue(id);
    if (inherited) {
      EXPECT_TRUE(v && v->cssText() == String("sentinel")) << css::propertyName(id);
    } else {
      EXPECT_TRUE(v == nullptr) << css::propertyName(id);
    }
    ++checked;
  }
  EXPECT_EQ(checked, generic);
  EXPECT_GT(generic, 0u);  // the count shrinks as props-* packages type their properties; every remaining one is checked above
  EXPECT_GT(typed, 20u);
  // Typed inherited fields: explicit values on the parent reach the child.
  Page q(u"<!DOCTYPE html><div style='visibility: hidden; direction: rtl; color: rgb(9, 8, 7); line-height: 30px; "
         u"white-space-collapse: preserve; text-wrap-mode: nowrap; list-style-type: square; font-size: 13px; "
         u"font-weight: 700; font-style: italic; font-family: Courier'><x-child id=k></x-child></div>");
  for (const char* prop : {"visibility", "direction", "color", "line-height", "white-space-collapse", "text-wrap-mode",
                           "list-style-type", "font-size", "font-weight", "font-style", "font-family"}) {
    std::string v = q.value("k", prop);
    std::string parentValue =
        getComputedStyle(*q.el("k")->parentElement(), String())->getPropertyValue(String(prop)).toUtf8();
    EXPECT_EQ(v, parentValue) << prop;
  }
}

// --- the Chrome probe --------------------------------------------------------------------------------------------

// The 200-property getComputedStyle probe: every row of tests/probes/style-cascade/chrome.json (Chrome 156) is
// recomputed from the same page. Remaining differences are listed and owned by the props-* packages (see the
// style-cascade report): min-height auto (props-box-display), contain-intrinsic-* with content-visibility
// (props-box-display), background-position-y keywords (props-backgrounds-borders), border-image-outset numbers
// (props-backgrounds-borders), `color: lab()` (props-fonts-text), counter-increment's implied integer and the
// column-rule shorthand (props-layout).
TEST(CascadeProbe, ChromeGetComputedStyleSerialization) {
  auto html = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/style-cascade/probe.html");
  ASSERT_TRUE(html.has_value());
  auto rows = chromeRows();
  ASSERT_GE(rows.size(), 350u);
  Page page(String::fromUtf8(*html));
  size_t matched = 0, compared = 0;
  std::set<std::string> properties;
  std::vector<std::string> mismatches;
  for (const auto& r : rows) {
    if (r[2] == "__enumeration") continue;
    ++compared;
    properties.insert(r[2]);
    std::string ours = page.value(r[0].c_str(), r[2].c_str(), r[1].c_str());
    if (ours == r[3]) ++matched;
    else mismatches.push_back(r[0] + " " + r[1] + " " + r[2] + ": chrome=\"" + r[3] + "\" ours=\"" + ours + "\"");
  }
  const double rate = static_cast<double>(matched) / static_cast<double>(compared);
  std::printf("[style probe] %zu/%zu rows match (%.2f%%), %zu distinct properties\n", matched, compared, rate * 100,
              properties.size());
  for (const auto& m : mismatches) std::printf("  mismatch %s\n", m.c_str());
  EXPECT_GE(properties.size(), 200u);
  EXPECT_GE(rate, 0.97);
}

// CSSOM §9 / Chrome 156: getComputedStyle enumerates the longhands of chrome_properties.json's "computed" list,
// unprefixed names alphabetically then -webkit- names alphabetically, then the custom properties. The probe records
// Chrome's actual list; custom properties come in Chrome's hash-map order, so only their set is compared (ours are
// sorted by name).
TEST(CascadeProbe, EnumerationOrderEqualsChrome) {
  auto rows = chromeRows();
  std::vector<std::string> chrome;
  for (const auto& r : rows) {
    if (r[2] == "__enumeration") chrome = split(r[3], ',');
  }
  ASSERT_GE(chrome.size(), 400u);
  auto html = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/style-cascade/probe.html");
  ASSERT_TRUE(html.has_value());
  Page page(String::fromUtf8(*html));
  RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*page.el("e28"), String());
  ASSERT_EQ(d->length(), chrome.size());
  std::vector<std::string> ours;
  for (unsigned i = 0; i < d->length(); ++i) ours.push_back(d->item(i).toUtf8());
  size_t longhands = 0;
  while (longhands < chrome.size() && !chrome[longhands].starts_with("--")) ++longhands;
  for (size_t i = 0; i < longhands; ++i) EXPECT_EQ(ours[i], chrome[i]) << i;
  std::set<std::string> chromeCustom(chrome.begin() + longhands, chrome.end());
  std::set<std::string> ourCustom(ours.begin() + longhands, ours.end());
  EXPECT_TRUE(chromeCustom == ourCustom);
  EXPECT_TRUE(std::is_sorted(ours.begin() + longhands, ours.end()));
  // The same list comes from src/css/properties/chrome_properties.json ("computed": true).
  auto props = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/src/css/properties/chrome_properties.json");
  ASSERT_TRUE(props.has_value());
  auto json = JsonValue::parse(*props);
  ASSERT_TRUE(json && json->isObject());
  std::vector<std::string> unprefixed, prefixed;
  for (const JsonValue& entry : json->get("properties").asArray()) {
    if (!entry.get("computed").asBool()) continue;
    std::string name = entry.get("name").asString();
    (name.starts_with("-") ? prefixed : unprefixed).push_back(name);
  }
  std::sort(unprefixed.begin(), unprefixed.end());
  std::sort(prefixed.begin(), prefixed.end());
  unprefixed.insert(unprefixed.end(), prefixed.begin(), prefixed.end());
  ASSERT_EQ(unprefixed.size(), longhands);
  EXPECT_TRUE(std::equal(unprefixed.begin(), unprefixed.end(), ours.begin()));
}

TEST(CascadeProbe, ComputedDeclarationIsReadOnly) {
  Page p(u"<!DOCTYPE html><div id=a></div>");
  RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*p.el("a"), String());
  ExceptionState es;
  d->setProperty(String("color"), String("red"), String(), es);
  EXPECT_TRUE(es.hadException());
  EXPECT_EQ(d->cssText().toUtf8(), "");
  EXPECT_EQ(d->getPropertyValue(String("all")).toUtf8(), "");
  EXPECT_EQ(d->getPropertyValue(String("margin")).toUtf8(), "0px");
  EXPECT_EQ(d->getPropertyValue(String("text-align")).toUtf8(), "start");
  EXPECT_EQ(d->getPropertyValue(String("-internal-forced-color")).toUtf8(), "");
}

// CSS Cascade 6 §2 as Chrome 156 (tests/probes/style-cascade/scope.html): nested <scope-start> relative to the outer
// root (inside a style rule: to the rule; inside a style rule in a @scope: to the outer root), <scope-end> relative
// to its own root (which it can limit), a nested scope kept inside its outer scope, proximity across nesting,
// prelude-less scopes and pseudo-elements. Every row must match.
TEST(CascadeProbe, ScopePreludesLimitsAndNestingAsChrome) {
  auto html = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/style-cascade/scope.html");
  ASSERT_TRUE(html.has_value());
  auto rows = chromeRows("scope.chrome.json");
  ASSERT_GE(rows.size(), 70u);
  Page page(String::fromUtf8(*html));
  for (const auto& r : rows) EXPECT_EQ(page.value(r[0].c_str(), r[2].c_str(), r[1].c_str()), r[3]) << r[0] << r[1];
}

// The memoized scoping roots live for one pass: a class change that adds a scoping limit (or removes a root) is seen
// by the next recalc, and display:none subtrees resolved on demand get their own roots.
TEST(Cascade, ScopeRootsFollowDomChanges) {
  Page p(u"<!DOCTYPE html><style>@scope (.a) to (.l) { @scope (.b) { .t { margin-left: 1px } } }</style>"
         u"<div class=a id=a><div class=b><div id=m><div class=t id=t></div></div></div></div>"
         u"<div class=a><div class=b><div style='display:none'><div class=t id=hidden></div></div></div></div>");
  EXPECT_EQ(p.value("t", "margin-left"), "1px");
  EXPECT_EQ(p.value("hidden", "margin-left"), "1px");
  p.el("m")->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("l"));
  p.update();
  EXPECT_EQ(p.value("t", "margin-left"), "0px");  // beyond the outer scope's limit
  p.el("m")->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("b"));
  p.el("a")->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("x"));
  p.update();
  EXPECT_EQ(p.value("t", "margin-left"), "0px");  // no outer root any more
  p.el("a")->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("a"));
  p.update();
  EXPECT_EQ(p.value("t", "margin-left"), "1px");
  EXPECT_EQ(p.value("hidden", "margin-left"), "1px");
}

// --- hostile input ----------------------------------------------------------------------------------------------

// @scope (div) nested 8 deep over a 200-deep div tree (and the same with scoping limits): scoping roots are computed
// once per (scope, element) from the parent's, so styling is linear in depth x nesting instead of exponential in the
// nesting (this page took minutes before).
TEST(Robustness, NestedScopesStayLinear) {
  const char* const bodies[] = {":scope { margin-left: 1px } span { margin-top: 2px }",
                                ":scope { margin-left: 1px } span { margin-top: 2px } } } @scope (div) to (:scope > * > div) {"
                                "@scope (div) to (div) { :scope > * > span { margin-right: 3px }"};
  for (const char* body : bodies) {
    std::string markup = "<!DOCTYPE html><style>";
    for (int i = 0; i < 8; ++i) markup += "@scope (div) {";
    markup += body;
    for (int i = 0; i < 8; ++i) markup += "}";
    markup += "</style>";
    for (int i = 0; i < 200; ++i) markup += "<div id=d" + std::to_string(i) + ">";
    markup += "<span id=x></span>";
    for (int i = 0; i < 200; ++i) markup += "</div>";
    const auto start = std::chrono::steady_clock::now();
    Page p(String::fromUtf8(markup));
    for (int i = 0; i < 200; i += 7) (void)p.value(("d" + std::to_string(i)).c_str(), "margin-left");
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    EXPECT_EQ(p.value("d6", "margin-left"), "0px");  // the first root of the seventh scope only
    EXPECT_EQ(p.value("d7", "margin-left"), "1px");  // the first root of the eighth (each is inside the previous)
    EXPECT_EQ(p.value("d199", "margin-left"), "1px");
    EXPECT_EQ(p.value("x", "margin-top"), "2px");
    EXPECT_LT(seconds, 1.0);
  }
  // Every element is a scoping limit of its parent's root while the top root stays: the nested scopes lose an
  // enclosing root at every level (values as Chrome 156 gives them for a shorter chain).
  std::string markup = "<!DOCTYPE html><style>@scope (div) to (:scope > .z) { @scope (div) { :scope > * { margin-right:"
                       " 1px } @scope (div) { :scope { margin-left: 1px } :scope > * > * { margin-top: 2px } } } }"
                       "</style><div class=top><div>";
  for (int i = 0; i < 300; ++i) markup += "<div class=z id=z" + std::to_string(i) + ">";
  markup += "<span id=x></span>";
  for (int i = 0; i < 300; ++i) markup += "</div>";
  markup += "</div></div>";
  const auto start = std::chrono::steady_clock::now();
  Page p(String::fromUtf8(markup));
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  EXPECT_EQ(p.value("z0", "margin-left"), "1px");
  EXPECT_EQ(p.value("z0", "margin-top"), "0px");
  for (const char* id : {"z5", "z299"}) {
    EXPECT_EQ(p.value(id, "margin-left"), "1px");
    EXPECT_EQ(p.value(id, "margin-right"), "1px");
    EXPECT_EQ(p.value(id, "margin-top"), "2px");
  }
  EXPECT_EQ(p.value("x", "margin-left"), "0px");
  EXPECT_EQ(p.value("x", "margin-top"), "2px");
  EXPECT_LT(seconds, 1.0);
}

// Thousands of @scope rules over a deep tree: only non-empty scoping results are stored along the path (not one
// per scope and ancestor), so memory follows the roots that exist.
TEST(Robustness, ManyScopesStoreOnlyTheirRoots) {
  std::string markup = "<!DOCTYPE html><style>";
  for (int i = 0; i < 3000; ++i) markup += "@scope (.c" + std::to_string(i) + ") { :scope { margin-left: 2px } }";
  markup += "</style>";
  for (int i = 0; i < 200; ++i) markup += "<div>";
  markup += "<span id=x class=c7></span>";
  for (int i = 0; i < 200; ++i) markup += "</div>";
  const auto start = std::chrono::steady_clock::now();
  Page p(String::fromUtf8(markup));
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  ScopeActivationCache& cache = p.engine->resolver().scopeActivations();
  cache.beginSession();
  {
    ElementRuleCollector collector(*p.el("x"), dom::PseudoKey(), p.engine.get());
    collector.collectMatchingRules(p.engine->authorRules(), CascadeOrigin::Author);
    EXPECT_TRUE(collector.hasMatches());
    EXPECT_LE(cache.storedEntries(), 2u);  // (.c7's scope, x); not 3000 scopes x 203 levels
  }
  cache.endSession();
  EXPECT_EQ(cache.storedEntries(), 0u);
  EXPECT_EQ(p.value("x", "margin-left"), "2px");
  EXPECT_LT(seconds, 1.0);
}

TEST(Robustness, HostileSheetsAndValuesDoNotCrash) {
  // Deep nesting of every grouping rule, layer explosions, scope chains, self-referencing functions and attr()
  // loops, and token soup in style attributes: the engine must neither crash nor grow without bound (memcap).
  std::string deep;
  for (int i = 0; i < 300; ++i) {
    deep += (i % 4 == 0) ? "@layer l" + std::to_string(i) + "{" : (i % 4 == 1) ? "@media all{" : (i % 4 == 2) ? "@scope (div){" : "div{";
  }
  deep += "margin-left: 1px;";
  for (int i = 0; i < 300; ++i) deep += "}";
  std::string layers;
  for (int i = 0; i < 3000; ++i) layers += "@layer a" + std::to_string(i) + "{#x{margin-left:" + std::to_string(i) + "px}}";
  const std::string sheets[] = {
      deep, layers,
      "@function --f(--a) { result: --f(var(--a)) var(--a); } #x { --q: --f(--f(--f(1))); width: --f(1) }",
      "#x { --a: attr(data-a type(*)); --b: if(style(--b: 1): 2; else: var(--b)); --c: if(if(x): y) }",
      "#x { margin: var(--, 1px) var( --a , ) var(--b,,) var(--c) env() attr() if() --() }",
      "@property --p { syntax: '<length>+'; inherits: true; initial-value: 1px 2px } #x { --p: 1px 2em; width: var(--p) }",
      ".a { & & & & & & & & & & & & & & & & & & & & { .b { & { & { & { margin: 1px } } } } } }",
      "@scope (a) to (b) { @scope (c) to (d) { @scope (e) { :scope { color: red } } } }",
      "@container style(--x: 1) { #x { margin-left: 2px } } @container (width > 1px) { #x { margin-left: 3px } }",
      "@import url(x.css) layer(a.b.c) supports(display: grid) screen; #x { color: revert-layer !important }",
  };
  for (const std::string& css : sheets) {
    Page p(String::fromUtf8("<!DOCTYPE html><style>" + css + "</style><div id=x data-a='attr(data-a)'><div></div></div>"));
    EXPECT_TRUE(p.el("x") && p.el("x")->computedStyle()) << css.substr(0, 40);
    (void)p.value("x", "margin-left");
    (void)p.value("x", "--q");
  }
  const char16_t* attributes[] = {u"--a: var(--a); width: var(--a)", u"margin: ;;;: :",
                                  u"color: color-mix(in srgb, currentcolor 300%, red)", u"--x: {;;}; width: var(--x)",
                                  u"width: calc(1px / 0 * 1e308)", u"all: revert-layer !important"};
  for (const char16_t* a : attributes) {
    String markup = String(u"<!DOCTYPE html><div id=x style=\"") + String(a) + String(u"\"></div>");
    Page p(markup);
    EXPECT_TRUE(p.el("x") && p.el("x")->computedStyle());
  }
}

// --- container queries, @page, position-try, slots, media, hints, animations -------------------------------------

TEST(Cascade, ContainerStyleAndSizeQueries) {
  Page p(u"<!DOCTYPE html><style>"
         u"#c { --mode: dark; container-type: inline-size; container-name: card }"
         u"@container style(--mode: dark) { .t { margin-left: 5px } }"
         u"@container style(--mode: light) { .t { margin-left: 99px } }"
         u"@container card (min-width: 100px) { .t { margin-top: 6px } }"
         u"@container nope (min-width: 1px) { .t { margin-right: 99px } }"
         u"</style><div id=c><span class=t id=t></span></div>");
  EXPECT_EQ(p.value("t", "margin-left"), "5px");   // every element is a style container
  EXPECT_EQ(p.value("t", "margin-top"), "0px");    // no laid-out size yet: the size query is unknown
  EXPECT_EQ(p.value("t", "margin-right"), "0px");  // no container of that name
  // Layout reports the container's size (style.md §9); its subtree restyles and the change is returned.
  ContainerSize size;
  size.width = 300;
  size.inlineSize = 300;
  size.height = 50;
  size.blockSize = 50;
  std::vector<StyleRecalcChange> changes = p.engine->recalcStyleForContainer(*p.el("c"), size);
  EXPECT_FALSE(changes.empty());
  ASSERT_TRUE(p.el("t")->computedStyle());
  EXPECT_TRUE(p.el("t")->computedStyle()->marginTop() == Length::fixed(6));
  EXPECT_TRUE(p.engine->recalcStyleForContainer(*p.el("c"), size).empty());  // unchanged size: nothing to do
}

TEST(Cascade, PageAndPositionTryStyles) {
  Page p(u"<!DOCTYPE html><style>@page { margin-left: 5px } @page :first { margin-top: 7px } @page :left { margin-right: 9px }"
         u"@position-try --flip { top: 10px; left: 20px; margin-left: 99px !important }"
         u"#a { position: absolute; top: 1px; bottom: 2px; left: 3px; right: 4px; margin-top: 5px }</style><div id=a></div>");
  std::shared_ptr<const ComputedStyle> first = p.engine->resolver().styleForPage(0, AtomicString());
  ASSERT_TRUE(first);
  EXPECT_TRUE(first->marginLeft() == Length::fixed(5));
  EXPECT_TRUE(first->marginTop() == Length::fixed(7));
  EXPECT_TRUE(first->marginRight() == Length::fixed(0));
  std::shared_ptr<const ComputedStyle> second = p.engine->resolver().styleForPage(1, AtomicString());
  EXPECT_TRUE(second->marginRight() == Length::fixed(9));
  EXPECT_TRUE(second->marginTop() == Length::fixed(0));
  // CSS Anchor Positioning 1 §5: the try rule's declarations beat the element's normal ones; tactics flip sides.
  dom::Element& a = *p.el("a");
  const css::CSSPositionTryRule* rule = p.engine->positionTryRule(AtomicString("--flip"), *p.doc);
  ASSERT_TRUE(rule);
  std::shared_ptr<const ComputedStyle> tried = p.engine->styleForPositionTry(a, rule, TryTactics{});
  EXPECT_TRUE(tried->top() == Length::fixed(10));
  EXPECT_TRUE(tried->left() == Length::fixed(20));
  EXPECT_TRUE(tried->bottom() == Length::fixed(2));
  EXPECT_TRUE(tried->marginLeft() == Length::fixed(0));  // !important is dropped from @position-try
  TryTactics flip;
  flip.flipBlock = true;
  std::shared_ptr<const ComputedStyle> flipped = p.engine->styleForPositionTry(a, nullptr, flip);
  EXPECT_TRUE(flipped->top() == Length::fixed(2));
  EXPECT_TRUE(flipped->bottom() == Length::fixed(1));
  EXPECT_TRUE(flipped->marginBottom() == Length::fixed(5));
  TryTactics swap;
  swap.flipStart = true;
  std::shared_ptr<const ComputedStyle> swapped = p.engine->styleForPositionTry(a, nullptr, swap);
  EXPECT_TRUE(swapped->top() == Length::fixed(3));
  EXPECT_TRUE(swapped->left() == Length::fixed(1));
}

TEST(Cascade, SlottedChildrenInheritThroughTheFlatTree) {
  Page p(u"<!DOCTYPE html><div id=host style='color: rgb(1, 1, 1)'><span id=light>x</span></div>");
  ExceptionState es;
  RefPtr<dom::ShadowRoot> root = p.el("host")->attachShadow(dom::ShadowRootInit{}, es);
  ASSERT_TRUE(root);
  RefPtr<dom::Element> wrapper = p.doc->createElement(AtomicString("div"), es);
  wrapper->setAttribute(dom::QualifiedName::attribute("style"), AtomicString("color: rgb(2, 2, 2); display: contents"));
  RefPtr<dom::Element> slot = p.doc->createElement(AtomicString("slot"), es);
  wrapper->appendChild(*slot, es);
  root->appendChild(*wrapper, es);
  p.update();
  // CSS Scoping 1 §3.1: the slotted span's parent box is the slot, which inherits from the wrapper.
  EXPECT_EQ(p.value("light", "color"), "rgb(2, 2, 2)");
  ASSERT_TRUE(p.el("light")->computedStyle());
  // A change to the light child's own style restyles it although its dirty bit climbs to the host.
  p.el("light")->setAttribute(dom::QualifiedName::attribute("style"), AtomicString("margin-left: 3px"));
  p.update();
  EXPECT_TRUE(p.el("light")->computedStyle()->marginLeft() == Length::fixed(3));
}

TEST(Cascade, MediaEnvironmentChangesReevaluateRules) {
  Page p(u"<!DOCTYPE html><style>@media (min-width: 2000px) { #a { margin-left: 5px } }"
         u"@media (prefers-color-scheme: dark) { #a { margin-top: 6px } } #b { width: 10vw }</style><div id=a></div><div id=b></div>");
  EXPECT_EQ(p.value("a", "margin-left"), "0px");
  EXPECT_EQ(p.value("b", "width"), "128px");
  css::MediaEnvironment env = p.engine->mediaEnvironment();
  env.viewportWidth = 2500;
  env.colorScheme = css::MediaEnvironment::ColorScheme::Dark;
  p.engine->setMediaEnvironment(env);
  EXPECT_EQ(p.value("a", "margin-left"), "5px");
  EXPECT_EQ(p.value("a", "margin-top"), "6px");
  EXPECT_EQ(p.value("b", "width"), "250px");
}

namespace {

// An element with presentational hints (HTML §15.3), as html-elements-core's legacy attributes will be.
class HintElement final : public html::HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HintElement(dom::Document& d) : html::HTMLElement(d, dom::QualifiedName::html(AtomicString("x-hint"))) {}
  bool isPresentationAttribute(const dom::QualifiedName& n) const override { return n.localName() == "width"; }
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override {
    const AtomicString& w = getAttribute(dom::QualifiedName::attribute("width"));
    if (!w.isNull()) out.addDimension("width", w);
    out.add("margin-left", String("4px"));
  }
};

}  // namespace

TEST(Cascade, PresentationalHintsAreTheLowestAuthorDeclarations) {
  Page p(u"<!DOCTYPE html><style>@layer l { x-hint { margin-left: 2px } } div x-hint { width: auto }</style><div id=d></div>");
  RefPtr<HintElement> e = adoptRef(new HintElement(*p.doc));
  e->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("h"));
  e->setAttribute(dom::QualifiedName::attribute("width"), AtomicString("50"));
  ExceptionState es;
  p.el("d")->appendChild(*e, es);
  p.update();
  // Cascade 5 §6.2: hints lose to every author rule, layered or not, but beat the UA.
  EXPECT_EQ(p.value("h", "margin-left"), "2px");
  EXPECT_EQ(p.value("h", "width"), "auto");
  e->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("c"));
  Page q(u"<!DOCTYPE html><div id=d></div>");
  RefPtr<HintElement> f = adoptRef(new HintElement(*q.doc));
  f->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("h"));
  f->setAttribute(dom::QualifiedName::attribute("width"), AtomicString("50%"));
  q.el("d")->appendChild(*f, es);
  q.update();
  EXPECT_EQ(q.value("h", "width"), "50%");
  EXPECT_EQ(q.value("h", "margin-left"), "4px");
  f->setAttribute(dom::QualifiedName::attribute("width"), AtomicString("7"));
  EXPECT_EQ(q.value("h", "width"), "7px");  // a presentational attribute change restyles the element
}

TEST(Cascade, InterpolationsEnterAsAnimationAndTransitionOrigins) {
  Page p(u"<!DOCTYPE html><div id=a></div>");
  RefPtr<css::CSSPropertyValueSet> author = css::CSSPropertyValueSet::parseDeclarations(
      String(u"margin-left: 1px; margin-top: 1px !important; margin-right: 1px !important").view(), css::ParserContext());
  MatchResult result;
  result.addMatched(*author, CascadeOrigin::Author);
  auto px = [](float v) { return css::CSSNumericValue::create(v, css::Unit::Px); };
  ActiveInterpolations animation{{css::PropertyId::MarginLeft, AtomicString(), nullptr, [&](StyleResolverState&) { return px(5); }},
                                 {css::PropertyId::MarginTop, AtomicString(), nullptr, [&](StyleResolverState&) { return px(6); }},
                                 {css::PropertyId::Variable, AtomicString("--k"), nullptr,
                                  [&](StyleResolverState&) { return px(8); }}};
  ActiveInterpolations transition{{css::PropertyId::MarginRight, AtomicString(), nullptr,
                                   [&](StyleResolverState&) { return px(7); }}};
  StyleResolverState state(*p.engine, *p.el("a"), dom::PseudoKey(), p.doc->body()->computedStyle().get(), nullptr);
  StyleCascade cascade(state);
  cascade.addMatchResult(result);
  cascade.addInterpolations(animation, CascadeOrigin::Animation);
  cascade.addInterpolations(transition, CascadeOrigin::Transition);
  cascade.apply();
  EXPECT_TRUE(state.style().marginLeft() == Length::fixed(5));   // animations beat normal author declarations
  EXPECT_TRUE(state.style().marginTop() == Length::fixed(1));    // ... but not important ones
  EXPECT_TRUE(state.style().marginRight() == Length::fixed(7));  // transitions beat everything
  const css::CSSValue* k = state.style().style().customProperties().get(AtomicString("--k"));
  EXPECT_TRUE(k && k->cssText() == String("8px"));
}

TEST(StyleSheets, QuirksModeLoadsQuirksSheet) {
  EXPECT_GT(uaStyleSheets(true).size(), uaStyleSheets(false).size());
  EXPECT_FALSE(uaStyleSheetText("html").empty());
  EXPECT_FALSE(uaStyleSheetText("style_mac").empty());
  EXPECT_FALSE(uaStyleSheetText("style_fullscreen").empty());
  EXPECT_GT(uaRuleSet(false).ruleCount(), 250u);
  Page quirks(u"<html><body><table><tr><td id=td>x</td></tr></table><input type=radio id=r></body></html>");
  EXPECT_TRUE(quirks.doc->inQuirksMode());
  EXPECT_EQ(quirks.value("r", "border-top-left-radius"), "50%");  // mac.css
}

TEST(Robustness, DeepUnrenderedSubtreesResolveIteratively) {
  // getComputedStyle inside a display:none subtree resolves every unstyled ancestor (style.md §11); script-built
  // trees can be far deeper than the parser's 512 levels, so that walk must not recurse.
  Page p(u"<!DOCTYPE html><div id=top style='display: none; color: rgb(1, 2, 3)'></div>");
  ExceptionState es;
  RefPtr<dom::Element> cur(p.el("top"));
  for (int i = 0; i < 20000; ++i) {
    RefPtr<dom::Element> next = p.doc->createElement(AtomicString("div"), es);
    cur->appendChild(*next, es);
    cur = next;
  }
  cur->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("deep"));
  EXPECT_EQ(p.value("deep", "color"), "rgb(1, 2, 3)");
  EXPECT_EQ(p.value("deep", "color", "::selection"), "rgb(1, 2, 3)");  // no highlight rules: the element's color
}

TEST(StyleSheets, UserOriginSitsBetweenUserAgentAndAuthor) {
  // CSS Cascade 5 §6.2: user normal beats UA normal and loses to author normal; user !important beats author
  // !important.
  Page p(u"<!DOCTYPE html><style>#a { margin-left: 3px; margin-top: 3px !important }</style><div id=a></div><p id=b></p>");
  css::ParserContext ctx;
  p.engine->addUserStyleSheet(css::CSSStyleSheet::createDetached(
      u"#a { margin-left: 2px; margin-top: 2px !important; margin-right: 2px } p { margin-top: 5px }", ctx));
  EXPECT_EQ(p.value("a", "margin-left"), "3px");
  EXPECT_EQ(p.value("a", "margin-top"), "2px");
  EXPECT_EQ(p.value("a", "margin-right"), "2px");
  EXPECT_EQ(p.value("b", "margin-top"), "5px");  // beats html.css p { margin-block: 1em }
}

TEST(Robustness, DeepRenderedTreesRecalcWithoutRecursion) {
  // Script-built trees can be far deeper than the parser's 512 levels; the recalc walk must not overflow the stack.
  Page p(u"<!DOCTYPE html><div id=top style='color: rgb(1, 2, 3)'></div>");
  ExceptionState es;
  RefPtr<dom::Element> cur(p.el("top"));
  for (int i = 0; i < 100000; ++i) {
    RefPtr<dom::Element> next = p.doc->createElement(AtomicString(i % 2 ? "span" : "div"), es);
    cur->appendChild(*next, es);
    cur = next;
  }
  cur->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("deep"));
  p.update();
  ASSERT_TRUE(cur->computedStyle());
  EXPECT_EQ(p.value("deep", "color"), "rgb(1, 2, 3)");
  p.el("top")->setAttribute(dom::QualifiedName::attribute("style"), AtomicString("color: rgb(4, 5, 6)"));
  p.update();
  EXPECT_EQ(p.value("deep", "color"), "rgb(4, 5, 6)");
}

TEST(Variables, DeepChainsResolveAsInChrome) {
  // Chrome 156 resolves these with no fixed depth limit (var() chains of 6000, @function chains of 500, 300 nested
  // fallbacks, 200 nested if()); only the stack bounds them.
  auto chain = [](int n) {
    std::string css = "--v0: 1px;";
    for (int i = 1; i <= n; ++i) css += "--v" + std::to_string(i) + ": var(--v" + std::to_string(i - 1) + ");";
    return css + "margin-left: var(--v" + std::to_string(n) + ")";
  };
  auto fallbacks = [](int n) {
    std::string v = "1px";
    for (int i = 0; i < n; ++i) v = "var(--u" + std::to_string(i) + ", " + v + ")";
    return "margin-left: " + v;
  };
  auto ifs = [](int n) {
    std::string v = "1px";
    for (int i = 0; i < n; ++i) v = "if(supports(display: block): " + v + "; else: 9px)";
    return "margin-left: " + v;
  };
  auto run = [](const std::string& style, const std::string& sheet = std::string()) {
    Page p(String::fromUtf8("<!DOCTYPE html><style>" + sheet + "</style><div id=x style='" + style + "'></div>"));
    return p.value("x", "margin-left");
  };
  for (int n : {10, 65, 100, 1000}) EXPECT_EQ(run(chain(n)), "1px") << n;
  // Far past any stack: invalid at computed-value time, never a crash.
  EXPECT_EQ(run(chain(30000)), "0px");
  for (int n : {65, 100, 200}) EXPECT_EQ(run(fallbacks(n)), "1px") << n;
  for (int n : {65, 100, 200}) EXPECT_EQ(run(ifs(n)), "1px") << n;
  for (int n : {17, 64, 500}) {
    std::string css = "@function --f0() { result: 1px; }";
    for (int i = 1; i <= n; ++i)
      css += "@function --f" + std::to_string(i) + "() { result: --f" + std::to_string(i - 1) + "(); }";
    EXPECT_EQ(run("margin-left: --f" + std::to_string(n) + "()", css), "1px") << n;
  }
}

TEST(CascadeProbe, ElementsWithoutAComputedStyleReadEmpty) {
  // CSSOM §9 getComputedStyle, as Chrome 156 does it: a disconnected element, or one in a document without a
  // browsing context, has an empty declaration (length 0); an element outside the flat tree (an unslotted child of
  // a shadow host) lists every property with "" values; a display:none descendant is computed.
  Page p(u"<!DOCTYPE html><style>#u { color: rgb(5, 6, 7) }</style><div id=host style='color: rgb(1, 1, 1)'>"
         u"<span id=u></span><b id=s slot=named></b></div><div style='display: none'><i id=n></i></div>"
         u"<template id=t><span style='color: blue'></span></template>");
  ExceptionState es;
  RefPtr<dom::ShadowRoot> root = p.el("host")->attachShadow(dom::ShadowRootInit{}, es);
  ASSERT_TRUE(root);
  RefPtr<dom::Element> slot = p.doc->createElement(AtomicString("slot"), es);
  slot->setAttribute(dom::QualifiedName::attribute("name"), AtomicString("named"));
  root->appendChild(*slot, es);
  p.update();
  RefPtr<css::CSSStyleDeclaration> u = getComputedStyle(*p.el("u"), String());
  EXPECT_TRUE(u->length() > 0);
  EXPECT_EQ(u->getPropertyValue(String(u"color")).toUtf8(), "");
  EXPECT_EQ(u->getPropertyValue(String(u"display")).toUtf8(), "");
  EXPECT_EQ(p.value("s", "color"), "rgb(1, 1, 1)");
  EXPECT_EQ(p.value("n", "display"), "inline");

  RefPtr<dom::Element> detached = p.doc->createElement(AtomicString("div"), es);
  detached->setAttribute(dom::QualifiedName::attribute("style"), AtomicString("color: red"));
  RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*detached, String());
  EXPECT_EQ(d->length(), 0u);
  EXPECT_EQ(d->getPropertyValue(String(u"color")).toUtf8(), "");
  EXPECT_EQ(d->item(0).toUtf8(), "");
  // Live: once connected the same declaration reads the element's style, and after removal it is empty again.
  p.doc->body()->appendChild(*detached, es);
  EXPECT_EQ(d->getPropertyValue(String(u"color")).toUtf8(), "rgb(255, 0, 0)");
  EXPECT_TRUE(d->length() > 0);
  detached->remove();
  EXPECT_EQ(d->length(), 0u);
  EXPECT_EQ(d->getPropertyValue(String(u"color")).toUtf8(), "");

  // DOMParser-like documents and template contents have no browsing context.
  RefPtr<dom::Document> other =
      html::parseHTMLString(u"<p id=q style='color: green'>x</p>", url::URL::parse(std::string_view("about:blank")));
  RefPtr<css::CSSStyleDeclaration> q = getComputedStyle(*other->getElementById(AtomicString("q")), String());
  EXPECT_EQ(q->length(), 0u);
  EXPECT_EQ(q->getPropertyValue(String(u"color")).toUtf8(), "");
}

TEST(StyleAdjuster, DisplayContentsOnUnusualElements) {
  // CSS Display 3 Appendix B, values from Chrome 156: replaced and form-control HTML elements, every SVG element but
  // <g>/<use>/<tspan>/an inner <svg>, and every MathML element compute display: contents to none.
  Page p(u"<!DOCTYPE html><style>.c { display: contents }</style>"
         u"<br class=c id=br><img class=c id=img><input class=c id=input><select class=c id=select></select>"
         u"<video class=c id=video></video><iframe class=c id=iframe></iframe><meter class=c id=meter></meter>"
         u"<button class=c id=button></button><details class=c id=details></details><fieldset class=c id=fieldset>"
         u"<legend class=c id=legend></legend></fieldset><slot class=c id=slot></slot><span class=c id=span></span>"
         u"<svg id=outer><g class=c id=g><rect class=c id=rect></rect></g><svg class=c id=inner></svg>"
         u"<text><tspan class=c id=tspan>x</tspan><textPath class=c id=tp>y</textPath></text><use class=c id=use></use>"
         u"<a class=c id=sa></a><switch class=c id=sw></switch><foreignObject class=c id=fo><div class=c id=fodiv></div>"
         u"<svg class=c id=fosvg></svg></foreignObject></svg><svg class=c id=svgc></svg>"
         u"<math class=c id=mathc></math><math><mrow class=c id=mrow><mi class=c id=mi>x</mi></mrow></math>");
  const std::pair<const char*, const char*> expected[] = {
      {"br", "none"}, {"img", "none"}, {"input", "none"}, {"select", "none"}, {"video", "none"}, {"iframe", "none"},
      {"meter", "none"}, {"button", "contents"}, {"details", "contents"}, {"fieldset", "contents"},
      {"legend", "contents"}, {"slot", "contents"}, {"span", "contents"}, {"outer", "inline"}, {"g", "contents"},
      {"rect", "none"}, {"inner", "contents"}, {"tspan", "contents"}, {"tp", "none"}, {"use", "contents"},
      {"sa", "none"}, {"sw", "none"}, {"fo", "none"}, {"fodiv", "contents"}, {"fosvg", "none"}, {"svgc", "none"},
      {"mathc", "none"}, {"mrow", "none"}, {"mi", "none"}};
  for (const auto& [id, display] : expected) EXPECT_EQ(p.value(id, "display"), display) << id;
}

TEST(StyleAdjuster, TextDecorationsPropagateAsInChrome) {
  // CSS Text Decoration 3 §2.1; -webkit-text-decorations-in-effect values from Chrome 156.
  Page p(u"<!DOCTYPE html><style>#set { -webkit-text-decorations-in-effect: overline }</style>"
         u"<a href=#x style='text-decoration: underline' id=a><span id=s1>x<b id=b1>y</b></span>"
         u"<span id=ib style='display:inline-block'><i id=i1>z</i></span><span id=fl style='float:left'><i id=i2>z</i></span>"
         u"<span id=ab style='position:absolute'><i id=i3>z</i></span><span id=rel style='position:relative'>r</span>"
         u"<span id=tc style='display:table-cell'>t</span><span id=rt style='display:ruby-text'>t</span><img id=img>"
         u"<svg id=svg><text id=svgtext>t</text></svg><math id=math style='display: math'></math></a>"
         u"<div id=d style='text-decoration: line-through overline'><p id=p style='text-decoration: underline wavy red'>"
         u"<span id=s2>q</span></p><div id=c style='display:contents'><i id=i4>w</i></div></div>"
         u"<span id=set>set</span><span style='text-decoration: underline'><span id=set2"
         u" style='-webkit-text-decorations-in-effect: none'>n</span></span><div id=host style='text-decoration: underline'></div>");
  ExceptionState es;
  RefPtr<dom::ShadowRoot> root = p.el("host")->attachShadow(dom::ShadowRootInit{}, es);
  RefPtr<dom::Element> inShadow = p.doc->createElement(AtomicString("span"), es);
  root->appendChild(*inShadow, es);
  p.update();
  const std::pair<const char*, const char*> expected[] = {
      {"a", "underline"}, {"s1", "underline"}, {"b1", "underline"}, {"ib", "none"}, {"i1", "none"}, {"fl", "none"},
      {"i2", "none"}, {"ab", "none"}, {"i3", "none"}, {"rel", "underline"}, {"tc", "underline"}, {"rt", "none"},
      {"img", "underline"}, {"svg", "none"}, {"svgtext", "none"}, {"math", "none"},
      {"d", "overline line-through"}, {"p", "underline overline line-through"},
      {"s2", "underline overline line-through"}, {"c", "overline line-through"}, {"i4", "overline line-through"},
      {"set", "none"}, {"set2", "underline"}, {"host", "underline"}};
  for (const auto& [id, value] : expected) EXPECT_EQ(p.value(id, "-webkit-text-decorations-in-effect"), value) << id;
  RefPtr<css::CSSStyleDeclaration> shadow = getComputedStyle(*inShadow, String());
  EXPECT_EQ(shadow->getPropertyValue(String(u"-webkit-text-decorations-in-effect")).toUtf8(), "underline");
  // Each decoration keeps its decorating box's line, style and resolved color, outermost first.
  const auto& list = p.el("s2")->computedStyle()->appliedTextDecorations().list();
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[0].lines, AppliedTextDecoration::kOverline | AppliedTextDecoration::kLineThrough);
  EXPECT_TRUE(list[0].style == css::Keyword::Solid);
  EXPECT_EQ(list[0].color.toRGBA32(), 0x000000FFu);
  EXPECT_EQ(list[1].lines, AppliedTextDecoration::kUnderline);
  EXPECT_TRUE(list[1].style == css::Keyword::Wavy);
  EXPECT_EQ(list[1].color.toRGBA32(), 0xFF0000FFu);

  // Quirks mode: a <font color> recolors the decorations it inherits (Blink OverridesTextDecorationColors).
  Page q(u"<html><div style='text-decoration: underline; color: rgb(0, 0, 255)'><font color=red style='color: red' id=f>"
         u"<span id=fs>x</span></font></div>");
  ASSERT_TRUE(q.doc->inQuirksMode());
  const auto& quirky = q.el("fs")->computedStyle()->appliedTextDecorations().list();
  ASSERT_EQ(quirky.size(), 1u);
  EXPECT_EQ(quirky[0].color.toRGBA32(), 0xFF0000FFu);
}

TEST(StyleAdjuster, ElementSpecificAdjustmentsAsInChrome) {
  // Blink's AdjustStyleForHTMLElement / AdjustStyleForSvgElement / AdjustStyleForDisplay / LayoutTheme::AdjustStyle;
  // every expected value is Chrome 156's getComputedStyle.
  Page p(u"<!DOCTYPE html><style>.d { text-decoration-skip-ink: all; text-underline-offset: 3px;"
         u" text-emphasis-style: dot; column-count: 2; column-width: 10px; column-gap: 5px }</style>"
         u"<textarea id=ta1></textarea><textarea id=ta3 style='overflow-x: visible; overflow-y: hidden'></textarea>"
         u"<marquee id=mq style='overflow: visible'>m</marquee>"
         u"<center><table id=t1><tr><td id=td1>x</td></tr></table></center>"
         u"<div style='text-align: right'><table id=t3></table></div>"
         u"<span id=wm style='writing-mode: vertical-rl'>v</span><div style='writing-mode: vertical-rl'><span id=wm2>v</span></div>"
         u"<table><tbody id=tb style='writing-mode: vertical-rl'><tr id=tr style='writing-mode: vertical-lr'>"
         u"<td id=td2 style='writing-mode: vertical-lr'>c</td></tr></tbody><colgroup id=cg style='writing-mode: vertical-rl'>"
         u"<col id=col style='writing-mode: vertical-rl'></colgroup></table>"
         u"<svg class=d id=svg><g class=d id=g></g><text class=d id=t style='display: inline'>t</text>"
         u"<foreignObject id=sfo style='display: inline'></foreignObject></svg><span class=d id=span>s</span>"
         u"<span id=m1 style='display: math'></span><div style='display: flex'><span id=fi style='float: left'>x</span></div>"
         u"<input id=in1 style='display: inline'><input id=in2 style='display: table'><input id=in3 style='display: list-item'>"
         u"<input id=in4 style='display: inline; appearance: none'><input id=in7 type=checkbox style='display: table-cell'>"
         u"<input id=in10 style='display: inline-flex'><select id=sel style='display: inline'></select>"
         u"<button id=btn2 style='display: inline; appearance: none'>x</button><meter id=met style='display: inline'></meter>");
  const std::tuple<const char*, const char*, const char*> expected[] = {
      {"ta1", "overflow-x", "auto"}, {"ta1", "overflow-y", "auto"}, {"ta3", "overflow-x", "auto"},
      {"ta3", "overflow-y", "hidden"}, {"mq", "overflow-x", "hidden"}, {"mq", "overflow-y", "hidden"},
      {"t1", "text-align", "start"}, {"td1", "text-align", "start"}, {"t3", "text-align", "right"},
      {"wm", "display", "inline-block"}, {"wm2", "display", "inline"}, {"tb", "writing-mode", "horizontal-tb"},
      {"tr", "writing-mode", "horizontal-tb"}, {"td2", "writing-mode", "vertical-lr"},
      {"cg", "writing-mode", "horizontal-tb"}, {"col", "writing-mode", "horizontal-tb"},
      {"svg", "text-decoration-skip-ink", "auto"}, {"svg", "text-underline-offset", "auto"},
      {"svg", "text-emphasis-style", "none"}, {"svg", "column-count", "2"}, {"g", "text-decoration-skip-ink", "auto"},
      {"t", "display", "block"}, {"t", "column-count", "auto"}, {"t", "column-width", "auto"},
      {"t", "column-gap", "normal"}, {"sfo", "display", "block"}, {"span", "text-decoration-skip-ink", "all"},
      {"span", "text-underline-offset", "3px"}, {"span", "text-emphasis-style", "dot"}, {"m1", "display", "inline"},
      {"fi", "float", "left"}, {"fi", "display", "block"}, {"in1", "display", "inline-block"},
      {"in2", "display", "block"}, {"in3", "display", "block"}, {"in4", "display", "inline"},
      {"in7", "display", "inline-block"}, {"in10", "display", "inline-flex"}, {"sel", "display", "inline-block"},
      {"btn2", "display", "inline"}, {"met", "display", "inline-block"}};
  for (const auto& [id, property, value] : expected) {
    EXPECT_EQ(p.value(id, property), value) << id << " " << property;
  }
}

TEST(PseudoElements, FirstLineAndFirstLetterInheritance) {
  // CSS Pseudo 4 §2.3-§2.4 with Chrome 156's getComputedStyle values: ::first-letter (when its rules match) inherits
  // from ::first-line; a block container that continues an ancestor's first formatted line (the ancestor's first
  // in-flow block-level box, through block containers) has that ancestor's ::first-line rules over its own style.
  Page p(u"<!DOCTYPE html><style>"
         u"#p::first-line { color: rgb(255, 0, 0); letter-spacing: 3px; background-color: rgb(0, 255, 0) }"
         u"#p::first-letter { font-size: 30px } #y2::first-letter { font-size: 20px } #own::first-line { letter-spacing: 4px }"
         u".fl::first-line { color: rgb(0, 0, 255); background-color: rgb(1, 1, 1) } #c3 { color: rgb(0, 128, 0); letter-spacing: 2px }"
         u"</style><p id=p style='color: rgb(0, 0, 0)'>Hello world</p>"
         u"<div class=fl><span>inline first</span><p id=p2>x</p></div>"
         u"<div class=fl><p id=p3 style='float:left'>f</p><p id=p3b>x</p></div>"
         u"<div class=fl>text<p id=p4>x</p></div><div class=fl><!-- c --> <p id=p5>x</p></div>"
         u"<div class=fl><p id=p6 style='display:inline-block'>x</p></div>"
         u"<div class=fl><div id=b><p id=c>x</p></div></div><div class=fl><div id=b2 style='display:flex'><p id=c2>x</p></div></div>"
         u"<div class=fl><p id=y2>x</p></div><div class=fl><p id=own>x</p></div>"
         u"<div class=fl><p style='display:none'></p><p id=after>x</p></div>"
         u"<span class=fl><p id=inspan>x</p></span><div class=fl style='display: flex'><p id=flexitem>x</p></div>"
         u"<ul class=fl><li id=li>x</li></ul><div class=fl><p id=pempty></p><p id=p7>x</p></div>"
         u"<div class=fl><p id=c3>x</p></div>");
  const std::tuple<const char*, const char*, const char*, const char*> expected[] = {
      {"p", "::first-letter", "color", "rgb(255, 0, 0)"}, {"p", "::first-letter", "letter-spacing", "3px"},
      {"p", "::first-letter", "background-color", "rgba(0, 0, 0, 0)"}, {"p", "::first-letter", "font-size", "30px"},
      {"p2", "::first-line", "color", "rgb(0, 0, 0)"}, {"p3", "::first-line", "color", "rgb(0, 0, 0)"},
      {"p3b", "::first-line", "color", "rgb(0, 0, 255)"}, {"p4", "::first-line", "color", "rgb(0, 0, 0)"},
      {"p5", "::first-line", "color", "rgb(0, 0, 255)"}, {"p6", "::first-line", "color", "rgb(0, 0, 0)"},
      {"b", "::first-line", "color", "rgb(0, 0, 0)"}, {"c", "::first-line", "color", "rgb(0, 0, 255)"},
      {"c2", "::first-line", "color", "rgb(0, 0, 0)"}, {"y2", "::first-line", "color", "rgb(0, 0, 255)"},
      {"y2", "::first-letter", "color", "rgb(0, 0, 255)"}, {"own", "::first-line", "color", "rgb(0, 0, 0)"},
      {"own", "::first-line", "letter-spacing", "4px"}, {"own", "::first-letter", "letter-spacing", "normal"},
      {"after", "::first-line", "color", "rgb(0, 0, 255)"}, {"inspan", "::first-line", "color", "rgb(0, 0, 0)"},
      {"flexitem", "::first-line", "color", "rgb(0, 0, 0)"}, {"li", "::first-line", "color", "rgb(0, 0, 255)"},
      {"pempty", "::first-line", "color", "rgb(0, 0, 255)"}, {"p7", "::first-line", "color", "rgb(0, 0, 0)"},
      {"p5", "::first-letter", "color", "rgb(0, 0, 0)"},
      // The ancestor's rules win over the element's own declarations; its other inherited values stay.
      {"c3", "::first-line", "color", "rgb(0, 0, 255)"}, {"c3", "::first-line", "letter-spacing", "2px"},
      {"c3", "::first-line", "background-color", "rgb(1, 1, 1)"}};
  for (const auto& [id, pseudo, property, value] : expected) {
    EXPECT_EQ(p.value(id, property, pseudo), value) << id << pseudo << " " << property;
  }
}

TEST(Robustness, NestedDecorationsStayBounded) {
  // 20000 nested decorating boxes: without a bound the propagated lists would hold 2 * 10^8 entries.
  Page p(u"<!DOCTYPE html><div id=top></div>");
  ExceptionState es;
  RefPtr<dom::Element> cur(p.el("top"));
  for (int i = 0; i < 20000; ++i) {
    RefPtr<dom::Element> next = p.doc->createElement(AtomicString("span"), es);
    next->setAttribute(dom::QualifiedName::attribute("style"),
                       AtomicString(i == 100 ? "text-decoration: overline" : "text-decoration: underline"));
    cur->appendChild(*next, es);
    cur = next;
  }
  p.update();
  ASSERT_TRUE(cur->computedStyle());
  EXPECT_TRUE(cur->computedStyle()->appliedTextDecorations().list().size() <= 64u);
  EXPECT_EQ(cur->computedStyle()->appliedTextDecorations().linesInEffect(),
            AppliedTextDecoration::kUnderline | AppliedTextDecoration::kOverline);
}

TEST(Robustness, NestedCustomPropertiesShareStorage) {
  // 20000 nested elements each declaring one more custom property: copied maps would hold 2 * 10^8 entries.
  Page p(u"<!DOCTYPE html><div id=top style='--root: r'></div>");
  ExceptionState es;
  RefPtr<dom::Element> cur(p.el("top"));
  for (int i = 0; i < 20000; ++i) {
    RefPtr<dom::Element> next = p.doc->createElement(AtomicString("span"), es);
    next->setAttribute(dom::QualifiedName::attribute("style"),
                       AtomicString(String::fromUtf8("--v" + std::to_string(i) + ": " + std::to_string(i))));
    cur->appendChild(*next, es);
    cur = next;
  }
  cur->setAttribute(dom::QualifiedName::attribute("id"), AtomicString("deep"));
  p.update();
  const CustomPropertyMap& map = cur->computedStyle()->customProperties();
  EXPECT_EQ(map.size(), 20001u);
  EXPECT_EQ(p.value("deep", "--v0"), "0");
  EXPECT_EQ(p.value("deep", "--v19999"), "19999");
  EXPECT_EQ(p.value("deep", "--root"), "r");
}

TEST(ComputedValues, CustomPropertyMapIsAPersistentSortedMap) {
  auto value = [](const char* text) { return css::CSSCustomIdentValue::create(AtomicString(text)); };
  CustomPropertyMap a;
  for (const char* name : {"--m", "--b", "--z", "--a", "--k"}) a.set(AtomicString(name), value(name));
  CustomPropertyMap b = a;  // shares every node
  EXPECT_TRUE(a == b);
  b.set(AtomicString("--b"), value("other"));
  b.set(AtomicString("--q"), value("q"), false);
  b.set(AtomicString("--z"), nullptr);
  EXPECT_EQ(a.size(), 5u);  // the copy's changes do not reach the original
  EXPECT_EQ(a.get(AtomicString("--b"))->cssText().toUtf8(), "--b");
  EXPECT_TRUE(a.get(AtomicString("--z")));
  EXPECT_EQ(b.get(AtomicString("--b"))->cssText().toUtf8(), "other");
  EXPECT_FALSE(b.get(AtomicString("--z")));
  EXPECT_FALSE(a == b);
  std::vector<std::string> names;
  for (const AtomicString& n : b.names()) names.push_back(n.string().toUtf8());
  EXPECT_TRUE((names == std::vector<std::string>{"--a", "--b", "--k", "--m", "--q"}));
  EXPECT_TRUE(b.hasNonInherited());
  b.removeNonInherited();
  EXPECT_FALSE(b.hasNonInherited());
  EXPECT_EQ(b.size(), 4u);
  CustomPropertyMap c;
  for (const char* name : {"--k", "--a", "--m", "--b"}) c.set(AtomicString(name), value(name));
  c.set(AtomicString("--b"), value("other"));
  EXPECT_TRUE(b == c);  // equal contents, different shapes
}

TEST(PseudoElements, ElementBackedAndUAHighlightPseudosAsInChrome) {
  // Chrome 156: ::placeholder, ::file-selector-button and ::details-content resolve only where their UA shadow element
  // exists (elsewhere no rule applies: inherited and initial values); the UA sheet's ::spelling-error rules match every
  // element but do not start a highlight style, so with no author rules the highlight inherits from the element.
  Page p(u"<!DOCTYPE html><style>#d2::placeholder { color: rgb(255, 0, 0) } #i2::placeholder { color: rgb(0, 255, 0) }"
         u" #det2::details-content { color: rgb(2, 2, 2) } #d5::file-selector-button { color: rgb(1, 1, 1) }</style>"
         u"<div id=d style='color: rgb(10, 10, 10)'></div><div id=d2 style='color: rgb(10, 10, 10)'></div>"
         u"<input id=i placeholder=x style='color: rgb(10, 10, 10)'><input id=i2 placeholder=x>"
         u"<textarea id=ta placeholder=y></textarea><input id=i3 style='color: rgb(10, 10, 10)'>"
         u"<details id=det style='color: rgb(3, 3, 3)'></details><details id=det2></details>"
         u"<div id=d4 style='color: rgb(4, 4, 4)'></div><div id=d5 style='color: rgb(5, 5, 5)'></div>");
  const std::tuple<const char*, const char*, const char*, const char*> expected[] = {
      {"d", "::placeholder", "color", "rgb(10, 10, 10)"}, {"d2", "::placeholder", "color", "rgb(10, 10, 10)"},
      {"i", "::placeholder", "color", "rgb(117, 117, 117)"}, {"i2", "::placeholder", "color", "rgb(0, 255, 0)"},
      {"ta", "::placeholder", "color", "rgb(117, 117, 117)"}, {"i3", "::placeholder", "color", "rgb(10, 10, 10)"},
      {"i", "::placeholder", "overflow-x", "hidden"}, {"d", "::placeholder", "overflow-x", "visible"},
      {"det", "::details-content", "color", "rgb(3, 3, 3)"}, {"det2", "::details-content", "color", "rgb(2, 2, 2)"},
      {"d4", "::details-content", "color", "rgb(4, 4, 4)"}, {"d4", "::details-content", "display", "inline"},
      {"d5", "::file-selector-button", "color", "rgb(5, 5, 5)"}, {"d2", "::placeholder", "display", "inline"},
      {"i3", "::placeholder", "display", "inline"},
      {"d", "::spelling-error", "color", "rgb(10, 10, 10)"}, {"d", "::grammar-error", "color", "rgb(10, 10, 10)"}};
  for (const auto& [id, pseudo, property, value] : expected) {
    EXPECT_EQ(p.value(id, property, pseudo), value) << id << pseudo << " " << property;
  }
}

// --- w3-followups: style correctness (status-w4 requests 15-19, 22, 27, 28, 30-34) ------------------------------------

TEST(FollowupsStyle, WebkitBoxChildrenAreNotBlockifiedButFlexItemsAre) {
  // Chrome 156 (props-box-display probe): only flex and grid containers blockify their children.
  Page p(u"<!DOCTYPE html><div id=wb style='display:-webkit-box'><span id=a>x</span></div>"
         u"<div id=fx style='display:flex'><span id=b>x</span></div><div id=gr style='display:inline-grid'><span id=c>x</span></div>");
  EXPECT_EQ(p.value("a", "display"), "inline");
  EXPECT_EQ(p.value("b", "display"), "block");
  EXPECT_EQ(p.value("c", "display"), "block");
}

TEST(FollowupsStyle, OverflowClipStaysClipWhenTheOtherAxisScrolls) {
  Page p(u"<!DOCTYPE html><div id=a style='overflow-x:hidden;overflow-y:clip'></div>"
         u"<div id=b style='overflow-x:visible;overflow-y:scroll'></div><div id=c style='overflow-x:clip;overflow-y:auto'></div>"
         u"<div id=d style='overflow-x:clip;overflow-y:visible'></div>");
  EXPECT_EQ(p.value("a", "overflow"), "hidden clip");
  EXPECT_EQ(p.value("b", "overflow"), "auto scroll");
  EXPECT_EQ(p.value("c", "overflow"), "clip auto");
  EXPECT_EQ(p.value("d", "overflow"), "clip visible");
}

TEST(FollowupsStyle, LhAndRlhUseTheParentsLineHeightInFontDeclarations) {
  Page p(u"<!DOCTYPE html><html style='line-height:30px;font-size:20px'><body style='margin:0'>"
         u"<div id=a style='font-size:1lh'></div><div id=b style='line-height:2lh'></div>"
         u"<div id=c style='line-height:10px;width:1lh'><i id=d style='font-size:1rlh;width:1rlh'></i></div></body></html>");
  EXPECT_EQ(p.value("a", "font-size"), "30px") << "1lh in font-size is the parent's computed line-height";
  EXPECT_EQ(p.value("b", "line-height"), "60px");
  EXPECT_EQ(p.value("c", "width"), "10px") << "elsewhere the element's own line-height";
  EXPECT_EQ(p.value("d", "font-size"), "30px") << "rlh is the root's";
}

TEST(FollowupsStyle, VarInAFlowRelativeShorthandSurvivesTheLogicalMapping) {
  Page p(u"<!DOCTYPE html><div id=a style='--x: red; border-block: 3px solid var(--x, blue)'></div>"
         u"<div id=b style='border-inline-color: var(--missing, green); border-inline-style: solid'></div>"
         u"<div id=c style='writing-mode: vertical-rl; border-block-width: var(--w, 5px); border-block-style: solid'></div>");
  EXPECT_EQ(p.value("a", "border-top-color"), "rgb(255, 0, 0)");
  EXPECT_EQ(p.value("a", "border-bottom-width"), "3px");
  EXPECT_EQ(p.value("b", "border-left-color"), "rgb(0, 128, 0)");
  EXPECT_EQ(p.value("c", "border-left-width"), "5px") << "block-start/end are left/right in vertical-rl";
}

TEST(FollowupsStyle, AttrFunctionStringKeywordAndNamespaces) {
  Page p(u"<!DOCTYPE html><div id=a title=x></div><div id=b></div><div id=c title=x></div><div id=d></div>"
         u"<style>#a::before { content: attr(title string, 'none') } #a::after { content: attr(title string, \"\") }"
         u"#b::before { content: attr(title foo, 'd') } #b::after { content: attr(svg|title) 'x' }"
         u"#c::before { content: attr(title string) } #c::after { content: attr(title foo) }"
         u"#d::before { content: attr(nope string) } #d::after { content: attr(nope raw-string) }</style>");
  // An unknown type, `string` included, is invalid: the fallback, else invalid at computed-value time (Chrome).
  EXPECT_EQ(p.value("a", "content", "::before"), "\"none\"");
  EXPECT_EQ(p.value("a", "content", "::after"), "\"\"");
  EXPECT_EQ(p.value("b", "content", "::before"), "\"d\"");
  EXPECT_EQ(p.value("b", "content", "::after"), "none") << "attr(ns|name) is not accepted";
  EXPECT_EQ(p.value("c", "content", "::before"), "none");
  EXPECT_EQ(p.value("c", "content", "::after"), "none");
  EXPECT_EQ(p.value("d", "content", "::before"), "none");
  EXPECT_EQ(p.value("d", "content", "::after"), "none") << "raw-string of a missing attribute, no fallback";
  // Chrome rejects attr(ns|name) while parsing, so the earlier declaration stays.
  Page q(u"<!DOCTYPE html><style>#a::before { content: \"a\"; content: attr(foo|bar) }</style><div id=a></div>");
  EXPECT_EQ(q.value("a", "content", "::before"), "\"a\"");
}

TEST(FollowupsStyle, AttrTaintOnlyRejectsUrlsBuiltFromAttributeText) {
  Page p(u"<!DOCTYPE html><div id=a title=x></div>"
         u"<style>#a::before { content: url(a.png) / attr(title) } #a::after { content: attr(title) url(a.png) }"
         u"#a { background-image: image-set(attr(title type(<string>)) 1x) }</style>");
  // The url token is the author's own: it passes, only url()/src()/image-set() built from attr() text is invalid.
  EXPECT_EQ(p.value("a", "content", "::before"), "url(\"a.png\") / \"x\"");
  EXPECT_EQ(p.value("a", "content", "::after"), "\"x\" url(\"a.png\")");
  EXPECT_EQ(p.value("a", "background-image"), "none");
}

TEST(FollowupsStyle, TransformCreatesAStackingContextOnlyWhenItIsNotNone) {
  Page p(u"<!DOCTYPE html><div id=a style='transform: translateX(1px)'></div><div id=b style='transform: none'></div>"
         u"<div id=c style='transform: translateX(0px)'></div>");
  EXPECT_TRUE(p.el("a")->computedStyle()->establishesStackingContext());
  EXPECT_FALSE(p.el("b")->computedStyle()->establishesStackingContext());
  EXPECT_TRUE(p.el("c")->computedStyle()->establishesStackingContext());
}

TEST(FollowupsStyle, ScopeBodiesTakeDeclarationsAndLeadingCombinators) {
  Page p(u"<!DOCTYPE html><style>@scope (.x) { margin-left: 6px; @scope (> .r) { :scope { margin-top: 7px } } }</style>"
         u"<div class=x id=a><div class=r id=b></div><div><div class=r id=c></div></div></div><div class=r id=d></div>");
  EXPECT_EQ(p.value("a", "margin-left"), "6px") << "declarations in a top-level @scope style the scoping root";
  EXPECT_EQ(p.value("b", "margin-top"), "7px") << "@scope (> .r) is :scope > .r";
  EXPECT_EQ(p.value("c", "margin-top"), "0px") << "a grandchild is not a child of the root";
  EXPECT_EQ(p.value("d", "margin-top"), "0px");
}

TEST(FollowupsStyle, ScopeEndAndBodyRulesTakeLeadingCombinators) {
  // `to (> .b)` is relative to the scope root; a rule `> .c` in the body is `:scope > .c`. Both keep their written form.
  Page p(u"<!DOCTYPE html><style>@scope (.a) to (> .b) { .c { margin-left: 3px } > .d { margin-top: 4px } }</style>"
         u"<div class=a><div class=c id=c1></div><div class=d id=d1></div><div class=b><div class=c id=c2></div></div></div>");
  EXPECT_EQ(p.value("c1", "margin-left"), "3px");
  EXPECT_EQ(p.value("c2", "margin-left"), "0px") << "below the scope limit";
  EXPECT_EQ(p.value("d1", "margin-top"), "4px") << "the body rule `> .d` is :scope > .d";
  ExceptionState es;
  css::CSSRuleList* rules = p.engine->styleSheetsFor(*p.doc).item(0)->cssRules(es);
  ASSERT_EQ(rules->length(), 1u);
  EXPECT_EQ(rules->item(0)->cssText().toUtf8(), "@scope (.a) to (> .b) {\n  .c { margin-left: 3px; }\n  > .d { margin-top: 4px; }\n}");
}

TEST(FollowupsStyle, ComputedVerticalAlignAndTextDecorationShorthands) {
  Page p(u"<!DOCTYPE html><div id=a></div><a id=b href=x>l</a><div id=c style='text-decoration: underline red; vertical-align: super'></div>");
  EXPECT_EQ(p.value("a", "vertical-align"), "baseline");
  EXPECT_EQ(p.value("a", "text-decoration"), "none");
  EXPECT_EQ(p.value("b", "text-decoration"), "underline") << "currentcolor is omitted";
  EXPECT_EQ(p.value("c", "text-decoration"), "underline rgb(255, 0, 0)");
  EXPECT_EQ(p.value("c", "vertical-align"), "super");
}

TEST(FollowupsStyle, TextAlignSerializesAsTextAlign) {
  css::ParserContext ctx;
  RefPtr<css::CSSPropertyValueSet> set = css::CSSPropertyValueSet::parseDeclarations(u"text-align: center; color: red", ctx);
  EXPECT_EQ(set->cssText().toUtf8(), "text-align: center; color: red;");
  set = css::CSSPropertyValueSet::parseDeclarations(u"text-align: inherit", ctx);
  EXPECT_EQ(set->cssText().toUtf8(), "text-align: inherit;");
  EXPECT_EQ(css::cssomPropertyName(css::PropertyId::TextAlignAll), "text-align");
}

TEST(FollowupsStyle, IntegersPrintInFullAndRatiosKeepMathFunctions) {
  Page p(u"<!DOCTYPE html><div id=a style='z-index: 1000000; order: 2147483647; aspect-ratio: calc(1 + 1) / 2'></div>"
         u"<div id=b style='clip-path: inset(10px 20px 30px); object-view-box: inset(1px 2px round 3px)'></div>");
  EXPECT_EQ(p.value("a", "z-index"), "1000000");
  EXPECT_EQ(p.value("a", "order"), "2147483647");
  EXPECT_EQ(p.el("a")->getAttribute(dom::QualifiedName::attribute("style")).string().toUtf8().find("calc(1 + 1)") != std::string::npos, true);
  EXPECT_EQ(p.value("b", "clip-path"), "inset(10px 20px 30px)");
  EXPECT_EQ(p.value("b", "object-view-box"), "inset(1px 2px round 3px)");
}

// --- proto-followups -------------------------------------------------------------------------------------------------------

namespace {

RefPtr<dom::Element> makeElement(Page& p, const char* tag, std::initializer_list<std::pair<const char*, const char*>> attributes = {}) {
  ExceptionState es;
  RefPtr<dom::Element> e = p.doc->createElement(AtomicString(tag), es);
  for (const auto& [name, value] : attributes) e->setAttribute(dom::QualifiedName::attribute(name), AtomicString(value));
  return e;
}

RefPtr<dom::Element> styleElement(Page& p, const char* text) {
  ExceptionState es;
  RefPtr<dom::Element> style = makeElement(p, "style");
  style->setTextContent(String(text), es);
  return style;
}

}  // namespace

// Item 11: text data changes reach the selector invalidation (:empty, :has(:empty), dir=auto), and so do style attribute changes.
TEST(ProtoFollowupsStyle, TextDataChangesInvalidateEmptyHasAndDirAuto) {
  Page p(u"<!DOCTYPE html><style>#e:empty { margin-left: 7px } #w:has(> #e2:empty) { margin-top: 5px }"
         u"#d:dir(rtl) { margin-left: 3px }</style><div id=e></div><div id=w><div id=e2></div></div><div id=d dir=auto>abc</div>");
  ExceptionState es;
  EXPECT_EQ(p.value("e", "margin-left"), "7px");
  EXPECT_EQ(p.value("w", "margin-top"), "5px");
  EXPECT_EQ(p.value("d", "margin-left"), "0px");
  RefPtr<dom::Text> text = p.doc->createTextNode(String("x"));
  p.el("e")->appendChild(text, es);
  RefPtr<dom::Text> text2 = p.doc->createTextNode(String(""));
  p.el("e2")->appendChild(text2, es);
  p.update();
  EXPECT_EQ(p.value("e", "margin-left"), "0px");  // inserted data: no longer empty
  EXPECT_EQ(p.value("w", "margin-top"), "5px");   // an empty text node keeps :empty
  text->setData(String(""));  // the data change itself, no tree change
  text2->setData(String("now not empty"));
  p.update();
  EXPECT_EQ(p.value("e", "margin-left"), "7px");  // :empty again
  EXPECT_EQ(p.value("w", "margin-top"), "0px");   // :has(:empty) follows
  text->setData(String("again"));
  p.update();
  EXPECT_EQ(p.value("e", "margin-left"), "0px");
  // dir=auto reads the text: a Hebrew letter makes it rtl, back to Latin ltr.
  dom::Node* abc = p.el("d")->firstChild();
  ASSERT_TRUE(abc != nullptr && abc->isTextNode());
  static_cast<dom::Text*>(abc)->setData(String(u"\u05d0\u05d1\u05d2"));
  p.update();
  EXPECT_EQ(p.value("d", "margin-left"), "3px");
  static_cast<dom::Text*>(abc)->setData(String("latin"));
  p.update();
  EXPECT_EQ(p.value("d", "margin-left"), "0px");
}

TEST(ProtoFollowupsStyle, StyleAttributeChangesReachAttributeSelectors) {
  Page p(u"<!DOCTYPE html><style>[style] + .y { margin-left: 9px } [style] .z { margin-top: 8px } div:has([style]) { margin-right: 4px }"
         u"</style><div id=x><span class=z id=z></span></div><div id=y class=y></div>");
  EXPECT_EQ(p.value("y", "margin-left"), "0px");
  EXPECT_EQ(p.value("z", "margin-top"), "0px");
  p.el("x")->setAttribute(dom::QualifiedName::attribute("style"), AtomicString("color: red"));
  p.update();
  EXPECT_EQ(p.value("y", "margin-left"), "9px");
  EXPECT_EQ(p.value("z", "margin-top"), "8px");
  p.el("x")->removeAttribute(dom::QualifiedName::attribute("style"));
  p.update();
  EXPECT_EQ(p.value("y", "margin-left"), "0px");
  EXPECT_EQ(p.value("z", "margin-top"), "0px");
  p.el("z")->setAttribute(dom::QualifiedName::attribute("style"), AtomicString("color: blue"));
  p.update();
  EXPECT_EQ(p.value("x", "margin-right"), "4px");  // :has([style])
}

// Item 12: a class toggle that only changes which ::first-letter rule applies reaches the box tree builder.
TEST(ProtoFollowupsStyle, FirstLetterRuleChangesAreStyleChanges) {
  Page p(u"<!DOCTYPE html><style>.k::first-letter { color: rgb(255, 0, 0) } .m::first-letter { color: rgb(0, 0, 255) }</style>"
         u"<p id=p>Hello</p>");
  p.engine->takeRecalcChanges();
  const dom::PseudoKey key(dom::PseudoId::FirstLetter);
  EXPECT_TRUE(p.el("p")->pseudoElementStyle(key) == nullptr);
  p.el("p")->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("k"));
  p.update();
  std::vector<StyleRecalcChange> changes = p.engine->takeRecalcChanges();
  bool reported = false;
  for (const StyleRecalcChange& c : changes) reported |= c.element == p.el("p") && !c.diff.isEmpty() && !c.reattach;
  EXPECT_TRUE(reported) << "the element's recalc change must not be empty, or layout never rebuilds the letter";
  ASSERT_TRUE(p.el("p")->pseudoElementStyle(key) != nullptr);
  EXPECT_EQ(p.value("p", "color", "::first-letter"), "rgb(255, 0, 0)");
  p.el("p")->setAttribute(dom::QualifiedName::attribute("class"), AtomicString("m"));
  p.update();
  changes = p.engine->takeRecalcChanges();
  reported = false;
  for (const StyleRecalcChange& c : changes) reported |= c.element == p.el("p") && !c.diff.isEmpty();
  EXPECT_TRUE(reported);
  EXPECT_EQ(p.value("p", "color", "::first-letter"), "rgb(0, 0, 255)");
  p.el("p")->removeAttribute(dom::QualifiedName::attribute("class"));
  p.update();
  changes = p.engine->takeRecalcChanges();
  reported = false;
  for (const StyleRecalcChange& c : changes) reported |= c.element == p.el("p") && !c.diff.isEmpty();
  EXPECT_TRUE(reported);
  EXPECT_TRUE(p.el("p")->pseudoElementStyle(key) == nullptr);
}

// Item 13: ::part() rules of every enclosing tree reach a part element, and ::part() / ::slotted() rules apply to pseudo-elements.
TEST(ProtoFollowupsStyle, PartRulesComeFromEveryOuterTreeAndReachPseudoElements) {
  Page p(u"<!DOCTYPE html><style>#outer::part(x) { margin-left: 11px } #outer::part(x)::before { content: 'p'; margin-top: 6px }"
         u"#outer::part(nope) { margin-right: 12px }</style><div id=outer></div>");
  ExceptionState es;
  RefPtr<dom::ShadowRoot> outerRoot = p.el("outer")->attachShadow(dom::ShadowRootInit{}, es);
  ASSERT_TRUE(outerRoot);
  RefPtr<dom::Element> middle = makeElement(p, "div", {{"id", "middle"}, {"exportparts", "x"}});
  outerRoot->appendChild(*middle, es);
  RefPtr<dom::ShadowRoot> middleRoot = middle->attachShadow(dom::ShadowRootInit{}, es);
  ASSERT_TRUE(middleRoot);
  RefPtr<dom::Element> part = makeElement(p, "span", {{"id", "part"}, {"part", "x y"}});
  middleRoot->appendChild(*part, es);
  p.update();
  auto value = [&](const char* property, const char* pseudo = "") {
    return getComputedStyle(*part, String(pseudo))->getPropertyValue(String(property)).toUtf8();
  };
  // The document's sheet is two trees up: the part is exported by `middle`.
  EXPECT_EQ(value("margin-left"), "11px");
  EXPECT_EQ(value("margin-right"), "0px");  // a part name nobody exported
  EXPECT_EQ(value("margin-top", "::before"), "6px");
  EXPECT_EQ(value("content", "::before"), "\"p\"");
  // Without exportparts the part stays hidden from the document.
  middle->removeAttribute(dom::QualifiedName::attribute("exportparts"));
  p.update();
  EXPECT_EQ(value("margin-left"), "0px");
  EXPECT_EQ(value("margin-top", "::before"), "0px");
}

TEST(ProtoFollowupsStyle, SlottedRulesReachPseudoElements) {
  Page p(u"<!DOCTYPE html><div id=host><span id=light>x</span></div>");
  ExceptionState es;
  RefPtr<dom::ShadowRoot> root = p.el("host")->attachShadow(dom::ShadowRootInit{}, es);
  ASSERT_TRUE(root);
  root->appendChild(*styleElement(p, "::slotted(span)::before { content: 's'; margin-left: 13px }"), es);
  root->appendChild(*makeElement(p, "slot"), es);
  p.update();
  EXPECT_EQ(p.value("light", "content", "::before"), "\"s\"");
  EXPECT_EQ(p.value("light", "margin-left", "::before"), "13px");
}

// Item 14: a :host nested in :is() / :where() / :not() or reached through `&` under :host styles the host.
TEST(ProtoFollowupsStyle, NestedHostSelectorsStyleTheHost) {
  Page p(u"<!DOCTYPE html><div id=host class=c></div><div id=plain></div>");
  ExceptionState es;
  RefPtr<dom::ShadowRoot> root = p.el("host")->attachShadow(dom::ShadowRootInit{}, es);
  ASSERT_TRUE(root);
  root->appendChild(*styleElement(p, ":is(:host) { margin-left: 1px } :not(:not(:host)) { margin-top: 2px }"
                                     ":is(:host, .x) { margin-right: 3px } :host { & { margin-bottom: 4px } &:hover { padding-left: 5px } }"
                                     ":where(:host) { padding-top: 6px } .x { padding-right: 7px }"), es);
  root->appendChild(*makeElement(p, "div", {{"id", "inner"}, {"class", "x"}}), es);
  p.update();
  EXPECT_EQ(p.value("host", "margin-left"), "1px");
  EXPECT_EQ(p.value("host", "margin-top"), "2px");
  EXPECT_EQ(p.value("host", "margin-right"), "3px");
  EXPECT_EQ(p.value("host", "margin-bottom"), "4px");
  EXPECT_EQ(p.value("host", "padding-top"), "6px");
  EXPECT_EQ(p.value("host", "padding-left"), "0px");  // &:hover: not hovered (the rule is in the host bucket and checked)
  // `.x` is still indexed with its regular rules.
  dom::Element* inner = root->getElementById(AtomicString("inner"));
  ASSERT_TRUE(inner != nullptr);
  RefPtr<css::CSSStyleDeclaration> d = getComputedStyle(*inner, String());
  EXPECT_EQ(d->getPropertyValue(String("margin-right")).toUtf8(), std::string("3px"));  // :is(:host, .x) also matches `.x`
  EXPECT_EQ(d->getPropertyValue(String("padding-right")).toUtf8(), std::string("7px"));
  EXPECT_EQ(d->getPropertyValue(String("margin-left")).toUtf8(), std::string("0px"));
  EXPECT_EQ(p.value("plain", "margin-left"), "0px");
}

// Item 14b: list-style-image: initial clears the generic value getComputedStyle prints.
TEST(ProtoFollowupsStyle, ListStyleImageInitialClearsTheInheritedValue) {
  Page p(u"<!DOCTYPE html><style>ul { list-style-image: url(a.png) } .i { list-style-image: initial } .n { list-style-image: none }"
         u".h { list-style-image: inherit } .u { list-style-image: unset }</style>"
         u"<ul id=p><li id=a>a</li><li id=b class=i>b</li><li id=c class=n>c</li><li id=d class=h>d</li><li id=e class=u>e</li></ul>");
  EXPECT_TRUE(p.value("p", "list-style-image").find("a.png") != std::string::npos);
  EXPECT_TRUE(p.value("a", "list-style-image").find("a.png") != std::string::npos);
  EXPECT_EQ(p.value("b", "list-style-image"), "none");
  EXPECT_TRUE(p.el("b")->computedStyle()->listStyleImage() == nullptr);
  EXPECT_EQ(p.value("c", "list-style-image"), "none");
  EXPECT_TRUE(p.value("d", "list-style-image").find("a.png") != std::string::npos);
  EXPECT_TRUE(p.value("e", "list-style-image").find("a.png") != std::string::npos);
}

// Item 9: a web font load changes the style of the elements that use the family (fontGeneration), not the others.
TEST(ProtoFollowupsStyle, WebFontLoadChangesTheFontGenerationOfTheRestyledElements) {
  Page p(u"<!DOCTYPE html><style>#a { font-family: Wf, serif } #b { font-family: serif }</style><p id=a>x</p><p id=b>y</p>");
  p.engine->takeRecalcChanges();
  uint32_t aBefore = p.el("a")->computedStyle()->fontGeneration();
  auto bytes = readFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/geist-latin.woff");
  ASSERT_TRUE(bytes.has_value());
  ExceptionState es;
  RefPtr<FontFace> face = FontFace::create(*p.doc, String("Wf"), FontFace::Source(Bytes(bytes->begin(), bytes->end())), {}, es);
  ASSERT_TRUE(face != nullptr);
  p.engine->fontFaceSet().add(face, es);
  p.update();
  uint32_t generation = p.engine->fontFaceSet().generation();
  EXPECT_NE(generation, aBefore);
  EXPECT_EQ(p.el("a")->computedStyle()->fontGeneration(), generation);
  EXPECT_EQ(p.el("b")->computedStyle()->fontGeneration(), generation);  // adding a face restyles the whole document
  bool layout = false, reattach = false;
  for (const StyleRecalcChange& c : p.engine->takeRecalcChanges())
    if (c.element == p.el("a")) {
      layout |= c.diff.layout;
      reattach |= c.reattach || c.diff.reattach;
    }
  EXPECT_TRUE(layout);     // the style difference alone tells layout the text must be reshaped
  EXPECT_FALSE(reattach);  // ... without rebuilding the box
}

// Items 6, 7: faces of one family split by unicode-range all take part, each drawing its own range; synthesis follows the
// faces' @font-face weight descriptor.
TEST(ProtoFollowupsStyle, UnicodeRangeFacesOfAFamilyAllReachTheFontList) {
  Page p(u"<!DOCTYPE html><style>p { font-size: 20px; font-weight: 700 } #reg { font-family: SplitReg, serif } #var { font-family: SplitVar, serif }"
         u"</style><p id=reg>x</p><p id=var>y</p>");
  auto latin = readFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/geist-latin.woff");
  auto other = readFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/data/fonts/colr-var-test.ttf");
  ASSERT_TRUE(latin.has_value() && other.has_value());
  ExceptionState es;
  auto addPair = [&](const char* family, const char* weight) {
    FontFaceDescriptors lower, upper;
    lower.unicodeRange = "U+61-7A";
    upper.unicodeRange = "U+41-5A";
    lower.weight = upper.weight = weight;
    RefPtr<FontFace> a = FontFace::create(*p.doc, String(family), FontFace::Source(Bytes(latin->begin(), latin->end())), lower, es);
    RefPtr<FontFace> b = FontFace::create(*p.doc, String(family), FontFace::Source(Bytes(other->begin(), other->end())), upper, es);
    p.engine->fontFaceSet().add(a, es);
    p.engine->fontFaceSet().add(b, es);
    return std::make_pair(a, b);
  };
  auto [regLower, regUpper] = addPair("SplitReg", "normal");
  auto [varLower, varUpper] = addPair("SplitVar", "100 900");
  ASSERT_TRUE(regLower && regUpper && varLower && varUpper);
  p.update();
  auto fontFor = [&](const char* id, const char16_t* text) {
    return p.el(id)->computedStyle()->fontList().fontForCluster(StringView(text), unicode::Script::Latin, fonts::EmojiPresentation::Default, String());
  };
  RefPtr<fonts::Font> lowerFont = fontFor("reg", u"a");
  ASSERT_TRUE(lowerFont != nullptr);
  EXPECT_EQ(lowerFont->data().uniqueId(), regLower->fontDataFor(p.el("reg")->computedStyle()->fontDescription())->uniqueId());
  RefPtr<fonts::Font> upperFont = fontFor("reg", u"Q");
  ASSERT_TRUE(upperFont != nullptr);
  if (regUpper->rawData()->hasGlyphFor('Q')) EXPECT_EQ(upperFont->data().uniqueId(), regUpper->rawData()->uniqueId());
  EXPECT_NE(lowerFont->data().uniqueId(), upperFont->data().uniqueId());
  // font-weight: 700 against faces declared `normal`: bold is synthesized; against faces declared `100 900` it is not.
  EXPECT_TRUE(lowerFont->syntheticBold());
  if (regUpper->rawData()->hasGlyphFor('Q')) EXPECT_TRUE(upperFont->syntheticBold());
  RefPtr<fonts::Font> variable = fontFor("var", u"a");
  ASSERT_TRUE(variable != nullptr);
  EXPECT_FALSE(variable->syntheticBold());
}
