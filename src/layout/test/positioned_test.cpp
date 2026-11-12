// Out-of-flow layout (CSS Position 3, CSS Anchor Positioning 1, docs/design/layout.md §11) against Chrome 156: the pages in
// tests/probes/layout-positioned were written by gen_pages.py there and captured from it, a case to a container, so that a
// difference names its case by path. The other tests are for what the layout JSON does not show.
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "base/json.h"
#include "base/utf.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/fragment/fragment_data.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_json.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/positioned/oof_geometry.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

std::string readFile(const std::string& path) {
  std::ifstream in(path);
  std::stringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

std::string probePath(const std::string& name) {
  return std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-positioned/" + name;
}

std::u16string toUtf16(const std::string& s) { return std::u16string(String::fromUtf8(s).view()); }

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;
  explicit Page(const std::string& markup, int width = 1280, int height = 720) {
    html::registerHTMLElements();
    const std::u16string wide = toUtf16(markup);
    // As a page's own load does, with declarative shadow roots (parseHTMLString does not have them).
    dom::Document::Init init;
    init.url = url::URL::parse(std::string_view("about:blank"));
    init.inertScripting = true;
    doc = dom::Document::create(init);
    html::DocumentParseOptions parseOptions;
    parseOptions.allowDeclarativeShadowRoots = true;
    html::parseDocument(*doc, StringView(wide), parseOptions);
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<LayoutView>(*doc, *engine);
    view->setViewportSize({LayoutUnit(width), LayoutUnit(height)});
    view->treeBuilder().rebuildAll(*doc);
    layout();
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  // LayoutView::layout() runs updatePositionedBoxesAfterLayout() itself: the sticky tests below check that it does.
  void layout() { view->layout(); }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  LayoutBox& box(const char* id) { return static_cast<LayoutBox&>(*el(id).layoutObject()); }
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
    layout();
  }
};

#define EXPECT_RECT(actual, X, Y, W, H)                   \
  do {                                                    \
    const gfx::DoubleRect r_ = (actual);                  \
    EXPECT_NEAR(r_.x, static_cast<double>(X), 0.02);      \
    EXPECT_NEAR(r_.y, static_cast<double>(Y), 0.02);      \
    EXPECT_NEAR(r_.width, static_cast<double>(W), 0.02);  \
    EXPECT_NEAR(r_.height, static_cast<double>(H), 0.02); \
  } while (false)

constexpr const char* kHead = "<!doctype html><meta charset=utf-8><style>body{margin:0;font:16px/20px Helvetica}";

std::string describeRect(const JsonValue& r) {
  std::string out = "[";
  for (size_t i = 0; i < r.size(); ++i) out += (i ? "," : "") + r[i].serialize();
  return out + "]";
}

// The geometry here is all in whole numbers or close to: a tenth of a pixel is a difference.
bool sameRect(const JsonValue& a, const JsonValue& b) {
  if (a.size() < 4 || b.size() < 4) return false;
  for (size_t i = 0; i < 4; ++i)
    if (std::abs(a[i].asNumber() - b[i].asNumber()) > 0.1) return false;
  return true;
}

// Every box of the page's Chrome reference against ours, but for paths that contain one of the strings in `skip`.
template <class Prepare>
std::vector<std::string> compareWithChrome(const std::string& name, const std::vector<std::string>& skip, Prepare prepare) {
  std::vector<std::string> out;
  std::string error;
  std::optional<JsonValue> expected = JsonValue::parse(readFile(probePath(name + ".expected.json")), &error);
  if (!expected) return {"cannot read the probe " + name + ": " + error};
  Page page(readFile(probePath(name + ".html")));
  prepare(page);
  LayoutJsonPageInfo info;
  LayoutJsonOptions options;
  options.includeStyle = false;
  const JsonValue dump = dumpLayoutJson(*page.doc, *page.view, info, options);
  std::map<std::string, const JsonValue*> nodes;
  const std::string body = "/html[1]/body[1]";
  for (const JsonValue& n : dump["nodes"].asArray()) {
    const std::string& path = n["path"].asString();
    if (path.rfind(body, 0) == 0) nodes[path.size() == body.size() ? "/" : path.substr(body.size())] = &n;
  }
  for (const auto& [path, e] : expected->asObject()) {
    if (path == "#document" || path == "/") continue;
    bool skipped = false;
    const std::string marked = path + "@";  // so that a skip can say where a path ends
    for (const std::string& s : skip) skipped = skipped || marked.find(s) != std::string::npos;
    if (skipped) continue;
    const auto found = nodes.find(path);
    if (found == nodes.end()) {
      out.push_back(path + ": missing");
      continue;
    }
    const JsonValue& ours = found->second->operator[]("box");
    if (e["box"].isNull() != ours.isNull() || (!e["box"].isNull() && !sameRect(e["box"], ours)))
      out.push_back(path + ": box " + describeRect(ours) + " Chrome " + describeRect(e["box"]));
  }
  return out;
}

void expectLikeChrome(const std::string& name, const std::vector<std::string>& skip = {}) {
  for (const std::string& d : compareWithChrome(name, skip, [](Page&) {})) ADD_FAILURE() << name << " " << d;
}

// What the script at the end of a probe page does in Chrome.
void scrollAsTheProbeScriptDoes(Page& p) {
  for (LayoutObject* o = p.view.get(); o; o = o->nextInPreOrder()) {
    if (!o->isBox() || !o->node() || !o->node()->isElementNode()) continue;
    auto& b = static_cast<LayoutBox&>(*o);
    if (!b.scrollableArea()) continue;
    const String cls = static_cast<dom::Element*>(o->node())->getAttribute(AtomicString("class"));
    if (cls == "sc") b.scrollableArea()->setScrollOffset({3, 20}, ScrollType::Programmatic);
    else if (cls == "c") b.scrollableArea()->setScrollOffset({0, 7}, ScrollType::Programmatic);
  }
  updateAnchorScrollOffsets(*p.view);
}

}  // namespace

// --- Chrome's geometry for whole pages -------------------------------------------------------------------------------------

