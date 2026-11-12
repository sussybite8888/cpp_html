// Tests of CSSOM View geometry, scroll areas, resolved values and the layout JSON writer (WORKPLAN.md
// layout-cssom-view-json). Expected numbers marked "Chrome" were read from Chrome 156 with
// tests/probes/layout-cssom-view-json/geometry.js on the same markup.
#include <cmath>
#include <string>
#include <vector>

#include "base/json.h"
#include "css/om/css_style_declaration.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/range.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/cssom_view.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_json.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed/computed_style_declaration.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

constexpr const char* kPrelude =
    "<!doctype html><html><meta charset=utf-8><style>html,body{margin:0}body{font:16px/20px Helvetica}</style><body>";

std::u16string widen(const std::string& s) { return std::u16string(s.begin(), s.end()); }

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;
  explicit Page(const std::string& body, bool quirks = false, int width = 300, int height = 200) {
    html::registerHTMLElements();
    const std::string markup = quirks ? "<html><meta charset=utf-8><style>html,body{margin:0}</style><body>" + body
                                      : kPrelude + body;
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
  void setStyle(const char* id, const char* value) {
    ExceptionState es;
    el(id).setAttribute(AtomicString("style"), String(value), es);
    engine->recalcStyle();
    view->treeBuilder().update(*doc, engine->takeRecalcChanges());
    view->layout();
  }
  std::string css(const char* id, const char* property, const char* pseudo = "") {
    RefPtr<css::CSSStyleDeclaration> d = style::getComputedStyle(el(id), String(pseudo));
    return d->getPropertyValue(String(property)).toUtf8();
  }
};

std::vector<double> rect(RefPtr<dom::DOMRect> r) { return {r->x(), r->y(), r->width(), r->height()}; }

#define EXPECT_RECT(actual, X, Y, W, H)                         \
  do {                                                          \
    const std::vector<double> r_ = (actual);                    \
    EXPECT_NEAR(r_[0], static_cast<double>(X), 0.02);           \
    EXPECT_NEAR(r_[1], static_cast<double>(Y), 0.02);           \
    EXPECT_NEAR(r_[2], static_cast<double>(W), 0.02);           \
    EXPECT_NEAR(r_[3], static_cast<double>(H), 0.02);           \
  } while (false)

}  // namespace

// --- rects ------------------------------------------------------------------------------------------------------------

TEST(CssomView, BoundingRectOfBlocksAndHiddenBoxes) {
  Page p("<div id=a style='margin:10px 20px;width:100px;height:50px'></div><div id=n style='display:none'></div>"
         "<div id=c style='display:contents'><span id=k>x</span></div>");
  EXPECT_RECT(rect(getBoundingClientRect(p.el("a"))), 20, 10, 100, 50);
  EXPECT_EQ(getClientRects(p.el("a"))->length(), 1u);
  EXPECT_RECT(rect(getBoundingClientRect(p.el("n"))), 0, 0, 0, 0);
  EXPECT_EQ(getClientRects(p.el("n"))->length(), 0u);
  EXPECT_EQ(getClientRects(p.el("c"))->length(), 0u);  // display: contents has no box
}

TEST(CssomView, BoundingRectSkipsEmptyRects) {
  // gfx::RectF::Union as Blink uses it: an empty rect never extends a non-empty one (Chrome: the span of a <br> line).
  Page p("<div style='width:60px;font:20px/20px monospace'><span id=s>aaa <br> bbb</span></div>");
  RefPtr<dom::DOMRectList> rects = getClientRects(p.el("s"));
  ASSERT_GE(rects->length(), 2u);
  RefPtr<dom::DOMRect> b = getBoundingClientRect(p.el("s"));
  double top = 1e9, bottom = -1e9;
  for (unsigned i = 0; i < rects->length(); ++i) {
    if (rects->item(i)->width() <= 0 || rects->item(i)->height() <= 0) continue;
    top = std::min(top, rects->item(i)->top());
    bottom = std::max(bottom, rects->item(i)->bottom());
  }
  EXPECT_NEAR(b->top(), top, 0.01);
  EXPECT_NEAR(b->bottom(), bottom, 0.01);
}

