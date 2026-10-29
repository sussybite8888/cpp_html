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
#include "style/types/anchor.h"
#include "style/types/content.h"
#include "style/types/counters.h"
#include "style/types/flex.h"
#include "style/types/grid.h"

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
  // WORKPLAN: >= 98% per category. Floors measured by props-layout: parse 2228/2237, serialize 2222/2237, computed
  // 1530/1555. The misses are outside this package: integers beyond six digits print in exponent form (css-values'
  // CSSNumericValue::cssText; also `order`, `widows`, counters, grid lines), the `-webkit-column-break-*` aliases are
  // not in the property registry, images in `content` / `list-style-image` compute through props-backgrounds-borders'
  // StyleImage (gradients, image-set), plus attr() inside content (style-cascade) and column-rule-width snapping
  // (list-valued CSS Gaps longhands stay generic).
  EXPECT_GE(pParse, 99.5);
  EXPECT_GE(pSer, 99.2);
  EXPECT_GE(pComp, 98.3);
}

namespace {

// A page whose stylesheet is `css` and whose body holds `body`; `st("id")` is the element's computed style.
struct Styled {
  Page page;
  explicit Styled(const std::string& css, const std::string& body = "<div id='t'></div>")
      : page(String::fromUtf8("<!DOCTYPE html><style>" + css + "</style><body style='font-size:16px'>" + body)) {}
  const ComputedStyle& st(const char* id = "t") const { return *page.el(id)->computedStyle(); }
};

}  // namespace

// CSS Flexbox 1 §7 and Box Alignment 3: the typed flex and alignment fields.
TEST(PropsLayout, FlexAndAlignmentFields) {
  Styled s("#t{flex:2 3 10px; order:-4; flex-flow:column-reverse wrap; align-content:safe center; justify-content:space-evenly;"
           "align-items:last baseline; justify-items:legacy left; align-self:anchor-center; justify-self:unsafe end;"
           "row-gap:2em; column-gap:10%}");
  const ComputedStyle& t = s.st();
  EXPECT_EQ(t.flexGrow(), 2.0f);
  EXPECT_EQ(t.flexShrink(), 3.0f);
  EXPECT_TRUE(t.flexBasis() == Length::fixed(10));
  EXPECT_EQ(t.order(), -4);
  EXPECT_TRUE(t.flexDirection() == EFlexDirection::ColumnReverse);
  EXPECT_TRUE(t.flexWrap() == EFlexWrap::Wrap);
  EXPECT_TRUE(t.alignContent().overflow == OverflowAlignment::Safe && t.alignContent().position == ContentPosition::Center);
  EXPECT_TRUE(t.justifyContent().distribution == ContentDistribution::SpaceEvenly);
  EXPECT_TRUE(t.alignItems().position == ItemPosition::LastBaseline);
  EXPECT_TRUE(t.justifyItems().legacy && t.justifyItems().position == ItemPosition::Left);
  EXPECT_TRUE(t.alignSelf().position == ItemPosition::AnchorCenter);
  EXPECT_TRUE(t.justifySelf().overflow == OverflowAlignment::Unsafe && t.justifySelf().position == ItemPosition::End);
  EXPECT_TRUE(t.rowGap() == Length::fixed(32));
  EXPECT_TRUE(t.columnGap() == Length::percent(10));
  // Initial values (Flexbox 1 §7.1, Align 3): grow 0, shrink 1, basis auto, justify-items legacy, gaps normal.
  Styled d("");
  EXPECT_EQ(d.st().flexShrink(), 1.0f);
  EXPECT_TRUE(d.st().flexBasis().isAuto());
  EXPECT_TRUE(d.st().justifyItems().position == ItemPosition::Legacy);
  EXPECT_TRUE(d.st().rowGap().isNormal());
  EXPECT_TRUE(d.st().alignSelf().isAuto());
}