TEST(PositionedProbe, InsetsMarginsAndSizes) { expectLikeChrome("insets"); }
TEST(PositionedProbe, StaticPositions) { expectLikeChrome("static"); }
TEST(PositionedProbe, Alignment) { expectLikeChrome("alignment"); }
TEST(PositionedProbe, WritingModes) { expectLikeChrome("writing-modes"); }
TEST(PositionedProbe, ContainingBlocks) {
  // The span's own rectangle around a block in it is the layout JSON's (block-in-inline), and the static positions of
  // the other two are the line's (below); the boxes in the rest of these cases are not.
  expectLikeChrome("containing-blocks", {"]/span[1]@", "/div[43]/", "/div[79]/", "/div[49]/", "/div[73]/"});
}
TEST(PositionedProbe, StaticPositionInARelativeInlineAndAtTheEndOfAWrappedLine) {
  // InlineLinesLayouter::placeOutOfFlowObjects: the line's top goes in with a relative inline's offset, and a box after the last
  // word of a wrapped line stays with that word (LineBreaker::computeCanBreakAfter).
  expectLikeChrome("containing-blocks", {"]/span[1]@"});
}
TEST(PositionedProbe, AnchorFunctions) { expectLikeChrome("anchor-functions"); }
TEST(PositionedProbe, AnchorScopes) {
  // The case in a flex container waits for flex layout.
  expectLikeChrome("scopes", {"/div[39]/"});
}
TEST(PositionedProbe, AnchorScopesInFlexItems) {
  expectLikeChrome("scopes");
}
TEST(PositionedProbe, TreeScopedAnchorNames) {
  // /div[14]: the name from :host is seen from outside as well, see isNameVisibleFrom().
  expectLikeChrome("tree-scopes", {"/div[14]/div[2]@"});
  std::string error;
  const std::optional<JsonValue> expected = JsonValue::parse(readFile(probePath("tree-scopes.chrome.json")), &error);
  ASSERT_TRUE(expected.has_value());
  Page page(readFile(probePath("tree-scopes.html")));
  size_t seen = 0;
  // The hosts are children of the case's containers.
  for (dom::Node* c = page.doc->body()->firstChild(); c; c = c->nextSibling()) for (dom::Node* n = c->firstChild(); n; n = n->nextSibling()) {
    if (!n->isElementNode()) continue;
    auto& host = static_cast<dom::Element&>(*n);
    dom::ShadowRoot* root = host.authorShadowRoot();
    if (!root) continue;
    for (const auto& [id, e] : expected->asObject()) {
      dom::Element* box = root->treeScope().getElementById(AtomicString::fromUtf8(id));
      if (!box) continue;
      ++seen;
      const std::vector<gfx::DoubleQuad> ours = mapLocalQuadsToViewport(*box->layoutObject());
      const std::vector<gfx::DoubleQuad> around = mapLocalQuadsToViewport(*host.parentElement()->layoutObject());
      ASSERT_FALSE(ours.empty());
      const gfx::DoubleRect r = ours[0].boundingBox(), c = around[0].boundingBox();
      EXPECT_NEAR(r.x - c.x, e[0].asNumber(), 0.1) << id;
      EXPECT_NEAR(r.y - c.y, e[1].asNumber(), 0.1) << id;
    }
  }
  EXPECT_EQ(seen, expected->asObject().size());
}
TEST(PositionedProbe, AnchorsUnderTransforms) { expectLikeChrome("anchor-transforms"); }
// What the script at the end of the page does, with the frames it waits for. No script runs here.
TEST(PositionedProbe, LastSuccessfulPositionOption) {
  constexpr const char* kMid = "left:60px;top:40px", *kHigh = "left:60px;top:5px", *kLow = "left:60px;top:85px";
  constexpr const char* kNone = "left:150px;top:40px;width:10px;height:90px";
  const auto compare = [&](Page& p) {
    const auto set = [&](const std::string& id, const std::string& v) {
      dom::Element& e = p.el(id.c_str());
      ExceptionState es;
      e.setAttribute(AtomicString("style"), String::fromUtf8(e.getAttribute(AtomicString("style")).toUtf8() + ";" + v), es);
    };
    set("a7", kLow);
    p.relayout();
    set("a7", kMid);
    p.relayout();
    recordLastSuccessfulPositionOptions(*p.view);
    set("a1", kMid);
    set("a2", kHigh);
    set("a3", kNone);
    set("a4", kMid);
    set("q4", "position-try-fallbacks:flip-inline,flip-block");
    set("a5", kMid);
    set("q5", "left:calc(anchor(--r right) + 1px)");
    set("a6", kMid);
    set("a8", kMid);
    p.relayout();
    set("a8", kHigh);
    p.relayout();
    set("a8", kMid);
    set("a9", kMid);
    set("q9", "margin-left:1px");
    set("a10", kMid);
    set("q10", "position-try-order:most-height");
    set("a11", kMid);
    set("q11", "position-area:bottom right;left:auto;top:auto");
    set("a12", kMid);
    set("q12", "width:61px;align-self:start");
    p.relayout();
  };
  for (const std::string& d : compareWithChrome("remembered", {}, compare)) ADD_FAILURE() << d;
}
TEST(PositionedProbe, PositionArea) { expectLikeChrome("position-area"); }
TEST(PositionedProbe, Fallbacks) { expectLikeChrome("fallbacks"); }
TEST(PositionedProbe, AutoSizesInAnchoredRanges) { expectLikeChrome("anchor-sizing"); }
TEST(PositionedProbe, ImplicitAnchorsAndFixedBoxes) { expectLikeChrome("implicit"); }
TEST(PositionedProbe, PseudoElementsHaveTheirOriginatingElementAsImplicitAnchor) {
  // implicit.chrome.json: the used insets, since the layout JSON has no rectangles for pseudo-elements. Those of a position-area
  // say nothing about its place, so those have to be seen in the numbers here: they were read from the rendered page.
  Page page(readFile(probePath("implicit.html")));
  LayoutJsonPageInfo info;
  LayoutJsonOptions options;
  options.includeStyle = false;
  const JsonValue dump = dumpLayoutJson(*page.doc, *page.view, info, options);
  std::string error;
  const std::optional<JsonValue> expected = JsonValue::parse(readFile(probePath("implicit.chrome.json")), &error);
  ASSERT_TRUE(expected.has_value());
  std::map<std::string, std::pair<double, double>> chrome;
  for (const JsonValue& e : expected->asArray()) {
    if (e["cls"].asString() == "pf" || e["cls"].asString() == "pc") continue;
    chrome[e["cls"].asString()] = {std::stod(e["left"].asString()), std::stod(e["top"].asString())};
  }
  const std::string body = "/html[1]/body[1]/div[";
  std::map<int, const JsonValue*> containers;
  for (const JsonValue& n : dump["nodes"].asArray()) {
    const std::string& path = n["path"].asString();
    if (path.rfind(body, 0) == 0 && path.find('/', body.size()) == std::string::npos)
      containers[std::stoi(path.substr(body.size()))] = &n;
  }
  size_t seen = 0;
  for (const JsonValue& n : dump["nodes"].asArray()) {
    if (!n.has("pseudo") || !n.has("class") || n["path"].asString().rfind(body, 0) != 0) continue;
    const auto it = chrome.find(n["class"].asString());
    if (it == chrome.end()) continue;
    const JsonValue& container = (*containers[std::stoi(n["path"].asString().substr(body.size()))])["box"];
    // The JSON's pseudo `box` is the reference's (the last text rect, zeros without text), so the pseudo-element's own
    // box is read from its layout object.
    const std::string type = n["pseudo"].asArray()[0]["type"].asString();
    dom::Element* host = nullptr;
    for (dom::Element* e = dom::ElementTraversal::firstWithin(*page.doc); e && !host; e = dom::ElementTraversal::next(*e))
      if (e->getAttribute(AtomicString("class")) == AtomicString(String::fromUtf8(n["class"].asString()))) host = e;
    ASSERT_TRUE(host != nullptr);
    const LayoutObject* pseudoObject = host->pseudoElementLayoutObject(
        dom::PseudoKey(type == "::after" ? dom::PseudoId::After : dom::PseudoId::Before));
    ASSERT_TRUE(pseudoObject != nullptr);
    const gfx::DoubleRect box = mapLocalQuadsToViewport(*pseudoObject).front().boundingBox();
    EXPECT_NEAR(box.x - container[0].asNumber(), it->second.first, 0.1);
    EXPECT_NEAR(box.y - container[1].asNumber(), it->second.second, 0.1);
    ++seen;
  }
  EXPECT_EQ(seen, chrome.size());
}
TEST(PositionedProbe, ReplacedBoxes) {
  // The natural size of an image is layout-replaced-forms's; canvases have theirs.
  expectLikeChrome("replaced", {"/img["});
}
TEST(PositionedProbe, ReplacedImages) {
  TEST_SKIP_UNTIL("status-w4");  // the image's natural size in the probe still differs from Chrome
  expectLikeChrome("replaced");
}
TEST(PositionedProbe, FlowRootsListsAndNesting) {
  expectLikeChrome("misc", {"/table["});
}
TEST(PositionedProbe, Tables) {
  expectLikeChrome("misc");
}
TEST(PositionedProbe, StaticPositionInFlexAndGrid) {
  expectLikeChrome("static-flex-grid");
}
// The parts of static-flex-grid that are this package's (the rest waits for flex and grid layout).
TEST(PositionedStatic, FlexChildIgnoresSelfAlignmentGridChildAlignsInTheContentBox) {
  Page p(std::string(kHead) +
         ".c{position:relative;width:200px;height:100px}.q{position:absolute;width:40px;height:10px}</style>"
         "<div class=c style='display:flex'><div id=f class=q style='justify-self:end;align-self:end'></div></div>"
         "<div class=c style='display:flex;flex-wrap:wrap-reverse'><div id=w class=q style='align-self:flex-end;justify-self:center'></div></div>"
         "<div class=c style='display:grid'><div id=g class=q style='align-self:end;justify-self:center'></div></div>"
         "<div class=c><div id=b class=q style='align-self:end;justify-self:end'></div></div>");
  const gfx::DoubleRect f = p.rect("f"), w = p.rect("w"), g = p.rect("g"), b = p.rect("b");
  // Chrome: justify-self does nothing for a child of a flex container, and align-self only through the static position flex
  // layout gives (in the probe).
  EXPECT_EQ(f.x, 0);
  EXPECT_EQ(w.x, 0);
  EXPECT_EQ(g.x, 80);  // a grid container's child aligns in its content box in both axes
  EXPECT_EQ(g.y, 200 + 90);
  EXPECT_EQ(b.x, 160);  // a block container's: its content box in its inline axis only,
  EXPECT_EQ(b.y, 290);  // the static position itself in its block axis
}
TEST(PositionedProbe, ScrolledAnchors) {
  for (const std::string& d : compareWithChrome("anchor-scroll", {}, scrollAsTheProbeScriptDoes)) ADD_FAILURE() << d;
}
TEST(PositionedProbe, Sticky) {
  for (const std::string& d : compareWithChrome("sticky", {"/table[", "/div[116]/"}, scrollAsTheProbeScriptDoes)) ADD_FAILURE() << d;
}
TEST(PositionedProbe, StickyInTables) {
  for (const std::string& d : compareWithChrome("sticky", {}, scrollAsTheProbeScriptDoes)) ADD_FAILURE() << d;
}