TEST(CssomView, TransformsAndScrollAreApplied) {
  Page p("<div id=s style='width:100px;height:100px;overflow:auto'><div style='height:30px'></div>"
         "<div id=a style='height:20px;width:40px;transform:translate(5px,7px)'></div><div style='height:500px'></div></div>");
  EXPECT_RECT(rect(getBoundingClientRect(p.el("a"))), 5, 37, 40, 20);
  setScrollTop(p.el("s"), 10);
  EXPECT_RECT(rect(getBoundingClientRect(p.el("a"))), 5, 27, 40, 20);
}

TEST(CssomView, RangeRects) {
  Page p("<div id=d style='width:300px;font:20px/20px monospace'><span id=a>hello</span> <b id=b "
         "style='display:inline-block;width:40px;height:20px'></b></div>");
  RefPtr<dom::Range> range = dom::Range::create(*p.doc);
  ExceptionState es;
  range->selectNode(*p.el("b").parentNode()->firstChild(), es);  // the first span
  RefPtr<dom::DOMRectList> list = rangeGetClientRects(*range);
  ASSERT_GE(list->length(), 1u);
  EXPECT_RECT(rect(rangeGetBoundingClientRect(*range)), list->item(0)->x(), list->item(0)->y(), list->item(0)->width(),
              list->item(0)->height());
  // A range over part of a text node: one rect of the width of the selected characters.
  dom::Node* text = p.el("a").firstChild();
  range->setStart(*text, 1, es);
  range->setEnd(*text, 3, es);
  RefPtr<dom::DOMRectList> part = rangeGetClientRects(*range);
  ASSERT_EQ(part->length(), 1u);
  range->setStart(*text, 0, es);
  range->setEnd(*text, 1, es);
  const double one = rangeGetBoundingClientRect(*range)->width();
  EXPECT_NEAR(part->item(0)->width(), 2 * one, 0.1);
  // A collapsed range in text has one rect without width.
  range->setStart(*text, 2, es);
  range->setEnd(*text, 2, es);
  EXPECT_EQ(rangeGetClientRects(*range)->length(), 1u);
  EXPECT_EQ(rangeGetBoundingClientRect(*range)->width(), 0.0);
}

// --- offsets and sizes ------------------------------------------------------------------------------------------------

TEST(CssomView, OffsetAndClientSizesRoundLikeChrome) {
  // Chrome: offset [8, 13, 116, 51], client [2, 2, 112, 47] for this box (115.6875 and 111.6875 px wide).
  Page p("<div id=a style='margin:3.3px 4.7px;width:100.5px;height:40.25px;padding:3.4px 5.6px;border:2px solid'></div>"
         "<div id=t style='width:0.3px;height:0.3px'></div>");
  dom::Element& a = p.el("a");
  EXPECT_EQ(offsetWidth(a), 116.0);
  EXPECT_EQ(offsetHeight(a), 51.0);
  EXPECT_EQ(clientWidth(a), 112.0);
  EXPECT_EQ(clientHeight(a), 47.0);
  EXPECT_EQ(clientLeft(a), 2.0);
  EXPECT_EQ(clientTop(a), 2.0);
  EXPECT_EQ(offsetLeft(a), 5.0);
  EXPECT_EQ(offsetTop(a), 3.0);
  EXPECT_EQ(offsetWidth(p.el("t")), 0.0);
}

TEST(CssomView, OffsetParent) {
  Page p("<div id=a style='position:relative;margin:20px 0 0 30px;border:4px solid;padding:7px'>"
         "<div id=b style='margin:5px 0 0 6px;height:10px'></div></div>"
         "<table id=t><tr><td id=td><div id=in></div><div id=pos style='position:absolute'></div></td></tr></table>"
         "<div id=f style='position:fixed'></div>");
  EXPECT_EQ(offsetParent(p.el("b")), &p.el("a"));
  EXPECT_EQ(offsetLeft(p.el("b")), 13.0);  // from the padding edge of the offsetParent
  EXPECT_EQ(offsetTop(p.el("b")), 12.0);
  EXPECT_EQ(offsetParent(p.el("a")), p.doc->body());
  EXPECT_EQ(offsetParent(p.el("in")), &p.el("td"));    // td is an offsetParent of its static descendants
  EXPECT_EQ(offsetParent(p.el("pos")), p.doc->body());  // ...but not of positioned ones
  EXPECT_EQ(offsetParent(p.el("f")), nullptr);
  EXPECT_EQ(offsetParent(*p.doc->body()), nullptr);
  EXPECT_EQ(offsetParent(*p.doc->documentElement()), nullptr);
}