// -webkit-box-* legacy properties (Blink): aliases, inheritance and clamping.
TEST(PropsLayout, WebkitBoxLegacy) {
  Styled s("#p{-webkit-box-direction:reverse} #t{-webkit-box-orient:block-axis; -webkit-box-pack:justify; -webkit-box-align:baseline;"
           "-webkit-box-flex:1.5; -webkit-box-ordinal-group:3}",
           "<div id='p'><div id='t'></div></div>");
  const ComputedStyle& t = s.st();
  EXPECT_TRUE(t.boxOrient() == EBoxOrient::Vertical);
  EXPECT_TRUE(t.boxPack() == EBoxPack::Justify);
  EXPECT_TRUE(t.boxAlign() == EBoxAlign::Baseline);
  EXPECT_EQ(t.boxFlex(), 1.5f);
  EXPECT_EQ(t.boxOrdinalGroup(), 3);
  EXPECT_TRUE(t.boxLines() == EBoxLines::Single);   // Chrome 156 accepts no -webkit-box-lines value
  EXPECT_TRUE(t.boxDirection() == EBoxDirection::Reverse);   // inherited
  EXPECT_EQ(s.page.computed("t", "-webkit-box-orient"), "vertical");
}

// CSS Grid 2 §7.2: track lists with names, repeat(), minmax() normalization and expansion.
TEST(PropsLayout, GridTrackLists) {
  Styled s("#t{grid-template-columns:[a] 100px [b c] minmax(10px, 1fr) repeat(2, [x] 1fr 2fr [y]) fit-content(30%);"
           "grid-template-rows:repeat(auto-fill, minmax(50px, auto)); grid-auto-rows:minmax(auto, 2fr) 5em;"
           "grid-auto-flow:column dense}");
  const GridTrackList& cols = s.st().gridTemplateColumns();
  ASSERT_FALSE(cols.isNone());
  EXPECT_FALSE(cols.hasAutoRepeat());
  EXPECT_EQ(cols.explicitTrackCount(), 7u);
  GridTrackSizes tracks;
  std::vector<std::vector<AtomicString>> lines;
  cols.expand(0, &tracks, &lines);
  ASSERT_EQ(tracks.size(), 7u);
  ASSERT_EQ(lines.size(), 8u);
  EXPECT_TRUE(tracks[0].min.length == Length::fixed(100));
  EXPECT_TRUE(tracks[1].kind == GridTrackSize::Kind::MinMax && tracks[1].max.isFlex());
  EXPECT_TRUE(tracks[6].isFitContent() && tracks[6].fitContentLimit == Length::percent(30));
  EXPECT_EQ(lines[0].size(), 1u);   // [a]
  EXPECT_EQ(lines[1].size(), 2u);   // [b c]
  EXPECT_EQ(lines[2].size(), 1u);   // [x]
  EXPECT_EQ(lines[3].size(), 0u);
  EXPECT_EQ(lines[4].size(), 2u);   // [y] of the first repeat merged with [x] of the second (Grid 2 §7.2.3.2)
  const GridTrackList& rows = s.st().gridTemplateRows();
  EXPECT_TRUE(rows.hasAutoRepeat());
  rows.expand(3, &tracks, &lines);
  EXPECT_EQ(tracks.size(), 3u);
  // minmax(auto, <flex>) is the same track as the bare <flex> (Grid 2 §7.2.3.1), and `5em` is 80px.
  const GridTrackSizes& autoRows = s.st().gridAutoRows();
  ASSERT_EQ(autoRows.size(), 2u);
  EXPECT_TRUE(autoRows[0].kind == GridTrackSize::Kind::Breadth && autoRows[0].max.isFlex() && autoRows[0].max.flex == 2.0f);
  EXPECT_TRUE(autoRows[1].min.length == Length::fixed(80));
  EXPECT_TRUE(s.st().gridAutoFlow() == GridAutoFlow::ColumnDense);
  EXPECT_TRUE(isDense(s.st().gridAutoFlow()) && isColumn(s.st().gridAutoFlow()));
  EXPECT_TRUE(Styled("").st().gridTemplateColumns().isNone());
  EXPECT_EQ(Styled("").st().gridAutoColumns().size(), 1u);
}