// --- One axis ------------------------------------------------------------------------------------------------------------

namespace {

OutOfFlowAxisInput axis(int containingEnd) {
  OutOfFlowAxisInput in;
  in.containingEnd = in.outerEnd = LayoutUnit(containingEnd);
  in.marginStart = in.marginEnd = LayoutUnit();
  return in;
}

LayoutUnit place(const OutOfFlowAxisInput& in, int size) {
  return placeOutOfFlowAxis(in, computeOutOfFlowAxisRange(in), LayoutUnit(size)).borderBoxStart;
}

}  // namespace

TEST(OutOfFlowAxis, StaticPositionSizesToTheFarSideOfTheContainingBlock) {
  OutOfFlowAxisInput in = axis(200);
  in.staticPosition = LayoutUnit(30);
  OutOfFlowAxisRange r = computeOutOfFlowAxisRange(in);
  EXPECT_EQ(r.size(), LayoutUnit(170));
  EXPECT_TRUE(r.hasAutoInset);
  EXPECT_FALSE(r.stretchesAutoSize);
  EXPECT_EQ(place(in, 50), LayoutUnit(30));
  in.staticEdge = StaticEdge::End;
  EXPECT_EQ(computeOutOfFlowAxisRange(in).size(), LayoutUnit(30));
  EXPECT_EQ(place(in, 50), LayoutUnit(-20));
  in.staticEdge = StaticEdge::Center;
  EXPECT_EQ(computeOutOfFlowAxisRange(in).size(), LayoutUnit(60));
  EXPECT_EQ(place(in, 50), LayoutUnit(5));
}