TEST(CssomView, ScrollSizes) {
  Page p("<div id=a style='width:100px;height:50px;padding:10px;border:5px solid;overflow:auto'>"
         "<div style='width:300px;height:200px'></div></div>"
         "<div id=b style='width:100px;height:50px;padding:10px;border:5px solid'><div style='width:300px;height:200px'></div></div>"
         "<span id=s>x</span><div id=n style='display:none'></div>");
  EXPECT_EQ(scrollWidth(p.el("a")), 320.0);  // start padding + content + end padding
  EXPECT_EQ(scrollHeight(p.el("a")), 220.0);
  EXPECT_EQ(scrollWidth(p.el("b")), 310.0);  // no end padding without a scroll container
  EXPECT_EQ(scrollHeight(p.el("b")), 210.0);
  EXPECT_EQ(scrollWidth(p.el("s")), 0.0);
  EXPECT_EQ(scrollWidth(p.el("n")), 0.0);
}

TEST(CssomView, ViewportAndScrollingElement) {
  Page p("<div style='width:700px;height:900px'></div>");
  EXPECT_EQ(scrollingElement(*p.doc), p.doc->documentElement());
  EXPECT_EQ(clientWidth(*p.doc->documentElement()), 300.0);
  EXPECT_EQ(clientHeight(*p.doc->documentElement()), 200.0);
  EXPECT_EQ(scrollWidth(*p.doc->documentElement()), 700.0);
  EXPECT_EQ(scrollHeight(*p.doc->documentElement()), 900.0);
  setScrollTop(*p.doc->documentElement(), 100000);
  EXPECT_EQ(scrollTop(*p.doc->documentElement()), 700.0);
  EXPECT_EQ(p.view->viewportScroller().scrollOffset().y, 700.0f);
}

TEST(CssomView, QuirksModeBodyIsTheScrollingElement) {
  Page p("<div style='width:600px;height:900px'></div>", true);
  ASSERT_TRUE(p.doc->inQuirksMode());
  EXPECT_EQ(scrollingElement(*p.doc), p.doc->body());
  setScrollTop(*p.doc->body(), 120);
  EXPECT_EQ(p.view->viewportScroller().scrollOffset().y, 120.0f);
  EXPECT_EQ(scrollTop(*p.doc->body()), 120.0);
  EXPECT_EQ(scrollTop(*p.doc->documentElement()), 0.0);
  EXPECT_EQ(clientWidth(*p.doc->body()), 300.0);
  EXPECT_EQ(scrollHeight(*p.doc->body()), 900.0);
}

// --- scrolling --------------------------------------------------------------------------------------------------------

TEST(CssomView, ScrollOffsetsClampAndSnap) {
  Page p("<div id=s style='width:100px;height:100px;overflow:scroll'><div style='width:400px;height:500px'></div></div>");
  dom::Element& s = p.el("s");
  setScrollTop(s, 10.5);
  setScrollLeft(s, 7.25);
  EXPECT_EQ(scrollTop(s), 11.0);  // Chrome snaps to whole pixels
  EXPECT_EQ(scrollLeft(s), 7.0);
  setScrollTop(s, 100000);
  EXPECT_EQ(scrollTop(s), 400.0);
  setScrollLeft(s, -50);
  EXPECT_EQ(scrollLeft(s), 0.0);
  ScrollToOptions o;
  o.left = std::nan("");
  o.top = 20;
  scrollTo(s, o);  // non-finite coordinates are 0
  EXPECT_EQ(scrollLeft(s), 0.0);
  EXPECT_EQ(scrollTop(s), 20.0);
  ScrollToOptions by;
  by.top = 5;
  scrollBy(s, by);
  EXPECT_EQ(scrollTop(s), 25.0);
  ScrollableArea* area = scrollingAreaFor(s);
  ASSERT_TRUE(area != nullptr);
  EXPECT_EQ(area->minimumScrollOffset().x, 0.0f);
  EXPECT_EQ(area->maximumScrollOffset().x, 300.0f);
}

