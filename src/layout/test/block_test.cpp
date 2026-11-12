// Tests of the block flow, its sizing helpers, exclusion space, caching and the geometry mapper (WORKPLAN.md
// layout-block-sizing). The expected boxes marked "Chrome" were read from Chrome 156 on the same markup with
// tools/chrome/chrome_ref.mjs.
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
#include "layout/block/block_layout_algorithm.h"
#include "layout/exclusions/exclusion_space.h"
#include "layout/exclusions/shape_outside.h"
#include "layout/fragment/box_fragment_builder.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/geometry/writing_mode_converter.h"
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

constexpr const char* kPrelude =
    "<!doctype html><html><meta charset=utf-8><style>body{margin:0;font:16px/20px Helvetica}</style><body>";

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
  explicit Page(const std::string& body, bool quirks = false, int width = 1280, int height = 720) {
    html::registerHTMLElements();
    const std::string markup = quirks ? "<html><meta charset=utf-8><body>" + body : kPrelude + body;
    const std::u16string wide = widen(markup);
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
  // [x, y, width, height] in the viewport, as getBoundingClientRect would answer.
  gfx::DoubleRect rect(const char* id, uint32_t flags = kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll) {
    std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(*el(id).layoutObject(), flags);
    return quads.empty() ? gfx::DoubleRect() : quads[0].boundingBox();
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
    EXPECT_NEAR(r_.x, static_cast<double>(X), 0.02);               \
    EXPECT_NEAR(r_.y, static_cast<double>(Y), 0.02);               \
    EXPECT_NEAR(r_.width, static_cast<double>(W), 0.02);           \
    EXPECT_NEAR(r_.height, static_cast<double>(H), 0.02);          \
  } while (false)

BfcRect bfcRect(int l, int t, int r, int b) {
  return {{LayoutUnit(l), LayoutUnit(t)}, {LayoutUnit(r), LayoutUnit(b)}};
}

ExclusionArea area(int l, int t, int r, int b, bool left = true) {
  ExclusionArea a;
  a.rect = bfcRect(l, t, r, b);
  a.type = left ? style::EFloat::Left : style::EFloat::Right;
  return a;
}

}  // namespace

// --- MarginStrut (CSS 2.1 §8.3.1) ----------------------------------------------------------------------------------------

TEST(MarginStrut, LargestPositivePlusMostNegative) {
  MarginStrut s;
  s.append(LayoutUnit(10), false);
  s.append(LayoutUnit(30), false);
  s.append(LayoutUnit(-5), false);
  s.append(LayoutUnit(-20), false);
  EXPECT_EQ(s.sum(), LayoutUnit(10));
  EXPECT_FALSE(s.isEmpty());
}

TEST(MarginStrut, QuirkyMargins) {
  MarginStrut s;
  s.append(LayoutUnit(40), true);
  EXPECT_EQ(s.sum(), LayoutUnit(40));
  EXPECT_EQ(s.quirkyContainerSum(), LayoutUnit());
  s.append(LayoutUnit(10), false);
  EXPECT_EQ(s.sum(), LayoutUnit(40));
  EXPECT_EQ(s.quirkyContainerSum(), LayoutUnit(10));
  MarginStrut start;
  start.isQuirkyContainerStart = true;
  start.append(LayoutUnit(40), true);
  EXPECT_EQ(start.sum(), LayoutUnit());
  MarginStrut discard;
  discard.append(LayoutUnit(40), false);
  discard.discardMargins = true;
  EXPECT_EQ(discard.sum(), LayoutUnit());
}

// --- ExclusionSpace (CSS 2.1 §9.5.1) -------------------------------------------------------------------------------------

TEST(ExclusionSpace, WithoutFloatsOneUnboundedOpportunity) {
  ExclusionSpace e;
  const auto all = e.allLayoutOpportunities({LayoutUnit(5), LayoutUnit(7)}, LayoutUnit(100));
  ASSERT_OR_RETURN(all.size() == 1);
  EXPECT_EQ(all[0].start.lineOffset, LayoutUnit(5));
  EXPECT_EQ(all[0].start.blockOffset, LayoutUnit(7));
  EXPECT_EQ(all[0].inlineSize, LayoutUnit(100));
  EXPECT_TRUE(all[0].isBlockSizeIndefinite());
  EXPECT_FALSE(e.hasFloats());
  EXPECT_EQ(e.clearanceOffset(style::EClear::Both), LayoutUnit::min());
}

TEST(ExclusionSpace, RectanglesAroundAFloat) {
  ExclusionSpace e;
  e.add(area(0, 0, 100, 100));
  const auto all = e.allLayoutOpportunities({LayoutUnit(), LayoutUnit()}, LayoutUnit(500));
  ASSERT_OR_RETURN(all.size() == 2);
  EXPECT_EQ(all[0].start.lineOffset, LayoutUnit(100));
  EXPECT_EQ(all[0].inlineSize, LayoutUnit(400));
  EXPECT_TRUE(all[0].isBlockSizeIndefinite());
  EXPECT_EQ(all[1].start.blockOffset, LayoutUnit(100));
  EXPECT_EQ(all[1].inlineSize, LayoutUnit(500));
}

TEST(ExclusionSpace, ClosedOffRectangleFirst) {
  // A left float over [0, 100), a right float over [50, 100): the wide rectangle ends where the right float starts.
  ExclusionSpace e;
  e.add(area(0, 0, 100, 100));
  e.add(area(400, 50, 500, 100, false));
  const auto all = e.allLayoutOpportunities({LayoutUnit(), LayoutUnit()}, LayoutUnit(500));
  ASSERT_OR_RETURN(all.size() == 3);
  EXPECT_EQ(all[0].inlineSize, LayoutUnit(400));
  EXPECT_EQ(all[0].blockEndOffset, LayoutUnit(50));
  EXPECT_EQ(all[1].start.lineOffset, LayoutUnit(100));
  EXPECT_EQ(all[1].inlineSize, LayoutUnit(300));
  EXPECT_TRUE(all[1].isBlockSizeIndefinite());
  EXPECT_EQ(all[2].start.blockOffset, LayoutUnit(100));
  EXPECT_EQ(all[2].inlineSize, LayoutUnit(500));
}

TEST(ExclusionSpace, QueriesBelowAndBesideAFloat) {
  ExclusionSpace e;
  e.add(area(0, 0, 100, 100));
  // Below it nothing is in the way; a query that does not reach it does not see it.
  EXPECT_EQ(e.findLayoutOpportunity({LayoutUnit(), LayoutUnit(150)}, LayoutUnit(500), LayoutUnit()).inlineSize, LayoutUnit(500));
  EXPECT_EQ(e.findLayoutOpportunity({LayoutUnit(200), LayoutUnit()}, LayoutUnit(50), LayoutUnit()).inlineSize, LayoutUnit(50));
  // Not enough room beside it: the next one down.
  const LayoutOpportunity o = e.findLayoutOpportunity({LayoutUnit(), LayoutUnit()}, LayoutUnit(500), LayoutUnit(450));
  EXPECT_EQ(o.start.blockOffset, LayoutUnit(100));
  // Nothing has the room: the last one (it may overflow there).
  EXPECT_EQ(e.findLayoutOpportunity({LayoutUnit(), LayoutUnit()}, LayoutUnit(500), LayoutUnit(600)).start.blockOffset, LayoutUnit(100));
}

TEST(ExclusionSpace, ClearanceAndRuleFive) {
  ExclusionSpace e;
  e.add(area(0, 10, 50, 60));
  e.add(area(100, 20, 150, 40, false));
  EXPECT_EQ(e.clearanceOffset(style::EClear::Left), LayoutUnit(60));
  EXPECT_EQ(e.clearanceOffset(style::EClear::Right), LayoutUnit(40));
  EXPECT_EQ(e.clearanceOffset(style::EClear::Both), LayoutUnit(60));
  EXPECT_EQ(e.clearanceOffset(style::EClear::None), LayoutUnit::min());
  EXPECT_EQ(e.lastFloatBlockStart(), LayoutUnit(20));
}

TEST(ExclusionSpace, FloatsWithoutSizeLeaveTheSpaceAlone) {
  ExclusionSpace e;
  e.add(area(0, 0, 0, 100));
  e.add(area(0, 50, 100, 50));
  EXPECT_EQ(e.findLayoutOpportunity({LayoutUnit(), LayoutUnit()}, LayoutUnit(100), LayoutUnit()).inlineSize, LayoutUnit(100));
  EXPECT_EQ(e.lastFloatBlockStart(), LayoutUnit(50));
  EXPECT_EQ(e.clearanceOffset(style::EClear::Left), LayoutUnit(100));
}

TEST(ExclusionSpace, CopyOnWriteAndEquality) {
  ExclusionSpace a;
  a.add(area(0, 0, 10, 10));
  ExclusionSpace b = a;
  EXPECT_TRUE(a == b);
  b.add(area(0, 10, 10, 20));
  EXPECT_FALSE(a == b);
  EXPECT_EQ(a.areas().size(), 1u);
  EXPECT_EQ(b.areas().size(), 2u);
  const ExclusionSpace moved = a.movedBy(LayoutUnit(5));
  EXPECT_EQ(moved.areas()[0].rect.start.blockOffset, LayoutUnit(5));
  EXPECT_EQ(moved.clearanceOffset(style::EClear::Left), LayoutUnit(15));
}

// --- Margin collapsing and self-collapsing boxes ------------------------------------------------------------------------

TEST(BlockFlowMargins, SelfCollapsingChildPassesThrough) {
  Page p("<div style='height:10px;margin-bottom:20px'></div><div id=e style='margin:5px 0 40px'></div><div id=n style='height:10px'></div>");
  EXPECT_RECT(p.rect("e"), 0, 30, 1280, 0);   // Chrome
  EXPECT_RECT(p.rect("n"), 0, 50, 1280, 10);  // Chrome
}

TEST(BlockFlowMargins, ParentAndFirstChild) {
  Page p("<div id=p><div id=c style='margin-top:10px'></div><div id=d style='height:10px;margin-top:30px'></div></div>");
  EXPECT_RECT(p.rect("p"), 0, 30, 1280, 10);  // Chrome
  EXPECT_RECT(p.rect("c"), 0, 30, 1280, 0);
  EXPECT_RECT(p.rect("d"), 0, 30, 1280, 10);
  Page q("<div id=a style='margin-top:15px'><div id=b style='margin-top:25px'><div id=c style='margin-top:5px;height:5px'></div></div></div>");
  EXPECT_RECT(q.rect("c"), 0, 25, 1280, 5);  // Chrome
}

TEST(BlockFlowMargins, NegativeMarginsThroughEmptyBoxes) {
  Page p("<div style='margin-bottom:-10px;height:30px'></div><div id=e style='margin:-5px 0 20px'></div><div id=n style='height:10px;margin-top:-7px'></div>");
  EXPECT_RECT(p.rect("e"), 0, 20, 1280, 0);   // Chrome
  EXPECT_RECT(p.rect("n"), 0, 40, 1280, 10);  // Chrome
}

TEST(BlockFlowMargins, EndMarginOfLastChild) {
  Page minHeight("<div id=a style='min-height:20px;margin-bottom:10px'><div style='margin-bottom:30px;height:5px'></div></div><div id=n style='height:5px'></div>");
  EXPECT_RECT(minHeight.rect("n"), 0, 30, 1280, 5);  // Chrome: the height is not the content's, nothing collapses through
  Page fixed("<div id=a style='height:20px;margin-bottom:10px'><div style='margin-bottom:30px;height:5px'></div></div><div id=n style='height:5px'></div>");
  EXPECT_RECT(fixed.rect("n"), 0, 30, 1280, 5);  // Chrome
  Page padding("<div id=a style='padding-bottom:1px;margin-bottom:10px'><div style='margin-bottom:30px;height:5px'></div></div><div id=n style='height:5px'></div>");
  EXPECT_RECT(padding.rect("a"), 0, 0, 1280, 36);  // Chrome
  EXPECT_RECT(padding.rect("n"), 0, 46, 1280, 5);
  Page plain("<div id=a style='margin-bottom:10px'><div style='margin-bottom:30px;height:5px'></div></div><div id=n style='height:5px'></div>");
  EXPECT_RECT(plain.rect("a"), 0, 0, 1280, 5);
  EXPECT_RECT(plain.rect("n"), 0, 35, 1280, 5);  // CSS 2.1 §8.3.1
}

TEST(BlockFlowMargins, FormattingContextRootKeepsItsChildrensMargins) {
  Page p("<div id=a style='overflow:hidden;margin:10px 0'><div id=b style='margin:30px 0;height:5px'></div></div><div id=n style='height:5px;margin-top:20px'></div>");
  EXPECT_RECT(p.rect("a"), 0, 10, 1280, 65);  // Chrome
  EXPECT_RECT(p.rect("b"), 0, 40, 1280, 5);
  EXPECT_RECT(p.rect("n"), 0, 95, 1280, 5);
}

TEST(BlockFlowMargins, QuirksModeIgnoresQuirkyMarginsAtBodyStart) {
  Page p("<p>first</p><div id=a style='height:10px'></div><p>last</p>", true);
  EXPECT_RECT(p.rect("a"), 8, 42, 1264, 10);  // Chrome
  Page q("<div id=a style='margin-top:20px'></div><h1 id=b>x</h1>", true);
  EXPECT_RECT(q.rect("b"), 8, 20, 1264, 37);  // Chrome
}