TEST(OutOfFlowAxis, TwoInsetsStretchAndAutoMarginsShare) {
  OutOfFlowAxisInput in = axis(200);
  in.insetStart = in.insetEnd = LayoutUnit(10);
  OutOfFlowAxisRange r = computeOutOfFlowAxisRange(in);
  EXPECT_TRUE(r.stretchesAutoSize);
  EXPECT_EQ(r.size(), LayoutUnit(180));
  in.marginStart = in.marginEnd = std::nullopt;
  EXPECT_EQ(place(in, 50), LayoutUnit(75));
  // CSS 2.1 §10.3.7: below zero the start side stays, §10.6.4: unless this is the box's block axis.
  EXPECT_EQ(place(in, 300), LayoutUnit(10));
  in.startDominant = false;
  EXPECT_EQ(place(in, 300), LayoutUnit(-110));
  in.isSelfBlockAxis = true;
  EXPECT_EQ(place(in, 300), LayoutUnit(-50));
}

TEST(OutOfFlowAxis, OneAutoInsetIgnoresAlignment) {
  OutOfFlowAxisInput in = axis(200);
  in.insetEnd = LayoutUnit(10);
  in.alignment = AxisAlignment::Start;
  EXPECT_EQ(place(in, 40), LayoutUnit(150));
  in.insetEnd = std::nullopt;
  in.insetStart = LayoutUnit(10);
  in.alignment = AxisAlignment::End;
  EXPECT_EQ(place(in, 40), LayoutUnit(10));
}

TEST(OutOfFlowAxis, DefaultOverflowStaysInTheContainingBlockButNormalAndUnsafeDoNot) {
  OutOfFlowAxisInput in = axis(200);
  in.insetStart = in.insetEnd = LayoutUnit(10);
  EXPECT_EQ(place(in, 300), LayoutUnit(10));
  in.alignment = AxisAlignment::End;
  EXPECT_EQ(place(in, 300), LayoutUnit());
  in.overflow = AxisOverflow::Unsafe;
  EXPECT_EQ(place(in, 300), LayoutUnit(-110));
  in.overflow = AxisOverflow::Safe;
  EXPECT_EQ(place(in, 300), LayoutUnit(10));
}

TEST(OutOfFlowAxis, AnInvertedRangeHasNoSizeAndAlignmentWorksAroundItsPoint) {
  OutOfFlowAxisInput in = axis(200);
  in.insetStart = in.insetEnd = LayoutUnit(150);
  in.alignment = AxisAlignment::Center;
  const OutOfFlowAxisRange r = computeOutOfFlowAxisRange(in);
  EXPECT_EQ(r.size(), LayoutUnit());
  EXPECT_EQ(r.start, LayoutUnit(150));
  EXPECT_EQ(place(in, 50), LayoutUnit(125));
}

TEST(OutOfFlowAxis, OverflowOfTheRangeCountsTheMarginBox) {
  OutOfFlowAxisInput in = axis(100);
  in.insetStart = LayoutUnit(10);
  in.marginEnd = LayoutUnit(5);
  OutOfFlowAxisRange r = computeOutOfFlowAxisRange(in);
  OutOfFlowAxisPlacement p = placeOutOfFlowAxis(in, r, LayoutUnit(85));
  EXPECT_FALSE(overflowsOutOfFlowAxis(r, p, LayoutUnit(85)));
  p = placeOutOfFlowAxis(in, r, LayoutUnit(86));
  EXPECT_TRUE(overflowsOutOfFlowAxis(r, p, LayoutUnit(86)));
}

// --- Fallbacks and the style of the box ----------------------------------------------------------------------------------------

namespace {

const char* kAnchored =
    "<style>#c{position:relative;width:200px;height:100px}"
    "#a{position:absolute;anchor-name:--a;left:150px;top:85px;width:30px;height:15px}"
    "#q{position:absolute;position-anchor:--a;left:anchor(right);top:anchor(bottom);width:40px;height:20px;"
    "position-try-fallbacks:--up,flip-inline}"
    "@position-try --up{top:auto;bottom:anchor(top);left:anchor(left);width:10px}</style>"
    "<div id=c><div id=a></div><div id=q></div></div>";

}  // namespace

TEST(PositionTry, TheBoxKeepsItsOwnStyleAfterLayout) {
  Page p(std::string(kHead) + "</style>" + kAnchored);
  EXPECT_RECT(p.rect("q"), 150, 65, 10, 20);  // --up: the first that fits
  // The elements' style is what the box has: only the layout that was just done goes by the try style.
  EXPECT_EQ(&p.box("q").style(), p.el("q").computedStyle().get());
  EXPECT_TRUE(p.box("q").style().width().isFixed());
  EXPECT_EQ(p.box("q").style().width().value(), 40.0f);
}

TEST(PositionTry, ANewAttemptIsNotAnsweredFromTheCacheOfTheLastOne) {
  Page p(std::string(kHead) + "</style>" + kAnchored);
  EXPECT_RECT(p.rect("q"), 150, 65, 10, 20);
  // Now the base style fits, with the same space as before for the box: it must not keep the 10px of the fallback.
  p.setStyle("a", "left:50px;top:20px");
  EXPECT_RECT(p.rect("q"), 80, 35, 40, 20);
  p.setStyle("a", "left:150px;top:85px");
  EXPECT_RECT(p.rect("q"), 150, 65, 10, 20);
}

TEST(PositionTry, AnOutOfFlowAnchorMovesWhatDependsOnIt) {
  Page p(std::string(kHead) + "</style><style>#c{position:relative;width:200px;height:100px}"
         "#a{position:absolute;anchor-name:--a;left:10px;top:10px;width:30px;height:15px}"
         "#q{position:absolute;left:anchor(--a right);top:anchor(--a bottom);width:40px;height:20px}"
         "#e{height:1px}</style><div id=c><div id=a></div><div id=q></div><div id=e></div></div>");
  EXPECT_RECT(p.rect("q"), 40, 25, 40, 20);
  // Only an out-of-flow box is dirty: simplified layout would keep the place of the other one.
  p.setStyle("a", "left:20px;top:30px");
  EXPECT_RECT(p.rect("q"), 50, 45, 40, 20);
}