TEST(CssomView, RtlAndVerticalScrollersUseNegativeOffsets) {
  Page p("<div id=r dir=rtl style='width:100px;height:60px;overflow:scroll'><div style='width:300px;height:30px'></div></div>"
         "<div id=v style='writing-mode:vertical-rl;width:100px;height:60px;overflow:scroll'><div style='width:300px;height:30px'></div></div>");
  dom::Element& r = p.el("r");
  EXPECT_EQ(scrollLeft(r), 0.0);
  setScrollLeft(r, -50);
  EXPECT_EQ(scrollLeft(r), -50.0);
  setScrollLeft(r, 80);
  EXPECT_EQ(scrollLeft(r), 0.0);
  setScrollLeft(r, -100000);
  EXPECT_EQ(scrollLeft(r), -200.0);  // Chrome: -(scrollWidth - clientWidth)
  dom::Element& v = p.el("v");
  setScrollLeft(v, -120);
  EXPECT_EQ(scrollLeft(v), -120.0);
  EXPECT_EQ(scrollWidth(v), 300.0);
}

TEST(CssomView, ScrollIntoViewPlan) {
  Page p("<div id=outer style='width:200px;height:150px;overflow:auto'><div style='height:100px'></div>"
         "<div id=inner style='width:150px;height:80px;overflow:auto'><div style='height:300px'></div>"
         "<div id=t style='height:20px;width:20px'></div><div style='height:300px'></div></div><div style='height:600px'></div></div>");
  ScrollIntoViewOptions o;
  o.block = ScrollIntoViewOptions::Align::Start;
  std::vector<ScrollIntoViewStep> steps = planScrollIntoView(p.el("t"), o);
  ASSERT_GE(steps.size(), 2u);
  EXPECT_EQ(steps[0].area, scrollingAreaFor(p.el("inner")));
  EXPECT_EQ(steps[0].offset.y, 300.0f);
  EXPECT_EQ(steps[1].area, scrollingAreaFor(p.el("outer")));
  EXPECT_EQ(steps[1].offset.y, 100.0f);
  EXPECT_EQ(scrollTop(p.el("inner")), 0.0);  // planning leaves the areas where they were
  scrollIntoView(p.el("t"), o);
  EXPECT_EQ(scrollTop(p.el("inner")), 300.0);
  o.container = ScrollIntoViewOptions::Container::Nearest;
  scrollTo(p.el("outer"), ScrollToOptions{0.0, 0.0});
  scrollIntoView(p.el("t"), o);
  EXPECT_EQ(scrollTop(p.el("outer")), 0.0);
}

TEST(CssomView, ScrollIntoViewHonoursMarginAndPadding) {
  Page p("<div id=s style='width:200px;height:100px;overflow:auto;scroll-padding-top:12px'><div style='height:300px'></div>"
         "<div id=t style='height:20px;scroll-margin-bottom:5px'></div><div style='height:300px'></div></div>");
  ScrollIntoViewOptions o;
  o.block = ScrollIntoViewOptions::Align::Start;
  scrollIntoView(p.el("t"), o);
  EXPECT_EQ(scrollTop(p.el("s")), 288.0);
  o.block = ScrollIntoViewOptions::Align::End;
  scrollIntoView(p.el("t"), o);
  EXPECT_EQ(scrollTop(p.el("s")), 225.0);
}

// --- visibility and quads ---------------------------------------------------------------------------------------------

