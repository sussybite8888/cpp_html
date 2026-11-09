// Tests of the flex algorithm and -webkit-box (WORKPLAN.md layout-flex). The numbers marked "Chrome" were read from Chrome 156 on
// the same markup with tools/chrome/chrome_ref.mjs; the larger part is in tests/probes/layout-flex.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "base/json.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/fragment/box_fragment_builder.h"
#include "layout/fragment/fragment_data.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

constexpr const char* kPrelude = "<!doctype html><html><meta charset=utf-8><style>body{margin:0;font:10px/10px monospace}</style><body>";

std::u16string widen(const std::string& s) {
  std::u16string out;
  out.reserve(s.size());
  for (unsigned char c : s) out.push_back(static_cast<char16_t>(c));
  return out;
}

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;
  explicit Page(const std::string& body, int width = 1280, int height = 720) {
    html::registerHTMLElements();
    const std::u16string wide = widen(kPrelude + body);
    doc = html::parseHTMLString(String(StringView(wide)), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<LayoutView>(*doc, *engine);
    view->setViewportSize({LayoutUnit(width), LayoutUnit(height)});
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  LayoutBox& box(const char* id) { return static_cast<LayoutBox&>(*el(id).layoutObject()); }
  gfx::DoubleRect rect(const char* id) {
    if (!el(id).layoutObject()) return {};
    std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(*el(id).layoutObject());
    if (quads.empty()) return {};
    gfx::DoubleRect r = quads[0].boundingBox();
    for (const gfx::DoubleQuad& q : quads) r.unite(q.boundingBox());
    return r;
  }
  void setStyle(const char* id, const char* value) {
    ExceptionState es;
    el(id).setAttribute(AtomicString("style"), String(value), es);
    relayout();
  }
  void relayout() {
    engine->recalcStyle();
    view->treeBuilder().update(*doc, engine->takeRecalcChanges());
    view->layout();
  }
};

#define EXPECT_RECT(actual, X, Y, W, H)                            \
  do {                                                             \
    const gfx::DoubleRect r_ = (actual);                           \
    EXPECT_NEAR(r_.x, static_cast<double>(X), 0.004);              \
    EXPECT_NEAR(r_.y, static_cast<double>(Y), 0.004);              \
    EXPECT_NEAR(r_.width, static_cast<double>(W), 0.004);          \
    EXPECT_NEAR(r_.height, static_cast<double>(H), 0.004);         \
  } while (false)

// A captured probe is an array of strings, one case per line of the file (the line budget counts them): {c: markup, r: {id: rect}}.
std::vector<JsonValue> readProbe(const std::string& name) {
  std::ifstream in(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-flex/" + name);
  std::stringstream buffer;
  buffer << in.rdbuf();
  std::string error;
  std::vector<JsonValue> cases;
  const std::optional<JsonValue> probe = JsonValue::parse(buffer.str(), &error);
  if (!probe) return cases;
  for (const JsonValue& line : probe->asArray()) {
    if (const std::optional<JsonValue> entry = JsonValue::parse(line.asString(), &error)) cases.push_back(*entry);
  }
  return cases;
}

void expectProbeCase(const JsonValue& entry) {
  Page page(entry["c"].asString());
  for (const auto& [id, rect] : entry["r"].asObject()) {
    const JsonValue::Array& r = rect.asArray();
    const gfx::DoubleRect ours = page.rect(id.c_str());
    const bool same = std::abs(ours.x - r[0].asNumber()) < 0.004 && std::abs(ours.y - r[1].asNumber()) < 0.004 &&
                      std::abs(ours.width - r[2].asNumber()) < 0.004 && std::abs(ours.height - r[3].asNumber()) < 0.004;
    if (!same) {
      printf("%s: %s ours [%g %g %g %g] chrome [%g %g %g %g]\n", entry["c"].asString().c_str(), id.c_str(), ours.x, ours.y, ours.width, ours.height,
             r[0].asNumber(), r[1].asNumber(), r[2].asNumber(), r[3].asNumber());
    }
    EXPECT_TRUE(same);
  }
}

}  // namespace

// --- Everything in tests/probes/layout-flex/flex_cases, to the 1/64 px ------------------------------------------------------

TEST(FlexProbe, CasesAsChrome) {
  const std::vector<JsonValue> cases = readProbe("flex_cases.chrome.json");
  EXPECT_GT(cases.size(), 600u);
  for (const JsonValue& entry : cases) expectProbeCase(entry);
}

// --- §9.7 Resolving flexible lengths ---------------------------------------------------------------------------------------

TEST(FlexLengths, TheSizesAddUpExactly) {
  // Chrome: going from the last item, each takes its share of what is left.
  Page thirds("<div style='display:flex;width:101px'><div id=a style='flex:1'></div><div id=b style='flex:1'></div><div id=c style='flex:1'></div></div>");
  EXPECT_EQ(thirds.box("a").size().width, LayoutUnit::fromRawValue(2154));
  EXPECT_EQ(thirds.box("b").size().width, LayoutUnit::fromRawValue(2155));
  EXPECT_EQ(thirds.box("c").size().width, LayoutUnit::fromRawValue(2155));
  Page shrink("<div style='display:flex;width:11px'><div id=a style='flex:1 1 100px;min-width:0'></div><div id=b style='flex:1 1 100px;min-width:0'></div><div id=c style='flex:1 1 100px;min-width:0'></div></div>");
  EXPECT_EQ(shrink.box("a").size().width, LayoutUnit::fromRawValue(235));
  EXPECT_EQ(shrink.box("b").size().width, LayoutUnit::fromRawValue(234));
  EXPECT_EQ(shrink.box("c").size().width, LayoutUnit::fromRawValue(235));
}

TEST(FlexLengths, FactorsBelowOneTakeTheirPartOfTheFreeSpace) {
  Page p("<div style='display:flex;width:100px'><div id=a style='flex:0.25'></div><div id=b style='flex:0.25'></div></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 25, 0);
  EXPECT_RECT(p.rect("b"), 25, 0, 25, 0);
}

TEST(FlexLengths, ViolationsFreezeUntilNothingViolates) {
  // §9.7 step 4d: the smallest and the largest clamp first, in rounds.
  Page p("<div style='display:flex;width:100px'><div id=a style='flex:1;min-width:80px'></div><div id=b style='flex:1'></div><div id=c style='flex:1;max-width:5px'></div></div>");
  EXPECT_EQ(p.box("a").size().width, LayoutUnit(80));
  EXPECT_EQ(p.box("c").size().width, LayoutUnit(5));
  EXPECT_EQ(p.box("b").size().width, LayoutUnit(15));
}

TEST(FlexLengths, ShrinkingIsWeightedByTheBaseSize) {
  Page p("<div style='display:flex;width:101px'><div id=a style='flex:1 1 100px;min-width:0'></div><div id=b style='flex:1 1 200px;min-width:0'></div><div id=c style='flex:1 1 300px;min-width:0'></div></div>");
  EXPECT_EQ(p.box("a").size().width, LayoutUnit::fromRawValue(1077));
  EXPECT_EQ(p.box("b").size().width, LayoutUnit::fromRawValue(2155));
  EXPECT_EQ(p.box("c").size().width, LayoutUnit::fromRawValue(3232));
}

TEST(FlexLengths, ContentBasedMinimumSize) {
  Page p("<div style='display:flex;width:10px'><div id=a>aaaaaaa</div><div id=b style='overflow:hidden'>aaaaaaa</div><div id=c style='min-width:0'>aaaaaaa</div><div id=d style='overflow:clip'>aaaaaaa</div><div id=e style='width:5px'>aaaaaaa</div></div>");
  EXPECT_GT(p.box("a").size().width, LayoutUnit(40));
  EXPECT_EQ(p.box("b").size().width, LayoutUnit());
  EXPECT_EQ(p.box("c").size().width, LayoutUnit());
  EXPECT_GT(p.box("d").size().width, LayoutUnit(40));  // clip does not make a scroll container (Chrome)
  EXPECT_EQ(p.box("e").size().width, LayoutUnit(5));   // the specified size suggestion
}

// --- Intrinsic sizes ------------------------------------------------------------------------------------------------------------

TEST(FlexIntrinsic, ChromeAddsContributionsAndAFlexBasisThatIsALengthHoldsThem) {
  const auto widthOf = [](const std::string& container, const std::string& items) {
    Page p("<div id=c style='" + container + "'>" + items + "</div>");
    return p.box("c").size().width;
  };
  // All Chrome.
  EXPECT_EQ(widthOf("display:inline-flex", "<div style='flex:1 1 0;width:100px'></div><div style='flex:2 1 0;width:100px'></div>"), LayoutUnit(200));
  EXPECT_EQ(widthOf("display:inline-flex", "<div style='flex:0 0 50px;width:100px'></div>"), LayoutUnit(50));
  EXPECT_EQ(widthOf("display:inline-flex", "<div style='flex:1 0 200px'>x</div>"), LayoutUnit(200));
  EXPECT_EQ(widthOf("display:inline-flex", "<div style='flex:0 0 0;width:100px'></div>"), LayoutUnit());
  EXPECT_EQ(widthOf("display:inline-flex", "<div style='flex:0 0 300px;min-width:10px;max-width:40px'>aaaa</div>"), LayoutUnit(40));
  // A basis from the content or a keyword does not.
  EXPECT_EQ(widthOf("display:flex;width:min-content", "<div style='flex:0 0 auto'>aa aa aa</div>"), LayoutUnit::fromRawValue(771));
  EXPECT_EQ(widthOf("display:flex;width:max-content", "<div style='flex:0 0 min-content'>aa aa aa</div>"), LayoutUnit::fromRawValue(3083));
  // Wrapping: the max-content size is the single line, the min-content size the largest of the plain contributions.
  EXPECT_EQ(widthOf("display:inline-flex;flex-wrap:wrap", "<div style='flex:0 0 50px;width:100px'></div><div style='flex:0 0 60px;width:10px'></div>"), LayoutUnit(110));
  EXPECT_EQ(widthOf("display:flex;width:min-content;flex-wrap:wrap", "<div style='flex:0 0 50px'>aa aa aa</div><div style='flex:0 0 60px;width:80px'></div>"), LayoutUnit(80));
}

TEST(FlexIntrinsic, ColumnsTakeTheLargestAndAWrappingColumnAddsItsLines) {
  Page column("<div id=c style='display:inline-flex;flex-direction:column'><div style='width:100px'></div><div style='width:120px;margin-left:5px'></div></div>");
  EXPECT_EQ(column.box("c").size().width, LayoutUnit(125));
  Page wrap("<div id=c style='display:inline-flex;flex-direction:column;flex-wrap:wrap;height:50px;column-gap:7px'><div id=a style='width:100px;height:30px'></div><div id=b style='width:120px;height:30px'></div><div id=d style='width:10px;height:10px'></div></div>");
  EXPECT_EQ(wrap.box("c").size().width, LayoutUnit(227));
  EXPECT_RECT(wrap.rect("b"), 107, 0, 120, 30);
  EXPECT_RECT(wrap.rect("d"), 107, 30, 10, 10);
  Page maxHeight("<div id=c style='display:inline-flex;flex-direction:column;flex-wrap:wrap;max-height:50px'><div style='width:100px;height:30px'></div><div style='width:120px;height:30px'></div></div>");
  EXPECT_EQ(maxHeight.box("c").size().width, LayoutUnit(220));
  EXPECT_EQ(maxHeight.box("c").size().height, LayoutUnit(30));
}

TEST(FlexIntrinsic, AStretchedRatioGoesThroughTheCrossSize) {
  Page p("<div id=c style='display:inline-flex;height:100px'><div id=a style='aspect-ratio:1/1'></div><div id=b style='aspect-ratio:2/1;height:20px'></div></div>");
  EXPECT_EQ(p.box("c").size().width, LayoutUnit(140));
  EXPECT_RECT(p.rect("a"), 0, 0, 100, 100);
  EXPECT_RECT(p.rect("b"), 100, 0, 40, 20);
  // The natural ratio of a replaced box as well (Chrome).
  Page canvas("<div id=c style='display:inline-flex;height:100px'><canvas id=a></canvas></div>");
  EXPECT_RECT(canvas.rect("a"), 0, 0, 200, 100);
}

// --- Baselines ------------------------------------------------------------------------------------------------------------------

TEST(FlexBaseline, SharingGroupsAtBothEndsOfTheLine) {
  Page p("<div style='display:flex;height:100px;align-items:baseline'><div id=a style='height:20px;width:10px'>a</div><div id=b style='height:30px;width:10px;font-size:20px;line-height:20px'>b</div><div id=d style='height:30px;width:10px;align-self:last baseline'>d</div></div>");
  EXPECT_RECT(p.rect("a"), 0, 9, 10, 20);
  EXPECT_RECT(p.rect("b"), 10, 0, 10, 30);
  EXPECT_RECT(p.rect("d"), 20, 70, 10, 30);
  // wrap-reverse swaps them.
  Page reversed("<div style='display:flex;flex-wrap:wrap-reverse;height:100px;align-items:baseline'><div id=a style='height:20px;width:10px'>a</div><div id=b style='height:30px;width:10px;font-size:20px;line-height:20px'>b</div></div>");
  EXPECT_RECT(reversed.rect("a"), 0, 79, 10, 20);
  EXPECT_RECT(reversed.rect("b"), 10, 70, 10, 30);
}

TEST(FlexBaseline, AColumnSynthesizesFromTheBorderBox) {
  // Chrome: the under edge of a box seen in vertical-lr or vertical-rl is its left edge.
  Page ltr("<div style='display:flex;flex-direction:column;align-items:baseline;width:300px'><div id=a style='width:50px;height:20px'>t</div><div id=b style='width:100px;height:40px;margin-left:10px'>t</div></div>");
  EXPECT_RECT(ltr.rect("a"), 10, 0, 50, 20);
  EXPECT_RECT(ltr.rect("b"), 10, 20, 100, 40);
  Page rtl("<div style='display:flex;direction:rtl;flex-direction:column;align-items:baseline;width:300px'><div id=a style='width:50px;height:20px'>t</div><div id=b style='width:100px;height:40px;margin-right:10px'>t</div></div>");
  EXPECT_RECT(rtl.rect("a"), 190, 0, 50, 20);
  EXPECT_RECT(rtl.rect("b"), 190, 20, 100, 40);
}

TEST(FlexBaseline, WhatTheContainerOffers) {
  const auto firstAndLast = [](const std::string& markup) {
    Page p(markup);
    const PhysicalBoxFragment& f = *p.box("c").firstFragment();
    return std::pair<std::optional<LayoutUnit>, std::optional<LayoutUnit>>(f.firstBaseline(), f.lastBaseline());
  };
  const std::string a = "<div style='font-size:20px;line-height:20px;height:50px;width:20px'>a</div>";
  const std::string b = "<div style='margin-top:5px;width:20px'>b</div>";
  // The startmost item; a line or item that is first by its offset, not by its order.
  EXPECT_EQ(firstAndLast("<div id=c style='display:flex;align-items:center'>" + a + b + "</div>").first, LayoutUnit(17));
  EXPECT_EQ(firstAndLast("<div id=c style='display:flex;align-items:flex-start;flex-direction:row-reverse'>" + a + b + "</div>").first, LayoutUnit(13));
  EXPECT_EQ(firstAndLast("<div id=c style='display:flex;align-items:flex-start;flex-wrap:wrap-reverse;width:30px'>" + a + b + "</div>").first, LayoutUnit(13));
  EXPECT_EQ(firstAndLast("<div id=c style='display:flex;flex-direction:column-reverse'>" + a + b + "</div>").first, LayoutUnit(13));
  // Taking part in baseline alignment goes first.
  EXPECT_EQ(firstAndLast("<div id=c style='display:flex;align-items:flex-start'>" + a + "<div style='margin-top:5px;align-self:baseline'>b</div></div>").first, LayoutUnit(13));
  // No text: the bottom of the border box. Nothing at all: nothing.
  EXPECT_EQ(firstAndLast("<div id=c style='display:flex;padding:3px'><div style='height:10px;width:10px;margin:2px'></div></div>").first, LayoutUnit(15));
  EXPECT_FALSE(firstAndLast("<div id=c style='display:flex;padding:3px'></div>").first.has_value());
  EXPECT_FALSE(firstAndLast("<div id=c style='display:flex;contain:layout'>" + a + "</div>").first.has_value());
  EXPECT_EQ(firstAndLast("<div id=c style='display:flex;align-items:flex-start'><div style='height:30px;width:10px'>a</div><div style='height:20px;width:10px'>b<br>b</div></div>").second, LayoutUnit(18));
}

// --- -webkit-box ----------------------------------------------------------------------------------------------------------------

TEST(WebkitBox, LegacyPropertiesAndWhatItIgnores) {
  // All Chrome: no wrapping, -webkit-box-* in place of flex-*, the order by ordinal group, flex-basis and gap still apply.
  Page wrap("<div style='display:-webkit-box;width:100px;flex-wrap:wrap;-webkit-box-lines:multiple'><div id=a style='width:80px;height:10px'></div><div id=b style='width:80px;height:10px'></div></div>");
  EXPECT_RECT(wrap.rect("b"), 80, 0, 80, 10);
  Page pack("<div style='display:-webkit-box;width:100px;-webkit-box-pack:justify;justify-content:flex-end'><div id=a style='width:20px;height:20px'></div><div id=b style='width:30px;height:20px'></div></div>");
  EXPECT_RECT(pack.rect("b"), 70, 0, 30, 20);
  Page align("<div style='display:-webkit-box;width:100px;height:50px;-webkit-box-align:center;align-items:flex-end'><div id=a style='width:20px;height:20px;align-self:flex-start'></div></div>");
  EXPECT_RECT(align.rect("a"), 0, 15, 20, 20);
  Page order("<div style='display:-webkit-box;width:100px;gap:10px'><div id=a style='width:20px;-webkit-box-ordinal-group:2;order:-5'></div><div id=b style='width:30px;-webkit-box-ordinal-group:1'></div></div>");
  EXPECT_RECT(order.rect("a"), 40, 0, 20, 0);
  Page basis("<div style='display:-webkit-box;width:100px'><div id=a style='-webkit-box-flex:0;flex:1 1 10px;height:5px'>aa aa aa aa aa aa aa aa</div></div>");
  EXPECT_RECT(basis.rect("a"), 0, 0, 10, 5);
  Page direction("<div style='display:-webkit-box;width:100px;-webkit-box-pack:end;-webkit-box-direction:reverse;flex-direction:column'><div id=a style='width:20px;height:20px'></div><div id=b style='width:30px;height:20px'></div></div>");
  EXPECT_RECT(direction.rect("a"), 30, 0, 20, 20);
  EXPECT_RECT(direction.rect("b"), 0, 0, 30, 20);
  // -webkit-box-* do nothing on a flex container.
  Page flex("<div style='display:flex;width:100px;-webkit-box-pack:end;-webkit-box-orient:vertical'><div id=a style='-webkit-box-flex:1;-webkit-box-ordinal-group:2;width:10px'></div><div id=b style='width:10px'></div></div>");
  EXPECT_RECT(flex.rect("a"), 0, 0, 10, 0);
}

TEST(WebkitBox, AnAutoSizeFitsTheAvailableSizeAndNothingShrinksWithoutAFlex) {
  Page p("<div style='display:-webkit-box;width:100px'><div id=a>aaaa aaaa aaaa aaaa aaaa aaaa aaaa</div><div id=b>bbbb bbbb bbbb bbbb bbbb bbbb bbbb bbbb bbbb bbbb</div></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 100, 40);
  EXPECT_RECT(p.rect("b"), 100, 0, 100, 40);
  Page flexing("<div style='display:-webkit-box;width:100px'><div id=a style='-webkit-box-flex:1'>aaaa aaaa aaaa aaaa aaaa aaaa aaaa</div><div id=b style='-webkit-box-flex:1'>bbbb bbbb bbbb bbbb bbbb bbbb bbbb bbbb bbbb bbbb</div></div>");
  EXPECT_RECT(flexing.rect("a"), 0, 0, 50, 100);
  EXPECT_RECT(flexing.rect("b"), 50, 0, 50, 100);
  // min-width: auto is 0.
  Page noMinimum("<div style='display:-webkit-box;width:10px'><div id=a style='-webkit-box-flex:1'>aaaaaaaaaa</div></div>");
  EXPECT_EQ(noMinimum.box("a").size().width, LayoutUnit(10));
}

TEST(WebkitBox, ChildrenThatStayInline) {
  // Not blockified: a run of inlines shares one anonymous item, a float and an out-of-flow box are not part of a run.
  Page p("<div id=c style='display:-webkit-box;width:100px'><span id=a>aa</span><span id=b>bb</span><div id=d style='width:30px;height:20px'></div>text<div id=f style='float:left;width:10px;height:10px'></div><span id=o style='position:absolute'>o</span></div>");
  EXPECT_EQ(p.box("d").size().width, LayoutUnit(30));
  EXPECT_NEAR(p.rect("d").x, 24.09375, 0.004);
  EXPECT_NEAR(p.rect("f").x, 78.1875, 0.004);
  EXPECT_FALSE(p.el("f").layoutObject()->isFloating());
  EXPECT_TRUE(p.el("c").layoutObject()->firstChild()->isAnonymousBox());
}

// Blink's LayoutObject::CreateObject: a vertical -webkit-box with a line clamp is a block flow.
TEST(WebkitBoxLineClamp, IsABlockFlowInTheTree) {
  Page p("<div id=c style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:hidden;width:50px'>  aaaa <span id=a>bb</span> <b id=b>cc</b><div id=f style='float:left;width:5px;height:5px'></div></div>");
  LayoutBox& box = p.box("c");
  EXPECT_TRUE(box.formattingContextKind() == FormattingContextKind::Block);
  EXPECT_TRUE(box.isBlockContainer());
  EXPECT_TRUE(box.hasInlineChildren());
  EXPECT_TRUE(box.establishesNewFormattingContext());
  EXPECT_TRUE(p.el("f").layoutObject()->isFloating());
  // Nothing wrapped: the text sits directly in the box, spaces between the inlines stay.
  EXPECT_TRUE(box.firstChild()->isText());
  EXPECT_TRUE(p.el("a").layoutObject()->nextSibling()->isText());
  // Only the vertical one with a clamp.
  Page horizontal("<div id=c style='display:-webkit-box;-webkit-line-clamp:2;width:50px'>aaaa</div><div id=d style='display:-webkit-box;-webkit-box-orient:vertical;width:50px'>aaaa</div><div id=e style='display:-webkit-inline-box;-webkit-box-orient:vertical;-webkit-line-clamp:1;width:50px'>aaaa</div>");
  EXPECT_TRUE(horizontal.box("c").formattingContextKind() == FormattingContextKind::Flex);
  EXPECT_TRUE(horizontal.box("d").formattingContextKind() == FormattingContextKind::Flex);
  EXPECT_TRUE(horizontal.box("e").formattingContextKind() == FormattingContextKind::Block);
}

TEST(WebkitBoxLineClamp, TruncatesWithAnEllipsisOnItsOwnLines) {
  Page p("<div id=c style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:hidden;width:50px'>aaaa aaaa aaaa aaaa aaaa aaaa aaaa</div>");
  EXPECT_RECT(p.rect("c"), 0, 0, 50, 20);
  bool hasEllipsis = false;
  for (const PhysicalFragmentLink& link : p.box("c").firstFragment()->children()) {
    if (!link.fragment->isLineBox()) continue;
    for (const PhysicalFragmentLink& child : static_cast<const PhysicalLineBoxFragment&>(*link.fragment).children())
      hasEllipsis = hasEllipsis || (child.fragment->isText() && static_cast<const PhysicalTextFragment&>(*child.fragment).isEllipsis());
  }
  EXPECT_TRUE(hasEllipsis);
}

TEST(WebkitBoxLineClamp, GainingAndLosingTheClampRebuildsTheChildren) {
  Page p("<div id=c style='display:-webkit-box;-webkit-box-orient:vertical;width:50px'>  aaaa aaaa aaaa <b id=b>bb</b>  cc</div>");
  EXPECT_TRUE(p.box("c").firstChild()->isAnonymousBox());
  EXPECT_EQ(p.box("c").size().height, LayoutUnit(40));
  p.setStyle("c", "display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:1;width:50px");
  EXPECT_TRUE(p.box("c").formattingContextKind() == FormattingContextKind::Block);
  EXPECT_TRUE(p.box("c").firstChild()->isText());
  EXPECT_EQ(p.box("c").size().height, LayoutUnit(10));
  p.setStyle("c", "display:-webkit-box;-webkit-box-orient:horizontal;-webkit-line-clamp:1;width:50px");
  EXPECT_TRUE(p.box("c").formattingContextKind() == FormattingContextKind::Flex);
  EXPECT_TRUE(p.box("c").firstChild()->isAnonymousBox());
  EXPECT_EQ(p.box("c").size().height, LayoutUnit(40));
}

// --- The tree of a flex container -----------------------------------------------------------------------------------------------

TEST(FlexTree, ItemsAndWhatIsNot) {
  // §4: text runs are anonymous items, white space between items is nothing, floats do not float, out-of-flow boxes are not items.
  Page p("<div id=c style='display:flex;width:100px'>  <span id=a>a</span>  <span id=b>b</span> text <i>i</i><div id=f style='float:right;width:10px;height:10px'></div><div id=o style='position:absolute;width:5px;height:5px'></div></div>");
  EXPECT_FALSE(p.el("f").layoutObject()->isFloating());
  EXPECT_TRUE(p.box("a").formattingContextKind() == FormattingContextKind::Block);
  EXPECT_NEAR(p.rect("b").x, 6.03125, 0.004);
  EXPECT_EQ(p.box("o").firstFragment()->boxType(), PhysicalBoxFragment::BoxType::OutOfFlowPositioned);
}

TEST(FlexTree, FragmentsAreInOrderModifiedOrder) {
  // §5.4: painting goes by `order`, whichever way the positions go.
  Page p("<div id=c style='display:flex;flex-direction:row-reverse'><div id=a style='order:2'>a</div><div id=b style='order:1'>b</div><div id=d style='order:3'>d</div></div>");
  std::vector<const LayoutObject*> objects;
  for (const PhysicalFragmentLink& link : p.box("c").firstFragment()->children()) objects.push_back(link.fragment->layoutObject());
  ASSERT_OR_RETURN(objects.size() == 3);
  EXPECT_EQ(objects[0], p.el("b").layoutObject());
  EXPECT_EQ(objects[1], p.el("a").layoutObject());
  EXPECT_EQ(objects[2], p.el("d").layoutObject());
}

TEST(FlexTree, AnchorsArePropagated) {
  Page p("<div style='padding:3px'><div id=c style='display:flex;padding:2px'><div style='width:10px'></div><div style='anchor-name:--a;width:20px;height:5px;margin-left:4px'></div><div style='display:flex'><div style='anchor-name:--b;width:7px;height:6px'></div></div></div></div>");
  const AnchorQuery* query = p.box("c").firstFragment()->anchorQuery();
  ASSERT_OR_RETURN(query != nullptr);
  const AnchorReference* a = query->find(AtomicString("--a"));
  const AnchorReference* b = query->find(AtomicString("--b"));
  ASSERT_OR_RETURN(a != nullptr && b != nullptr);
  EXPECT_EQ(a->rect.offset.left, LayoutUnit(16));
  EXPECT_EQ(a->rect.offset.top, LayoutUnit(2));
  EXPECT_EQ(b->rect.offset.left, LayoutUnit(36));
  EXPECT_EQ(b->rect.size.height, LayoutUnit(6));
}

// --- §4.1 Absolutely positioned children: which edge the static position stands for ----------------------------------------------

TEST(FlexStaticPosition, EdgesFromTheAlignmentProperties) {
  const auto positionOf = [](const std::string& containerStyle, const std::string& childStyle) {
    Page p("<div id=c style='display:flex;position:relative;width:100px;height:60px;padding:1px 2px 3px 4px;box-sizing:border-box;" + containerStyle +
           "'><div id=i style='width:10px;height:10px'></div><div id=o style='position:absolute;width:5px;height:5px;" + childStyle + "'></div></div>");
    const StaticPosition* position = p.box("c").layoutResults()[0]->outOfFlowChildPosition(p.box("o"));
    return position ? *position : StaticPosition{};
  };
  using I = StaticPositionEdges::Inline;
  using B = StaticPositionEdges::Block;
  const auto check = [&](const std::string& container, const std::string& child, I inlineEdge, B blockEdge, int inlineOffset, int blockOffset) {
    const StaticPosition position = positionOf(container, child);
    EXPECT_TRUE(position.edges.inlineEdge == inlineEdge);
    EXPECT_TRUE(position.edges.blockEdge == blockEdge);
    EXPECT_EQ(position.offset.inlineOffset, LayoutUnit(inlineOffset));
    EXPECT_EQ(position.offset.blockOffset, LayoutUnit(blockOffset));
  };
  // The padding box is 94 by 56 inside, at (4, 1).
  check("", "", I::Start, B::Start, 4, 1);
  check("justify-content:center;align-items:center", "", I::Center, B::Center, 4 + 47, 1 + 28);
  check("justify-content:flex-end;align-items:flex-end", "", I::End, B::End, 4 + 94, 1 + 56);
  check("flex-direction:row-reverse", "", I::End, B::Start, 4 + 94, 1);
  check("flex-direction:row-reverse;justify-content:flex-end", "", I::Start, B::Start, 4, 1);
  check("flex-direction:column;justify-content:center;align-items:flex-end", "", I::End, B::Center, 4 + 94, 1 + 28);
  check("flex-direction:column-reverse", "", I::Start, B::End, 4, 1 + 56);
  check("justify-content:space-around", "", I::Center, B::Start, 4 + 47, 1);
  check("justify-content:space-between", "", I::Start, B::Start, 4, 1);
  check("flex-wrap:wrap-reverse", "", I::Start, B::End, 4, 1 + 56);
  check("flex-wrap:wrap-reverse;align-items:flex-start", "", I::Start, B::End, 4, 1 + 56);
  check("", "align-self:center", I::Start, B::Center, 4, 1 + 28);
  check("", "align-self:end", I::Start, B::End, 4, 1 + 56);
  check("-webkit-box-pack:end;display:-webkit-box", "", I::End, B::Start, 4 + 94, 1);
}

TEST(FlexStaticPosition, TheBoxGoesWhereTheEdgeSays) {
  TEST_SKIP_UNTIL("layout-positioned");
  // Chrome: tests/pages/flex/flex-abspos-01, -02.
  Page p("<div style='display:flex;position:relative;width:300px;height:100px;justify-content:center;align-items:center'><div id=o style='position:absolute;width:40px;height:40px'></div></div>");
  EXPECT_RECT(p.rect("o"), 130, 30, 40, 40);
  Page end("<div style='display:flex;position:relative;width:300px;height:100px;justify-content:flex-end;align-items:flex-end'><div id=o style='position:absolute;width:40px;height:40px;margin:5px'></div></div>");
  EXPECT_RECT(end.rect("o"), 255, 55, 40, 40);
  const std::vector<JsonValue> cases = readProbe("flex_static_cases.chrome.json");
  EXPECT_GT(cases.size(), 200u);
  for (const JsonValue& entry : cases) expectProbeCase(entry);
}

// --- Scrollable overflow ----------------------------------------------------------------------------------------------------------

TEST(FlexOverflow, ReverseFlowsScrollTheOtherWay) {
  // CSS Overflow 3 §2.2. Chrome: scrollTop goes negative in a chat-like column-reverse.
  Page column("<div id=c style='display:flex;flex-direction:column-reverse;width:100px;height:50px;overflow:auto'><div style='flex:none;height:300px'></div></div>");
  ScrollableArea* area = column.box("c").scrollableArea();
  ASSERT_OR_RETURN(area != nullptr);
  EXPECT_EQ(area->minimumScrollOffset().y, -250.f);
  EXPECT_EQ(area->maximumScrollOffset().y, 0.f);
  Page row("<div id=c style='display:flex;flex-direction:row-reverse;width:100px;height:50px;overflow:auto;padding:10px;gap:5px'><div style='flex:none;width:300px;height:100px;margin:7px'></div><div style='flex:none;width:30px;height:10px;margin:3px'></div></div>");
  const PhysicalRect overflow = row.box("c").scrollableArea()->scrollableOverflowRect();
  EXPECT_EQ(overflow.size.width, LayoutUnit(375));  // Chrome's scrollWidth
  EXPECT_EQ(overflow.size.height, LayoutUnit(134));
  EXPECT_EQ(row.box("c").scrollableArea()->maximumScrollOffset().x, 0.f);
  Page wrap("<div id=c style='display:flex;flex-wrap:wrap-reverse;width:100px;height:50px;overflow:auto;padding:10px'><div style='flex:none;width:80px;height:100px;margin:7px'></div><div style='flex:none;width:80px;height:10px;margin:3px'></div></div>");
  EXPECT_EQ(wrap.box("c").scrollableArea()->scrollableOverflowRect().size.height, LayoutUnit(150));
  // The usual directions keep what the builder gives them.
  Page plain("<div id=c style='display:flex;width:100px;height:50px;overflow:auto;padding:10px;gap:5px'><div style='flex:none;width:300px;height:100px;margin:7px'></div><div style='flex:none;width:30px;height:10px;margin:3px'></div></div>");
  EXPECT_EQ(plain.box("c").scrollableArea()->scrollableOverflowRect().size.width, LayoutUnit(375));
  EXPECT_EQ(plain.box("c").scrollableArea()->minimumScrollOffset().x, 0.f);
}

// --- Fragmentation (the basic form) --------------------------------------------------------------------------------------------

namespace {
ConstraintSpace columnSpace(const LayoutBox& box, LayoutUnit inlineSize, LayoutUnit fragmentainer) {
  const WritingDirectionMode own(box.style().writingDirection());
  ConstraintSpaceBuilder b(own.mode, own, true);
  b.setAvailableSize({inlineSize, fragmentainer});
  b.setPercentageResolutionSize({inlineSize, kIndefiniteSize});
  b.setInlineAutoBehavior(AutoSizeBehavior::StretchImplicit);
  b.setFragmentationType(FragmentationType::Columns);
  b.setFragmentainerBlockSize(fragmentainer);
  return b.toConstraintSpace();
}
}  // namespace

TEST(FlexFragmentation, RowsAndColumnItemsStayInOnePiece) {
  Page p("<div id=c style='display:flex;flex-wrap:wrap;width:50px;row-gap:5px'><div id=a style='width:30px;height:40px'></div><div id=b style='width:30px;height:40px'></div><div id=d style='width:30px;height:40px'></div><div id=e style='width:30px;height:10px'></div></div>");
  BlockNode node(&p.box("c"));
  const ConstraintSpace space = columnSpace(p.box("c"), LayoutUnit(50), LayoutUnit(90));
  const RefPtr<const LayoutResult> first = node.layout(space);
  const PhysicalBoxFragment& one = first->fragment();
  EXPECT_EQ(one.size().height, LayoutUnit(90));  // the lines at 0, 45 and the break before the one at 90
  EXPECT_FALSE(one.isLastForNode());
  EXPECT_TRUE(one.isFirstForNode());
  ASSERT_OR_RETURN(one.breakToken() != nullptr);
  EXPECT_EQ(one.children().size(), 2u);
  EXPECT_EQ(one.breakToken()->consumedBlockSize(), LayoutUnit(90));
  const RefPtr<const LayoutResult> second = node.layout(space, one.breakToken());
  const PhysicalBoxFragment& two = second->fragment();
  EXPECT_EQ(two.children().size(), 2u);
  EXPECT_TRUE(two.breakToken() == nullptr);
  EXPECT_FALSE(two.isFirstForNode());
  EXPECT_TRUE(two.isLastForNode());
  EXPECT_EQ(two.children()[0].offset.top, LayoutUnit());
  EXPECT_EQ(two.children()[1].offset.top, LayoutUnit(45));
  EXPECT_EQ(two.size().height, LayoutUnit(55));
}

TEST(FlexFragmentation, AColumnBreaksBetweenItemsAndTakesForcedBreaks) {
  Page p("<div id=c style='display:flex;flex-direction:column;width:50px'><div id=a style='height:40px'></div><div id=b style='height:40px'></div><div id=d style='height:40px;break-before:column'></div><div id=e style='height:200px'></div><div id=f style='height:5px'></div></div>");
  BlockNode node(&p.box("c"));
  const ConstraintSpace space = columnSpace(p.box("c"), LayoutUnit(50), LayoutUnit(100));
  const RefPtr<const LayoutResult> one = node.layout(space);
  EXPECT_EQ(one->fragment().children().size(), 2u);  // a and b, the forced break before d with room left
  ASSERT_OR_RETURN(one->fragment().breakToken() != nullptr);
  const RefPtr<const LayoutResult> two = node.layout(space, one->fragment().breakToken());
  EXPECT_EQ(two->fragment().children().size(), 1u);  // d; e does not fit
  ASSERT_OR_RETURN(two->fragment().breakToken() != nullptr);
  const RefPtr<const LayoutResult> three = node.layout(space, two->fragment().breakToken());
  EXPECT_EQ(three->fragment().children().size(), 1u);  // e is monolithic and overflows the fragmentainer
  ASSERT_OR_RETURN(three->fragment().breakToken() != nullptr);
  const RefPtr<const LayoutResult> four = node.layout(space, three->fragment().breakToken());
  EXPECT_EQ(four->fragment().children().size(), 1u);
  EXPECT_TRUE(four->fragment().breakToken() == nullptr);
  EXPECT_TRUE(four->fragment().isLastForNode());
}

TEST(FlexFragmentation, WithoutOneNothingBreaks) {
  Page p("<div id=c style='display:flex;flex-direction:column;width:50px'><div style='height:4000px'></div><div style='height:4000px;break-before:column'></div></div>");
  EXPECT_TRUE(p.box("c").firstFragment()->breakToken() == nullptr);
  EXPECT_EQ(p.box("c").size().height, LayoutUnit(8000));
}

// --- Passes and caches ------------------------------------------------------------------------------------------------------------

TEST(FlexPasses, AMeasureLeavesNoTraceInTheFinalLayout) {
  // A stretched item is measured first: what is inside it has to be where the final layout put it.
  Page p("<div style='display:flex'><div id=a style='width:50px'><div id=x style='height:100%'></div><div id=y>y</div></div><div style='width:10px;height:40px'></div></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 50, 40);
  EXPECT_RECT(p.rect("x"), 0, 0, 50, 40);
  EXPECT_RECT(p.rect("y"), 0, 40, 50, 10);
}

TEST(FlexPasses, NestingStaysPolynomial) {
  // Each level stretched by a taller sibling: two passes per level would be 2^40 layouts.
  const auto timed = [](const std::string& open, const std::string& close, int depth) {
    std::string body;
    for (int i = 0; i < depth; ++i) body += open;
    body += "x";
    for (int i = 0; i < depth; ++i) body += close;
    const auto start = std::chrono::steady_clock::now();
    Page p(body);
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  };
  EXPECT_LT(timed("<div style='display:flex'><div style='width:1px;height:1000px'></div><div style='display:flex;flex:1'>", "</div></div>", 40), 5.0);
  EXPECT_LT(timed("<div style='display:flex;flex-wrap:wrap'><div style='width:1px;height:1000px'></div>", "</div>", 40), 5.0);
  EXPECT_LT(timed("<div style='display:flex;flex-direction:column'><div style='height:1px'></div><div style='flex:1'>", "</div></div>", 40), 5.0);
  EXPECT_LT(timed("<div style='display:flex;flex-direction:column;flex-wrap:wrap;max-height:1000px'>", "</div>", 30), 5.0);
  EXPECT_LT(timed("<div style='display:inline-flex;flex-direction:column;flex-wrap:wrap;height:500px'><div>a</div>", "</div>", 30), 5.0);
  EXPECT_LT(timed("<div style='display:flex;flex-direction:column'><div style='display:flex;align-items:center'><div>a</div>", "</div></div>", 40), 5.0);
  // Intrinsic sizes that depend on the block size, which the box's own cache does not keep (verifier, 3.7x per level before).
  EXPECT_LT(timed("<div style='display:flex;height:500px'><div style='aspect-ratio:1;display:flex'>", "</div></div>", 30), 5.0);
  EXPECT_LT(timed("<div style='display:flex'><div style='aspect-ratio:1;display:flex;flex:1'>", "</div></div>", 30), 5.0);
  EXPECT_LT(timed("<div style='display:inline-flex'><div style='display:inline-flex;flex-direction:column;flex-wrap:wrap;height:100px'>", "</div></div>", 30), 5.0);
}

namespace {

struct Random {
  uint32_t state;
  uint32_t next() {  // xorshift32
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
  }
  int below(int n) { return static_cast<int>(next() % static_cast<uint32_t>(n)); }
  template <size_t N>
  const char* pick(const char* const (&list)[N]) { return list[below(N)]; }
};

std::string randomFlexStyle(Random& r) {
  static const char* const kDisplay[] = {"", "", "display:flex", "display:flex", "display:flex;flex-direction:column", "display:flex;flex-wrap:wrap", "display:flex;flex-direction:column;flex-wrap:wrap", "display:-webkit-box", "display:-webkit-box;-webkit-box-orient:vertical", "display:none"};
  static const char* const kFlex[] = {"", "", "flex:1", "flex:none", "flex:2 1 40px", "flex:0 0 30%", "order:-1", "min-width:0", "min-height:0", "max-width:30px", "-webkit-box-flex:1"};
  static const char* const kSize[] = {"", "", "", "height:30px", "height:80px", "width:50%", "width:60px", "height:50%", "min-height:25px", "aspect-ratio:2/1"};
  static const char* const kAlign[] = {"", "", "", "align-items:center", "align-items:baseline", "justify-content:space-between", "align-content:flex-end", "gap:3px", "align-self:flex-end", "margin:auto", "padding:4px"};
  static const char* const kOther[] = {"", "", "", "", "position:relative;left:3px", "position:absolute;left:5px", "overflow:hidden"};
  return std::string(r.pick(kDisplay)) + ";" + r.pick(kFlex) + ";" + r.pick(kSize) + ";" + r.pick(kAlign) + ";" + r.pick(kOther);
}

struct FlexCase {
  static constexpr int kNodes = 8;
  std::vector<std::string> styles = std::vector<std::string>(kNodes);
  std::vector<int> parents = std::vector<int>(kNodes);
  std::vector<std::string> texts = std::vector<std::string>(kNodes);
  std::string markup() const {
    std::string out;
    const std::function<void(int)> add = [&](int i) {
      out += "<div id=n" + std::to_string(i) + " style='" + styles[i] + "'>" + texts[i];
      for (int c = i + 1; c < kNodes; ++c)
        if (parents[c] == i) add(c);
      out += "</div>";
    };
    for (int c = 0; c < kNodes; ++c)
      if (parents[c] < 0) add(c);
    return out;
  }
};

}  // namespace

// The memo of the measuring passes, the caches of BlockNode and the skipped measures all have to give what a fresh layout gives.
TEST(FlexPasses, IncrementalEqualsFresh) {
  static const char* const kTexts[] = {"", "", "text", "two words"};
  static const char* const kNewTexts[] = {"x", "text", "several words that take more than one line in a narrow box"};
  static const int kWidths[] = {1280, 500, 800, 90};
  const char* const fromEnvironment = std::getenv("FLEX_INCREMENTAL_SEEDS");
  const int seeds = fromEnvironment ? std::atoi(fromEnvironment) : 150;
  for (int seed = 1; seed <= seeds; ++seed) {
    Random r{static_cast<uint32_t>(seed) * 2654435761u + 1};
    FlexCase c;
    for (int i = 0; i < FlexCase::kNodes; ++i) {
      c.parents[i] = i == 0 ? -1 : r.below(i);
      c.styles[i] = randomFlexStyle(r);
      c.texts[i] = r.pick(kTexts);
    }
    c.styles[0] = "display:flex;width:300px;" + c.styles[0];
    Page incremental(c.markup());
    int width = 1280;
    for (int step = 0; step < 3; ++step) {
      const int node = r.below(FlexCase::kNodes);
      const std::string id = "n" + std::to_string(node);
      const int change = r.below(4);
      dom::Node* first = incremental.el(id.c_str()).firstChild();
      if (change == 0) {
        width = kWidths[r.below(4)];
        incremental.view->setViewportSize({LayoutUnit(width), LayoutUnit(720)});
        incremental.relayout();
      } else if (change == 1 && first && first->isTextNode()) {
        c.texts[node] = r.pick(kNewTexts);
        static_cast<dom::Text*>(first)->setData(String(StringView(widen(c.texts[node]))));
        incremental.relayout();
      } else {
        c.styles[node] = randomFlexStyle(r);
        incremental.setStyle(id.c_str(), c.styles[node].c_str());
      }
      Page fresh(c.markup(), width);
      for (int i = 0; i < FlexCase::kNodes; ++i) {
        const std::string name = "n" + std::to_string(i);
        const LayoutObject* a = incremental.el(name.c_str()).layoutObject();
        const LayoutObject* b = fresh.el(name.c_str()).layoutObject();
        EXPECT_EQ(a != nullptr, b != nullptr);
        if (!a || !b) continue;
        const gfx::DoubleRect x = incremental.rect(name.c_str()), y = fresh.rect(name.c_str());
        const bool same = std::abs(x.x - y.x) < 0.02 && std::abs(x.y - y.y) < 0.02 && std::abs(x.width - y.width) < 0.02 && std::abs(x.height - y.height) < 0.02;
        if (!same) {
          printf("seed %d step %d width %d changed n%d, n%d: incremental [%g %g %g %g] fresh [%g %g %g %g]\n  %s\n", seed, step, width, node, i, x.x, x.y,
                 x.width, x.height, y.x, y.y, y.width, y.height, c.markup().c_str());
        }
        EXPECT_TRUE(same);
      }
    }
  }
}

TEST(FlexTree, AParentThatBecomesAFlexContainerBlockifiesItsChildren) {
  // The style engine does not restyle the children when only the parent's display changes (src/style/style_engine.cpp).
  TEST_SKIP_UNTIL("proto2-followups");
  Page p("<div id=p style='width:60px'>text<div id=k style='display:inline-flex;flex:2 1 40px'></div></div>");
  p.setStyle("p", "display:flex;flex-direction:column;width:60px");
  EXPECT_TRUE(p.box("k").style().display() == style::EDisplay::Flex);
  EXPECT_RECT(p.rect("k"), 0, 10, 60, 40);
}

TEST(FlexPasses, ChangesReachThePage) {
  Page p("<div id=c style='display:flex;width:100px'><div id=a style='flex:1'>a</div><div id=b style='flex:1'>b</div></div>");
  EXPECT_RECT(p.rect("b"), 50, 0, 50, 10);
  p.setStyle("a", "flex:3");
  EXPECT_RECT(p.rect("b"), 75, 0, 25, 10);
  p.setStyle("c", "display:flex;width:100px;flex-direction:column");
  EXPECT_RECT(p.rect("b"), 0, 10, 100, 10);
  p.setStyle("c", "display:flex;width:100px;flex-direction:row-reverse");
  EXPECT_RECT(p.rect("a"), 25, 0, 75, 10);
  p.setStyle("a", "order:5;flex:3");
  EXPECT_RECT(p.rect("a"), 0, 0, 75, 10);
  p.el("b").remove();
  p.relayout();
  EXPECT_RECT(p.rect("a"), 0, 0, 100, 10);
  p.setStyle("c", "display:block;width:100px");
  EXPECT_RECT(p.rect("a"), 0, 0, 100, 10);
  p.setStyle("c", "display:flex;width:100px;height:50px;align-items:center");
  EXPECT_RECT(p.rect("a"), 0, 20, 100, 10);
}

// --- Hostile input -----------------------------------------------------------------------------------------------------------------

TEST(FlexHostile, ExtremeValues) {
  const std::vector<std::string> items = {
      "flex:1e30", "flex:1e-30", "flex:0 1e30 1px", "flex:0 1e-30 1e9px", "flex-basis:1e9px", "flex-basis:-1px", "order:2147483647", "order:-2147483648",
      "margin:1e9px", "margin:-1e9px", "padding:1e9px", "border:1e9px solid", "width:1e9px", "height:1e9px", "min-width:1e9px", "max-width:0", "min-height:1e9px",
      "aspect-ratio:1e9/1", "aspect-ratio:1/1e9", "font-size:1e6px", "flex-basis:calc(1e9px - 100%)", "margin:auto", "width:0;height:0;flex:none", "align-self:last baseline",
      "writing-mode:vertical-rl;flex-basis:1e9px", "writing-mode:vertical-lr;height:1e9px",
  };
  const std::vector<std::string> containers = {
      "display:flex", "display:flex;flex-direction:column", "display:flex;flex-wrap:wrap", "display:flex;flex-direction:column;flex-wrap:wrap;height:1e9px",
      "display:inline-flex", "display:-webkit-box", "display:-webkit-box;-webkit-box-orient:vertical", "display:flex;gap:1e9px", "display:flex;gap:1000%", "display:flex;flex-wrap:wrap-reverse;align-content:space-around;height:1px",
      "display:flex;justify-content:space-evenly;width:0", "display:flex;writing-mode:vertical-rl;flex-direction:row-reverse", "display:flex;align-items:baseline;flex-wrap:wrap-reverse",
  };
  for (const std::string& container : containers) {
    for (const std::string& item : items) {
      Page p("<div id=c style='" + container + "'><div style='" + item + "'>x</div><div style='flex:1'>y</div><div style='" + item + "'></div></div>");
      EXPECT_TRUE(p.view->rootFragment() != nullptr);
    }
  }
}

TEST(FlexHostile, ManyItemsAndClampsThatFreezeOneAtATime) {
  std::string body = "<div id=c style='display:flex;width:300px'>";
  for (int i = 0; i < 2000; ++i) body += "<div style='flex:1;max-width:" + std::to_string(i % 7 + 1) + "px'></div>";
  body += "</div><div id=w style='display:flex;flex-wrap:wrap;width:100px'>";
  for (int i = 0; i < 3000; ++i) body += "<div style='flex:1 1 " + std::to_string(i % 40) + "px'>x</div>";
  body += "</div>";
  const auto start = std::chrono::steady_clock::now();
  Page p(body);
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 20.0);
  EXPECT_EQ(p.box("c").size().width, LayoutUnit(300));
  EXPECT_GT(p.box("w").size().height, LayoutUnit());
}

TEST(FlexHostile, DeepestTree) {
  Page p("<div id=top></div>");
  dom::Element* parent = &p.el("top");
  ExceptionState es;
  const char* const fromEnvironment = std::getenv("FLEX_DEEPEST");
  const int depth = fromEnvironment ? std::atoi(fromEnvironment) : 2000;
  for (int i = 0; i < depth; ++i) {
    RefPtr<dom::Element> e = p.doc->createElement(AtomicString("div"), es);
    e->setAttribute(AtomicString("style"), String(i % 3 == 0 ? "display:flex" : i % 3 == 1 ? "display:flex;flex-direction:column;flex:1" : "display:-webkit-box"), es);
    parent->appendChild(*e, es);
    parent = e.get();
  }
  p.relayout();
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(FlexHostile, NoItemsAndNothingToDo) {
  Page p("<div id=a style='display:flex;flex-wrap:wrap;gap:10px;align-content:space-between'></div><div id=b style='display:flex;flex-direction:column;justify-content:center;height:30px;width:0'></div><div id=c style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-box-pack:justify'></div>");
  EXPECT_EQ(p.box("a").size().height, LayoutUnit());
  EXPECT_EQ(p.box("b").size().height, LayoutUnit(30));
  EXPECT_EQ(p.box("c").size().height, LayoutUnit());
}