TEST(PositionTry, AListOfManyOptionsStaysBounded) {
  std::string options = "--none";
  for (int i = 0; i < 3000; ++i) options += ",flip-block,flip-inline flip-start,--none";
  Page p(std::string(kHead) + "#a{position:absolute;anchor-name:--a;left:0;top:0;width:10px;height:10px}"
         "#q{position:absolute;left:anchor(--a right);top:5000px;width:10px;height:10px;position-try-fallbacks:" + options + "}"
         "</style><div id=a></div><div id=q></div>", 100, 100);
  EXPECT_NEAR(p.rect("q").x, 10, 0.02);
}

// --- What cannot go wrong --------------------------------------------------------------------------------------------------------

TEST(PositionedHostile, AnchorsThatPointAtEachOtherOrThemselves) {
  Page p(std::string(kHead) +
         ".q{position:absolute;width:anchor-size(--b width,5px);height:anchor-size(--a height,6px);left:anchor(--b right,1px);top:anchor(--a bottom,2px)}"
         "</style><div id=c style='position:relative'><div class=q id=a style='anchor-name:--a'></div>"
         "<div class=q id=b style='anchor-name:--b'></div>"
         "<div class=q id=x style='anchor-name:--x;left:anchor(--x right);width:anchor-size(--x width)'><div style='anchor-name:--x'></div></div></div>");
  EXPECT_RECT(p.rect("a"), 1, 0 + 2, 5, 6);  // --b comes later, --a is itself
  EXPECT_RECT(p.rect("b"), 1, 8, 5, 6);      // --b is itself, --a is before it
}

TEST(PositionedHostile, ExtremeValuesInAnchorFunctionsAndInsets) {
  Page p(std::string(kHead) +
         "#a{position:absolute;anchor-name:--a;left:1e30px;top:-1e30px;width:1e30px;height:1e30px}"
         ".q{position:absolute}"
         "</style><div id=a></div>"
         "<div class=q id=q1 style='left:anchor(--a right);top:anchor(--a 1e30%)'></div>"
         "<div class=q id=q2 style='left:calc(anchor(--a right) * 1e30);right:calc(anchor(--a left) / 0);width:anchor-size(--a width)'></div>"
         "<div class=q id=q3 style='position-anchor:--a;position-area:top left;width:1e30px;height:1e30px;margin:1e30px'></div>"
         "<div class=q id=q4 style='left:1e30px;right:1e30px;width:1e30px;margin:auto;justify-self:center;align-self:end;top:-1e30px'></div>"
         "<div class=q id=q5 style='aspect-ratio:1e30/1e-30;top:0;bottom:0;left:0'></div>"
         "<div class=q id=q6 style='position-anchor:--a;justify-self:anchor-center;align-self:anchor-center;width:1e30px'></div>");
  for (const char* id : {"q1", "q2", "q3", "q4", "q5", "q6"}) {
    const gfx::DoubleRect r = p.rect(id);
    EXPECT_TRUE(std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height));
  }
}

TEST(PositionedHostile, AnchorFunctionsOnBoxesThatAreNotOutOfFlow) {
  Page p(std::string(kHead) + "</style><div id=x style='position:relative;left:anchor(--a right);top:anchor(top,3px);width:anchor-size(--a width);height:anchor-size(width,7px)'></div>"
         "<div id=y style='position:sticky;top:anchor(bottom);left:anchor-size(width)'></div>"
         "<div id=z style='float:left;width:anchor-size(--a height);margin:anchor-size(--a height)'></div>");
  EXPECT_TRUE(p.box("x").firstFragment() && p.box("y").firstFragment() && p.box("z").firstFragment());
}

TEST(PositionedHostile, DeepNestingOfContainingBlocks) {
  std::string open, close;
  for (int i = 0; i < 100; ++i) {
    open += "<div class=q style='anchor-name:--a;left:anchor(--a right,1px);position-try-fallbacks:flip-block'>";
    close += "</div>";
  }
  Page p(std::string(kHead) + ".q{position:absolute;width:10px;height:10px}</style>" + open + "<div id=in></div>" + close, 200, 200);
  EXPECT_TRUE(p.box("in").firstFragment() != nullptr);
}

TEST(PositionedHostile, NestedFallbacksOfOtherSizesDoNotMultiply) {
  // A fallback of another size goes through the contents again, and each level below has fallbacks of its own: without a limit
  // this one takes 2^40 layouts.
  std::string open, close;
  for (int i = 0; i < 40; ++i) {
    open += "<div class=q>";
    close += "</div>";
  }
  Page p(std::string(kHead) + "@position-try --w{width:30px}@position-try --v{width:40px}"
         ".q{position:absolute;left:100px;width:150px;height:10px;position-try-fallbacks:--w,--v}</style>" + open + "<div id=in></div>" + close, 200, 200);
  EXPECT_TRUE(p.box("in").firstFragment() != nullptr);
}

TEST(PositionedHostile, ChangesAcrossLayouts) {
  Page p(std::string(kHead) + "</style><div id=c style='position:relative;width:100px;height:100px'>"
         "<div id=a style='anchor-name:--a;position:absolute;left:5px'></div><div id=q style='position:absolute;left:anchor(--a right)'></div></div>");
  p.setStyle("a", "display:none");
  p.setStyle("q", "position:sticky;top:0");
  p.setStyle("q", "position:fixed;left:anchor(--a right,3px);position-try-fallbacks:flip-block,flip-start");
  EXPECT_NEAR(p.rect("q").x, 3, 0.02);
  p.setStyle("a", "anchor-name:--a;position:absolute;left:9px");
  EXPECT_NEAR(p.rect("q").x, 9, 0.02);
  p.setStyle("q", "");
  p.setStyle("c", "display:none");
  p.setStyle("c", "");
  EXPECT_TRUE(p.box("q").firstFragment() != nullptr);
}