// Grid 2 §7.2.3.2: auto-repeat rules, subgrid name lists, and expansion bounds.
TEST(PropsLayout, GridSubgridAndBounds) {
  Styled s("#t{grid-template-columns:subgrid [a b] [] [c]; grid-template-rows:repeat(10000, 1px)}");
  const GridTrackList& cols = s.st().gridTemplateColumns();
  EXPECT_TRUE(cols.subgrid);
  std::vector<std::vector<AtomicString>> lines;
  cols.expand(0, nullptr, &lines);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[0].size(), 2u);
  EXPECT_TRUE(lines[1].empty());
  GridTrackSizes tracks;
  s.st().gridTemplateRows().expand(0, &tracks, nullptr);
  EXPECT_EQ(tracks.size(), 10000u);
  // A repeat count beyond kGridMaxTracks is clamped when computed, and expansion never exceeds it.
  Styled big("#t{grid-template-columns:repeat(2000000000, 1px) repeat(auto-fill, 2px)}");
  EXPECT_LE(big.st().gridTemplateColumns().explicitTrackCount(), size_t(kGridMaxTracks));
  big.st().gridTemplateColumns().expand(1000000, &tracks, nullptr);
  EXPECT_LE(tracks.size(), size_t(kGridMaxTracks));
  // Only fixed sizes may sit beside an auto repeat; two auto repeats are invalid.
  EXPECT_FALSE(supports("grid-template-columns", "repeat(auto-fill, 10px) auto"));
  EXPECT_FALSE(supports("grid-template-columns", "repeat(auto-fill, 10px) repeat(auto-fit, 10px)"));
  EXPECT_TRUE(supports("grid-template-columns", "repeat(auto-fill, minmax(10px, 20px)) 5px repeat(2, auto-fill)") == false);
}

// Grid 2 §8.3 placement and §7.3 areas.
TEST(PropsLayout, GridPlacementAndAreas) {
  Styled s("#t{grid-row:2 / span 3; grid-column:a 4 / b; grid-template-areas:'a a b' 'c . b'}");
  const ComputedStyle& t = s.st();
  EXPECT_TRUE(t.gridRowStart() == GridPosition::line(2));
  EXPECT_TRUE(t.gridRowEnd() == GridPosition::span(3));
  EXPECT_TRUE(t.gridColumnStart() == GridPosition::line(4, "a"));
  EXPECT_TRUE(t.gridColumnEnd() == GridPosition::area("b"));
  const GridTemplateAreas& areas = t.gridTemplateAreas();
  ASSERT_FALSE(areas.isNone());
  EXPECT_EQ(areas.rowCount(), 2u);
  EXPECT_EQ(areas.columnCount(), 3u);
  bool foundB = false;
  for (const auto& a : *areas.areas()) {
    if (a.name != AtomicString("b")) continue;
    foundB = true;
    EXPECT_EQ(a.rowStart, 1u);
    EXPECT_EQ(a.rowEnd, 3u);
    EXPECT_EQ(a.columnStart, 3u);
    EXPECT_EQ(a.columnEnd, 4u);
  }
  EXPECT_TRUE(foundB);
  EXPECT_FALSE(supports("grid-template-areas", "'a b' 'b a'"));   // not rectangular
  EXPECT_FALSE(supports("grid-template-areas", "'a' 'b c'"));     // ragged
  EXPECT_TRUE(Styled("").st().gridRowStart().isAuto());
  // Lines clamp to kGridMaxPosition when computed.
  Styled c("#t{grid-row-start:99999999999; grid-row-end:span 99999999999}");
  EXPECT_EQ(c.st().gridRowStart().integer, kGridMaxPosition);
  EXPECT_EQ(c.st().gridRowEnd().integer, kGridMaxPosition);
}

