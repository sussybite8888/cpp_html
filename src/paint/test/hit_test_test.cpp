// Unit tests for hit testing (docs/design/paint.md §7): reverse paint order over the PaintLayer tree and property trees,
// pointer-events, visibility and inert, clips and border radii, transforms (including 3D planes), scroll offsets, clip-path,
// image maps, frames, the elementFromPoint family and its retargeting, and caret positions.
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

#include "dom/document.h"
#include "dom/element.h"
#include "dom/geometry/caret_position.h"
#include "dom/range.h"
#include "dom/shadow_root.h"
#include "dom/character_data.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/frame_owner.h"
#include "html/parser/html_parser.h"
#include "layout/layout_object.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/foreign_paint.h"
#include "paint/hit_test/hit_space.h"
#include "paint/hit_test/hit_test.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::paint;
using style::ComputedStyleBuilder;
using style::Length;

namespace {

// A laid-out page: `css` and `body` go into a document whose margins are zero, viewport 200x200 unless told otherwise.
struct HitPage {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  explicit HitPage(const std::string& css, const std::string& body, int width = 200, int height = 200, const std::string& head = "") {
    html::registerHTMLElements();
    std::string markup = "<!doctype html><html><head><style>html,body{margin:0}body{font:16px monospace}" + css + "</style>" + head +
                         "</head><body>" + body + "</body></html>";
    std::u16string wide(markup.begin(), markup.end());
    doc = html::parseHTMLString(wide.c_str(), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<layout::LayoutView>(*doc, *engine);
    view->setViewportSize({gfx::LayoutUnit(width), gfx::LayoutUnit(height)});
    layout();
  }
  ~HitPage() {
    html::setFrameOwnerHost(*doc, nullptr);
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  void layout() {
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  dom::Element* el(const char* id) { return doc->getElementById(AtomicString(id)); }
  layout::LayoutBox& box(const char* id) { return static_cast<layout::LayoutBox&>(*el(id)->layoutObject()); }
  dom::Element* hit(double x, double y, uint32_t flags = HitTestRequest::ReadOnly) {
    HitTestResult r;
    hitTest(*view, {gfx::LayoutUnit(x), gfx::LayoutUnit(y)}, HitTestRequest{flags}, r);
    return r.innerElement;
  }
  HitTestResult full(double x, double y, uint32_t flags = HitTestRequest::ReadOnly) {
    HitTestResult r;
    hitTest(*view, {gfx::LayoutUnit(x), gfx::LayoutUnit(y)}, HitTestRequest{flags}, r);
    return r;
  }
  dom::Element* from(double x, double y) { return elementFromPoint(*doc, x, y); }
  dom::Element* root() { return doc->documentElement(); }
};

}  // namespace

// --- the order of things ------------------------------------------------------------------------------------------------

TEST(PaintHitTest, DeepestBoxAndPositionedOrder) {
  HitPage p("#outer{height:50px}#inner{width:20px;height:20px}#abs{position:absolute;left:10px;top:10px;width:5px;height:5px}",
            "<div id=outer><div id=inner></div></div><div id=abs></div>");
  EXPECT_EQ(p.hit(15, 5), p.el("inner"));
  EXPECT_EQ(p.hit(12, 12), p.el("abs"));      // positioned content is above normal flow
  EXPECT_EQ(p.hit(40, 30), p.el("outer"));
  EXPECT_EQ(p.from(40, 30), p.el("outer"));
  EXPECT_EQ(p.from(50, 90), p.root());        // nothing but the canvas: the root element
  EXPECT_EQ(p.from(-1, 5), nullptr);          // outside the viewport
  EXPECT_EQ(p.from(5, 200), nullptr);
  EXPECT_EQ(p.from(std::nan(""), 5), nullptr);
  std::vector<dom::Element*> all = elementsFromPoint(*p.doc, 12, 12);
  ASSERT_EQ(all.size(), 5u);
  EXPECT_EQ(all[0], p.el("abs"));
  EXPECT_EQ(all[1], p.el("inner"));
  EXPECT_EQ(all[2], p.el("outer"));
  EXPECT_EQ(all[3], p.doc->body());
  EXPECT_EQ(all[4], p.root());
}

// Appendix E: a float is above the block backgrounds of what follows it, and inline content above both.
TEST(PaintHitTest, FloatsAndInlineContentAreAboveBlockBackgrounds) {
  HitPage p("#f{float:left;width:30px;height:30px}#b{height:30px;background:#0f0}#a{height:20px}#c{height:20px;margin-top:-20px;background:#00f}",
            "<div id=f></div><div id=b></div>"
            "<div id=a><span id=sp>abcdef</span></div><div id=c></div>");
  EXPECT_EQ(p.hit(10, 10), p.el("f"));       // the float, not the later block under it
  EXPECT_EQ(p.hit(100, 10), p.el("b"));
  EXPECT_EQ(p.hit(1, 35), p.el("sp"));       // the text of #a, not #c's background that follows it in tree order
  EXPECT_EQ(p.hit(150, 35), p.el("c"));
}

TEST(PaintHitTest, ZIndexOrderAndStackingContexts) {
  HitPage p("div{position:absolute;width:40px;height:40px;left:0;top:0}#p{z-index:0;background:#f00}#n{z-index:-1;background:#0f0}"
            "#z1{z-index:1;left:100px}#z2{z-index:2;left:110px}#z3{z-index:1;left:120px}",
            "<div id=p><div id=n></div></div><div id=z2></div><div id=z1></div><div id=z3></div>");
  EXPECT_EQ(p.hit(10, 10), p.el("n"));        // a negative z-index child of a stacking context is above its background
  EXPECT_EQ(p.hit(115, 10), p.el("z2"));      // z-index 2 over 1 whatever the tree order
  EXPECT_EQ(p.hit(105, 10), p.el("z1"));
  EXPECT_EQ(p.hit(155, 10), p.el("z3"));
}

TEST(PaintHitTest, TableGapsHitTheTableAndCellsHitThemselves) {
  HitPage p("table{border-spacing:10px}td{width:20px;height:20px;padding:0}", "<table id=t><tr id=r><td id=a></td><td id=b></td></tr></table>");
  EXPECT_EQ(p.hit(20, 20), p.el("a"));
  EXPECT_EQ(p.hit(35, 20), p.el("t"));        // between the cells: the row is not hit, the table is
  EXPECT_EQ(p.hit(55, 20), p.el("b"));
}

// --- what can be hit ------------------------------------------------------------------------------------------------------

TEST(PaintHitTest, PointerEventsVisibilityAndInert) {
  HitPage p("div{position:absolute;left:0;top:0;width:60px;height:60px}#under{background:#ccc}#none{pointer-events:none}"
            "#kid{pointer-events:auto;left:30px;top:30px;width:20px;height:20px}"
            "#hid{visibility:hidden;left:80px}#hkid{visibility:visible;left:10px;top:10px;width:10px;height:10px}",
            "<div id=under></div><div id=none><div id=kid></div></div><div id=hid><div id=hkid></div></div>"
            "<div id=behind style='left:120px;width:60px;height:60px'></div><div id=in inert style='left:120px;width:30px;height:30px'></div>");
  EXPECT_EQ(p.hit(10, 10), p.el("under"));    // pointer-events: none lets the point through
  EXPECT_EQ(p.hit(35, 35), p.el("kid"));      // a child can opt back in
  EXPECT_EQ(p.hit(10, 10, HitTestRequest::ReadOnly | HitTestRequest::IgnorePointerEventsNone), p.el("none"));
  EXPECT_EQ(p.from(85, 5), p.root());         // visibility: hidden is not hit ...
  EXPECT_EQ(p.hit(95, 15), p.el("hkid"));     // ... but a visible descendant is
  EXPECT_EQ(p.hit(125, 5), p.el("behind"));   // an inert element is not hit either
  EXPECT_EQ(p.hit(125, 5, HitTestRequest::ReadOnly | HitTestRequest::IgnorePointerEventsNone), p.el("in"));
}

TEST(PaintHitTest, ContentVisibilityHiddenSkipsTheContents) {
  HitPage p("#c{content-visibility:hidden;width:50px;height:50px;contain-intrinsic-size:50px}#k{width:20px;height:20px}",
            "<div id=c><div id=k></div></div>");
  EXPECT_EQ(p.hit(5, 5), p.el("c"));
}

TEST(PaintHitTest, OverflowClipsAndTheContainingBlockChain) {
  HitPage p("#wrap{position:relative;width:100px;height:100px}#clip{overflow:hidden;width:20px;height:20px}"
            "#in{width:60px;height:60px}#esc{position:absolute;left:0;top:0;width:80px;height:10px;margin-top:30px}"
            "#round{overflow:hidden;border-radius:20px;width:40px;height:40px;margin-top:30px}#rk{width:40px;height:40px}",
            "<div id=wrap><div id=clip><div id=in></div><div id=esc></div></div><div id=round><div id=rk></div></div></div>");
  EXPECT_EQ(p.hit(10, 10), p.el("in"));
  EXPECT_EQ(p.from(30, 15), p.el("wrap"));    // the part of #in outside the clip is not there
  EXPECT_EQ(p.hit(50, 35), p.el("esc"));      // an absolutely positioned child of #wrap is not clipped by #clip
  // The rounded clip also cuts the child's corner (CSS Backgrounds 3 §5.2: overflow clips along the padding edge's curve).
  EXPECT_EQ(p.hit(20, 70), p.el("rk"));
  EXPECT_EQ(p.from(1, 51), p.el("wrap"));
}

TEST(PaintHitTest, BorderRadiusMakesTheCornersMiss) {
  HitPage p("#r{width:40px;height:40px;border-radius:20px;background:#00f}#e{width:60px;height:20px;border-radius:50%/100%;background:red}",
            "<div id=r></div><div id=e></div>");
  EXPECT_EQ(p.hit(20, 20), p.el("r"));
  EXPECT_NE(p.hit(1, 1), p.el("r"));          // the corner is outside the curve
  EXPECT_EQ(p.hit(30, 50), p.el("e"));
  EXPECT_NE(p.hit(1, 41), p.el("e"));
}

TEST(PaintHitTest, ClipPathCutsWhatIsHit) {
  HitPage p("#c{width:60px;height:60px;clip-path:circle(20px at 30px 30px);background:red}", "<div id=c></div>");
  EXPECT_EQ(p.hit(30, 30), p.el("c"));
  EXPECT_NE(p.hit(2, 2), p.el("c"));
  EXPECT_NE(p.hit(58, 58), p.el("c"));
}

TEST(PaintHitTest, ZeroSizedAndOutOfViewportNeverHit) {
  HitPage p("#z{width:0;height:30px;background:red}#w{width:30px;height:0}", "<div id=z></div><div id=w></div>");
  EXPECT_NE(p.hit(0, 5), p.el("z"));
  EXPECT_NE(p.hit(5, 30), p.el("w"));
}

// --- transforms and scrolling -----------------------------------------------------------------------------------------

TEST(PaintHitTest, TransformsMapThePointBack) {
  HitPage p("div{position:absolute;left:0;top:0;width:40px;height:20px;background:red}#t{transform:translate(100px,50px)}"
            "#r{left:20px;top:100px;transform:rotate(90deg)}#s{left:100px;top:100px;transform:scale(0)}"
            "#k{left:150px;top:100px;transform:scale(2);transform-origin:0 0}",
            "<div id=t></div><div id=r></div><div id=s></div><div id=k></div>");
  EXPECT_EQ(p.hit(120, 60), p.el("t"));
  EXPECT_NE(p.hit(20, 10), p.el("t"));        // where it would be without the transform
  // 40x20 rotated 90 degrees about its centre (40, 110): it now covers x 30..50, y 90..130.
  EXPECT_EQ(p.hit(40, 125), p.el("r"));
  EXPECT_NE(p.hit(25, 105), p.el("r"));
  EXPECT_NE(p.hit(110, 110), p.el("s"));      // a singular transform hides its content
  EXPECT_EQ(p.hit(190, 130), p.el("k"));      // scaled box: 80x40 from (150, 100)
}

TEST(PaintHitTest, PerspectivePlanesAndBackfaces) {
  HitPage p("#scene{perspective:400px;width:200px;height:200px}div.f{position:absolute;left:20px;top:20px;width:100px;height:100px}"
            "#flat{transform:rotateY(60deg);background:red}#gone{left:130px;transform:rotateY(180deg);backface-visibility:hidden;width:60px}"
            "#edge{top:150px;transform:rotateY(90deg)}",
            "<div id=scene><div class=f id=flat></div><div class=f id=gone></div><div class=f id=edge></div></div>");
  EXPECT_EQ(p.hit(70, 70), p.el("flat"));
  EXPECT_NE(p.hit(160, 70), p.el("gone"));    // its back is hidden
  p.hit(70, 200 - 1);                          // an edge-on plane has no area to hit, and must not fault
}

TEST(PaintHitTest, ThreeDimensionalContextsHitTheNearestPlane) {
  HitPage p("#scene{perspective:600px;transform-style:preserve-3d;width:200px;height:200px}"
            ".f{position:absolute;left:0;top:0;width:100px;height:100px}"
            "#far{background:red;transform:translateZ(-100px)}#near{background:blue;transform:translateZ(100px)}",
            "<div id=scene><div id=near class=f></div><div id=far class=f></div></div>");
  // #near is earlier in the tree but nearer to the viewer; #far is later and farther.
  EXPECT_EQ(p.hit(50, 50), p.el("near"));
  std::vector<dom::Element*> list = elementsFromPoint(*p.doc, 50, 50);
  ASSERT_GE(list.size(), 3u);
  EXPECT_EQ(list[0], p.el("near"));
  EXPECT_EQ(list[1], p.el("scene"));       // the context's own box lies between the planes
  EXPECT_EQ(list[2], p.el("far"));
}

TEST(PaintHitTest, ScrollOffsetsMoveTheContent) {
  HitPage p("#s{overflow:scroll;width:50px;height:50px}.i{width:50px;height:50px}", "<div id=s><div id=a class=i></div><div id=b class=i></div><div id=c class=i></div></div>");
  EXPECT_EQ(p.hit(10, 10), p.el("a"));
  EXPECT_EQ(p.from(10, 60), p.root());
  p.box("s").scrollableArea()->setScrollOffset(gfx::Point(0, 60), layout::ScrollType::Programmatic);
  EXPECT_EQ(p.hit(10, 10), p.el("b"));        // 60 px down: the middle of #b is under the top edge
  EXPECT_EQ(p.hit(10, 45), p.el("c"));
}

TEST(PaintHitTest, ViewportScrollAndFixedPosition) {
  HitPage p("#tall{height:1000px}#fx{position:fixed;left:0;top:0;width:20px;height:20px}", "<div id=tall></div><div id=fx></div>");
  p.view->viewportScroller().setScrollOffset(gfx::Point(0, 300), layout::ScrollType::Programmatic);
  EXPECT_EQ(p.hit(100, 100), p.el("tall"));
  EXPECT_EQ(p.hit(5, 5), p.el("fx"));         // fixed content stays in the viewport
}

// --- text and caret positions ------------------------------------------------------------------------------------------

TEST(PaintHitTest, TextHitsAnswerTheirElementAndOffsets) {
  HitPage p("#t{width:150px}", "<p id=t style='margin:0'>abcdef <b id=b>ghi</b></p>");
  HitTestResult r = p.full(2, 4, HitTestRequest::ReadOnly | HitTestRequest::TextOffsets);
  EXPECT_EQ(r.innerElement, p.el("t"));
  ASSERT_TRUE(r.textPosition.has_value());
  EXPECT_EQ(r.textPosition->first, p.el("t")->firstChild());
  EXPECT_EQ(r.textPosition->second, 0u);
  // Far to the right of the text on the same line: the nearest position, the end of the line.
  RefPtr<dom::CaretPosition> end = caretPositionFromPoint(*p.doc, 140, 4);
  ASSERT_TRUE(end != nullptr);
  EXPECT_EQ(&end->offsetNode(), p.el("b")->firstChild());
  EXPECT_EQ(end->offset(), 3u);
  RefPtr<dom::CaretPosition> start = caretPositionFromPoint(*p.doc, 0, 4);
  ASSERT_TRUE(start != nullptr);
  EXPECT_EQ(&start->offsetNode(), p.el("t")->firstChild());
  EXPECT_EQ(start->offset(), 0u);
}

TEST(PaintHitTest, CaretOffsetFollowsTheNearestCharacterBoundary) {
  HitPage p("#t{margin:0;width:400px}", "<p id=t>0123456789</p>");
  // Monospace: every character has the same advance, so the offsets change at the half-advance points.
  HitTestResult first = p.full(0.5, 4, HitTestRequest::ReadOnly | HitTestRequest::TextOffsets);
  HitTestResult third = p.full(1, 4, HitTestRequest::ReadOnly | HitTestRequest::TextOffsets);
  ASSERT_TRUE(first.textPosition && third.textPosition);
  const double advance = [&] {
    for (double x = 1; x < 20; x += 0.01) {
      HitTestResult r = p.full(x, 4, HitTestRequest::ReadOnly | HitTestRequest::TextOffsets);
      if (r.textPosition && r.textPosition->second == 1) return x * 2;   // the switch to offset 1 is half an advance in
    }
    return 0.0;
  }();
  ASSERT_GT(advance, 4.0);
  for (unsigned k = 0; k < 8; ++k) {
    HitTestResult r = p.full(advance * (k + 0.4), 4, HitTestRequest::ReadOnly | HitTestRequest::TextOffsets);
    ASSERT_TRUE(r.textPosition.has_value());
    EXPECT_EQ(r.textPosition->second, k) << "at " << k;
    r = p.full(advance * (k + 0.6), 4, HitTestRequest::ReadOnly | HitTestRequest::TextOffsets);
    EXPECT_EQ(r.textPosition->second, k + 1) << "at " << k;
  }
  RefPtr<dom::Range> range = caretRangeFromPoint(*p.doc, advance * 3.4, 4);
  ASSERT_TRUE(range != nullptr);
  EXPECT_TRUE(range->collapsed());
  EXPECT_EQ(range->startOffset(), 3u);
}

TEST(PaintHitTest, TheNearestPositionIsFoundOffTheText) {
  HitPage p("#t{margin:0;width:100px;height:100px}#e{width:50px;height:30px}", "<div id=t>one two three</div><div id=e></div>");
  dom::Node* text = p.el("t")->firstChild();
  // Below the last line of the block, whatever the x: the end of that line (Chrome); above the first one it would be the start.
  RefPtr<dom::CaretPosition> below = caretPositionFromPoint(*p.doc, 10, 90);
  ASSERT_TRUE(below != nullptr);
  EXPECT_EQ(&below->offsetNode(), text);
  EXPECT_EQ(below->offset(), 13u);
  RefPtr<dom::CaretPosition> empty = caretPositionFromPoint(*p.doc, 10, 120);   // inside the empty #e
  ASSERT_TRUE(empty != nullptr);
  EXPECT_EQ(&empty->offsetNode(), p.el("e"));
  EXPECT_EQ(empty->offset(), 0u);
  EXPECT_TRUE(caretPositionFromPoint(*p.doc, -5, 0) == nullptr);
}

TEST(PaintHitTest, TheCanvasAndTheLinesOfTheDocumentGiveTheStartOrTheEnd) {
  HitPage p("#a{position:absolute;left:100px;top:50px;width:60px}#b{position:absolute;left:100px;top:120px;width:200px}",
            "<div id=a>aaa bbb ccc</div><div id=b>second</div>");
  // Nothing is under the point, which is above the whole page: the root's nearest content is entered.
  RefPtr<dom::CaretPosition> top = caretPositionFromPoint(*p.doc, 10, 5);
  ASSERT_TRUE(top != nullptr);
  EXPECT_EQ(&top->offsetNode(), p.doc->body());
  EXPECT_EQ(top->offset(), 0u);
  // Above the first line of #a (inside its box, as it has padding): its start whatever x is; below the last line: its end.
  HitPage q("#a{margin:0;padding:20px 0;width:60px;font:16px monospace}", "<div id=a>aaa bbb ccc</div>");
  dom::Node* text = q.el("a")->firstChild();
  for (double x : {1.0, 30.0, 59.0}) {
    RefPtr<dom::CaretPosition> above = caretPositionFromPoint(*q.doc, x, 5);
    ASSERT_TRUE(above != nullptr);
    EXPECT_EQ(&above->offsetNode(), text);
    EXPECT_EQ(above->offset(), 0u) << x;
    RefPtr<dom::CaretPosition> beneath = caretPositionFromPoint(*q.doc, x, 20 + 3 * 20 + 15);
    ASSERT_TRUE(beneath != nullptr);
    EXPECT_EQ(&beneath->offsetNode(), text);
    EXPECT_EQ(beneath->offset(), 11u) << x;
  }
}

TEST(PaintHitTest, RightToLeftLinesStartOnTheRight) {
  HitPage p("#a{direction:rtl;margin:0;width:200px;font:16px monospace}", "<div id=a>abc</div>");
  dom::Node* text = p.el("a")->firstChild();
  // The text sits at the right edge; a point to its left is beyond the end of the line.
  RefPtr<dom::CaretPosition> left = caretPositionFromPoint(*p.doc, 2, 5);
  ASSERT_TRUE(left != nullptr);
  EXPECT_EQ(&left->offsetNode(), text);
  EXPECT_EQ(left->offset(), 3u);
}

TEST(PaintHitTest, TablesAndControlsAreNotEnteredFromOutside) {
  HitPage p("table{margin:0;border-spacing:0}td{padding:0;width:40px;height:20px}#sel{display:block;width:100px;height:20px}",
            "<table id=t><tr><td>cell</td></tr></table><select id=sel><option>x</option></select>");
  RefPtr<dom::CaretPosition> before = caretPositionFromPoint(*p.doc, 100, 10);   // to the right of the table: after it
  ASSERT_TRUE(before != nullptr);
  EXPECT_EQ(&before->offsetNode(), p.doc->body());
  EXPECT_EQ(before->offset(), 1u);
  RefPtr<dom::CaretPosition> control = caretPositionFromPoint(*p.doc, 150, 30);   // beyond the select: before it
  ASSERT_TRUE(control != nullptr);
  EXPECT_EQ(&control->offsetNode(), p.doc->body());
  EXPECT_EQ(control->offset(), 1u);
}

TEST(PaintHitTest, ACaretAtTheStartOfAnInlineElementsTextIsInsideItsOwnTextNode) {
  // Measured in Chrome: <p>before <b>bold</b> after</p>, just inside the first glyph of "bold": #text(bold)@0, not the end of "before ".
  HitPage p("p{margin:0}", "<p id=p>before <b id=b>bold</b> after</p>");
  dom::Node* bold = p.el("b")->firstChild();
  ASSERT_TRUE(bold != nullptr);
  RefPtr<dom::CaretPosition> c;
  for (double x = 20; x < 200 && !c; x += 1) {
    RefPtr<dom::CaretPosition> at = caretPositionFromPoint(*p.doc, x, 8);
    if (at && &at->offsetNode() == bold) c = at;
  }
  ASSERT_TRUE(c != nullptr);
  EXPECT_EQ(c->offset(), 0u);
  // Over the start of "before " the caret is in that text.
  RefPtr<dom::CaretPosition> after = caretPositionFromPoint(*p.doc, 1, 8);
  ASSERT_TRUE(after != nullptr);
  EXPECT_EQ(after->offset(), 0u);   // the start of "before " itself
}

TEST(PaintHitTest, ACaretAtTheStartOfShadowTextStaysInTheOpenedRoot) {
  HitPage p("#h{display:inline-block;width:60px;height:20px}p{margin:0}", "<p>before <span id=h></span></p>");
  ExceptionState es;
  dom::ShadowRootInit init;
  init.mode = dom::ShadowRootMode::Open;
  RefPtr<dom::ShadowRoot> shadow = p.el("h")->attachShadow(init, es);
  ASSERT_TRUE(shadow != nullptr);
  RefPtr<dom::Text> text = p.doc->createTextNode(String("A-"));
  shadow->appendChild(text, es);
  p.engine->recalcStyle();
  (void)p.engine->takeRecalcChanges();
  p.layout();
  CaretPositionFromPointOptions options;
  options.shadowRoots.push_back(shadow);
  bool seen = false;
  for (double x = 40; x < 120 && !seen; x += 0.5) {
    RefPtr<dom::CaretPosition> c = caretPositionFromPoint(*p.doc, x, 8, options);
    if (c && &c->offsetNode() == text.get()) {
      EXPECT_EQ(c->offset(), 0u);   // not the end of the light text "before " before the host
      seen = true;
    }
  }
  EXPECT_TRUE(seen);
  RefPtr<dom::CaretPosition> hidden = caretPositionFromPoint(*p.doc, 60, 8);
  ASSERT_TRUE(hidden != nullptr);
  EXPECT_NE(&hidden->offsetNode(), text.get());
}

TEST(PaintHitTest, ACaretOverACheckboxIsBeforeItInItsParent) {
  HitPage p("input{margin:0;width:13px;height:13px;display:block}", "<input id=c1 type=checkbox><input id=rd type=radio>");
  RefPtr<dom::CaretPosition> c = caretPositionFromPoint(*p.doc, 5, 5);
  ASSERT_TRUE(c != nullptr);
  EXPECT_EQ(&c->offsetNode(), p.doc->body());
  EXPECT_EQ(c->offset(), 0u);
  RefPtr<dom::CaretPosition> r = caretPositionFromPoint(*p.doc, 5, 5 + 13);
  ASSERT_TRUE(r != nullptr);
  EXPECT_EQ(&r->offsetNode(), p.doc->body());
  EXPECT_EQ(r->offset(), 1u);
}

TEST(PaintHitTest, QuoteTextBelongsToTheEnclosingBlock) {
  // Measured in Chrome: the generated quote of an inline q is the block around it, of a block q the q itself.
  HitPage p("#a q{quotes:'<' '>'}#b q{display:block;quotes:'<' '>'}", "<div id=a><q id=q>x</q></div><div id=b><q id=bq>y</q></div>");
  EXPECT_EQ(p.hit(1, 4), p.el("a"));
  EXPECT_EQ(p.hit(1, 24), p.el("bq"));
  std::vector<dom::Element*> list = elementsFromPoint(*p.doc, 1, 4);
  ASSERT_GE(list.size(), 2u);
  EXPECT_EQ(list[0], p.el("q"));
}

// --- the lists and the scopes ------------------------------------------------------------------------------------------------

TEST(PaintHitTest, ElementsFromPointListsTopFirstOnce) {
  HitPage p("div{position:absolute;left:0;top:0;width:50px;height:50px}#a{z-index:1}#b{z-index:2}#c{z-index:3;width:10px}",
            "<div id=a><span id=sp>text</span></div><div id=b></div><div id=c></div>");
  std::vector<dom::Element*> list = elementsFromPoint(*p.doc, 5, 5);
  ASSERT_EQ(list.size(), 5u);
  EXPECT_EQ(list[0], p.el("c"));
  EXPECT_EQ(list[1], p.el("b"));
  EXPECT_EQ(list[2], p.el("sp"));     // the text is the span's, in front of #a's own box
  EXPECT_EQ(list[3], p.el("a"));
  EXPECT_TRUE(elementsFromPoint(*p.doc, 500, 5).empty());
}

TEST(PaintHitTest, ShadowTreesAreRetargetedForTheCaller) {
  HitPage p("#h{width:60px;height:60px}", "<div id=h></div><div id=o></div>");
  ExceptionState es;
  dom::ShadowRootInit init;
  init.mode = dom::ShadowRootMode::Open;
  RefPtr<dom::ShadowRoot> shadow = p.el("h")->attachShadow(init, es);
  ASSERT_TRUE(shadow != nullptr);
  RefPtr<dom::Element> innerRef = p.doc->createElement(AtomicString("div"), es);
  innerRef->setAttribute(AtomicString("style"), AtomicString("width:30px;height:30px;background:red"), es);
  shadow->appendChild(innerRef, es);
  dom::Element* inner = innerRef.get();
  p.engine->recalcStyle();
  (void)p.engine->takeRecalcChanges();
  p.layout();
  HitTestResult r = p.full(10, 10);
  EXPECT_EQ(r.innerElement, inner);                       // the raw result is the inner element
  EXPECT_EQ(p.from(10, 10), p.el("h"));                   // seen from the document: its host
  EXPECT_EQ(elementFromPoint(static_cast<dom::TreeScope&>(*shadow), 10, 10), inner);   // seen from the shadow root: itself
  EXPECT_EQ(elementFromPoint(static_cast<dom::TreeScope&>(*shadow), 100, 100), nullptr);   // outside the scope: nothing
  std::vector<dom::Element*> list = elementsFromPoint(*p.doc, 10, 10);
  EXPECT_EQ(std::count(list.begin(), list.end(), p.el("h")), 1);
  EXPECT_EQ(std::count(list.begin(), list.end(), inner), 0);
  // A caret position in the shadow tree is the host's unless the caller names the shadow root.
  RefPtr<dom::CaretPosition> hidden = caretPositionFromPoint(*p.doc, 10, 10);
  ASSERT_TRUE(hidden != nullptr);
  EXPECT_EQ(&hidden->offsetNode(), p.doc->body());   // the host's place in its parent (CSSOM View §7), not the host
  EXPECT_EQ(hidden->offset(), 0u);
  CaretPositionFromPointOptions options;
  options.shadowRoots.push_back(shadow);
  RefPtr<dom::CaretPosition> shown = caretPositionFromPoint(*p.doc, 10, 10, options);
  ASSERT_TRUE(shown != nullptr);
  EXPECT_EQ(&shown->offsetNode(), inner);
}

TEST(PaintHitTest, NamingAnInnerShadowRootOpensTheOuterOne) {
  HitPage p("#h{width:60px;height:60px}#m{width:60px;height:60px}", "<div id=h></div>");
  ExceptionState es;
  dom::ShadowRootInit init;
  init.mode = dom::ShadowRootMode::Open;
  RefPtr<dom::ShadowRoot> outer = p.el("h")->attachShadow(init, es);
  RefPtr<dom::Element> mid = p.doc->createElement(AtomicString("div"), es);
  mid->setAttribute(AtomicString("id"), AtomicString("m"), es);
  outer->appendChild(mid, es);
  RefPtr<dom::ShadowRoot> inner = mid->attachShadow(init, es);
  RefPtr<dom::Text> text = p.doc->createTextNode(String("deep"));
  RefPtr<dom::Element> leaf = p.doc->createElement(AtomicString("div"), es);
  leaf->appendChild(text, es);
  inner->appendChild(leaf, es);
  p.engine->recalcStyle();
  (void)p.engine->takeRecalcChanges();
  p.layout();
  CaretPositionFromPointOptions options;
  RefPtr<dom::CaretPosition> none = caretPositionFromPoint(*p.doc, 2, 4, options);
  ASSERT_TRUE(none != nullptr);
  EXPECT_EQ(&none->offsetNode(), p.doc->body());
  options.shadowRoots.push_back(outer);
  RefPtr<dom::CaretPosition> outerOnly = caretPositionFromPoint(*p.doc, 2, 4, options);
  ASSERT_TRUE(outerOnly != nullptr);
  EXPECT_EQ(&outerOnly->offsetNode(), outer.get());   // the inner host's place in the outer root
  EXPECT_EQ(outerOnly->offset(), 0u);
  options.shadowRoots.clear();
  options.shadowRoots.push_back(inner);
  RefPtr<dom::CaretPosition> innerNamed = caretPositionFromPoint(*p.doc, 2, 4, options);
  ASSERT_TRUE(innerNamed != nullptr);
  EXPECT_EQ(&innerNamed->offsetNode(), text.get());
}

TEST(PaintHitTest, TextControlsReportTheOffsetInTheirValue) {
  HitPage p("input,textarea{position:absolute;left:0;border:0;padding:0;margin:0;font:16px monospace;width:300px}#i{top:0}#ta{top:60px;height:80px}",
            "<input id=i value='hello world'><textarea id=ta>abc\ndef</textarea>");
  // The advance of a monospace character: where the caret leaves offset 0 is half of it.
  double advance = 0;
  for (double x = 0.5; x < 20 && advance == 0; x += 0.25) {
    RefPtr<dom::CaretPosition> c = caretPositionFromPoint(*p.doc, x, 4);
    if (c && c->offset() == 1) advance = x * 2;
  }
  ASSERT_GT(advance, 4.0);
  RefPtr<dom::CaretPosition> third = caretPositionFromPoint(*p.doc, advance * 3 + 1, 4);
  ASSERT_TRUE(third != nullptr);
  EXPECT_EQ(&third->offsetNode(), p.el("i"));
  EXPECT_EQ(third->offset(), 3u);
  RefPtr<dom::CaretPosition> end = caretPositionFromPoint(*p.doc, 190, 4);
  ASSERT_TRUE(end != nullptr);
  EXPECT_EQ(end->offset(), 11u);
  RefPtr<dom::CaretPosition> area = caretPositionFromPoint(*p.doc, advance * 2 + 1, 62);
  ASSERT_TRUE(area != nullptr);
  EXPECT_EQ(&area->offsetNode(), p.el("ta"));
  EXPECT_EQ(area->offset(), 2u);
  RefPtr<dom::CaretPosition> second = caretPositionFromPoint(*p.doc, advance * 2 + 1, 62 + 18);
  ASSERT_TRUE(second != nullptr);
  EXPECT_EQ(second->offset(), 6u);   // after "abc\n" and two characters
  // Chrome's caretRangeFromPoint does not look inside a control: the position is before it.
  RefPtr<dom::Range> range = caretRangeFromPoint(*p.doc, 5, 4);
  ASSERT_TRUE(range != nullptr);
  EXPECT_EQ(range->startContainer(), p.doc->body());
  EXPECT_EQ(range->startOffset(), 0u);
}

TEST(PaintHitTest, ImageMapAreasAreNotListedAndHaveNoCaret) {
  HitPage p("#i{display:block;width:100px;height:100px}",
            "<img id=i usemap='#m' width=100 height=100><map name=m><area id=a shape=rect coords='0,0,50,50'></map>");
  EXPECT_EQ(p.from(10, 10), p.el("a"));
  std::vector<dom::Element*> list = elementsFromPoint(*p.doc, 10, 10);
  ASSERT_EQ(list.size(), 3u);
  EXPECT_EQ(list[0], p.el("i"));
  EXPECT_TRUE(caretPositionFromPoint(*p.doc, 10, 10) == nullptr);
}

TEST(PaintHitTest, TextAddsNothingToTheListOfAnElementsBox) {
  HitPage p("#f{float:left;width:40px;height:40px}#t{height:40px}", "<div id=f></div><div id=t>text beside the float</div>");
  std::vector<dom::Element*> list = elementsFromPoint(*p.doc, 20, 10);
  ASSERT_GE(list.size(), 2u);
  EXPECT_EQ(list[0], p.el("f"));
  EXPECT_EQ(list[1], p.el("t"));
}

// A ligature is split evenly among the characters it stands for (Chrome: ffi is three equal parts), so the offsets advance across it.
TEST(PaintHitTest, CaretOffsetsAdvanceEvenlyInsideALigature) {
  HitPage p("#t{margin:0;width:400px;font:32px 'Times New Roman',Times,'Hoefler Text',serif}", "<p id=t>office</p>");
  // The caret rule's offsets, scanned along the line, must visit each of 0..6 and never skip or go back.
  std::vector<uint32_t> seen;
  for (double x = 0.5; x < 140; x += 0.5) {
    RefPtr<dom::CaretPosition> c = caretPositionFromPoint(*p.doc, x, 16);
    if (c && (seen.empty() || seen.back() != c->offset())) seen.push_back(c->offset());
  }
  ASSERT_FALSE(seen.empty());
  for (size_t i = 1; i < seen.size(); ++i) EXPECT_EQ(seen[i], seen[i - 1] + 1) << "offsets step by one";
  EXPECT_EQ(seen.front(), 0u);
  EXPECT_EQ(seen.back(), 6u);
}

// --- image maps and frames --------------------------------------------------------------------------------------------

TEST(PaintHitTest, ImageMapAreasAreWhatIsHit) {
  HitPage p("#i{display:block;width:100px;height:100px}",
            "<img id=i usemap='#m' width=100 height=100><map name=m><area id=d shape=default><area id=r shape=rect coords='10,10,50,50'>"
            "<area id=c shape=circle coords='75,75,10'><area id=p shape=poly coords='60,5,95,5,95,30'></map><div id=o></div>");
  EXPECT_EQ(p.hit(30, 30), p.el("r"));
  EXPECT_EQ(p.hit(75, 75), p.el("c"));
  EXPECT_EQ(p.hit(90, 10), p.el("p"));
  EXPECT_EQ(p.hit(5, 5), p.el("d"));          // the default area, only where no shape matches
}

namespace {

// A frame owner host that shows one prepared document in every owner.
class FakeFrames : public html::FrameOwnerHost {
 public:
  explicit FakeFrames(dom::Document* child) : child_(child) {}
  void frameOwnerInserted(html::HTMLFrameOwnerElement&) override {}
  void frameOwnerRemoved(html::HTMLFrameOwnerElement&) override {}
  void navigateFrameOwner(html::HTMLFrameOwnerElement&, const html::FrameNavigation&) override {}
  dom::Document* contentDocument(const html::HTMLFrameOwnerElement&) override { return child_; }
  dom::EventTarget* contentWindow(const html::HTMLFrameOwnerElement&) override { return nullptr; }