TEST(PositionedHostile, TryRulesCannotChangeWhatTheBoxIs) {
  Page p(std::string(kHead) + "@position-try --x{position:static;display:none;overflow:scroll;float:left;left:anchor(--a right);transform:scale(2);width:10px}"
         "#a{position:absolute;anchor-name:--a;left:0;width:10px;height:10px}"
         "#q{position:absolute;left:5000px;width:20px;height:10px;position-try-fallbacks:--x}</style>"
         "<div id=c style='position:relative;width:100px;height:100px'><div id=a></div><div id=q><div id=in style='height:5px'></div></div></div>");
  EXPECT_TRUE(p.box("q").isOutOfFlowPositioned());
  EXPECT_RECT(p.rect("q"), 10, 0, 10, 10);
  EXPECT_TRUE(p.box("q").scrollableArea() == nullptr);
}

TEST(PositionedHostile, RandomStylesAndChanges) {
  // The same sequence every time: whatever it finds can be run again.
  uint32_t state = 12345;
  const auto next = [&](size_t n) {
    state = state * 1664525u + 1013904223u;
    return static_cast<size_t>((state >> 8) % n);
  };
  const std::vector<std::string> choices = {
      "left:10px", "right:-5px", "top:50%", "bottom:calc(10% - 5px)", "inset:0", "left:anchor(--a right)", "right:anchor(--b left,5px)", "top:anchor(--a 30%)",
      "bottom:anchor(--c inside)", "left:anchor(outside)", "width:anchor-size(--a width)", "height:calc(anchor-size(--b height) * 2)", "max-width:anchor-size(inline)",
      "min-height:anchor-size(--a self-block,3px)", "margin:anchor-size(--c block)", "margin:auto", "margin:-7px 3%", "padding:4px", "border:2px solid", "width:50%", "height:120px", "width:max-content",
      "height:stretch", "width:fit-content", "aspect-ratio:2", "position-anchor:--a", "position-anchor:--c", "position-anchor:none", "position-anchor:auto", "position-area:top", "position-area:bottom left",
      "position-area:span-all center", "position-area:start end", "position-area:self-end", "position-try-fallbacks:flip-block", "position-try-fallbacks:flip-start flip-x,--t", "position-try-fallbacks:--t flip-inline,top left",
      "position-try-order:most-width", "position-try-order:most-block-size", "position-visibility:no-overflow", "position-visibility:always", "justify-self:anchor-center", "align-self:anchor-center", "justify-self:safe end",
      "align-self:center", "justify-self:stretch", "align-self:unsafe self-end", "writing-mode:vertical-rl", "writing-mode:sideways-lr", "direction:rtl", "display:inline", "display:flex", "display:grid", "display:table", "display:none",
      "display:contents", "float:left", "overflow:auto", "overflow:clip", "transform:rotate(3deg)", "contain:layout", "contain:size", "anchor-name:--a", "anchor-name:--b,--c", "anchor-scope:all", "anchor-scope:--a", "position:absolute",
      "position:absolute", "position:absolute", "position:fixed", "position:relative", "position:sticky", "columns:2", "box-sizing:border-box"};
  const auto randomStyle = [&]() {
    std::string out;
    for (size_t n = next(7); n > 0; --n) out += choices[next(choices.size())] + ";";
    return out;
  };
  for (int round = 0; round < 60; ++round) {
    std::string body;
    const char* ids[] = {"e0", "e1", "e2", "e3", "e4", "e5", "e6", "e7"};
    int open = 0;
    for (const char* id : ids) {
      body += std::string("<") + (next(4) == 0 ? "span" : "div") + " id=" + id + " style='" + randomStyle() + "'>";
      ++open;
      if (next(3) == 0) body += "text ";
      if (next(2) == 0 && open > 0) {
        body += "</" + std::string(body.rfind("<span") > body.rfind("<div") ? "span" : "div") + ">";
        --open;
      }
    }
    Page p(std::string(kHead) + "@position-try --t{left:anchor(--b right);top:anchor(--a bottom);width:20px;position-area:none}</style>" + body, 300, 200);
    for (int change = 0; change < 6; ++change) {
      const char* id = ids[next(8)];
      if (dom::Element* e = p.doc->getElementById(AtomicString(id))) {
        ExceptionState es;
        e->setAttribute(AtomicString("style"), String::fromUtf8(randomStyle()), es);
      }
      p.relayout();
      for (const char* other : ids) {
        dom::Element* e = p.doc->getElementById(AtomicString(other));
        const LayoutObject* o = e ? e->layoutObject() : nullptr;
        if (!o || !o->isBox()) continue;
        auto& b = static_cast<LayoutBox&>(const_cast<LayoutObject&>(*o));
        if (b.scrollableArea()) b.scrollableArea()->setScrollOffset({5, 9}, ScrollType::Programmatic);
        for (const gfx::DoubleQuad& q : mapLocalQuadsToViewport(b, kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll)) {
          const gfx::DoubleRect r = q.boundingBox();
          EXPECT_TRUE(std::isfinite(r.x) && std::isfinite(r.y));
        }
      }
      updateAnchorScrollOffsets(*p.view);
    }
  }
}

// --- Scrolling, sticky ------------------------------------------------------------------------------------------------------------

TEST(StickyConstraints, AreFilledOnceTheTreeIsComplete) {
  Page p(std::string(kHead) + "</style><div id=sc style='overflow:auto;width:100px;height:100px;border:3px solid;padding:7px'>"
         "<div style='height:50px'></div><div id=wrap style='margin:2px;padding:4px;height:400px'>"
         "<div id=s style='position:sticky;top:10px;bottom:20%;left:5%;height:20px;margin:1px'></div></div></div>");
  const auto* data = dynamic_cast<const StickyData*>(p.box("s").firstFragment()->extensionData());
  ASSERT_TRUE(data != nullptr);
  const StickyConstraints& c = data->constraints;
  EXPECT_EQ(c.scrollContainer, &p.box("sc"));
  // In the scroller's padding box coordinates at offset zero, less its padding.
  EXPECT_EQ(c.constrainingRect, (PhysicalRect{{LayoutUnit(7), LayoutUnit(7)}, {LayoutUnit(100), LayoutUnit(100)}}));
  EXPECT_EQ(c.stickyBoxRect.offset, (PhysicalOffset{LayoutUnit(7 + 2 + 4 + 1), LayoutUnit(7 + 50 + 2 + 4 + 1)}));
  EXPECT_EQ(c.containingBlockRect.y(), LayoutUnit(7 + 50 + 2 + 4 + 1));
  EXPECT_EQ(c.containingBlockRect.height(), LayoutUnit(400 - 2));
  EXPECT_EQ(*c.top, LayoutUnit(10));
  EXPECT_EQ(*c.bottom, LayoutUnit(20));
  EXPECT_EQ(*c.left, LayoutUnit(5));
  EXPECT_FALSE(c.right.has_value());
}