// Lists 3 §4.3 counters, Content 3 §2 content items and §3.2 quotes.
TEST(PropsLayout, CountersContentQuotes) {
  Styled s("#t{counter-reset:a b 5 a -2; counter-increment:c; counter-set:d 7;"
           "quotes:'<' '>' '[' ']'; list-style:square inside}"
           "#t::before{content:'x' 'y' counter(n, upper-roman) counters(n, '.') open-quote url(a.png) / 'alt'}"
           "#u::before{content:normal} #v::before{content:'' ''}",
           "<div id='t'></div><div id='u'></div><div id='v'></div>");
  const ComputedStyle& t = s.st();
  ASSERT_EQ(t.counterReset().items.size(), 3u);
  EXPECT_TRUE(t.counterReset().items[0].name == AtomicString("a") && t.counterReset().items[0].value == 0);
  EXPECT_TRUE(t.counterReset().items[1].name == AtomicString("b") && t.counterReset().items[1].value == 5);
  EXPECT_EQ(t.counterReset().find(AtomicString("a"))->value, -2);   // the last directive for a name
  EXPECT_EQ(t.counterIncrement().items[0].value, 1);
  EXPECT_EQ(t.counterSet().items[0].value, 7);
  EXPECT_TRUE(Styled("").st().counterReset().isNone());
  EXPECT_EQ(t.quotes().pairs.size(), 2u);
  EXPECT_EQ(t.quotes().open(0), String("<"));
  EXPECT_EQ(t.quotes().close(1), String("]"));
  EXPECT_EQ(t.quotes().open(5), String("["));   // deeper levels reuse the last pair
  EXPECT_EQ(Styled("").st().quotes().open(0), String::fromUtf8("\xE2\x80\x9C"));
  EXPECT_TRUE(t.listStyleType().kind == ListStyleType::Kind::CounterStyle && t.listStylePosition() == EListStylePosition::Inside);
  auto before = s.page.el("t")->document().renderingHost() ? StyleEngine::from(s.page.el("t")->document())
                                                             .ensureComputedStyle(*s.page.el("t"), dom::PseudoKey(dom::PseudoId::Before, AtomicString()))
                                                       : nullptr;
  ASSERT_TRUE(before != nullptr);
  const ContentData& c = before->contentData();
  ASSERT_TRUE(c.mode == ContentData::Mode::Items);
  ASSERT_EQ(c.items.size(), 5u);
  EXPECT_TRUE(c.items[0].kind == ContentItem::Kind::Text && c.items[0].text == String("xy"));   // adjacent strings merge
  EXPECT_TRUE(c.items[1].kind == ContentItem::Kind::Counter && c.items[1].hasCounterStyle);
  EXPECT_TRUE(c.items[2].kind == ContentItem::Kind::Counters && c.items[2].text == String("."));
  EXPECT_TRUE(c.items[3].kind == ContentItem::Kind::OpenQuote);
  EXPECT_TRUE(c.items[4].kind == ContentItem::Kind::Image);
  ASSERT_TRUE(c.hasAlt);
  EXPECT_EQ(c.altItems.size(), 1u);
  EXPECT_EQ(s.page.computed("v", "content", "::before"), "\"\"");
}

// Lists 3 §3.1 list-style-type values.
TEST(PropsLayout, ListStyleType) {
  Styled s("#t{list-style-type:symbols(cyclic 'a' 'b')} #u{list-style-type:'-'} #v{list-style-type:none}",
           "<div id='t'></div><div id='u'></div><div id='v'></div>");
  EXPECT_TRUE(s.st().listStyleType().kind == ListStyleType::Kind::Symbols);
  EXPECT_EQ(s.page.computed("t", "list-style-type"), "symbols(cyclic \"a\" \"b\")");
  EXPECT_TRUE(s.st("u").listStyleType().kind == ListStyleType::Kind::String);
  EXPECT_TRUE(s.st("v").listStyleType().kind == ListStyleType::Kind::None);
  EXPECT_FALSE(supports("list-style-type", "symbols(alphabetic 'a')"));
  EXPECT_FALSE(supports("list-style-type", "symbols(cyclic)"));
}