 private:
  dom::Document* child_;
};

}  // namespace

TEST(PaintHitTest, FrameContentIsHitOnlyWhenAsked) {
  HitPage parent("#f{position:absolute;left:10px;top:20px;width:100px;height:80px;border:0}", "<iframe id=f></iframe>", 200, 200);
  HitPage child("#k{width:30px;height:30px;background:red}", "<div id=k></div>", 100, 80);
  FakeFrames frames(child.doc.get());
  html::setFrameOwnerHost(*parent.doc, &frames);
  EXPECT_EQ(parent.hit(15, 25), parent.el("f"));    // elementFromPoint stops at the frame owner
  HitTestResult r = parent.full(15, 25, HitTestRequest::ReadOnly | HitTestRequest::AllowChildFrameContent);
  EXPECT_EQ(r.innerElement, child.el("k"));          // event targeting goes into the frame
  EXPECT_EQ(r.document, child.doc.get());
  r = parent.full(105, 95, HitTestRequest::ReadOnly | HitTestRequest::AllowChildFrameContent);
  EXPECT_EQ(r.innerElement, child.doc->documentElement());   // the frame's canvas: its root element
  r = parent.full(105, 95, HitTestRequest::ReadOnly | HitTestRequest::AllowChildFrameContent | HitTestRequest::ListBased);
  EXPECT_FALSE(r.listBased.empty());
  EXPECT_EQ(r.listBased.front(), parent.el("f"));
}

// --- foreign content -------------------------------------------------------------------------------------------------------

namespace {

class SquareForeign : public ForeignPainter {
 public:
  void paint(const layout::LayoutObject&, layout::PhysicalOffset, PaintPhase, PaintContext&) override {}
  bool hitTest(const layout::LayoutObject& root, gfx::LayoutPoint p, const HitTestRequest&, HitTestResult& result) override {
    ++calls;
    if (p.x.toDouble() < 20 || p.x.toDouble() >= 40 || p.y.toDouble() < 0 || p.y.toDouble() >= 10) return false;
    result.innerNode = root.node();
    result.innerElement = static_cast<dom::Element*>(root.node());
    result.layoutObject = &root;
    return true;
  }
  gfx::Rect inkOverflow(const layout::LayoutObject&) const override { return {}; }
  int calls = 0;
};

}  // namespace

TEST(PaintHitTest, ForeignPaintersAnswerForTheirBox) {
  HitPage p("#sq{display:block;width:60px;height:30px}", "<div id=sq></div>");
  SquareForeign foreign;
  registerForeignPainter(AtomicString("http://www.w3.org/1999/xhtml"), &foreign);
  EXPECT_EQ(p.hit(30, 5), p.el("sq"));
  EXPECT_GT(foreign.calls, 0);
  registerForeignPainter(AtomicString("http://www.w3.org/1999/xhtml"), nullptr);
}

// --- geometry helpers ----------------------------------------------------------------------------------------------------

TEST(PaintHitTest, UnprojectionSolvesThePlaneUnderPerspective) {
  // An affine matrix is an ordinary inverse.
  gfx::Transform t = gfx::Transform::translation(10, 20) * gfx::Transform::scaling(2, 2);
  std::optional<PlanePoint> a = unprojectToPlane(t, {50, 60});
  ASSERT_TRUE(a.has_value());
  EXPECT_NEAR(a->point.x, 20, 1e-9);
  EXPECT_NEAR(a->point.y, 20, 1e-9);
  // Perspective: the plane z = 0 pushed back by 100 under a 400 px camera shrinks by 400 / 500.
  gfx::Transform persp = gfx::Transform::perspective(400) * gfx::Transform::translation(0, 0, -100);
  std::optional<PlanePoint> b = unprojectToPlane(persp, {80, 40});
  ASSERT_TRUE(b.has_value());
  EXPECT_NEAR(b->point.x, 100, 1e-6);
  EXPECT_NEAR(b->point.y, 50, 1e-6);
  EXPECT_LT(b->depth, 0);
  // A plane turned edge-on, a singular matrix and a point behind the eye have no answer.
  EXPECT_FALSE(unprojectToPlane(gfx::Transform::rotation(0, 1, 0, 1.5707963267948966), {10, 10}).has_value());
  EXPECT_FALSE(unprojectToPlane(gfx::Transform::scaling(0, 0), {10, 10}).has_value());
  EXPECT_FALSE(unprojectToPlane(gfx::Transform::perspective(100) * gfx::Transform::translation(0, 0, 200), {10, 10}).has_value());
}

TEST(PaintHitTest, RoundedRectContainmentFollowsTheCorners) {
  gfx::RoundedRect rr{gfx::Rect(0, 0, 40, 40), gfx::Size(20, 20), gfx::Size(20, 20), gfx::Size(20, 20), gfx::Size(20, 20)};
  EXPECT_TRUE(roundedRectContains(rr, {20, 20}));
  EXPECT_TRUE(roundedRectContains(rr, {20, 0.5}));
  EXPECT_FALSE(roundedRectContains(rr, {1, 1}));
  EXPECT_TRUE(roundedRectContains(rr, {5.9, 5.9}));    // inside the arc: (20-5.9)^2 * 2 < 400
  EXPECT_FALSE(roundedRectContains(rr, {39.9, 39.9}));
  EXPECT_FALSE(roundedRectContains(rr, {40, 20}));      // the far edge is outside
  EXPECT_EQ(snapToLayoutUnit(1.0 / 3.0), 21.0 / 64.0);
  EXPECT_EQ(snapToLayoutUnit(std::nan("")), 0);
}

// --- hostile input ----------------------------------------------------------------------------------------------------------

TEST(PaintHitTest, HostilePointsAndShapesDoNotFault) {
  HitPage p("#a{width:80px;height:80px;transform:matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0.1, 0,0,0,1)}#b{transform:matrix(0,0,0,0,0,0)}"
            "#c{width:1e9px;height:1e9px;transform:scale(1e9)}",
            "<div id=a></div><div id=b>x</div><div id=c></div>");
  for (double v : {0.0, -0.0, 1e308, -1e308, 1e-300, std::nan(""), 199.99, 200.0}) {
    p.hit(v, v);
    p.from(v, 3);
    p.from(3, v);
    elementsFromPoint(*p.doc, v, v);
    caretPositionFromPoint(*p.doc, v, v);
    caretRangeFromPoint(*p.doc, v, v);
  }
  SUCCEED();
}

TEST(PaintHitTest, DeepNestingOfClipsAndLayersTerminates) {
  std::string open, close;
  for (int i = 0; i < 1200; ++i) {
    open += "<div style='overflow:hidden;position:relative;width:150px;height:150px'>";
    close += "</div>";
  }
  HitPage p("", open + "<span id=leaf style='display:block;width:10px;height:10px'></span>" + close);
  EXPECT_TRUE(p.hit(5, 5) != nullptr);   // the parser caps the nesting (HTML tree construction depth), so which element is not the point
  EXPECT_FALSE(elementsFromPoint(*p.doc, 5, 5).empty());
  EXPECT_TRUE(caretPositionFromPoint(*p.doc, 5, 5) != nullptr);
}