TEST(CssomView, CheckVisibility) {
  Page p("<div id=a></div><div id=n style='display:none'><div id=nc></div></div><div id=v style='visibility:hidden'></div>"
         "<div id=o style='opacity:0'><div id=oc></div></div><div id=h style='content-visibility:hidden;height:20px'><div id=hc></div></div>");
  CheckVisibilityOptions none, opacity, vis;
  opacity.checkOpacity = true;
  vis.checkVisibilityCSS = true;
  EXPECT_TRUE(checkVisibility(p.el("a"), none));
  EXPECT_FALSE(checkVisibility(p.el("n"), none));
  EXPECT_FALSE(checkVisibility(p.el("nc"), none));
  EXPECT_TRUE(checkVisibility(p.el("v"), none));
  EXPECT_FALSE(checkVisibility(p.el("v"), vis));
  EXPECT_TRUE(checkVisibility(p.el("o"), none));
  EXPECT_FALSE(checkVisibility(p.el("oc"), opacity));
  EXPECT_TRUE(checkVisibility(p.el("h"), none));
  EXPECT_FALSE(checkVisibility(p.el("hc"), none));  // skipped contents
}

TEST(CssomView, BoxQuads) {
  Page p("<div id=a style='margin:10px;padding:5px;border:2px solid;width:100px;height:40px'></div>");
  BoxQuadOptions o;
  o.box = BoxQuadOptions::Box::Content;
  std::vector<RefPtr<dom::DOMQuad>> q = getBoxQuads(p.el("a"), o);
  ASSERT_EQ(q.size(), 1u);
  EXPECT_NEAR(q[0]->p1().x(), 17, 0.01);
  EXPECT_NEAR(q[0]->p3().x(), 117, 0.01);
  o.box = BoxQuadOptions::Box::Margin;
  q = getBoxQuads(p.el("a"), o);
  EXPECT_NEAR(q[0]->p1().x(), 0, 0.01);
  EXPECT_NEAR(q[0]->p3().y(), 10 + 40 + 10 + 4 + 10, 0.01);
}

// --- resolved values --------------------------------------------------------------------------------------------------

TEST(CssomView, ResolvedSizesMarginsAndPaddings) {
  Page p("<div style='width:200px'><div id=a style='margin:10% auto;width:100px;height:5px;padding:5%'></div>"
         "<div id=b style='margin-left:auto;width:50px;height:5px'></div></div>"
         "<div id=c style='box-sizing:border-box;width:100px;height:40px;padding:10px;border:2px solid'></div>"
         "<div id=n style='display:none;width:30px'></div><span id=s>x</span>");
  EXPECT_STREQ(p.css("a", "margin-top"), "20px");  // 10% of the containing block width
  EXPECT_STREQ(p.css("a", "margin-left"), "40px");  // (200 - 100 - 20) / 2
  EXPECT_STREQ(p.css("a", "margin-right"), "40px");
  EXPECT_STREQ(p.css("a", "padding-top"), "10px");
  EXPECT_STREQ(p.css("a", "width"), "100px");
  EXPECT_STREQ(p.css("b", "margin-left"), "150px");
  EXPECT_STREQ(p.css("c", "width"), "100px");  // border-box sizing reports the border box
  EXPECT_STREQ(p.css("c", "height"), "40px");
  EXPECT_STREQ(p.css("n", "width"), "30px");   // no box: the computed value
  EXPECT_STREQ(p.css("s", "width"), "auto");   // an inline box is not a box for this purpose
}

TEST(CssomView, ResolvedInsets) {
  Page p("<div style='position:relative;width:200px;height:100px;padding:10px'>"
         "<div id=a style='position:absolute;left:20px;top:10%;width:30px;height:20px'></div>"
         "<div id=b style='position:absolute;width:30px;height:20px;margin:3px'></div>"
         "<div id=r style='position:relative;left:11px;top:auto;bottom:4px'></div>"
         "<div id=s style='position:static;left:5px;top:auto'></div></div>");
  EXPECT_STREQ(p.css("a", "left"), "20px");
  EXPECT_STREQ(p.css("a", "top"), "12px");  // 10% of the padding box height
  EXPECT_STREQ(p.css("b", "left"), "10px");  // auto: the used offset, margin excluded
  EXPECT_STREQ(p.css("b", "right"), "174px");
  EXPECT_STREQ(p.css("r", "right"), "-11px");
  EXPECT_STREQ(p.css("r", "top"), "-4px");
  EXPECT_STREQ(p.css("s", "top"), "auto");
  EXPECT_STREQ(p.css("s", "left"), "5px");
}