// Tables (CSS 2.1 §17), fragmentation (Break 3), multicol (Multicol 1): typed fields and inheritance.
TEST(PropsLayout, TablesBreaksMulticol) {
  Styled s("#p{border-collapse:collapse; border-spacing:3px 4px; caption-side:bottom; empty-cells:hide; orphans:5; widows:99999}"
           "#t{table-layout:fixed; break-before:page; break-after:avoid-column; break-inside:avoid; page:chapter;"
           "column-count:3; column-width:2em; column-span:all; column-fill:auto; box-decoration-break:clone}",
           "<div id='p'><div id='t'></div></div>");
  const ComputedStyle& t = s.st();
  EXPECT_TRUE(t.borderCollapse() == EBorderCollapse::Collapse);   // inherited
  EXPECT_TRUE(t.borderSpacing().width == Length::fixed(3) && t.borderSpacing().height == Length::fixed(4));
  EXPECT_TRUE(t.captionSide() == ECaptionSide::Bottom);
  EXPECT_TRUE(t.emptyCells() == EEmptyCells::Hide);
  EXPECT_EQ(t.orphans(), 5);
  EXPECT_EQ(t.widows(), 32767);   // clamped at computed-value time (Chrome)
  EXPECT_TRUE(t.tableLayout() == ETableLayout::Fixed);
  EXPECT_TRUE(t.breakBefore() == EBreak::Page && t.breakAfter() == EBreak::AvoidColumn && t.breakInside() == EBreak::Avoid);
  EXPECT_TRUE(t.page() == AtomicString("chapter"));
  EXPECT_FALSE(s.st("p").page() == AtomicString("chapter"));   // `page` is not inherited
  EXPECT_TRUE(t.columnCount() == std::optional<int>(3));
  EXPECT_TRUE(t.columnWidth() == Length::fixed(32));
  EXPECT_TRUE(t.columnSpan() == EColumnSpan::All && t.columnFill() == EColumnFill::Auto);
  EXPECT_TRUE(t.boxDecorationBreak() == EBoxDecorationBreak::Clone);
  EXPECT_FALSE(Styled("").st().columnCount().has_value());
}

// Anchor Positioning 1 and Conditional 5 containers.
TEST(PropsLayout, AnchorsAndContainers) {
  Styled s("#t{anchor-name:--a, --b; anchor-scope:--a; position-anchor:--b; position-area:top span-left;"
           "position-try-fallbacks:--x flip-block, flip-start flip-inline, top left; position-try-order:most-width;"
           "position-visibility:anchors-visible no-overflow; container:card / inline-size scroll-state}");
  const ComputedStyle& t = s.st();
  EXPECT_EQ(t.anchorName().size(), 2u);
  EXPECT_TRUE(t.anchorScope().mode == AnchorScope::Mode::Names);
  EXPECT_TRUE(t.positionAnchor().kind == PositionAnchor::Kind::Named && t.positionAnchor().name == AtomicString("--b"));
  EXPECT_TRUE(t.positionArea().flavor == PositionArea::Flavor::Physical);
  ASSERT_EQ(t.positionTryFallbacks().size(), 3u);
  EXPECT_TRUE(t.positionTryFallbacks()[0].ruleName == AtomicString("--x") && t.positionTryFallbacks()[0].tactics.size() == 1);
  EXPECT_EQ(t.positionTryFallbacks()[1].tactics.size(), 2u);
  EXPECT_TRUE(t.positionTryFallbacks()[1].tacticsSet().flipStart && t.positionTryFallbacks()[1].tacticsSet().flipInline);
  EXPECT_FALSE(t.positionTryFallbacks()[2].area.isNone());
  EXPECT_TRUE(t.positionTryOrder() == PositionTryOrder::MostWidth);
  EXPECT_EQ(t.positionVisibility(), kPositionVisibilityAnchorsVisible | kPositionVisibilityNoOverflow);
  EXPECT_EQ(t.containerType(), kContainerTypeInlineSize | kContainerTypeScrollState);
  ASSERT_EQ(t.containerName().size(), 1u);
  EXPECT_TRUE(Styled("").st().anchorName().empty());
  EXPECT_TRUE(Styled("").st().containerType() == 0);
}