TEST(StickyConstraints, AnAnonymousBlockIsNoBoundOfAnInlineLevelBox) {
  Page p(std::string(kHead) + "</style><div id=sc style='overflow:auto;width:150px;height:80px'>"
         "<div id=s style='display:inline-block;position:sticky;top:0;width:50px;height:20px'></div><div style='height:600px'></div></div>");
  ASSERT_TRUE(dynamic_cast<const StickyData*>(p.box("s").firstFragment()->extensionData()) != nullptr);
  p.box("sc").scrollableArea()->setScrollOffset({0, 20}, ScrollType::Programmatic);
  EXPECT_RECT(p.rect("s"), 0, 0, 50, 20);
}

TEST(StickyConstraints, FollowLayoutAndCorrectEverythingElseOfTheFragment) {
  Page p(std::string(kHead) + "</style><div style='height:30px' id=pre></div>"
         "<div id=s style='position:sticky;top:0;height:20px;anchor-name:--a'><div id=in style='height:5px'></div></div><div style='height:2000px'></div>", 200, 100);
  const PhysicalBoxFragment* f = p.box("s").firstFragment();
  ASSERT_TRUE(dynamic_cast<const StickyData*>(f->extensionData()) != nullptr);
  EXPECT_EQ(f->children().size(), 1u);
  EXPECT_TRUE(f->anchorQuery() == nullptr);
  p.view->viewportScroller().setScrollOffset({0, 500}, ScrollType::Programmatic);
  EXPECT_RECT(p.rect("s"), 0, 0, 200, 20);
  EXPECT_RECT(p.rect("in"), 0, 0, 200, 5);
  p.setStyle("pre", "height:70px");
  EXPECT_RECT(p.rect("s"), 0, 0, 200, 20);
  p.view->viewportScroller().setScrollOffset({0, 0}, ScrollType::Programmatic);
  EXPECT_RECT(p.rect("s"), 0, 70, 200, 20);
}

TEST(AnchorScroll, TheBoxFollowsItsAnchorWhenAScrollerAroundItScrolls) {
  Page p(std::string(kHead) + "</style><div style='position:relative;width:300px;height:300px'>"
         "<div id=sc style='overflow:hidden;width:100px;height:100px'><div style='height:30px'></div>"
         "<div id=a style='anchor-name:--a;width:10px;height:10px'></div><div style='height:500px;width:500px'></div></div>"
         "<div id=q style='position:absolute;position-anchor:--a;position-visibility:always;left:anchor(right);top:anchor(bottom);width:5px;height:5px'></div></div>");
  EXPECT_RECT(p.rect("q"), 10, 40, 5, 5);
  p.box("sc").scrollableArea()->setScrollOffset({3, 20}, ScrollType::Programmatic);
  updateAnchorScrollOffsets(*p.view);
  EXPECT_RECT(p.rect("a"), -3, 10, 10, 10);
  EXPECT_RECT(p.rect("q"), 7, 20, 5, 5);
  // Only the axes it is anchored in.
  p.setStyle("q", "position:absolute;position-anchor:--a;position-visibility:always;left:0;top:anchor(bottom);width:5px;height:5px");
  updateAnchorScrollOffsets(*p.view);
  EXPECT_RECT(p.rect("q"), 0, 20, 5, 5);
}

TEST(AnchorScroll, AFixedBoxFollowsAnAnchorInTheScrolledViewport) {
  Page p(std::string(kHead) + "</style><div style='height:30px'></div><div id=a style='anchor-name:--a;width:10px;height:10px'></div>"
         "<div id=f style='position:fixed;position-anchor:--a;position-visibility:always;left:anchor(right);top:anchor(bottom);width:5px;height:5px'></div>"
         "<div id=b style='position:absolute;position-anchor:--a;position-visibility:always;left:anchor(right);top:anchor(bottom);width:5px;height:5px'></div>"
         "<div style='height:3000px'></div>", 200, 100);
  EXPECT_RECT(p.rect("f"), 10, 40, 5, 5);
  p.view->viewportScroller().setScrollOffset({0, 25}, ScrollType::Programmatic);
  updateAnchorScrollOffsets(*p.view);
  EXPECT_RECT(p.rect("a"), 0, 5, 10, 10);
  EXPECT_RECT(p.rect("f"), 10, 15, 5, 5);
  EXPECT_RECT(p.rect("b"), 10, 15, 5, 5);
}

TEST(AnchorScroll, UntilTheNextLayoutAScrollLeavesEverythingAlone) {
  Page p(std::string(kHead) + "</style><div id=c style='position:relative'><div id=sc style='overflow:hidden;height:50px'>"
         "<div id=a style='anchor-name:--a;height:10px'></div><div style='height:500px'></div></div>"
         "<div id=q style='position:absolute;left:anchor(--a right);top:anchor(--a bottom)'></div></div>");
  // The anchor goes, and a scroll comes before layout does.
  p.el("a").parentNode()->removeChild(p.el("a"), *std::make_unique<ExceptionState>());
  p.engine->recalcStyle();
  p.view->treeBuilder().update(*p.doc, p.engine->takeRecalcChanges());
  p.box("sc").scrollableArea()->setScrollOffset({0, 20}, ScrollType::Programmatic);
  updateAnchorScrollOffsets(*p.view);
  p.layout();
  EXPECT_TRUE(p.box("q").firstFragment() != nullptr);
}