TEST(CssomView, ResolvedTransformsAndGrid) {
  Page p("<div id=a style='width:100px;height:40px;transform:translate(10px,20px) scale(2)'></div>"
         "<div id=b style='width:100px;height:40px;transform:translate(50%,25%)'></div>"
         "<div id=f style='width:100px;height:40px;transform:rotateY(180deg)'></div>"
         "<div id=g style='display:grid;grid-template-columns:50px 1fr 2fr;grid-template-rows:20px auto;width:305px;gap:5px'>"
         "<div style='grid-column:1/3'></div><div style='height:30px'></div></div>");
  EXPECT_STREQ(p.css("a", "transform"), "matrix(2, 0, 0, 2, 10, 20)");
  EXPECT_STREQ(p.css("b", "transform"), "matrix(1, 0, 0, 1, 50, 10)");
  EXPECT_STREQ(p.css("f", "transform"), "matrix3d(-1, 0, 0, 0, 0, 1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1)");
  EXPECT_STREQ(p.css("a", "transform-origin"), "50px 20px");
  EXPECT_STREQ(p.css("g", "grid-template-columns"), "50px 81.6562px 163.344px");
}

// --- layout JSON ------------------------------------------------------------------------------------------------------

namespace {
JsonValue dump(Page& p, bool shadow = false) {
  LayoutJsonPageInfo info;
  info.viewportWidth = 300;
  info.viewportHeight = 200;
  LayoutJsonOptions options;
  options.includeShadow = shadow;
  return dumpLayoutJson(*p.doc, *p.view, info, options);
}
const JsonValue* nodeWithPath(const JsonValue& root, const std::string& path) {
  for (const JsonValue& n : root["nodes"].asArray())
    if (n["path"].asString() == path) return &n;
  return nullptr;
}
}  // namespace

TEST(LayoutJson, TextFragmentsFollowTheTextBoxesOfWhiteSpace) {
  // Chrome (text/ws-02): the collapsed white space splits one nowrap line into text boxes with their DOM offsets.
  Page p("<div id=d style='white-space:nowrap;width:200px'>  leading   spaces and more</div>");
  JsonValue root = dump(p);
  const JsonValue* d = nodeWithPath(root, "/html[1]/body[1]/div[1]");
  ASSERT_TRUE(d != nullptr);
  const JsonValue& frags = (*d)["text"][0]["fragments"];
  ASSERT_GE(frags.size(), 2u);
  EXPECT_EQ(frags[0][4].asInt(), 2);  // leading white space is skipped: the first box starts at "leading"
  EXPECT_EQ(frags[0][5].asInt(), 10);  // a box covers the single space that remains after its word
  EXPECT_GT(frags[1][4].asInt(), frags[0][5].asInt());
}

TEST(LayoutJson, FirstLetterBoxesBelongToTheTextNode) {
  Page p("<style>p::first-letter{font-size:32px}</style><p id=p>Hello world</p>");
  JsonValue root = dump(p);
  const JsonValue* n = nodeWithPath(root, "/html[1]/body[1]/p[1]");
  ASSERT_TRUE(n != nullptr);
  const JsonValue& frags = (*n)["text"][0]["fragments"];
  ASSERT_EQ(frags.size(), 2u);
  EXPECT_EQ(frags[0][4].asInt(), 0);  // the first letter, then the rest
  EXPECT_EQ(frags[0][5].asInt(), 1);
  EXPECT_EQ(frags[1][4].asInt(), 1);
  const JsonValue& pseudo = (*n)["pseudo"][0];
  EXPECT_STREQ(pseudo["type"].asString(), "::first-letter");
  EXPECT_EQ(pseudo["text"].size(), 0u);
  EXPECT_EQ(pseudo["box"][2].asNumber(), frags[0][2].asNumber());  // its box is the letter's box
}