// Anchor 1 §3.2: position-area resolution against the 3x3 grid for physical, logical and self keywords.
TEST(PropsLayout, PositionAreaResolution) {
  using Flavor = PositionArea::Flavor;
  using K = css::Keyword;
  WritingDirectionMode ltr{}, rtl{gfx::WritingMode::HorizontalTb, gfx::TextDirection::Rtl};
  WritingDirectionMode vrl{gfx::WritingMode::VerticalRl, gfx::TextDirection::Ltr};
  PositionArea::AxisRange x, y;
  PositionArea::fromKeywords({K::Top, K::Left}).resolve(ltr, ltr, &x, &y);   // canonical order is (x, y)
  EXPECT_TRUE(PositionArea::fromKeywords({K::Left, K::Top}).flavor == Flavor::Physical);
  PositionArea::fromKeywords({K::Left, K::Top}).resolve(ltr, ltr, &x, &y);
  EXPECT_TRUE(x.begin == 0 && x.end == 0 && y.begin == 0 && y.end == 0);
  PositionArea::fromKeywords({K::SpanAll, K::Bottom}).resolve(ltr, ltr, &x, &y);
  EXPECT_TRUE(x.begin == 0 && x.end == 2 && y.begin == 2 && y.end == 2);
  PositionArea::fromKeywords({K::InlineStart}).resolve(ltr, ltr, &x, &y);   // inline-start: left in ltr, right in rtl
  EXPECT_TRUE(x.begin == 0 && x.end == 0 && y.begin == 0 && y.end == 2);
  PositionArea::fromKeywords({K::InlineStart}).resolve(rtl, rtl, &x, &y);
  EXPECT_TRUE(x.begin == 2 && x.end == 2);
  PositionArea::fromKeywords({K::BlockStart}).resolve(vrl, vrl, &x, &y);   // block-start: right in vertical-rl
  EXPECT_TRUE(x.begin == 2 && x.end == 2 && y.begin == 0 && y.end == 2);
  PositionArea::fromKeywords({K::SpanStart, K::End}).resolve(ltr, ltr, &x, &y);   // (block, inline): span the top half, right
  EXPECT_TRUE(y.begin == 0 && y.end == 1 && x.begin == 2 && x.end == 2);
  PositionArea::fromKeywords({K::Center}).resolve(ltr, ltr, &x, &y);
  EXPECT_TRUE(x.begin == 1 && x.end == 1 && y.begin == 1 && y.end == 1);
  EXPECT_TRUE(PositionArea().isNone());
  // Chrome serializes a complete logical pair in its neutral form only when computed.
  EXPECT_EQ(setGet("position-area", "inline-start block-start"), "block-start inline-start");
}

// Untrusted input: every probe value, truncated at each token boundary and with a character corrupted, parses without
// crashing (parsers are total), and the hostile nesting / size inputs stay bounded.
TEST(PropsLayout, HostileInputSweeps) {
  auto rows = probeRows("chrome.json");
  ASSERT_GE(rows.size(), 2000u);
  size_t checked = 0;
  for (const auto& row : rows) {
    const std::string& v = row[1];
    for (size_t cut = 0; cut <= v.size(); cut += 3) {
      supports(row[0], v.substr(0, cut));
      std::string corrupt = v;
      if (cut < corrupt.size()) corrupt[cut] = "()[]/,\"' \\;!-"[cut % 13];
      supports(row[0], corrupt);
      ++checked;
    }
  }
  EXPECT_GT(checked, 9000u);
  // Deep and wide inputs.
  std::string deep, wide;
  for (int i = 0; i < 2000; ++i) deep += "repeat(2,";
  deep += "1px";
  for (int i = 0; i < 2000; ++i) deep += ")";
  EXPECT_FALSE(supports("grid-template-columns", deep));
  for (int i = 0; i < 3000; ++i) wide += "[a" + std::to_string(i % 7) + "] 1fr ";
  EXPECT_TRUE(supports("grid-template-columns", wide));
  Styled s("#t{grid-template-columns:" + wide + "}");
  GridTrackSizes tracks;
  s.st().gridTemplateColumns().expand(0, &tracks, nullptr);
  EXPECT_EQ(tracks.size(), 3000u);
  std::string names;
  for (int i = 0; i < 4000; ++i) names += "[n] ";
  Styled sg("#t{grid-template-rows: subgrid repeat(10000, " + names + ")}");
  std::vector<std::vector<AtomicString>> lines;
  sg.st().gridTemplateRows().expand(0, nullptr, &lines);
  EXPECT_LE(lines.size(), size_t(kGridMaxTracks) + 4001);   // expansion stops near kGridMaxTracks lines
  EXPECT_TRUE(supports("counter-reset", "a 1 b 2 c 3 d 4 e 5"));
  // grid-template-areas with many distinct names is validated in linear time.
  std::string areas;
  for (int r = 0; r < 300; ++r) {
    areas += "'";
    for (int c = 0; c < 300; ++c) areas += "n" + std::to_string(r * 300 + c) + " ";
    areas += "' ";
  }
  EXPECT_TRUE(supports("grid-template-areas", areas));
}