TEST(PositionVisibility, HidesTheBoxForPaint) {
  Page p(std::string(kHead) + "</style><div style='position:relative;width:100px;height:100px'>"
         "<div id=sc style='overflow:hidden;width:50px;height:50px'><div style='height:30px'></div>"
         "<div id=a style='anchor-name:--a;width:10px;height:10px'></div><div style='height:500px;width:500px'></div></div>"
         "<div id=v style='position:absolute;position-anchor:--a;top:anchor(bottom);width:5px;height:5px'></div>"
         "<div id=w style='position:absolute;position-anchor:--a;top:anchor(bottom);width:5px;height:5px;position-visibility:always'></div>"
         "<div id=n style='position:absolute;left:90px;width:50px;height:5px;position-visibility:no-overflow'></div>"
         "<div id=o style='position:absolute;left:10px;width:50px;height:5px;position-visibility:no-overflow'></div>"
         "<div id=x style='position:absolute;left:90px;width:50px;height:5px;position-visibility:always'></div></div>");
  EXPECT_FALSE(p.box("v").firstFragment()->isHiddenForPaint());
  EXPECT_TRUE(p.box("n").firstFragment()->isHiddenForPaint());
  EXPECT_FALSE(p.box("o").firstFragment()->isHiddenForPaint());
  EXPECT_FALSE(p.box("x").firstFragment()->isHiddenForPaint());
  p.box("sc").scrollableArea()->setScrollOffset({0, 100}, ScrollType::Programmatic);
  updateAnchorScrollOffsets(*p.view);
  EXPECT_TRUE(p.box("v").firstFragment()->isHiddenForPaint());
  EXPECT_FALSE(p.box("w").firstFragment()->isHiddenForPaint());
  p.box("sc").scrollableArea()->setScrollOffset({0, 0}, ScrollType::Programmatic);
  updateAnchorScrollOffsets(*p.view);
  EXPECT_FALSE(p.box("v").firstFragment()->isHiddenForPaint());
}

TEST(PositionVisibility, InAMeasuringPassNothingIsDecided) {
  Page p(std::string(kHead) + "</style><div style='display:inline-block;position:relative;width:max-content'>"
         "<div id=a style='position:absolute;anchor-name:--a;left:5px'></div>"
         "<div id=q style='position:absolute;left:anchor(--a right);width:anchor-size(--a width,5px);position-try-fallbacks:flip-inline;writing-mode:vertical-rl'></div>"
         "<div style='width:50px;height:50px;writing-mode:vertical-rl'></div></div>");
  EXPECT_NEAR(p.rect("q").x, 5, 0.02);
}

TEST(PositionedAnchors, ScopedAnchorsFollowChangesBelowTheScope) {
  Page p(std::string(kHead) + ".s{anchor-scope:--b}.q{position:absolute;left:anchor(--b right,1px);top:anchor(--b top,2px);width:5px;height:5px}</style>"
         "<div style='position:relative'><div class=s id=s1><div id=a1 style='anchor-name:--b;width:10px;height:10px'></div><div class=q id=q1></div></div>"
         "<div class=s id=s2><div id=a2 style='anchor-name:--b;width:10px;height:10px;margin-left:20px'></div><div class=q id=q2></div></div></div>");
  EXPECT_NEAR(p.rect("q1").x, 10, 0.02);
  EXPECT_NEAR(p.rect("q2").x, 30, 0.02);
  EXPECT_NEAR(p.rect("q2").y, 10, 0.02);
  p.setStyle("a1", "anchor-name:--b;width:40px;height:10px");
  EXPECT_NEAR(p.rect("q1").x, 40, 0.02);
  EXPECT_NEAR(p.rect("q2").x, 30, 0.02);
  // Out of the scope: then neither sees the other's, and the box outside does not have it either.
  p.setStyle("s2", "anchor-scope:none");
  EXPECT_NEAR(p.rect("q1").x, 40, 0.02);
  EXPECT_NEAR(p.rect("q2").x, 30, 0.02);
  p.setStyle("a2", "");
  EXPECT_NEAR(p.rect("q2").x, 1, 0.02);
  p.setStyle("s1", "display:none");
  p.setStyle("s1", "anchor-scope:all");
  EXPECT_NEAR(p.rect("q1").x, 40, 0.02);
}

TEST(PositionedAnchors, TransformOfTheAnchorMovesTheBox) {
  Page p(std::string(kHead) + "</style><div style='position:relative'><div id=a style='anchor-name:--a;width:10px;height:10px'></div>"
         "<div id=q style='position:absolute;left:anchor(--a right);top:0'></div></div>");
  EXPECT_NEAR(p.rect("q").x, 10, 0.02);
  p.setStyle("a", "anchor-name:--a;width:10px;height:10px;transform:translateX(100px)");
  EXPECT_NEAR(p.rect("q").x, 110, 0.02);
}

TEST(PositionedAnchors, ChangedTransformOfTheAnchorMovesTheBox) {
  // A change from one transform to another is no layout, but the box anchored to it must follow (LayoutObject::setStyle).
  Page p(std::string(kHead) + "</style><div style='position:relative'><div id=a style='anchor-name:--a;width:10px;height:10px;transform:translateX(100px)'></div>"
         "<div id=q style='position:absolute;left:anchor(--a right);top:0'></div></div>");
  EXPECT_NEAR(p.rect("q").x, 110, 0.02);
  p.setStyle("a", "anchor-name:--a;width:10px;height:10px;transform:translateX(50px)");
  EXPECT_NEAR(p.rect("q").x, 60, 0.02);
  p.setStyle("a", "anchor-name:--a;width:10px;height:10px;translate:5px");
  EXPECT_NEAR(p.rect("q").x, 15, 0.02);
}

// Each box looks below its own scope, and those of other scopes on the way cost one walk of a run's budget.
TEST(PositionedHostile, ManyScopesAndNamesOfOtherTrees) {
  std::string markup = std::string(kHead) + ".s{anchor-scope:--b}.a{anchor-name:--b;width:9px;height:2px}"
                       ".q{position:absolute;left:anchor(--b right,1px);top:anchor(--b top,2px);width:1px;height:1px}</style><div style='position:relative'>";
  for (int i = 0; i < 1500; ++i) markup += "<div class=s><div class=a></div><div class=q></div></div>";
  markup += "<div class=a></div>";
  for (int i = 0; i < 300; ++i) markup += "<div><template shadowrootmode=open><div style='anchor-name:--b;height:1px'></div></template></div><div class=q></div>";
  markup += "<div class=q id=last></div></div>";
  Page p(markup);
  EXPECT_NEAR(p.rect("last").x, 9, 0.02);
}