TEST(LayoutJson, PseudoBoxIsTheLastTextRect) {
  // The reference (DOMSnapshot) gives a pseudo the bounds of its last text object, and zeros when it has none.
  Page p("<style>#a::before{content:'ab';} #a::after{content:'';display:block;height:10px}</style><p id=a>x</p>");
  JsonValue root = dump(p);
  const JsonValue* n = nodeWithPath(root, "/html[1]/body[1]/p[1]");
  ASSERT_TRUE(n != nullptr);
  const JsonValue& pseudo = (*n)["pseudo"];
  ASSERT_EQ(pseudo.size(), 2u);
  EXPECT_STREQ(pseudo[0]["type"].asString(), "::before");
  EXPECT_EQ(pseudo[0]["box"][2].asNumber(), pseudo[0]["text"][pseudo[0]["text"].size() - 1][2].asNumber());
  EXPECT_STREQ(pseudo[1]["type"].asString(), "::after");
  EXPECT_EQ(pseudo[1]["box"][2].asNumber(), 0.0);
  EXPECT_EQ(pseudo[1]["text"].size(), 0u);
}

TEST(LayoutJson, ScrollEntriesOnlyForScrollContainerBoxes) {
  Page p("<div id=a style='width:100px;height:50px;overflow:hidden'><div style='height:200px'></div></div>"
         "<table><tbody id=tb style='overflow:hidden'><tr><td>x</td></tr></tbody></table><span id=s style='overflow:hidden'>y</span>");
  JsonValue root = dump(p);
  const JsonValue* a = nodeWithPath(root, "/html[1]/body[1]/div[1]");
  ASSERT_TRUE(a != nullptr);
  EXPECT_EQ((*a)["scroll"].size(), 6u);
  EXPECT_EQ((*a)["scroll"][3].asInt(), 200);
  EXPECT_TRUE(!nodeWithPath(root, "/html[1]/body[1]/table[1]/tbody[1]")->has("scroll"));  // row groups are not containers
  EXPECT_TRUE(!nodeWithPath(root, "/html[1]/body[1]/span[1]")->has("scroll"));            // nor inline boxes
}

TEST(LayoutJson, NodeListMatchesTheElementTree) {
  Page p("<div id=a><span>t</span><b>u</b></div><p></p>");
  JsonValue root = dump(p);
  std::vector<std::string> paths;
  for (const JsonValue& n : root["nodes"].asArray()) paths.push_back(n["path"].asString());
  const std::vector<std::string> expected{"/html[1]", "/html[1]/head[1]", "/html[1]/head[1]/meta[1]", "/html[1]/head[1]/style[1]",
                                          "/html[1]/body[1]", "/html[1]/body[1]/div[1]", "/html[1]/body[1]/div[1]/span[1]",
                                          "/html[1]/body[1]/div[1]/b[1]", "/html[1]/body[1]/p[1]"};
  EXPECT_EQ(paths, expected);
  const std::string text = serializeLayoutJson(root);
  EXPECT_TRUE(text.find("\"nodes\":[\n") != std::string::npos);  // one node per line
}

// --- innerText through the layout-aware provider ----------------------------------------------------------------------

TEST(CssomView, InnerTextFollowsComputedStyle) {
  // Chrome: "abc", "MIXED CASE", "a\nb" (probes/html-elements-core/innertext.js, t5, t11, t18).
  Page p("<div id=a>a<span style='visibility:hidden'>invisible</span>b<span style='display:none'>x</span>c</div>"
         "<div id=b style='text-transform:uppercase'>mixed Case</div><div id=c><div style='display:flex'><span>a</span><span>b</span></div></div>"
         "<div id=d>one<p>two</p><p>three</p>four</div><div id=e style='white-space:pre'>  x\n y  </div>"
         "<table id=t><tr><td>a</td><td>b</td></tr><tr><td>c</td><td>d</td></tr></table>");
  auto text = [&](const char* id) { return static_cast<html::HTMLElement&>(p.el(id)).innerText().toUtf8(); };
  EXPECT_EQ(text("a"), "abc");
  EXPECT_EQ(text("b"), "MIXED CASE");
  EXPECT_EQ(text("c"), "a\nb");
  EXPECT_EQ(text("d"), "one\n\ntwo\n\nthree\n\nfour");
  EXPECT_EQ(text("e"), "  x\n y  ");
  EXPECT_EQ(text("t"), "a\tb\nc\td");
}