TEST(BlockFlowMargins, MarginTrimAtTheContainerEdges) {
  Page p("<div id=a style='margin-trim:block'><p id=b style='margin:20px 0'>x</p><p id=c style='margin:20px 0'>y</p></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 1280, 60);
  EXPECT_RECT(p.rect("c"), 0, 40, 1280, 20);
}

// --- BFC offset resolution ---------------------------------------------------------------------------------------------

TEST(BlockFlowBfc, FloatsMoveWithTheOffsetFoundLater) {
  // Chrome: the float's expected position was 30; the child's margin moves the parent, so everything goes again at 50.
  Page p("<style>.f{float:left;width:50px;height:50px}</style><div id=a style='margin-top:30px'><div class=f id=f></div><div id=b style='margin-top:50px;height:10px'></div></div>");
  EXPECT_RECT(p.rect("a"), 0, 50, 1280, 10);
  EXPECT_RECT(p.rect("f"), 0, 50, 50, 50);
  EXPECT_RECT(p.rect("b"), 0, 50, 1280, 10);
}

TEST(BlockFlowBfc, FloatInASelfCollapsingBox) {
  Page p("<style>.f{float:left;width:50px;height:50px}</style><div id=a style='margin-top:30px'><div class=f id=f></div></div><div id=b style='height:10px;margin-top:10px'></div>");
  EXPECT_RECT(p.rect("a"), 0, 30, 1280, 0);  // Chrome
  EXPECT_RECT(p.rect("f"), 0, 30, 50, 50);
  EXPECT_RECT(p.rect("b"), 0, 30, 1280, 10);
  Page q("<style>.f{float:left;width:50px;height:50px}</style><div id=a style='margin-top:10px'><div id=e style='margin-top:20px'><div class=f id=g></div></div></div><div id=x style='margin-top:40px;height:5px'></div>");
  EXPECT_RECT(q.rect("g"), 0, 40, 50, 50);  // Chrome
  EXPECT_RECT(q.rect("x"), 0, 40, 1280, 5);
}

TEST(BlockFlowBfc, SelfCollapsingWithFloatInBetween) {
  Page p("<style>.f{float:left;width:30px;height:30px}</style><div><div class=f id=f1></div><div id=z style='margin:10px 0'></div><div class=f id=f2></div><div id=y style='height:5px'></div></div>");
  EXPECT_RECT(p.rect("f1"), 0, 10, 30, 30);  // Chrome
  EXPECT_RECT(p.rect("f2"), 30, 10, 30, 30);
  EXPECT_RECT(p.rect("y"), 0, 10, 1280, 5);
}

TEST(BlockFlowBfc, InlineContentEndsTheCollapsing) {
  Page p("<style>.f{float:left;width:50px;height:50px}</style><div id=a style='margin-top:30px'><span class=f id=g></span>text</div>");
  EXPECT_RECT(p.rect("a"), 0, 30, 1280, 20);  // Chrome
  EXPECT_RECT(p.rect("g"), 0, 30, 50, 50);
  // Only white space and a float: an empty formatting context, so the box collapses through.
  Page q("<style>.f{float:left;width:50px;height:50px}</style><div id=a style='margin-top:30px'> <span class=f id=g></span> </div><div id=b style='height:10px;margin-top:10px'>x</div>");
  EXPECT_RECT(q.rect("a"), 0, 30, 1280, 0);  // Chrome
  EXPECT_RECT(q.rect("b"), 0, 30, 1280, 10);
}

TEST(BlockFlowBfc, NewFormattingContextThatDoesNotFitSeparatesItsMargin) {
  Page p("<style>.f{float:left;width:100px;height:50px}</style><div style='width:300px'><div class=f id=f></div><div id=bfc style='overflow:hidden;margin-top:20px;width:250px;height:10px'></div></div>");
  EXPECT_RECT(p.rect("f"), 0, 0, 100, 50);  // Chrome: the margin does not move the float
  EXPECT_RECT(p.rect("bfc"), 0, 50, 250, 10);
  Page q("<style>.f{float:left;width:100px;height:50px}</style><div id=w style='width:300px;margin-top:10px'><div class=f id=f></div><div id=bfc style='overflow:hidden;margin-top:20px;height:10px'></div><div id=n style='height:5px'></div></div>");
  EXPECT_RECT(q.rect("w"), 0, 20, 300, 15);  // Chrome: it fits: the margin is adjoining
  EXPECT_RECT(q.rect("f"), 0, 20, 100, 50);
  EXPECT_RECT(q.rect("bfc"), 100, 20, 200, 10);
  Page r("<style>.f{float:left;width:50px;height:50px}</style><div id=q style='margin-top:40px'><div class=f id=g></div><div id=a style='margin-top:20px'><div id=i style='overflow:hidden;height:5px;width:1300px;margin-top:10px'></div></div></div>");
  EXPECT_RECT(r.rect("q"), 0, 40, 1280, 55);  // Chrome
  EXPECT_RECT(r.rect("i"), 0, 90, 1300, 5);
}

// --- Floats --------------------------------------------------------------------------------------------------------------

TEST(BlockFlowFloats, Placement) {
  Page p("<style>.l{float:left;width:60px;height:30px}.r{float:right;width:60px;height:40px}</style><div style='width:150px'><div class=l id=a></div><div class=r id=b></div><div class=l id=c></div><div class=r id=d></div><div class=l id=e style='clear:right'></div></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 60, 30);  // Chrome, all of them
  EXPECT_RECT(p.rect("b"), 90, 0, 60, 40);
  EXPECT_RECT(p.rect("c"), 0, 30, 60, 30);
  EXPECT_RECT(p.rect("d"), 90, 40, 60, 40);
  EXPECT_RECT(p.rect("e"), 0, 80, 60, 30);
}

TEST(BlockFlowFloats, MarginsAndContainment) {
  Page p("<style>.f{float:left;margin:10px 20px;width:30px;height:30px}</style><div id=a style='margin:5px'><div class=f id=f></div><div class=f id=g style='margin-left:-10px'></div>t</div>");
  EXPECT_RECT(p.rect("f"), 25, 15, 30, 30);  // Chrome
  EXPECT_RECT(p.rect("g"), 65, 15, 30, 30);
  Page q("<style>.f{float:left;width:50px;height:20px}</style><div id=a style='display:flow-root;width:100px'><div class=f></div><div class=f></div><div class=f></div></div><div id=b style='width:100px;contain:layout'><div class=f></div></div>");
  EXPECT_RECT(q.rect("a"), 0, 0, 100, 40);  // Chrome: CSS 2.1 §10.6.7
  EXPECT_RECT(q.rect("b"), 0, 40, 100, 20);
}

TEST(BlockFlowFloats, LinesWrapAroundThem) {
  Page p("<style>.f{float:left;width:50px;height:50px}</style><div id=a style='width:200px'>Lorem ipsum <span class=f id=f></span>dolor sit amet consectetur adipiscing elit sed do eiusmod</div>");
  EXPECT_RECT(p.rect("f"), 0, 0, 50, 50);  // Chrome
  const std::span<const InlineFragmentRef> refs =
      static_cast<LayoutText&>(*p.el("a").firstChild()->layoutObject()).fragmentRefs();
  PhysicalRect first;
  ASSERT_OR_RETURN(resolveInlineFragmentRef(refs[0], &first));
  EXPECT_EQ(first.x(), LayoutUnit(50));  // a float placed on the line moves what is already on it
}

TEST(BlockFlowFloats, TooWideForTheLineGoesBelowIt) {
  Page p("<style>.f{float:left;width:300px;height:30px}</style><div id=a style='width:200px'><span class=f id=f></span>Lorem ipsum dolor sit amet consectetur adipiscing elit</div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 200, 70);  // Chrome: lines go below a float as wide as everything
  EXPECT_RECT(p.rect("f"), 0, 0, 300, 30);
}

TEST(BlockFlowFloats, RtlAndLogicalValues) {
  Page p("<style>.f{float:left;width:50px;height:20px}.g{float:right;width:50px;height:20px}</style><div dir=rtl style='width:300px'><div class=f id=a></div><div class=g id=b></div><div id=c style='float:inline-start;width:30px;height:20px'></div><div id=d style='float:inline-end;width:30px;height:20px'></div>rtl text</div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 50, 20);  // Chrome
  EXPECT_RECT(p.rect("b"), 250, 0, 50, 20);
  EXPECT_RECT(p.rect("c"), 220, 0, 30, 20);
  EXPECT_RECT(p.rect("d"), 50, 0, 30, 20);
}

TEST(BlockFlowFloats, FormattingContextsAvoidThem) {
  Page p("<div id=a style='width:300px'><div style='float:left;width:100px;height:100px'></div><div id=b style='margin-left:50px;height:20px'>x</div><div id=c style='overflow:hidden;margin-left:50px;height:20px'></div><div id=d style='overflow:hidden;margin-left:150px;height:20px'></div><div id=e style='overflow:hidden;margin-left:-30px;height:20px'></div><div id=g style='overflow:hidden;margin:0 auto;width:50px;height:20px'></div></div>");
  EXPECT_RECT(p.rect("b"), 50, 0, 250, 20);  // Chrome, all of them
  EXPECT_RECT(p.rect("c"), 100, 20, 200, 20);
  EXPECT_RECT(p.rect("d"), 150, 40, 150, 20);
  EXPECT_RECT(p.rect("e"), 100, 60, 200, 20);
  EXPECT_RECT(p.rect("g"), 175, 80, 50, 20);
}

TEST(BlockFlowFloats, Clearance) {
  const std::string f = "<style>.f{float:left;width:50px;height:50px}</style>";
  Page margin(f + "<div class=f></div><div id=c style='clear:both;height:10px;margin-top:100px'></div>");
  EXPECT_RECT(margin.rect("c"), 0, 50, 1280, 10);  // Chrome: clearance takes the margin's place
  Page adjoining(f + "<div id=a style='margin-bottom:60px'><div class=f></div></div><div id=c style='clear:both;height:10px;margin-top:10px'></div>");
  EXPECT_RECT(adjoining.rect("a"), 0, 60, 1280, 0);  // Chrome: the floats' position decides
  EXPECT_RECT(adjoining.rect("c"), 0, 110, 1280, 10);
  Page nested(f + "<div class=f></div><div id=p><div id=c style='clear:left;height:10px;margin-top:5px'></div></div><div id=n style='height:10px;margin-top:5px'></div>");
  EXPECT_RECT(nested.rect("p"), 0, 0, 1280, 60);  // Chrome
  EXPECT_RECT(nested.rect("c"), 0, 50, 1280, 10);
  EXPECT_RECT(nested.rect("n"), 0, 65, 1280, 10);
}

TEST(BlockFlowFloats, ClearanceOfSelfCollapsingBoxes) {
  const std::string f = "<style>.f{float:left;width:50px;height:50px}</style>";
  // Chrome, all of it: what follows starts at the clearance, the margins of the box taken back.
  Page negative(f + "<div style='margin-bottom:50px'></div><div class=f></div><div id=z style='clear:left;margin-top:-20px'></div><div id=i style='height:10px'></div>");
  EXPECT_RECT(negative.rect("i"), 0, 100, 1280, 10);
  Page both(f + "<div style='margin-bottom:50px'></div><div class=f></div><div id=z style='clear:left;margin-top:-20px;margin-bottom:10px'></div><div id=i style='margin-top:30px;height:10px'></div>");
  EXPECT_RECT(both.rect("z"), 0, 100, 1280, 0);
  EXPECT_RECT(both.rect("i"), 0, 130, 1280, 10);
  Page end(f + "<div id=p><div class=f></div><div id=z style='clear:left;margin:5px 0 15px'></div></div><div id=n style='height:5px'></div>");
  EXPECT_RECT(end.rect("p"), 0, 0, 1280, 60);
  EXPECT_RECT(end.rect("n"), 0, 60, 1280, 5);
  Page large(f + "<div class=f></div><div id=z style='clear:left;margin-top:200px'></div><div id=i style='height:10px'></div>");
  EXPECT_RECT(large.rect("z"), 0, 50, 1280, 0);
  EXPECT_RECT(large.rect("i"), 0, 50, 1280, 10);
  Page inner(f + "<div style='height:10px;margin-bottom:10px'></div><div class=f></div><div id=z style='clear:left;margin:5px 0 15px'><div id=y style='margin:7px 0'></div></div><div id=i style='margin-top:3px;height:10px'></div>");
  EXPECT_RECT(inner.rect("z"), 0, 70, 1280, 0);
  EXPECT_RECT(inner.rect("i"), 0, 78, 1280, 10);
}

// Chrome: the end margin before a clearing child that collapses through stays in the box exactly when the floats reach
// further below the box's start than that margin. A clearfix is short by the last margin otherwise.
TEST(BlockFlowClearance, EndMarginStaysInsideWhenTheFloatsReachPastIt) {
  struct Row {
    int margin, floatHeight, height;
  };
  for (const Row& row : {Row{10, 10, 20}, Row{10, 11, 30}, Row{10, 30, 30}, Row{30, 29, 20}, Row{30, 31, 50}, Row{2, 1, 20}, Row{2, 3, 22}}) {
    const std::string body = "<div id=c><div style='float:left;width:10px;height:" + std::to_string(row.floatHeight) +
                             "px'></div><div style='height:20px;margin-bottom:" + std::to_string(row.margin) +
                             "px'></div><div id=z style='clear:both'></div></div><div id=n style='height:5px'></div>";
    for (const std::string& prefix : {std::string(), std::string("<div style='height:70px'></div>")}) {
      Page p(prefix + body);
      const double top = prefix.empty() ? 0 : 70;
      EXPECT_RECT(p.rect("c"), 0, top, 1280, row.height);
      EXPECT_RECT(p.rect("z"), 0, top + 20 + row.margin, 1280, 0);
      EXPECT_RECT(p.rect("n"), 0, top + 20 + row.margin, 1280, 5);
    }
  }
  Page clearfix("<style>.cf::after{content:'';display:block;clear:both}p{margin:16px 0}</style><div id=c class=cf>"
                "<div style='float:left;width:10px;height:100px'></div><p>a</p></div><div id=n style='height:5px'></div>");
  EXPECT_RECT(clearfix.rect("c"), 0, 16, 1280, 100);
  EXPECT_RECT(clearfix.rect("n"), 0, 116, 1280, 5);
}

// Everything in tests/probes/layout-block-sizing/clearance_block_in_inline: what comes around that rule, and blocks in
// inlines at the start of their parent (`<a><h1>Title</h1></a>`), whose margins collapse through it as any block child's.
TEST(BlockFlowClearance, ProbeOfClearanceAndBlocksInInlinesAsChrome) {
  std::ifstream in(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-block-sizing/clearance_block_in_inline.chrome.json");
  std::stringstream buffer;
  buffer << in.rdbuf();
  std::string error;
  const std::optional<JsonValue> probe = JsonValue::parse(buffer.str(), &error);
  ASSERT_OR_RETURN(probe.has_value());
  EXPECT_GT(probe->asArray().size(), 70u);
  for (const JsonValue& entry : probe->asArray()) {
    Page p(entry["c"].asString());
    for (const auto& [id, rect] : entry["r"].asObject()) {
      const LayoutObject* box = p.el(id.c_str()).layoutObject();
      // The inline boxes around a block report what layout-inline-lines gives them.
      if (!box || !box->isBox()) continue;
      const gfx::DoubleRect ours = p.rect(id.c_str());
      const JsonValue::Array& r = rect.asArray();
      const bool same = std::abs(ours.x - r[0].asNumber()) < 0.02 && std::abs(ours.y - r[1].asNumber()) < 0.02 &&
                        std::abs(ours.width - r[2].asNumber()) < 0.02 && std::abs(ours.height - r[3].asNumber()) < 0.02;
      if (!same) {
        printf("%s: %s ours [%g %g %g %g] chrome [%g %g %g %g]\n", entry["c"].asString().c_str(), id.c_str(), ours.x, ours.y, ours.width,
               ours.height, r[0].asNumber(), r[1].asNumber(), r[2].asNumber(), r[3].asNumber());
      }
      EXPECT_TRUE(same);
    }
  }
}

// A float met on the line of a block inside an inline is placed with that line (InlineLinesLayouter::layoutNextLine), where the block goes.
TEST(BlockInInline, AFloatBesideTheBlockInAnInlineIsPlaced) {
  Page p("<div id=c style='width:200px'><span><div style='height:10px'></div><div id=f style='float:left;width:20px;height:15px'></div>"
         "<div id=b style='height:10px'></div></span></div>");
  EXPECT_RECT(p.rect("f"), 0, 10, 20, 15);
  EXPECT_RECT(p.rect("b"), 0, 10, 200, 10);
  EXPECT_RECT(p.rect("c"), 0, 0, 200, 20);
  Page first("<div id=c style='width:200px'><span><div id=f style='float:right;width:30px;height:5px'></div><div id=b style='height:10px'></div></span></div>");
  EXPECT_RECT(first.rect("f"), 170, 0, 30, 5);
}

// CSS Sizing 4 §5.1: the automatic minimum block size from an aspect ratio is capped by max-height (Chrome: 30x30).
TEST(BlockSizing, RatioMinimumIsCappedByTheMaximum) {
  Page p("<div id=o style='width:30px'><div id=a style='aspect-ratio:1;max-height:30px;font:10px/10px monospace'>long text long text long text long text</div></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 30, 30);
}

// CSS 2.1 §10.5: an atomic inline resolves a percentage height against the container's content box, so height:100% on an
// inline-block, inline-flex or inline image is the container's height.
TEST(BlockSizing, PercentageHeightsResolveAgainstTheContainer) {
  Page p("<div style='height:100px;width:300px'><span id=a style='display:inline-block;height:100%;width:10px'></span>"
         "<span id=b style='display:inline-flex;height:50%;width:10px'></span><img id=i style='height:25%;width:10px'></div>"
         "<div style='width:300px'><span id=c style='display:inline-block;height:100%;width:10px'></span></div>");
  EXPECT_NEAR(p.rect("a").height, 100, 0.01);
  EXPECT_NEAR(p.rect("b").height, 50, 0.01);
  EXPECT_NEAR(p.rect("i").height, 25, 0.01);
  EXPECT_NEAR(p.rect("c").height, 0, 0.01);   // an auto-height container gives no base
}

// HTML §3.2.6.2: the lang attribute is the element's language for shaping and font fallback: it reaches -webkit-locale and the
// font description, and what is inside inherits it.
TEST(BlockSizing, LangReachesTheFontLocale) {
  Page p("<div lang=ja id=a><span id=b>x</span><i lang=en-US id=c>y</i><u lang='' id=d>z</u></div><div id=e>w</div>");
  auto locale = [&](const char* id) { return p.el(id).computedStyle()->webkitLocale().toUtf8(); };
  EXPECT_EQ(locale("a"), "ja");
  EXPECT_EQ(locale("b"), "ja");
  EXPECT_EQ(locale("c"), "en-US");
  EXPECT_EQ(locale("d"), "");
  EXPECT_EQ(locale("e"), "");
  EXPECT_EQ(p.el("b").computedStyle()->fontDescription().locale.toUtf8(), "ja");
}

// Blink maps SVG's xml:lang (ahead of lang) and lang the same way.
TEST(BlockSizing, LangOnSVGElementsReachesTheFontLocale) {
  Page p("<svg><text id=a xml:lang=ja lang=fr>x</text><text id=b lang=de>y</text><text id=c>z</text></svg>");
  auto locale = [&](const char* id) { return p.el(id).computedStyle()->webkitLocale().toUtf8(); };
  EXPECT_EQ(locale("a"), "ja");
  EXPECT_EQ(locale("b"), "de");
  EXPECT_EQ(locale("c"), "");
}

TEST(BlockInInline, FirstThingInAParentCollapsesThroughIt) {
  // Chrome.
  Page link("<body id=body><a href=x><h1 id=h style='margin:21.44px 0;font-size:32px'>Title</h1></a>");
  EXPECT_NEAR(link.rect("body").y, 21.4375, 0.02);
  EXPECT_NEAR(link.rect("h").y, 21.4375, 0.02);
  Page wrapped("<div id=c style='margin-top:30px'><a><h1 style='margin:21.44px 0;height:20px'>T</h1></a></div><div id=n></div>");
  EXPECT_RECT(wrapped.rect("c"), 0, 30, 1280, 20);
  EXPECT_NEAR(wrapped.rect("n").y, 71.4375, 0.02);
  Page span("<div id=c><span><div style='margin:10px 0'>x</div></span></div>");
  EXPECT_RECT(span.rect("c"), 0, 10, 1280, 20);
  // Collapsing through is over when something on a line comes next, and goes on when that is nothing either.
  Page tail("<div id=c style='margin-top:3px'><span><div id=h style='margin:10px 0'></div></span>tail</div>");
  EXPECT_RECT(tail.rect("c"), 0, 10, 1280, 20);
  EXPECT_RECT(tail.rect("h"), 0, 10, 1280, 0);
  Page empty("<div id=c><span><div style='margin:10px 0'></div></span></div><div id=n style='height:5px'></div>");
  EXPECT_RECT(empty.rect("c"), 0, 10, 1280, 0);
  EXPECT_RECT(empty.rect("n"), 0, 10, 1280, 5);
}

TEST(BlockFlowFloats, ShapeOutside) {
  // Chrome: x of each line next to a circle of radius 50 at (50, 50), lines of 20px.
  Page p("<style>.f{float:left;width:100px;height:100px;shape-outside:circle(50%)}</style><div id=t style='width:300px'><div class=f></div>Lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor incididunt ut labore et dolore magna aliqua ut enim ad minim veniam quis nostrud</div>");
  const auto& text = static_cast<LayoutText&>(*p.el("t").lastChild()->layoutObject());
  const std::span<const InlineFragmentRef> refs = text.fragmentRefs();
  ASSERT_OR_RETURN(refs.size() >= 4);
  PhysicalRect r;
  ASSERT_OR_RETURN(resolveInlineFragmentRef(refs[0], &r));
  EXPECT_NEAR(r.x().toDouble(), 90, 0.02);
  ASSERT_OR_RETURN(resolveInlineFragmentRef(refs[1], &r));
  EXPECT_NEAR(r.x().toDouble(), 98.98, 0.02);
  ASSERT_OR_RETURN(resolveInlineFragmentRef(refs[2], &r));
  EXPECT_NEAR(r.x().toDouble(), 100, 0.02);
}

TEST(BlockFlowFloats, InsetShapeStartsWhereItStarts) {
  Page p("<style>.f{float:left;width:100px;height:100px;shape-outside:inset(20px 30px round 10px)}</style><div id=t style='width:300px'><div class=f></div>Lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor incididunt ut labore et dolore magna aliqua ut enim ad minim veniam quis nostrud</div>");
  const auto& text = static_cast<LayoutText&>(*p.el("t").lastChild()->layoutObject());
  PhysicalRect r;
  ASSERT_OR_RETURN(!text.fragmentRefs().empty() && resolveInlineFragmentRef(text.fragmentRefs()[0], &r));
  EXPECT_EQ(r.x(), LayoutUnit());  // Chrome: the line above the shape touches nothing
  ASSERT_OR_RETURN(text.fragmentRefs().size() > 1 && resolveInlineFragmentRef(text.fragmentRefs()[1], &r));
  EXPECT_EQ(r.x(), LayoutUnit(70));
}

// --- Sizes (CSS 2.1 §10, CSS Sizing 3/4) -------------------------------------------------------------------------------

TEST(BlockSizing, InlineAxis) {
  Page p("<div id=a style='width:50%;min-width:800px;max-width:100px;height:10px'></div><div id=b style='width:100px;margin:0 auto;height:10px'></div><div id=c style='width:100px;margin-left:auto;height:10px'></div><center><div id=d style='width:100px;height:10px'></div></center>");
  EXPECT_RECT(p.rect("a"), 0, 0, 800, 10);  // Chrome: min wins over max
  EXPECT_RECT(p.rect("b"), 590, 10, 100, 10);
  EXPECT_RECT(p.rect("c"), 1180, 20, 100, 10);
  EXPECT_RECT(p.rect("d"), 590, 30, 100, 10);  // -webkit-center
}

TEST(BlockSizing, BoxSizing) {
  Page p("<div id=a style='box-sizing:border-box;width:10px;padding:10px;border:3px solid'></div><div id=b style='box-sizing:border-box;width:100px;height:50px;padding:10px;border:5px solid;min-height:60px'></div><div id=c style='box-sizing:border-box;max-width:10px;padding:10px;height:5px'></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 26, 26);  // Chrome
  EXPECT_RECT(p.rect("b"), 0, 26, 100, 60);
  EXPECT_RECT(p.rect("c"), 0, 86, 20, 20);
}

TEST(BlockSizing, BlockPercentagesAndQuirks) {
  Page p("<div style='height:100px'><div id=a style='height:50%'></div><div id=b style='min-height:20%'></div><div id=c style='max-height:10%;height:200px'></div></div><div id=d style='height:50%'><div id=e style='height:50%'>x</div></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 1280, 50);  // Chrome
  EXPECT_RECT(p.rect("b"), 0, 50, 1280, 20);
  EXPECT_RECT(p.rect("c"), 0, 70, 1280, 10);
  EXPECT_RECT(p.rect("d"), 0, 100, 1280, 20);  // an indefinite base: auto
  Page q("<style>p{margin:10px 0}</style><div style='height:100px'><div><div id=a style='height:50%'>x</div></div></div><div><div id=b style='height:50%'>x</div></div>", true);
  EXPECT_RECT(q.rect("a"), 8, 8, 1264, 50);  // Chrome: the percentage goes up through auto heights
  EXPECT_RECT(q.rect("b"), 8, 108, 1264, 352);
}

TEST(BlockSizing, QuirkyHtmlAndBodyFillTheViewport) {
  Page p("<div id=a>x</div>", true);
  EXPECT_RECT(p.rect("a"), 8, 8, 1264, 18);
  const PhysicalBoxFragment* body = static_cast<LayoutBox*>(p.doc->body()->layoutObject())->firstFragment();
  EXPECT_EQ(body->size().height, LayoutUnit(704));  // Chrome
  const PhysicalBoxFragment* html = static_cast<LayoutBox*>(p.doc->documentElement()->layoutObject())->firstFragment();
  EXPECT_EQ(html->size().height, LayoutUnit(720));
}

TEST(BlockSizing, IntrinsicKeywords) {
  Page p("<div id=a style='width:min-content'>hello world</div><div id=b style='width:max-content'>hello world</div><div id=c style='width:fit-content'>hello world</div><div style='width:50px'><div id=d style='width:fit-content'>hello world</div></div>");
  EXPECT_NEAR(p.rect("a").width, 38.23, 0.02);  // Chrome
  EXPECT_NEAR(p.rect("b").width, 76.48, 0.02);
  EXPECT_NEAR(p.rect("c").width, 76.48, 0.02);
  EXPECT_NEAR(p.rect("d").width, 50, 0.02);
}

TEST(BlockSizing, AspectRatio) {
  Page p("<div id=a style='aspect-ratio:2;width:100px'></div><div id=b style='aspect-ratio:2;height:100px;width:fit-content'></div><div id=c style='aspect-ratio:1/1;width:50px'>a very long text that overflows the box many many many times over and over again</div><div id=d style='aspect-ratio:1/1;width:50px;overflow:hidden'>a very long text that overflows the box many many many times over and over again</div><div id=e style='aspect-ratio:2;float:left;height:30px'></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 100, 50);  // Chrome, all of them
  EXPECT_RECT(p.rect("b"), 0, 50, 200, 100);
  EXPECT_RECT(p.rect("c"), 0, 150, 50, 300);  // §5.1 automatic minimum size
  EXPECT_RECT(p.rect("d"), 0, 450, 50, 50);   // not when it scrolls
  EXPECT_RECT(p.rect("e"), 0, 500, 60, 30);
}

TEST(BlockSizing, SizeContainment) {
  Page p("<div id=a style='contain:size;width:100px'>text</div><div id=b style='contain:size;contain-intrinsic-size:30px 40px;float:left'></div><div id=c style='content-visibility:hidden;contain-intrinsic-height:50px'><p>hidden</p></div><div id=d style='contain:inline-size;float:left'>text</div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 100, 0);  // Chrome, all of them
  EXPECT_RECT(p.rect("b"), 0, 0, 30, 40);
  EXPECT_RECT(p.rect("c"), 30, 0, 1250, 50);
  EXPECT_RECT(p.rect("d"), 0, 50, 0, 20);
  EXPECT_EQ(p.el("c").firstElementChild()->layoutObject() && static_cast<LayoutBox*>(p.el("c").firstElementChild()->layoutObject())->firstFragment(), false);
}

TEST(BlockSizing, ShrinkToFitAndIntrinsicContributions) {
  Page p("<div id=a style='width:fit-content'><div id=f style='float:left;width:30px;height:10px'></div><div id=g style='float:left;width:40px;height:10px'></div>text<div id=c style='clear:both;height:10px;width:20px'></div></div><div id=h style='float:left'><div id=i style='margin:0 10px;width:50px;height:10px'></div><div id=j style='overflow:hidden;margin-left:-5px;width:20px;height:10px'></div></div>");
  EXPECT_NEAR(p.rect("a").width, 95.8, 0.02);  // Chrome
  EXPECT_RECT(p.rect("h"), 0, 30, 70, 20);
  EXPECT_RECT(p.rect("j"), -5, 40, 20, 10);
  Page q("<div id=w style='width:max-content'><div id=a style='margin:0 10px'>aaa</div><div id=b style='margin-left:-5px'>bbbbbb</div><div id=c style='width:50px;padding:5px;box-sizing:content-box'>c</div><div id=d style='width:50%'>d</div><div id=e style='padding:10%'>e</div></div>");
  EXPECT_RECT(q.rect("w"), 0, 0, 60, 122);  // Chrome
  EXPECT_RECT(q.rect("e"), 0, 90, 60, 32);
}

TEST(BlockSizing, PercentagesOfPaddingInShrinkToFit) {
  Page p("<div style='width:200px'><div id=c style='float:left;padding:10%;margin:5%'>x</div></div>");
  EXPECT_NEAR(p.rect("c").width, 48, 0.02);  // Chrome: known at layout, unlike for an intrinsic contribution
}

TEST(BlockSizing, StretchKeyword) {
  Page p("<div id=a style='width:stretch;margin:0 10px;height:5px'></div><div style='width:200px;height:100px'><div id=b style='height:stretch;margin:5px 0;width:10px'></div></div><div style='width:200px;height:100px;padding:1px'><div id=c style='height:stretch;margin:5px 0;width:10px'></div></div>");
  EXPECT_RECT(p.rect("a"), 10, 0, 1260, 5);  // Chrome
  EXPECT_EQ(static_cast<int>(p.rect("b").height), 100);  // margins adjoining the parent's edges do not count
  EXPECT_EQ(static_cast<int>(p.rect("c").height), 90);
}

TEST(BlockSizing, RtlInlineMargins) {
  Page p("<div dir=rtl style='width:300px'><div id=a style='width:100px;height:5px'></div><div id=b style='width:100px;margin:0 auto;height:5px'></div><div id=c style='width:100px;margin-right:auto;height:5px'></div><div id=d style='width:100px;margin-left:20px;margin-right:30px;height:5px'></div><div id=e style='width:400px;height:5px'></div><div id=g style='overflow:hidden;width:100px;margin:0 auto;height:5px'></div><div id=h style='overflow:hidden;width:100px;height:5px;margin-right:10px'></div></div>");
  EXPECT_RECT(p.rect("a"), 200, 0, 100, 5);  // Chrome, all of them
  EXPECT_RECT(p.rect("b"), 100, 5, 100, 5);
  EXPECT_RECT(p.rect("c"), 0, 10, 100, 5);
  EXPECT_RECT(p.rect("d"), 170, 15, 100, 5);
  EXPECT_RECT(p.rect("e"), -100, 20, 400, 5);
  EXPECT_RECT(p.rect("g"), 100, 25, 100, 5);
  EXPECT_RECT(p.rect("h"), 190, 30, 100, 5);
}

TEST(BlockSizing, ReplacedSize) {
  Page p("<canvas id=a></canvas><canvas id=b style='width:100px'></canvas><canvas id=c style='height:100px'></canvas><canvas id=d style='width:100px;height:10px'></canvas><canvas id=e style='max-width:150px'></canvas><canvas id=f style='min-height:300px'></canvas>");
  // The default object size has a ratio of 2 (CSS Images 3 §5.2; CSS 2.1 §10.4 for the clamps).
  EXPECT_NEAR(p.rect("a").width, 300, 0.02);
  EXPECT_NEAR(p.rect("a").height, 150, 0.02);
  EXPECT_NEAR(p.rect("b").height, 50, 0.02);
  EXPECT_NEAR(p.rect("c").width, 200, 0.02);
  EXPECT_NEAR(p.rect("d").height, 10, 0.02);
  EXPECT_NEAR(p.rect("e").height, 75, 0.02);
  EXPECT_NEAR(p.rect("f").width, 600, 0.02);
}

// --- Writing modes ---------------------------------------------------------------------------------------------------

TEST(BlockWritingModes, VerticalFlowAndOrthogonalRoots) {
  Page p("<div id=a style='writing-mode:vertical-rl;width:100px;height:100px'><div id=b style='width:30px;height:20px;margin:5px'></div><div id=c style='writing-mode:horizontal-tb;margin:3px'>xx</div></div><div id=d style='writing-mode:vertical-lr'>vertical block<div id=e style='writing-mode:horizontal-tb;width:50%'>hello</div></div>");
  EXPECT_RECT(p.rect("b"), 65, 5, 30, 20);  // Chrome
  EXPECT_RECT(p.rect("c"), 44, 3, 16, 20);
  EXPECT_RECT(p.rect("d"), 0, 100, 660, 92.48);  // inline size from the initial containing block
  EXPECT_RECT(p.rect("e"), 20, 100, 640, 20);
}

TEST(BlockWritingModes, FloatsInVerticalFlow) {
  Page p("<style>.f{float:left;width:50px;height:50px}</style><div id=a style='writing-mode:vertical-lr;height:100px'><div class=f id=g></div><div id=b style='margin-left:20px;width:10px;height:10px'></div><div id=c style='clear:left;width:10px'></div></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 60, 100);  // Chrome
  EXPECT_RECT(p.rect("g"), 0, 0, 50, 50);
  EXPECT_RECT(p.rect("b"), 20, 0, 10, 10);
  EXPECT_RECT(p.rect("c"), 50, 0, 10, 100);
}

TEST(BlockWritingModes, PrincipalWritingModeOfTheViewport) {
  Page p("<style>html{writing-mode:vertical-rl}</style><div id=a style='height:30px;width:40px'>x</div><p id=b style='margin:10px'>text</p>");
  EXPECT_RECT(p.rect("a"), 1240, 0, 40, 30);  // Chrome
  EXPECT_RECT(p.rect("b"), 1210, 10, 20, 700);
  Page q("<style>body{direction:rtl;width:400px}</style><div id=a style='width:100px;height:10px'>x</div>");
  EXPECT_RECT(q.rect("a"), 1180, 0, 100, 10);  // Chrome: the root takes the direction of <body>
}

// --- Lists -------------------------------------------------------------------------------------------------------------

TEST(BlockListMarkers, OutsideMarkers) {
  Page p("<ul style='margin:0'><li id=a><div>block in li</div></li><li id=b></li><li id=c><div style='height:40px'></div></li><li id=e style='font-size:40px'><span style='font-size:10px'>small</span></li></ul>");
  EXPECT_RECT(p.rect("a"), 40, 0, 1240, 20);  // Chrome
  EXPECT_RECT(p.rect("b"), 40, 20, 1240, 20);  // an empty list item is as tall as its marker
  EXPECT_RECT(p.rect("c"), 40, 40, 1240, 40);  // with no baseline, the marker is at the top
  auto marker = [&](const char* id) { return static_cast<LayoutBox*>(p.el(id).layoutObject()->firstChild()); };
  ASSERT_OR_RETURN(marker("a")->isListMarker());
  const PhysicalBoxFragment* f = marker("a")->firstFragment();
  ASSERT_OR_RETURN(f);
  EXPECT_EQ(f->size().width, LayoutUnit(7));  // Blink's width of a symbol at this font size
  EXPECT_EQ(marker("a")->offsetInContainerFragment(0).left, LayoutUnit(-17));
  EXPECT_NEAR(p.rect("e").height, 30, 0.02);  // Chrome: a marker of a bigger font takes the line down with it
}

TEST(BlockListMarkers, OutsideThePaddingToo) {
  Page p("<ol style='margin:0'><li id=a style='padding:5px;border:1px solid'>x</li></ol>");
  const auto* marker = static_cast<LayoutBox*>(p.el("a").layoutObject()->firstChild());
  ASSERT_OR_RETURN(marker->isListMarker() && marker->firstFragment());
  EXPECT_EQ(marker->offsetInContainerFragment(0).left, -marker->firstFragment()->size().width);  // Chrome
}

TEST(BlockListMarkers, TextMarkerKeepsItsSpace) {
  Page p("<ol style='margin:0'><li id=a>one</li></ol>");
  const auto* marker = static_cast<LayoutBox*>(p.el("a").layoutObject()->firstChild());
  ASSERT_OR_RETURN(marker->isListMarker() && marker->firstFragment());
  EXPECT_GT(marker->firstFragment()->size().width, LayoutUnit(12));  // "1. " with the space: UA `white-space: pre`
  EXPECT_EQ(marker->offsetInContainerFragment(0).left, -marker->firstFragment()->size().width);
}

// --- Line clamp, text-box-trim ------------------------------------------------------------------------------------------

TEST(BlockLineClamp, ClampsAcrossNestedBlocks) {
  Page p("<div id=a style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:hidden;width:100px'>Lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod</div><div id=b style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:hidden;width:100px'><p style='margin:0' id=one>one</p><p style='margin:0' id=two>two</p><p style='margin:0' id=three>three</p></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 100, 40);  // Chrome
  EXPECT_RECT(p.rect("b"), 0, 40, 100, 40);
  EXPECT_FALSE(p.box("two").firstFragment()->isHiddenForPaint());
  EXPECT_TRUE(p.box("three").firstFragment()->isHiddenForPaint());
  EXPECT_EQ(p.box("b").firstFragment()->scrollableOverflow().height(), LayoutUnit(60));
}

TEST(BlockTextBoxTrim, TrimsFirstAndLastFormattedLines) {
  Page p("<div id=a style='text-box:trim-both cap alphabetic'>Hello</div><div id=b style='text-box-trim:trim-start;line-height:40px'>two<br>lines</div><div id=c style='text-box-trim:trim-end;line-height:40px'><p style='margin:0' id=d>nested</p></div>");
  EXPECT_NEAR(p.rect("a").height, 11.48, 0.02);  // Chrome: cap height to alphabetic
  EXPECT_NEAR(p.rect("b").height, 69, 0.02);
  EXPECT_NEAR(p.rect("c").height, 29, 0.02);
  EXPECT_NEAR(p.rect("d").height, 29, 0.02);
}

// --- Scrollable overflow (CSS Overflow 3 §2.2) ---------------------------------------------------------------------------

TEST(BlockOverflow, ScrollableOverflowRectangles) {
  Page p("<div id=a style='width:100px;height:50px;overflow:auto;padding:10px'><div style='width:200px;height:200px;margin:5px'></div></div><div id=c style='width:100px;height:50px;overflow:auto'><div style='float:left;width:300px;height:300px'></div></div><div id=d style='width:100px;height:50px;overflow:auto'><div style='transform:translateX(200px);width:10px;height:10px'></div><div style='position:relative;left:300px;width:10px;height:10px'></div></div><div id=e style='overflow:auto;height:50px'><div style='width:10px;height:0;margin-top:500px'></div></div><div id=f style='overflow:hidden;width:100px;height:50px;padding:10px;white-space:nowrap'>a very long line of text that overflows</div>");
  const auto overflow = [&](const char* id) { return p.box(id).scrollableArea()->scrollableOverflowRect(); };
  EXPECT_EQ(overflow("a").width(), LayoutUnit(230));  // Chrome, all of them: end padding after the margin box
  EXPECT_EQ(overflow("a").height(), LayoutUnit(230));
  EXPECT_EQ(overflow("c").width(), LayoutUnit(300));
  EXPECT_EQ(overflow("c").height(), LayoutUnit(300));
  EXPECT_EQ(overflow("d").width(), LayoutUnit(310));
  EXPECT_EQ(overflow("e").height(), LayoutUnit(500));
  EXPECT_NEAR(overflow("f").width().toDouble(), 279, 1);
}

TEST(BlockOverflow, LineBoxesCountWithTheirBlockSize) {
  Page p("<div id=a style='height:50px;overflow:auto;width:100px'><span style='display:inline-block;width:300px;height:80px'></span></div>");
  const PhysicalRect o = p.box("a").scrollableArea()->scrollableOverflowRect();
  EXPECT_EQ(o.width(), LayoutUnit(300));
  EXPECT_EQ(o.height(), LayoutUnit(85));  // Chrome: the line box has room under the baseline
}

TEST(BlockOverflow, OverflowClipIsPerAxis) {
  Page p("<div id=o><div id=a style='width:100px;height:50px;overflow-x:clip'><div style='width:300px;height:300px'></div></div></div>");
  EXPECT_EQ(p.box("o").firstFragment()->scrollableOverflow().width(), LayoutUnit(1280));
  EXPECT_EQ(p.box("o").firstFragment()->scrollableOverflow().height(), LayoutUnit(300));
}

TEST(BlockOverflow, RtlOverflowIsOnTheLeft) {
  Page p("<div id=a dir=rtl style='width:100px;height:50px;overflow:auto'><div style='width:300px;height:10px'></div></div>");
  const PhysicalRect o = p.box("a").scrollableArea()->scrollableOverflowRect();
  EXPECT_EQ(o.x(), LayoutUnit(-200));
  EXPECT_EQ(o.width(), LayoutUnit(300));
}

// --- Baselines ----------------------------------------------------------------------------------------------------------

TEST(BlockBaselines, FirstAndLastAndInlineBlocks) {
  Page p("<div id=a><p style='margin:0'>one</p><div style='height:10px'></div><p style='margin:0'>two</p></div><div id=i style='display:inline-block;overflow:hidden'>x</div>");
  const PhysicalBoxFragment* f = p.box("a").firstFragment();
  ASSERT_OR_RETURN(f->firstBaseline() && f->lastBaseline());
  EXPECT_GT(*f->lastBaseline(), *f->firstBaseline() + LayoutUnit(25));
  // CSS 2.1 §10.8.1: an inline-block that scrolls has no last baseline for the line to use.
  EXPECT_FALSE(p.box("i").firstFragment()->lastBaseline().has_value());
  Page c("<div id=a style='contain:layout'>x</div>");
  EXPECT_FALSE(c.box("a").firstFragment()->firstBaseline().has_value());
}

// --- Caching (layout.md §7) -------------------------------------------------------------------------------------------

TEST(BlockCaching, CleanBoxWithTheSameSpaceKeepsItsResult) {
  Page p("<div id=a style='height:10px'></div><div id=b>text</div>");
  const LayoutResult* before = p.box("b").layoutResults()[0].get();
  p.setStyle("a", "height:10px;color:red");
  EXPECT_EQ(p.box("b").layoutResults()[0].get(), before);
}

TEST(BlockCaching, MovingInTheBfcReusesTheFragment) {
  Page p("<div id=a style='height:10px'></div><div id=b><div id=c>text</div></div>");
  const PhysicalBoxFragment* fragment = p.box("b").firstFragment();
  const PhysicalBoxFragment* inner = p.box("c").firstFragment();
  p.setStyle("a", "height:30px");
  EXPECT_RECT(p.rect("b"), 0, 30, 1280, 20);
  EXPECT_RECT(p.rect("c"), 0, 30, 1280, 20);
  EXPECT_EQ(p.box("b").firstFragment(), fragment);  // laid out by nobody: same fragment
  EXPECT_EQ(p.box("c").firstFragment(), inner);
  EXPECT_EQ(*p.box("b").layoutResults()[0]->bfcBlockOffset(), LayoutUnit(30));
}

TEST(BlockCaching, NoReuseNextToFloats) {
  Page p("<div id=a style='height:10px'></div><div style='float:left;width:50px;height:100px'></div><div id=b style='height:20px'>text</div>");
  const PhysicalBoxFragment* before = p.box("b").firstFragment();
  p.setStyle("a", "height:30px");
  EXPECT_NE(p.box("b").firstFragment(), before);
  EXPECT_RECT(p.rect("b"), 0, 30, 1280, 20);
}

TEST(BlockCaching, ABlockSizeNoOneDependsOn) {
  Page p("<div id=p style='height:100px'><div id=a style='height:10px'>x</div><div id=b style='height:50%'>y</div></div>");
  const PhysicalBoxFragment* a = p.box("a").firstFragment();
  const PhysicalBoxFragment* b = p.box("b").firstFragment();
  p.setStyle("p", "height:200px");
  EXPECT_EQ(p.box("a").firstFragment(), a);
  EXPECT_NE(p.box("b").firstFragment(), b);
  EXPECT_RECT(p.rect("b"), 0, 10, 1280, 100);
}

TEST(BlockCaching, SimplifiedLayoutOfOutOfFlowChanges) {
  Page p("<div id=c style='position:relative'><div id=w><div id=in>in flow</div><div id=o style='position:absolute;top:5px;left:5px;width:10px;height:10px'></div></div></div>");
  const PhysicalBoxFragment* inner = p.box("in").firstFragment();
  const PhysicalBoxFragment* wrapper = p.box("w").firstFragment();
  p.setStyle("o", "position:absolute;top:50px;left:60px;width:20px;height:10px");
  EXPECT_RECT(p.rect("o"), 60, 50, 20, 10);
  EXPECT_EQ(p.box("in").firstFragment(), inner);  // in flow nothing happened
  EXPECT_NE(p.box("w").firstFragment(), wrapper);  // a new one on the way to the containing block
  EXPECT_RECT(p.rect("w"), 0, 0, 1280, 20);
}

TEST(BlockCaching, IntrinsicSizesAreCachedAndInvalidated) {
  Page p("<div id=f style='float:left'><div id=a>hello</div></div>");
  const LayoutUnit width = p.box("f").firstFragment()->size().width;
  EXPECT_TRUE(p.box("f").cachedMinMaxSizes(MinMaxSizesType::Content).has_value());
  p.setStyle("a", "width:300px");
  EXPECT_NE(p.box("f").firstFragment()->size().width, width);
  EXPECT_EQ(p.box("f").firstFragment()->size().width, LayoutUnit(300));
}

TEST(BlockCaching, AMeasuringPassLeavesTheLayoutResultAlone) {
  Page p("<div id=w style='width:200px'><div id=a>hello world</div></div>");
  const LayoutResult* before = p.box("a").layoutResults()[0].get();
  const PhysicalOffset location = p.box("a").offsetInContainerFragment(0);
  LayoutBox& w = p.box("w");
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, WritingDirectionMode(), true);
  b.setAvailableSize({LayoutUnit(50), kIndefiniteSize});
  b.setPercentageResolutionSize({LayoutUnit(50), kIndefiniteSize});
  b.setIsFixedInlineSize(true);
  b.setCacheSlot(CacheSlot::Measure);
  const ConstraintSpace measure = b.toConstraintSpace();
  const RefPtr<const LayoutResult> measured = BlockNode(&w).layout(measure);
  EXPECT_EQ(measured->fragment().size().width, LayoutUnit(50));
  EXPECT_EQ(p.box("a").layoutResults()[0].get(), before);
  EXPECT_EQ(p.box("a").offsetInContainerFragment(0), location);
  EXPECT_EQ(w.firstFragment()->size().width, LayoutUnit(200));
  // The same again comes from the slot.
  EXPECT_EQ(BlockNode(&w).layout(measure).get(), measured.get());
}

// --- The ConstraintSpace builder --------------------------------------------------------------------------------------

TEST(ConstraintSpace, OrthogonalRootsSwapAndFallBack) {
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, WritingDirectionMode(WritingMode::VerticalRl, TextDirection::Ltr), false);
  b.setAvailableSize({LayoutUnit(100), kIndefiniteSize});
  b.setPercentageResolutionSize({LayoutUnit(100), kIndefiniteSize});
  b.setOrthogonalFallbackInlineSize(LayoutUnit(720));
  const ConstraintSpace s = b.toConstraintSpace();
  EXPECT_TRUE(s.isOrthogonalWritingModeRoot());
  EXPECT_TRUE(s.isNewFormattingContext());
  EXPECT_EQ(s.availableSize().inlineSize, LayoutUnit(720));
  EXPECT_EQ(s.availableSize().blockSize, LayoutUnit(100));
  EXPECT_EQ(s.marginPaddingPercentageBase(), LayoutUnit(100));
}

TEST(ConstraintSpace, ExpectedBfcBlockOffset) {
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, WritingDirectionMode(), false);
  b.setBfcOffset({LayoutUnit(), LayoutUnit(10)});
  MarginStrut strut;
  strut.append(LayoutUnit(5), false);
  b.setMarginStrut(strut);
  EXPECT_EQ(b.toConstraintSpace().expectedBfcBlockOffset(), LayoutUnit(15));
  b.setForcedBfcBlockOffset(LayoutUnit(40));
  EXPECT_EQ(b.toConstraintSpace().expectedBfcBlockOffset(), LayoutUnit(40));
}

// --- Geometry mapper (layout.md §16): transforms with origins, nested scrollers, sticky and fixed boxes -------------------

TEST(GeometryMapper, TransformAboutItsOrigin) {
  Page p("<div id=c style='margin:100px;width:100px;height:40px;transform:rotate(90deg)'></div>");
  EXPECT_RECT(p.rect("c"), 130, 70, 40, 100);  // about the center
  Page q("<div id=c style='margin:100px;width:100px;height:40px;transform:rotate(90deg);transform-origin:0 0'></div>");
  EXPECT_RECT(q.rect("c"), 60, 100, 40, 100);
  Page r("<div id=c style='margin:100px;width:100px;height:40px;transform:scale(2);transform-origin:100% 100%'></div>");
  EXPECT_RECT(r.rect("c"), 0, 60, 200, 80);
  Page s("<div id=c style='margin:100px;width:100px;height:40px;transform:translate(50%,25%)'></div>");
  EXPECT_RECT(s.rect("c"), 150, 110, 100, 40);
}

TEST(GeometryMapper, IndividualTransformPropertiesInOrder) {
  Page p("<div id=c style='margin:100px;width:100px;height:100px;translate:10px 20px;scale:2;transform:translateX(5px)'></div>");
  // Transforms 2 §6: translate, then scale (about the center), then transform in the scaled space.
  EXPECT_RECT(p.rect("c"), 70, 70, 200, 200);
}

TEST(GeometryMapper, TransformBoxContentBox) {
  Page p("<div id=c style='margin:100px;width:100px;height:100px;padding:10px;transform-box:content-box;transform:scale(2);transform-origin:0 0'></div>");
  // About the content box corner (110, 110) in the page: the border box corner goes to (90, 90).
  EXPECT_RECT(p.rect("c"), 90, 90, 240, 240);
}

TEST(GeometryMapper, PerspectiveOfTheContainingBox) {
  Page p("<div style='perspective:200px;perspective-origin:0 0;width:100px;height:100px'><div id=c style='width:100px;height:100px;transform:translateZ(100px)'></div></div>");
  // Depth 200 at z 100 doubles what is on the plane, away from the origin.
  EXPECT_RECT(p.rect("c"), 0, 0, 200, 200);
}

TEST(GeometryMapper, TransformsCompoundThroughAncestors) {
  Page p("<div style='margin:10px;transform:translateX(100px)'><div style='transform:translateY(50px)'><div id=c style='width:10px;height:10px;margin:5px'></div></div></div>");
  EXPECT_RECT(p.rect("c"), 115, 60, 10, 10);  // the margins collapse through the transformed boxes
  const PhysicalOffset untransformed = fragmentOffsetInRoot(p.box("c"), 0);
  EXPECT_EQ(untransformed.left, LayoutUnit(15));
  EXPECT_EQ(untransformed.top, LayoutUnit(10));
}

TEST(GeometryMapper, NestedScrollers) {
  Page p("<div id=o style='width:200px;height:200px;overflow:auto'><div style='height:50px'></div><div id=i style='width:100px;height:100px;overflow:auto'><div style='height:30px'></div><div id=c style='width:10px;height:1000px'>text</div></div><div style='height:1000px'></div></div>");
  p.box("o").scrollableArea()->setScrollOffset({0, 20}, ScrollType::Programmatic);
  p.box("i").scrollableArea()->setScrollOffset({0, 7}, ScrollType::Programmatic);
  EXPECT_RECT(p.rect("c"), 0, 53, 10, 1000);  // 50 + 30 - 20 - 7
  // Without scroll offsets.
  EXPECT_RECT(p.rect("c", 0), 0, 80, 10, 1000);
  // Text in the scroller moves too, though it is in the scroller's own fragment.
  const auto& text = static_cast<const LayoutText&>(*p.el("c").firstChild()->layoutObject());
  const std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(text);
  ASSERT_OR_RETURN(!quads.empty());
  EXPECT_NEAR(quads[0].boundingBox().y, 54, 1.1);
  // The containing-block chain clips with kApplyClips.
  const gfx::DoubleRect clipped = p.rect("c", kIncludeScroll | kApplyClips);
  EXPECT_RECT(clipped, 0, 53, 10, 77);  // by the inner scroller, which ends at 130
}

TEST(GeometryMapper, TextInAScrollerThatIsItsContainingBlock) {
  Page p("<div id=o style='width:100px;height:50px;overflow:hidden'>a<br>b<br>c<br>d<br>e<br>f</div>");
  p.box("o").scrollableArea()->setScrollOffset({0, 30}, ScrollType::Programmatic);
  const auto& text = static_cast<const LayoutText&>(*p.el("o").firstChild()->layoutObject());
  const std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(text);
  ASSERT_OR_RETURN(!quads.empty());
  EXPECT_NEAR(quads[0].boundingBox().y, -29, 1.1);
}

TEST(GeometryMapper, FixedBoxesIgnoreTheViewportScroll) {
  Page p("<div id=f style='position:fixed;top:5px;left:6px;width:10px;height:10px'></div><div id=a style='height:5000px'></div>");
  p.view->viewportScroller().setScrollOffset({0, 100}, ScrollType::Programmatic);
  EXPECT_RECT(p.rect("f"), 6, 5, 10, 10);
  EXPECT_RECT(p.rect("a"), 0, -100, 1280, 5000);
}

TEST(GeometryMapper, FixedInsideATransformFollowsIt) {
  Page p("<div id=t style='transform:translate(10px,20px);width:100px;height:100px'><div id=f style='position:fixed;top:5px;left:6px;width:10px;height:10px'></div></div><div style='height:5000px'></div>");
  p.view->viewportScroller().setScrollOffset({0, 100}, ScrollType::Programmatic);
  EXPECT_RECT(p.rect("f"), 16, -75, 10, 10);  // CSS Transforms 1 §2: the transform is its containing block
}

TEST(GeometryMapper, StickyOffsetsFromStickyData) {
  // The constraints themselves are layout-positioned's; here they go on the fragment by hand.
  Page p("<div id=s style='width:100px;height:100px;overflow:auto'><div id=st style='position:sticky;top:0;width:100%;height:10px'></div><div style='height:1000px'></div></div>");
  LayoutBox& sticky = p.box("st");
  const PhysicalBoxFragment* f = sticky.firstFragment();
  PhysicalBoxFragment::Init init;
  init.object = &sticky;
  init.size = f->size();
  auto data = std::make_unique<StickyData>();
  data->constraints.scrollContainer = &p.box("s");
  data->constraints.constrainingRect = {{}, {LayoutUnit(100), LayoutUnit(100)}};
  data->constraints.stickyBoxRect = {{}, f->size()};
  data->constraints.containingBlockRect = {{}, {LayoutUnit(100), LayoutUnit(1010)}};
  data->constraints.top = LayoutUnit();
  init.extensionData = std::move(data);
  LayoutResult::Init result;
  result.fragment = PhysicalBoxFragment::create(std::move(init));
  sticky.setLayoutResult(LayoutResult::create(std::move(result)), 0);
  p.box("s").scrollableArea()->setScrollOffset({0, 70}, ScrollType::Programmatic);
  EXPECT_RECT(p.rect("st"), 0, 0, 100, 10);  // stuck at the top
  EXPECT_RECT(p.rect("st", kIncludeScroll), 0, -70, 100, 10);  // without sticky
  EXPECT_EQ(p.box("st").offsetInContainerFragment(0), PhysicalOffset());
}

TEST(GeometryMapper, StickyConstraintsCompute) {
  StickyConstraints c;
  c.constrainingRect = {{}, {LayoutUnit(100), LayoutUnit(100)}};
  c.stickyBoxRect = {{LayoutUnit(), LayoutUnit(50)}, {LayoutUnit(10), LayoutUnit(10)}};
  c.containingBlockRect = {{}, {LayoutUnit(100), LayoutUnit(200)}};
  c.top = LayoutUnit(5);
  EXPECT_EQ(c.computeOffset({0, 0}).top, LayoutUnit());       // below the limit: it stays
  EXPECT_EQ(c.computeOffset({0, 60}).top, LayoutUnit(15));    // 60 + 5 - 50
  EXPECT_EQ(c.computeOffset({0, 500}).top, LayoutUnit(140));  // not out of its containing block
  c.top.reset();
  c.bottom = LayoutUnit(5);
  EXPECT_EQ(c.computeOffset({0, 0}).top, LayoutUnit());
  c.stickyBoxRect.offset.top = LayoutUnit(150);
  EXPECT_EQ(c.computeOffset({0, 0}).top, LayoutUnit(-65));    // 100 - 5 - 160
  c.left = LayoutUnit(5);
  c.stickyBoxRect.offset.left = LayoutUnit(1);
  EXPECT_EQ(c.computeOffset({10, 0}).left, LayoutUnit(14));
}

TEST(GeometryMapper, BoxFlagsAndAncestors) {
  Page p("<div id=a style='margin:5px;border:3px solid;padding:4px;width:100px;height:100px'><div id=b style='height:10px'></div></div>");
  EXPECT_RECT(p.rect("a", kUseContentBox), 12, 12, 100, 100);
  EXPECT_RECT(p.rect("a", kUsePaddingBox), 8, 8, 108, 108);
  const gfx::DoubleQuad inA = mapLocalRectToAncestor(*p.el("b").layoutObject(), {{}, {LayoutUnit(1), LayoutUnit(1)}}, &p.box("a"), 0);
  EXPECT_RECT(inA.boundingBox(), 7, 7, 1, 1);
}

TEST(GeometryMapper, ChildFrameOffsetThroughTheOwner) {
  // A second document stands in for the frame; its owner comes from the lookup the browser layer installs.
  Page parent("<iframe id=f style='position:absolute;left:10px;top:20px;border:5px solid;padding:3px;width:100px;height:100px'></iframe>");
  Page child("<div id=c style='margin:7px;width:10px;height:10px'></div>");
  static dom::Element* owner;
  static const LayoutView* frameView;
  owner = &parent.el("f");
  frameView = child.view.get();
  setFrameOwnerLookup([](const LayoutView& v) { return &v == frameView ? owner : nullptr; });
  EXPECT_RECT(child.rect("c", kIncludeChildFrameOffset), 25, 35, 10, 10);  // 10 + 5 + 3 + 7, 20 + 5 + 3 + 7
  EXPECT_RECT(child.rect("c", kIncludeChildFrameOffset | kStopAtFrameRoot), 7, 7, 10, 10);
  setFrameOwnerLookup(nullptr);
  EXPECT_RECT(child.rect("c", kIncludeChildFrameOffset), 7, 7, 10, 10);
}

TEST(GeometryMapper, EmptyInlineBoxHasAPosition) {
  Page p("<div style='padding:5px'><a id=a name=x></a></div>");
  EXPECT_RECT(p.rect("a"), 5, 5, 0, 0);
}

// --- Anchor queries (CSS Anchor Positioning 1 §2) --------------------------------------------------------------------

TEST(AnchorQuery, PropagatesThroughTheTreeWithTheLastWinning) {
  Page p("<div id=w><div id=a style='anchor-name:--x;height:10px'></div><div id=b style='margin:5px;height:10px;anchor-name:--x,--y'></div></div>");
  const AnchorQuery* q = p.box("w").firstFragment()->anchorQuery();
  ASSERT_OR_RETURN(q);
  const AnchorReference* x = q->find(AtomicString("--x"));
  ASSERT_OR_RETURN(x);
  EXPECT_EQ(x->anchor, p.el("b").layoutObject());
  EXPECT_EQ(x->rect.y(), LayoutUnit(15));
  EXPECT_EQ(x->rect.x(), LayoutUnit(5));
  EXPECT_TRUE(q->find(AtomicString("--y")) != nullptr);
  EXPECT_EQ(q->find(AtomicString("--z")), nullptr);
}

TEST(AnchorQuery, AnchorScopeKeepsNamesIn) {
  Page p("<div id=w><div id=s style='anchor-scope:--x'><div id=a style='anchor-name:--x,--y;height:10px'></div></div></div>");
  const AnchorQuery* inner = p.box("s").firstFragment()->anchorQuery();
  ASSERT_OR_RETURN(inner);
  EXPECT_TRUE(inner->find(AtomicString("--x")) != nullptr);
  const AnchorQuery* outer = p.box("w").firstFragment()->anchorQuery();
  ASSERT_OR_RETURN(outer);
  EXPECT_EQ(outer->find(AtomicString("--x")), nullptr);
  EXPECT_TRUE(outer->find(AtomicString("--y")) != nullptr);
}

TEST(AnchorQuery, OutOfFlowAnchorsLeaveEarlierOnesBehind) {
  AnchorQuery q;
  const AtomicString name("--x");
  AnchorReference first;
  first.treeOrder = 1;
  AnchorReference second;
  second.treeOrder = 2;
  second.isOutOfFlow = true;
  AnchorReference third;
  third.treeOrder = 3;
  // Distinct objects stand in by pointer identity only.
  first.anchor = reinterpret_cast<const LayoutObject*>(0x10);
  second.anchor = reinterpret_cast<const LayoutObject*>(0x20);
  third.anchor = reinterpret_cast<const LayoutObject*>(0x30);
  q.set(name, first, nullptr);
  q.set(name, second, nullptr);
  EXPECT_EQ(q.find(name)->treeOrder, 2u);
  EXPECT_EQ(q.candidates(name)->size(), 2u);
  q.set(name, third, nullptr);
  EXPECT_EQ(q.candidates(name)->size(), 1u);
  EXPECT_EQ(q.find(name)->treeOrder, 3u);
}

// --- What the verifier found: all numbers below were read from Chrome 156 on the same markup ------------------------------

namespace {

constexpr const char* kFloat10 = "float:left;width:10px;height:10px";

std::string floatBox(const char* id) { return std::string("<div id=") + id + " style='" + kFloat10 + "'></div>"; }

gfx::DoubleRect bodyRect(Page& p) {
  return mapLocalQuadsToViewport(*p.doc->body()->layoutObject())[0].boundingBox();
}

gfx::DoubleRect markerRect(Page& p, const char* id) {
  const LayoutObject* marker = p.el(id).layoutObject()->firstChild();
  if (!marker || !marker->isListMarker()) return {};
  return mapLocalQuadsToViewport(*marker)[0].boundingBox();
}

}  // namespace

TEST(BlockFlowBfc, SelfCollapsingBoxIsPastTheMarginsThroughIt) {
  Page wrapper("<div style='height:10px'></div><div id=w><div id=e style='margin-top:20px'>" + floatBox("f") + "</div></div><div id=n style='height:10px'></div>");
  EXPECT_RECT(wrapper.rect("w"), 0, 30, 1280, 0);
  EXPECT_RECT(wrapper.rect("f"), 0, 30, 10, 10);
  EXPECT_RECT(wrapper.rect("n"), 0, 30, 1280, 10);
  EXPECT_RECT(bodyRect(wrapper), 0, 0, 1280, 40);
  Page endMargin("<div style='height:10px'></div><div id=w><div id=e style='margin:20px 0 50px'>" + floatBox("f") + "</div></div><div id=n style='height:10px'></div>");
  EXPECT_RECT(endMargin.rect("e"), 0, 60, 1280, 0);
  EXPECT_RECT(endMargin.rect("f"), 0, 60, 10, 10);
  EXPECT_RECT(endMargin.rect("n"), 0, 60, 1280, 10);
  // Its own end margin comes after it, also with floats inside.
  Page own("<div id=r style='overflow:hidden'><div id=e style='margin:5px 0 40px'><div id=f style='" + std::string(kFloat10) + ";margin-top:3px'></div></div><div id=n style='height:10px'></div></div>");
  EXPECT_RECT(own.rect("r"), 0, 0, 1280, 50);
  EXPECT_RECT(own.rect("e"), 0, 5, 1280, 0);
  EXPECT_RECT(own.rect("f"), 0, 8, 10, 10);
  EXPECT_RECT(own.rect("n"), 0, 40, 1280, 10);
  Page clearance("<div style='height:10px'></div><div id=f style='float:left;width:10px;height:40px'></div><div id=e style='clear:left;margin:5px 0 7px'>" + floatBox("g") + "</div><div id=n style='height:10px'></div>");
  EXPECT_RECT(clearance.rect("e"), 0, 50, 1280, 0);
  EXPECT_RECT(clearance.rect("g"), 0, 50, 10, 10);
  EXPECT_RECT(clearance.rect("n"), 0, 52, 1280, 10);
}

TEST(BlockFlowBfc, ABodyOfOnlyEmptyBlocksHasTheirMargins) {
  Page one("<div id=a style='margin:10px 0'><div id=b style='margin:20px 0'></div></div><div id=o style='position:absolute;width:10px;height:10px'></div>");
  EXPECT_RECT(bodyRect(one), 0, 20, 1280, 0);
  EXPECT_RECT(one.rect("b"), 0, 20, 1280, 0);
  EXPECT_RECT(one.rect("o"), 0, 20, 10, 10);
  Page two("<div id=a style='margin:10px 0'></div><div id=o style='position:absolute;width:10px;height:10px'></div><div id=b style='margin:20px 0'></div>" + floatBox("f"));
  EXPECT_RECT(bodyRect(two), 0, 20, 1280, 0);
  EXPECT_RECT(two.rect("o"), 0, 20, 10, 10);
  EXPECT_RECT(two.rect("f"), 0, 20, 10, 10);
  Page row("<div id=c><div id=r style='margin-top:20px'>" + floatBox("a") + floatBox("b") + "</div></div><div id=n style='height:5px'></div>");
  EXPECT_RECT(row.rect("a"), 0, 20, 10, 10);
  EXPECT_RECT(row.rect("b"), 10, 20, 10, 10);
  EXPECT_RECT(row.rect("n"), 0, 20, 1280, 5);
  Page paragraph("<style>body{margin:8px}</style><p id=p></p>" + floatBox("f"));
  EXPECT_RECT(paragraph.rect("f"), 8, 16, 10, 10);
  EXPECT_RECT(bodyRect(paragraph), 8, 16, 1264, 0);
}

TEST(BlockListMarkers, GoWithTheLineBesideEarlierFloats) {
  Page p("<div style='float:left;width:100px;height:100px'></div><ul><li id=a>beside<li id=b>second</ul><ol><li id=c>num</ol>");
  EXPECT_NEAR(markerRect(p, "a").x, 83, 0.02);
  EXPECT_NEAR(markerRect(p, "b").x, 83, 0.02);
  EXPECT_NEAR(markerRect(p, "c").x + markerRect(p, "c").width, 100, 0.02);
  // Down to where the float ends.
  Page below("<div style='float:right;width:100px;height:100px'></div><div style='float:left;width:50px;height:30px'></div><ul style='margin:0;padding-left:20px'><li id=a>one<li id=b>two<li id=c>three<li id=d><div>block</div><li id=e><p style='margin:0'>para</p></ul>");
  EXPECT_NEAR(markerRect(below, "a").x, 33, 0.02);
  EXPECT_NEAR(markerRect(below, "b").x, 33, 0.02);
  EXPECT_NEAR(markerRect(below, "c").x, 3, 0.02);
  EXPECT_NEAR(markerRect(below, "d").x, 3, 0.02);
  EXPECT_NEAR(markerRect(below, "e").x, 3, 0.02);
  // Mirrored in a right-to-left list.
  Page rtl("<div style='width:400px;height:100px'><div style='float:right;width:100px;height:60px'></div><ul dir=rtl style='margin:0;padding:0 30px 0 0'><li id=a>rtl<li id=b>two<li id=c>three<li id=d>four</ul></div>");
  EXPECT_NEAR(markerRect(rtl, "a").x, 310, 0.02);
  EXPECT_NEAR(markerRect(rtl, "c").x, 310, 0.02);
  EXPECT_NEAR(markerRect(rtl, "d").x, 380, 0.02);
  // Without a line to sit on, and with a block in front of the line.
  Page empty("<div style='width:400px;height:100px'><div style='float:left;width:100px;height:60px'></div><ul style='margin:0;padding:0'><li id=a></li><li id=b><div style='height:10px'></div>x</li></ul></div>");
  EXPECT_NEAR(markerRect(empty, "a").x, 83, 0.02);
  EXPECT_NEAR(markerRect(empty, "b").x, 83, 0.02);
  EXPECT_NEAR(markerRect(empty, "b").y, 30, 1.5);
  // Only as far as the float reaches past the content edge.
  Page past("<div style='width:400px;height:100px'><div style='float:left;width:100px;height:60px'></div><ul style='margin:0;padding-left:150px'><li id=a>past</li></ul></div>");
  EXPECT_NEAR(markerRect(past, "a").x, 133, 0.02);
  // A float as wide as all: the line goes below it, and so does the marker's place.
  Page wide("<div style='width:400px;height:100px'><div style='float:left;width:400px;height:60px'></div><ul style='margin:0;padding-left:20px'><li id=a>below</li></ul></div>");
  EXPECT_NEAR(markerRect(wide, "a").x, 3, 0.02);
  EXPECT_RECT(wide.rect("a"), 20, 0, 380, 80);
  // A float of its own does not count.
  Page own("<ul style='margin:0;padding-left:40px'><li id=a><div style='float:left;width:50px;height:50px'></div>own float</li></ul>");
  EXPECT_NEAR(markerRect(own, "a").x, 23, 0.02);
}

TEST(BlockListMarkers, ListStyleImageFailedAndValid) {
  // A failed image falls back to the symbol, a valid one has its natural size.
  Page p("<ul style='margin:0'><li id=a style='list-style-image:url(nonexistent.png);font:16px/18px Helvetica'>broken</li></ul>");
  EXPECT_RECT(p.rect("a"), 40, 0, 1240, 18);
}

TEST(BlockLineClamp, EndsWhereTheClampCameTo) {
  const std::string style = "<style>.c{display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:2;overflow:hidden;width:120px}</style>";
  // A block after the last line shown: no margins after it, and the block goes on where the flow has it.
  Page next(style + "<div class=c id=a><p id=a1 style='margin:0 0 5px'>one<br>two</p><p id=a2>second</p></div><div id=a3>after</div>");
  EXPECT_RECT(next.rect("a"), 0, 0, 120, 40);
  EXPECT_RECT(next.rect("a2"), 0, 56, 120, 20);
  EXPECT_RECT(next.rect("a3"), 0, 40, 1280, 20);
  EXPECT_TRUE(next.box("a2").firstFragment()->isHiddenForPaint());
  EXPECT_FALSE(next.box("a1").firstFragment()->isHiddenForPaint());
  EXPECT_EQ(next.box("a").scrollableArea()->scrollableOverflowRect().height(), LayoutUnit(92));
  Page padded(style + "<div class=c id=a><p id=a1 style='margin:0 0 5px;padding-bottom:7px'>one<br>two</p><p id=a2>second</p></div>");
  EXPECT_RECT(padded.rect("a"), 0, 0, 120, 47);
  EXPECT_RECT(padded.rect("a2"), 0, 63, 120, 20);
  // Nothing after the lines: nothing is clamped.
  Page exact(style + "<div class=c id=a><p id=a1 style='margin:0 0 5px'>one<br>two</p></div>");
  EXPECT_RECT(exact.rect("a"), 0, 0, 120, 45);
  // A line after them in the child is something after them.
  Page line(style + "<div class=c id=a><p id=a1 style='margin:0 0 5px'>one<br>two<br>three</p></div>");
  EXPECT_RECT(line.rect("a"), 0, 0, 120, 40);
  EXPECT_EQ(line.box("a").scrollableArea()->scrollableOverflowRect().height(), LayoutUnit(60));
  Page nested(style + "<div class=c id=a><div id=a0 style='margin-bottom:9px;padding-bottom:1px'><p id=a1 style='margin:0 0 5px'>one<br>two<br>three</p><p id=a2 style='margin:3px 0'>four<br>five</p></div><p id=a3>six<br>seven</p></div>");
  EXPECT_RECT(nested.rect("a"), 0, 0, 120, 41);
  EXPECT_RECT(nested.rect("a0"), 0, 0, 120, 41);
  EXPECT_RECT(nested.rect("a2"), 0, 45, 120, 20);
  EXPECT_RECT(nested.rect("a3"), 0, 57, 120, 20);
  // A block past the clamp has the size of its first line, the others in its overflow.
  Page hidden(style + "<div class=c id=a><div id=a1>one<br>two</div><div id=a2>hidden<br>lines<br>here</div><div id=a3>third</div></div>");
  EXPECT_RECT(hidden.rect("a"), 0, 0, 120, 40);
  EXPECT_RECT(hidden.rect("a2"), 0, 40, 120, 20);
  EXPECT_RECT(hidden.rect("a3"), 0, 60, 120, 20);
  EXPECT_EQ(hidden.box("a").scrollableArea()->scrollableOverflowRect().height(), LayoutUnit(100));
}

TEST(BlockTextBoxTrim, GoesInUntilSomethingStopsIt) {
  Page p("<style>.t{text-box:trim-both cap alphabetic}</style><div id=l class=t><div id=l1 style='padding-top:1px'>pad child</div></div><div id=m class=t><div id=m1 style='padding-bottom:1px'>pad child</div></div><div id=n class=t><div id=n1 style='border-top:1px solid'>pad child</div></div><div id=o class=t><div id=o1 style='display:flow-root'>flow child</div></div><div id=p class=t><div id=p1 style='overflow:hidden'>clip child</div></div><div id=s class=t><div id=s1 style='display:flex'>flex child</div></div><div id=x class=t><div id=x1></div><div id=x2>y</div></div><div id=z class=t><div id=z1 style='display:flow-root;padding-top:2px'>fr pad</div></div>");
  EXPECT_NEAR(p.rect("l").height, 16, 0.02);
  EXPECT_NEAR(p.rect("m").height, 17.484375, 0.02);
  EXPECT_NEAR(p.rect("n").height, 16, 0.02);
  EXPECT_NEAR(p.rect("o").height, 11.484375, 0.02);
  EXPECT_NEAR(p.rect("p").height, 11.484375, 0.02);
  EXPECT_NEAR(p.rect("s").height, 20, 0.02);
  EXPECT_NEAR(p.rect("x").height, 15, 0.02);
  EXPECT_NEAR(p.rect("z").height, 17, 0.02);
}

TEST(BlockTextBoxTrim, ScrollableOverflowHasTheUntrimmedLines) {
  Page p("<style>.t{text-box:trim-both cap alphabetic;overflow:hidden}</style><div id=a class=t>clip</div><div id=b class=t style='text-box-trim:trim-start'>clip<br>two</div><div id=c class=t style='padding:5px'>clip<br>two</div><div id=d class=t><div>clip</div></div>");
  const auto bottom = [&](const char* id) { return p.box(id).scrollableArea()->scrollableOverflowRect().bottom().round(); };
  EXPECT_EQ(bottom("a"), 20);
  EXPECT_EQ(bottom("b"), 40);
  EXPECT_EQ(bottom("c"), 46);
  EXPECT_EQ(bottom("d"), 16);  // with a block in between it is the trimmed one
}

TEST(BlockTextBoxTrim, VerticalLinesAndTheClampedLine) {
  Page p("<div id=a style='writing-mode:vertical-rl;height:60px;text-box:trim-both cap alphabetic'><span id=a1>vert</span></div><div id=b style='display:-webkit-box;-webkit-box-orient:vertical;-webkit-line-clamp:1;overflow:hidden;width:50px;text-box:trim-both cap alphabetic'>clamp<br>clamp</div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 11.484375, 60);
  EXPECT_NEAR(p.rect("a1").x, -4, 0.02);
  EXPECT_NEAR(p.rect("b").height, 11.484375, 0.02);
}

TEST(BlockOverflow, MarginBoxesOfFloatsAtomicInlinesAndWhatCollapsesThrough) {
  Page p("<style>.s{overflow:auto;width:100px;height:60px}.b{width:200px;height:200px}</style>"
         "<div id=a class=s><div class=b style='float:left;margin:10px'></div></div>"
         "<div id=b class=s style='padding:10px'><div class=b style='float:left;margin:10px'></div></div>"
         "<div id=c class=s><div class=b style='display:inline-block;margin:10px'></div></div>"
         "<div id=d class=s style='padding:10px'><div class=b style='display:inline-block;margin:10px'></div></div>"
         "<div id=e class=s style='white-space:nowrap'><span style='margin-right:300px'>x</span></div>"
         "<div id=j class=s><div><div class=b style='margin:10px'></div></div></div>"
         "<div id=k class=s><div><div><div class=b style='margin:10px 10px 30px'></div></div></div></div>"
         "<div id=n class=s style='padding:5px'><div><div class=b style='margin:10px'></div></div></div>"
         "<div id=o class=s><div style='margin-bottom:5px'><div class=b style='margin:10px'></div></div></div>"
         "<div id=q class=s><div style='overflow:hidden'><div class=b style='margin:10px'></div></div></div>"
         "<div id=t class=s><div class=b style='float:right;margin:10px'></div></div>"
         "<div id=u class=s><div class=b style='float:left;margin:10px'></div><div class=b style='float:left;margin:10px'></div></div>"
         "<div id=v class=s><div class=b style='float:left;margin:-10px'></div></div>"
         "<div id=w class=s><div class=b style='float:left;margin:10px;position:relative;left:50px;top:50px'></div></div>"
         "<div id=z class=s><div style='float:left;width:10px;height:10px;margin-bottom:300px'></div></div>"
         "<div id=aa class=s><div><div class=b style='float:left;margin:10px'></div></div></div>"
         "<div id=ah class=s style='white-space:nowrap'><span style='display:inline-block;width:300px;margin-right:50px'>x</span></div>");
  const auto expect = [&](const char* id, int width, int height) {
    const PhysicalRect o = p.box(id).scrollableArea()->scrollableOverflowRect();
    EXPECT_EQ(o.right().round(), width);
    EXPECT_EQ(o.bottom().round(), height);
  };
  expect("a", 220, 220);
  expect("b", 240, 240);
  expect("j", 210, 220);
  expect("k", 210, 240);
  expect("n", 215, 230);
  expect("o", 210, 220);
  expect("q", 100, 220);
  expect("t", 100, 220);
  expect("u", 220, 440);
  expect("v", 190, 190);
  expect("w", 260, 260);
  expect("z", 100, 310);
  expect("aa", 210, 210);
  // Lines end after the end margin of what is last on them. Their block sizes depend on the font's strut.
  EXPECT_EQ(p.box("c").scrollableArea()->scrollableOverflowRect().right().round(), 220);
  EXPECT_EQ(p.box("d").scrollableArea()->scrollableOverflowRect().right().round(), 240);
  EXPECT_EQ(p.box("ah").scrollableArea()->scrollableOverflowRect().right().round(), 350);
  EXPECT_GT(p.box("e").scrollableArea()->scrollableOverflowRect().right().round(), 300);
}

// CSS Overflow 3 §3.3: what the viewport takes, the box does not have (Document::ViewportDefiningElement).
TEST(BlockOverflow, BodyGivesItsOverflowToTheViewport) {
  const auto document = [](Page& p) { return p.view->documentRect(); };
  Page hiddenX("<style>html,body{height:100%}body{overflow-x:hidden}</style><div style='height:3000px;width:50px'>tall</div>");
  EXPECT_EQ(document(hiddenX).height, LayoutUnit(3000));
  Page autoBoth("<style>html,body{height:100%}body{overflow:auto}</style><div style='height:3000px;width:2000px'>tall</div>");
  EXPECT_EQ(document(autoBoth).width, LayoutUnit(2000));
  EXPECT_EQ(document(autoBoth).height, LayoutUnit(3000));
  Page hidden("<style>body{overflow:hidden}</style><div style='height:3000px;width:3000px'>tall</div>");
  EXPECT_EQ(document(hidden).width, LayoutUnit(3000));
  EXPECT_EQ(document(hidden).height, LayoutUnit(3000));
  Page clip("<style>body{overflow:clip;height:50px}</style><div style='height:3000px;width:3000px'>tall</div>");
  EXPECT_EQ(document(clip).width, LayoutUnit(3000));
  EXPECT_EQ(document(clip).height, LayoutUnit(3000));
  Page scroll("<style>body{overflow:scroll;height:100px;margin:5px}</style><div style='height:300px;width:2000px'>x</div>");
  EXPECT_EQ(document(scroll).width, LayoutUnit(2005));
  EXPECT_EQ(document(scroll).height, LayoutUnit(720));
  // It is no formatting context either: margins go through it.
  Page margins("<style>body{margin:8px;overflow:hidden}</style><div id=a style='margin-top:20px;height:3000px;width:50px'>x</div><div id=f style='float:left;width:10px;height:10px'></div>");
  EXPECT_RECT(bodyRect(margins), 8, 20, 1264, 3000);
  EXPECT_RECT(margins.rect("f"), 8, 3020, 10, 10);
  EXPECT_EQ(document(margins).height, LayoutUnit(3030));
  EXPECT_FALSE(margins.box("a").firstFragment()->isFormattingContextRoot());
  EXPECT_FALSE(static_cast<LayoutBox*>(margins.doc->body()->layoutObject())->firstFragment()->isFormattingContextRoot());
  // And the mapper does not clip what is in it.
  Page clipped("<style>html,body{height:100%}body{overflow:hidden}</style><div id=a style='height:3000px;width:50px'>x</div>");
  const std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(clipped.box("a"), kApplyClips);
  EXPECT_NEAR(quads[0].boundingBox().height, 3000, 0.02);
}

TEST(BlockOverflow, BodyKeepsItsOverflowWhenTheRootHasOneOrItHasContainment) {
  const auto document = [](Page& p) { return p.view->documentRect(); };
  Page root("<style>html{overflow:hidden}body{margin:8px;overflow:scroll;height:100px}</style><div id=a style='margin-top:20px;height:3000px;width:50px'>x</div>");
  EXPECT_EQ(document(root).height, LayoutUnit(720));
  EXPECT_RECT(root.rect("a"), 8, 28, 50, 3000);
  EXPECT_RECT(bodyRect(root), 8, 8, 1264, 100);
  Page contained("<style>body{overflow:hidden;contain:paint;height:100px}</style><div style='height:3000px;width:3000px'>x</div>");
  EXPECT_EQ(document(contained).width, LayoutUnit(1280));
  EXPECT_EQ(document(contained).height, LayoutUnit(720));
  // The root's own overflow is always the viewport's.
  Page clipRoot("<style>html{overflow:clip}html,body{height:100%}</style><div style='height:3000px;width:50px'>x</div>");
  EXPECT_EQ(document(clipRoot).height, LayoutUnit(3000));
}

TEST(BlockOverflow, BodyOfAQuirksModePageToo) {
  Page p("<style>body{margin:0;overflow:hidden}</style><div id=a style='margin-top:30px;height:3000px;width:3000px'>x</div>", true);
  EXPECT_RECT(p.rect("a"), 0, 30, 3000, 3000);
  EXPECT_EQ(p.view->documentRect().width, LayoutUnit(3000));
  EXPECT_EQ(p.view->documentRect().height, LayoutUnit(3030));
}

// CSS Motion Path 1, with a containing block of definite size; see the note in geometry_mapper.cpp for the others.
TEST(GeometryMapper, OffsetPathsFromChrome) {
  Page p("<style>div{width:100px;height:50px}</style><div></div>"
         "<div id=wrap style='width:400px;height:200px;margin:20px;border:5px solid;padding:7px;position:relative'>"
         "<div id=b style='margin:3px;offset-path:circle(50px);offset-distance:0%'></div>"
         "<div id=c style='position:absolute;left:30px;top:40px;offset-path:circle(50px);offset-distance:0%'></div>"
         "<div id=d style='offset-path:ray(90deg);offset-distance:50px'></div>"
         "<div id=e style='offset-path:inset(10px);offset-distance:25%'></div>"
         "<div id=f style='offset-path:ray(90deg);offset-position:auto;offset-distance:50px'></div>"
         "<div id=g style='offset-path:ray(90deg);offset-position:10px 20px;offset-distance:50px'></div>"
         "<div id=h style='offset-path:circle(50px);offset-position:10px 20px;offset-distance:0%'></div>"
         "<div id=i style='offset-path:circle(50px);offset-position:auto;offset-distance:0%'></div>"
         "<div id=j style=\"offset-path:path('M10 10 L110 10');offset-position:10px 20px;offset-distance:0%\"></div>"
         "<div id=k style=\"offset-path:path('M10 10 L110 10');offset-anchor:0 0;offset-distance:0%\"></div>"
         "<div id=l style=\"offset-path:path('M10 10 L110 10');offset-anchor:0 0;transform-origin:0 0;offset-distance:0%\"></div>"
         "<div id=m style=\"offset-path:path('M0 0 L100 100');offset-distance:0%\"></div>"
         "<div id=n style=\"offset-path:path('M0 0 Q 100 0 100 100');offset-distance:0%\"></div>"
         "<div id=o style=\"offset-path:path('M0 0 Q 100 0 100 100');offset-distance:100%\"></div>"
         "<div id=p style=\"offset-path:path('M0 0 C 0 100 100 100 100 0');offset-distance:50%\"></div>"
         "<div id=q style=\"offset-path:path('M0 0 L100 0 L100 100 Z');offset-distance:-10%\"></div>"
         "<div id=r style='offset-path:content-box;offset-distance:25%'></div>"
         "<div id=s style='offset-path:padding-box;offset-distance:25%'></div>"
         "<div id=t style='offset-path:circle(50px) content-box;offset-distance:0%'></div>"
         "<div id=u style='offset-path:xywh(10px 20px 50px 50px);offset-distance:25%'></div>"
         "<div id=v style='offset-path:polygon(0 0,100px 0,100px 100px);offset-distance:25%'></div>"
         "<div id=w style='offset-path:ellipse(50px 20px);offset-distance:0%'></div>"
         "<div id=x style='offset-path:ray(0deg contain);offset-distance:100%'></div>"
         "<div id=y style='offset-path:ray(45deg farthest-corner);offset-distance:100%'></div>"
         "<div id=z style='offset-path:ray(0deg sides);offset-rotate:reverse;offset-distance:10%'></div></div>");
  EXPECT_RECT(p.rect("b"), 257, 132, 50, 100);
  EXPECT_RECT(p.rect("c"), 257, 132, 50, 100);
  EXPECT_RECT(p.rect("d"), 232, 157, 100, 50);
  EXPECT_RECT(p.rect("e"), 284, 55, 100, 50);
  EXPECT_RECT(p.rect("f"), 32, 213, 100, 50);
  EXPECT_RECT(p.rect("g"), 30, 65, 100, 50);
  EXPECT_RECT(p.rect("h"), 55, 40, 50, 100);
  EXPECT_RECT(p.rect("i"), 57, 338, 50, 100);
  EXPECT_RECT(p.rect("j"), -8, 423, 100, 50);
  EXPECT_RECT(p.rect("k"), 42, 498, 100, 50);
  EXPECT_RECT(p.rect("l"), 42, 548, 100, 50);
  EXPECT_RECT(p.rect("m"), -21.03125, 534.96875, 106.0625, 106.0625);
  EXPECT_RECT(p.rect("n"), -18, 613, 100, 50);
  EXPECT_RECT(p.rect("o"), 107, 738, 50, 100);
  EXPECT_RECT(p.rect("p"), 32, 788, 100, 50);
  EXPECT_RECT(p.rect("q"), 3.109375, 759.109375, 106.0625, 106.0625);
  EXPECT_RECT(p.rect("r"), 282, 57, 100, 50);
  EXPECT_RECT(p.rect("s"), 289, 50, 100, 50);
  EXPECT_RECT(p.rect("t"), 257, 132, 50, 100);
  EXPECT_RECT(p.rect("u"), 30, 65, 100, 50);
  EXPECT_RECT(p.rect("v"), 55.359375, 45, 100, 50);
  EXPECT_RECT(p.rect("w"), 257, 132, 50, 100);
  EXPECT_RECT(p.rect("x"), 207, 70, 50, 100);
  EXPECT_RECT(p.rect("y"), 348.5, -40.578125, 106.0625, 106.0625);
  EXPECT_RECT(p.rect("z"), 207, 120.796875, 50, 100);
}

TEST(GeometryMapper, OffsetPathCountsInScrollableOverflow) {
  Page p("<style>div{width:100px;height:50px}</style><div id=s style='overflow:auto;width:200px;height:100px'><div style=\"offset-path:path('M0 0 L0 3000');offset-distance:100%\"></div></div><div id=t style='overflow:auto;width:200px;height:100px'><div style=\"margin-top:3000px;offset-path:path('M0 0 L0 -3000');offset-distance:100%\"></div></div>");
  EXPECT_EQ(p.box("s").scrollableArea()->scrollableOverflowRect().height(), LayoutUnit(3050));
  EXPECT_EQ(p.box("t").scrollableArea()->scrollableOverflowRect().height(), LayoutUnit(3050));
}

TEST(GeometryMapper, ThreeDRenderingContextsAddUp) {
  Page p("<div style='transform-style:preserve-3d;transform:rotateY(45deg);width:100px;height:40px'><div id=a style='transform:translateZ(30px);width:30px;height:30px'></div></div><div style='transform-style:preserve-3d;overflow:hidden;transform:rotateY(45deg);width:100px;height:40px'><div id=b style='transform:translateZ(30px);width:30px;height:30px'></div></div><div style='transform:rotateX(30deg);width:100px;height:40px'><div id=c style='transform:translateZ(30px);width:30px;height:30px'></div></div><div style='transform-style:preserve-3d;width:100px;height:40px'><div style='transform-style:preserve-3d;transform:rotateY(30deg);margin-left:10px;width:50px;height:40px'><div id=d style='transform:rotateY(30deg) translateZ(20px);width:30px;height:30px'></div></div></div>");
  EXPECT_RECT(p.rect("a"), 35.859375, 0, 21.21875, 30);
  EXPECT_RECT(p.rect("b"), 14.640625, 40, 21.21875, 30);  // a grouping property flattens it
  EXPECT_RECT(p.rect("c"), 0, 82.671875, 30, 25.984375);  // transform-style: flat
  EXPECT_RECT(p.rect("d"), 36.15625, 120, 15, 30);
}

// --- Incremental layout comes out as a fresh one ---------------------------------------------------------------------

TEST(BlockCaching, AnAbortedPassKeepsTheChangeForTheNextOne) {
  const std::string before = "<div id=a><div id=f style='float:left;width:50px;height:50px'></div><p id=b style='margin:10px 0'>text</p><div id=c>y</div></div>";
  Page p(before);
  p.setStyle("b", "margin:10px 0;height:80px");
  EXPECT_RECT(p.rect("a"), 0, 10, 1280, 110);
  EXPECT_RECT(p.rect("c"), 0, 100, 1280, 20);
  p.setStyle("f", "float:right;width:50px;height:50px");
  EXPECT_RECT(p.rect("f"), 1230, 10, 50, 50);
  EXPECT_RECT(p.rect("a"), 0, 10, 1280, 110);
}

TEST(BlockCaching, BecomingOutOfFlowIsAChangeToTheFlow) {
  Page p("<div id=a><div id=n style='height:30px'>nav</div><div id=c style='height:100px'></div></div><div id=e>after</div>");
  p.setStyle("n", "height:30px;position:absolute");
  EXPECT_RECT(p.rect("a"), 0, 0, 1280, 100);
  EXPECT_RECT(p.rect("c"), 0, 0, 1280, 100);
  EXPECT_RECT(p.rect("e"), 0, 100, 1280, 20);
  p.setStyle("n", "height:30px;position:static");
  EXPECT_RECT(p.rect("a"), 0, 0, 1280, 130);
  EXPECT_RECT(p.rect("c"), 0, 30, 1280, 100);
  p.setStyle("n", "height:30px;position:fixed;top:0");
  EXPECT_RECT(p.rect("a"), 0, 0, 1280, 100);
  EXPECT_RECT(p.rect("c"), 0, 0, 1280, 100);
  // Nested below a box that stays, and in a box that goes by its content.
  Page q("<div id=s style='float:left'><div id=w><div id=i style='width:200px;height:10px'></div></div></div>");
  EXPECT_RECT(q.rect("s"), 0, 0, 200, 10);
  q.setStyle("i", "width:200px;height:10px;position:absolute");
  EXPECT_RECT(q.rect("s"), 0, 0, 0, 0);
}

TEST(BlockCaching, ABoxThatAppearsOutOfFlowGetsItsStaticPosition) {
  Page p("<div id=c><div style='height:40px'></div><div id=o style='display:none;position:absolute;width:5px;height:5px'></div><div id=n style='height:10px'></div></div>");
  p.setStyle("o", "position:absolute;width:5px;height:5px");
  EXPECT_RECT(p.rect("o"), 0, 40, 5, 5);
  EXPECT_RECT(p.rect("n"), 0, 40, 1280, 10);
}

TEST(BlockCaching, SimplifiedLayoutKeepsWhatItDoesNotChange) {
  // What it passed on to a containing block further up moves with the box later.
  Page moved("<div id=a style='height:10px'></div><div id=f style='float:left;width:50px'><div style='height:5px'></div><div id=o style='position:absolute;width:5px;height:5px'></div></div>");
  moved.setStyle("o", "position:absolute;width:7px;height:5px");
  EXPECT_RECT(moved.rect("o"), 0, 15, 7, 5);
  moved.setStyle("a", "height:30px");
  EXPECT_RECT(moved.rect("o"), 0, 35, 7, 5);
  // Another containing block than the last time.
  Page below("<div id=r style='position:relative;left:3px'><div id=o style='position:fixed;left:5px;top:0;width:5px;height:5px'></div><div style='height:5px'></div></div>");
  below.setStyle("o", "position:absolute;left:5px;top:0;width:5px;height:5px");
  EXPECT_RECT(below.rect("o"), 8, 0, 5, 5);
  // What comes out of a box that was laid out again is newer than what the last result had.
  Page fixedInside("<div id=a style='position:absolute;width:100px'><div style='height:5px'></div><div id=o style='position:fixed;width:5px;height:5px'></div></div>");
  fixedInside.setStyle("a", "position:absolute;width:100px;padding:4px");
  EXPECT_RECT(fixedInside.rect("o"), 4, 9, 5, 5);
  // Not a matter for a parent that is a line.
  Page atomic("<div style='height:7px'></div><span id=s style='display:inline-block;width:20px;height:5px'><div id=o style='position:absolute;top:1px;width:5px;height:5px'></div></span>");
  atomic.setStyle("o", "position:absolute;top:2px;width:9px;height:5px");
  EXPECT_RECT(atomic.rect("o"), 0, 2, 9, 5);
  // The static position is the one in the parent, whatever a containing block further up made of it.
  Page margins("<div id=p style='margin-top:10px'>text<div id=o style='position:absolute;width:5px;height:5px'></div></div>");
  const gfx::DoubleRect before = margins.rect("o");
  margins.setStyle("o", "position:absolute;width:6px;height:5px");
  EXPECT_RECT(margins.rect("o"), before.x, before.y, 6, 5);
}

namespace {

// A small tree of boxes in the styles that matter to the caching paths: floats, margins that collapse, new formatting
// contexts, boxes in and out of flow, and text.
struct IncrementalCase {
  static constexpr int kNodes = 9;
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

std::string randomStyle(Random& r) {
  static const char* const kPosition[] = {"", "", "", "", "position:relative;left:3px", "position:absolute;left:5px", "position:absolute", "position:absolute;top:7px;width:30px", "position:fixed;top:4px", "display:none"};
  static const char* const kFloat[] = {"", "", "", "float:left;width:40px;height:20px", "float:right;width:60px", "float:left"};
  static const char* const kClear[] = {"", "", "", "clear:left", "clear:both"};
  static const char* const kMargin[] = {"", "", "margin:10px 0", "margin-top:20px", "margin-bottom:15px", "margin:-5px 0 8px", "margin-left:10px"};
  static const char* const kSize[] = {"", "", "", "height:30px", "height:80px", "width:50%", "width:200px", "min-height:25px", "height:0"};
  static const char* const kBox[] = {"", "", "", "", "padding:4px", "border-top:2px solid", "overflow:hidden", "display:flow-root", "display:inline-block", "padding-bottom:1px"};
  return std::string(r.pick(kPosition)) + ";" + r.pick(kFloat) + ";" + r.pick(kClear) + ";" + r.pick(kMargin) + ";" + r.pick(kSize) + ";" + r.pick(kBox);
}

}  // namespace

// An aborted pass over a box that was clean left a child with the intermediate result, and nothing told the next pass.
TEST(BlockCaching, AbortedPassOverACleanBoxIsDoneAgain) {
  Page p("<div id=n1 style='width:60px'><div id=n3><div id=n4 style='float:right;width:60px;height:10px'></div>"
         "<div id=n6 style='margin-top:20px'>text</div></div></div>");
  EXPECT_RECT(p.rect("n6"), 0, 20, 60, 30);
  p.view->setViewportSize({LayoutUnit(500), LayoutUnit(720)});
  p.view->layout();
  EXPECT_RECT(p.rect("n6"), 0, 20, 60, 30);
  EXPECT_RECT(p.rect("n1"), 0, 20, 60, 30);
}

TEST(BlockCaching, IncrementalEqualsFresh) {
  const char* const fromEnvironment = std::getenv("BLOCK_INCREMENTAL_SEEDS");
  const int seeds = fromEnvironment ? std::atoi(fromEnvironment) : 150;
  static const char* const kTexts[] = {"", "", "text", "two words"};
  static const char* const kNewTexts[] = {"x", "text", "several words that take more than one line in a narrow box"};
  static const int kWidths[] = {1280, 500, 800, 90};
  for (int seed = 1; seed <= seeds; ++seed) {
    Random r{static_cast<uint32_t>(seed) * 2654435761u + 1};
    IncrementalCase c;
    for (int i = 0; i < IncrementalCase::kNodes; ++i) {
      c.parents[i] = i == 0 ? -1 : r.below(i + 1) - 1;
      c.styles[i] = randomStyle(r);
      c.texts[i] = r.pick(kTexts);
    }
    Page incremental(c.markup());
    int width = 1280;
    for (int step = 0; step < 3; ++step) {
      const int node = r.below(IncrementalCase::kNodes);
      const std::string id = "n" + std::to_string(node);
      const int change = r.below(4);
      dom::Node* first = incremental.el(id.c_str()).firstChild();
      if (change == 0) {
        width = kWidths[r.below(4)];
        incremental.view->setViewportSize({LayoutUnit(width), LayoutUnit(720)});
        incremental.relayout();
      } else if (change == 1 && first && first->isTextNode()) {
        // A node of the case with text has it as its first child.
        c.texts[node] = r.pick(kNewTexts);
        static_cast<dom::Text*>(first)->setData(String(StringView(widen(c.texts[node]))));
        incremental.relayout();
      } else {
        c.styles[node] = randomStyle(r);
        incremental.setStyle(id.c_str(), c.styles[node].c_str());
      }
      Page fresh(c.markup(), false, width);
      for (int i = 0; i < IncrementalCase::kNodes; ++i) {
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

// --- Hostile input -----------------------------------------------------------------------------------------------------

TEST(BlockHostile, DeepNestingWithFloatsAndClearance) {
  std::string body;
  for (int i = 0; i < 400; ++i) body += "<div style='margin:1px 0'><div style='float:left;width:1px;height:1px'></div><div style='clear:both;margin:-1px'></div>";
  Page p(body);
  EXPECT_GT(p.view->documentRect().height, LayoutUnit());
}

TEST(BlockHostile, DeepestTreeOfFormattingContexts) {
  Page p("<div id=top></div>");
  dom::Element* parent = &p.el("top");
  ExceptionState es;
  for (int i = 0; i < 2000; ++i) {
    RefPtr<dom::Element> e = p.doc->createElement(AtomicString("div"), es);
    e->setAttribute(AtomicString("style"), String(i % 2 ? "overflow:hidden;margin:1px" : "float:left;padding:1px"), es);
    parent->appendChild(*e, es);
    parent = e.get();
  }
  p.relayout();
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(BlockHostile, AbortsAlwaysEndInAResult) {
  // Floats at every level, each new formatting context not fitting beside them, margins everywhere.
  std::string body = "<div style='width:100px'>";
  for (int i = 0; i < 60; ++i)
    body += "<div style='margin-top:" + std::to_string(i % 7) + "px'><div style='float:left;width:60px;height:5px'></div><div style='overflow:hidden;width:60px;height:1px;margin-top:" + std::to_string(i % 5) + "px'></div><div style='clear:left;margin:-3px 0'></div>";
  Page p(body);
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(BlockHostile, ManyFloats) {
  std::string body = "<div id=w style='width:100px'>";
  for (int i = 0; i < 3000; ++i) body += "<div style='float:left;width:" + std::to_string(i % 7) + "px;height:" + std::to_string(i % 5) + "px'></div>";
  body += "</div>";
  Page p(body);
  EXPECT_GT(p.rect("w").width, 0);
}

TEST(BlockHostile, ExtremeLengths) {
  Page p("<div id=a style='width:99999999999px;height:99999999999px;margin:-99999999999px'></div><div id=b style='float:left;width:calc(1e30px);height:1e30px;margin:1e30px'></div><div id=c style='padding:1e30px;border:1e30px solid'>x</div><div id=d style='aspect-ratio:1/1e30;width:1e30px'></div><div id=e style='aspect-ratio:1e30/1;height:1e30px'></div><div style='float:left;shape-outside:circle(1e30px);shape-margin:1e30px;width:10px;height:10px'></div>text");
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(BlockHostile, HugePolygonShape) {
  std::string points;
  for (int i = 0; i < 2000; ++i) points += std::string(i ? "," : "") + std::to_string(i % 100) + "px " + std::to_string(i % 37) + "px";
  Page p("<div style='float:left;width:100px;height:100px;shape-margin:3px;shape-outside:polygon(" + points + ")'></div>text text text text");
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(BlockHostile, ListItemsWithStrangeMarkers) {
  Page p("<li style='list-style-image:url(data:x)'></li><li style='float:left'></li><li style='display:inline-block'></li><li style='list-style:none'></li><li style='font-size:0'>x</li><li style='writing-mode:vertical-rl'>x</li><ol style='writing-mode:vertical-lr'><li>y</li><li><div>z</div></li></ol>");
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

TEST(BlockHostile, InvalidationAfterRemoval) {
  Page p("<div id=a style='float:left;width:10px;height:10px'></div><div id=b>text</div><div id=c style='position:absolute'></div>");
  p.el("a").remove();
  p.relayout();
  EXPECT_RECT(p.rect("b"), 0, 0, 1280, 20);
}
