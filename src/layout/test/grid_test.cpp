// Tests of the grid layout algorithm (WORKPLAN.md layout-grid). tests/probes/layout-grid holds what Chrome 156 makes of several
// hundred grids; the numbers in the other tests were read from Chrome on the same markup with tools/chrome/chrome_ref.mjs.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "base/json.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/grid/grid_placement.h"
#include "layout/grid/grid_resolved_value.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_input_node.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

constexpr const char* kPrelude =
    "<!doctype html><html><meta charset=utf-8><style>*{box-sizing:border-box}body{margin:0;font:16px/20px Helvetica}.g{display:grid}</style><body>";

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
  gfx::DoubleRect rectOf(const dom::Element& e) {
    const std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(*e.layoutObject(), kIncludeScroll | kIncludeSticky | kIncludeAnchorScroll);
    return quads.empty() ? gfx::DoubleRect() : quads[0].boundingBox();
  }
  gfx::DoubleRect rect(const char* id) { return rectOf(el(id)); }
  void setStyle(const char* id, const std::string& value) {
    ExceptionState es;
    el(id).setAttribute(AtomicString("style"), String::fromUtf8(value), es);
    relayout();
  }
  void relayout() {
    engine->recalcStyle();
    view->treeBuilder().update(*doc, engine->takeRecalcChanges());
    view->layout();
  }
  // The rectangles of all boxes below <body> in tree order.
  void forEachElement(const std::function<void(dom::Element&)>& f) {
    std::function<void(dom::Node&)> walk = [&](dom::Node& n) {
      for (dom::Node* c = n.firstChild(); c; c = c->nextSibling()) {
        if (!c->isElementNode()) continue;
        f(static_cast<dom::Element&>(*c));
        walk(*c);
      }
    };
    walk(*doc->body());
  }
};

#define EXPECT_RECT(actual, X, Y, W, H)                  \
  do {                                                   \
    const gfx::DoubleRect r_ = (actual);                 \
    EXPECT_NEAR(r_.x, static_cast<double>(X), 0.02);     \
    EXPECT_NEAR(r_.y, static_cast<double>(Y), 0.02);     \
    EXPECT_NEAR(r_.width, static_cast<double>(W), 0.02); \
    EXPECT_NEAR(r_.height, static_cast<double>(H), 0.02); \
  } while (false)

std::string readProbe(const char* name) {
  std::ifstream in(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-grid/" + name);
  std::stringstream buffer;
  buffer << in.rdbuf();
  return buffer.str();
}

std::vector<double> parseNumbers(const std::string& text) {
  std::vector<double> out;
  const char* p = text.c_str();
  char* end = nullptr;
  while (*p) {
    out.push_back(std::strtod(p, &end));
    p = *end ? end + 1 : end;
  }
  return out;
}

std::vector<std::string> split(const std::string& text, char separator) {
  std::vector<std::string> out;
  size_t start = 0;
  for (size_t at = text.find(separator); at != std::string::npos; at = text.find(separator, start)) {
    out.push_back(text.substr(start, at - start));
    start = at + 1;
  }
  out.push_back(text.substr(start));
  return out;
}

const PhysicalBoxFragment& fragmentOf(Page& p, const char* id) { return *p.box(id).firstFragment(); }
const GridLayoutData& gridData(Page& p, const char* id) { return *dynamic_cast<const GridLayoutData*>(fragmentOf(p, id).extensionData()); }

std::string resolved(Page& p, const char* id, bool columns) {
  const std::optional<String> value = resolvedGridTrackList(p.box(id), columns);
  return value ? value->toUtf8() : std::string("(none)");
}

}  // namespace

// --- Against Chrome ------------------------------------------------------------------------------------------------------

namespace {

int comparedWithProbe(const JsonValue& probe) {
  int failures = 0;
  for (const JsonValue& entry : probe.asArray()) {
    const std::string& line = entry.asString();
    const size_t newline = line.rfind('\n');
    const std::string markup = line.substr(0, newline);
    const std::vector<std::string> rects = split(line.substr(newline + 1), ';');
    Page p(markup);
    size_t index = 0;
    p.forEachElement([&](dom::Element& e) {
      if (e.localName() == "style" || e.localName() == "script") return;
      const size_t at = index++;
      const LayoutObject* object = e.layoutObject();
      // Inline boxes report what layout-inline-lines gives them, and an element in a box without layout has no box to ask.
      if (!object || !object->isBox() || at >= rects.size()) return;
      const std::vector<double> r = parseNumbers(rects[at]);
      const gfx::DoubleRect ours = p.rectOf(e);
      const bool same = std::abs(ours.x - r[0]) < 0.02 && std::abs(ours.y - r[1]) < 0.02 && std::abs(ours.width - r[2]) < 0.02 && std::abs(ours.height - r[3]) < 0.02;
      if (!same && ++failures <= 30) {
        printf("%s: element %zu ours [%g %g %g %g] chrome [%g %g %g %g]\n", markup.c_str(), at, ours.x, ours.y, ours.width, ours.height, r[0], r[1], r[2], r[3]);
      }
    });
  }
  return failures;
}

}  // namespace

TEST(GridProbe, EveryCaseAsChrome) {
  std::string error;
  const std::optional<JsonValue> probe = JsonValue::parse(readProbe("grid_cases.chrome.json"), &error);
  ASSERT_TRUE(probe.has_value());
  EXPECT_GT(probe->asArray().size(), 400u);
  EXPECT_EQ(comparedWithProbe(*probe), 0);
}

// GRID_EXTRA_PROBE names another capture in that format: how the numbers here were found, with generated grids.
TEST(GridProbe, ExtraCapture) {
  const char* const path = std::getenv("GRID_EXTRA_PROBE");
  if (!path) return;
  std::ifstream in(path);
  std::stringstream buffer;
  buffer << in.rdbuf();
  std::string error;
  const std::optional<JsonValue> probe = JsonValue::parse(buffer.str(), &error);
  ASSERT_TRUE(probe.has_value());
  EXPECT_EQ(comparedWithProbe(*probe), 0);
}

// --- Placement (§8) ------------------------------------------------------------------------------------------------------

namespace {

// A grid with the given container style and item styles; the rectangles of the items.
std::vector<gfx::DoubleRect> itemRects(const std::string& container, const std::vector<std::string>& items) {
  std::string markup = "<div class=g id=g style='" + container + "'>";
  for (size_t i = 0; i < items.size(); ++i) markup += "<div id=i" + std::to_string(i) + " style='" + items[i] + "'></div>";
  Page p(markup + "</div>");
  std::vector<gfx::DoubleRect> out;
  for (size_t i = 0; i < items.size(); ++i) out.push_back(p.rect(("i" + std::to_string(i)).c_str()));
  return out;
}

}  // namespace

TEST(GridPlacement, NamedLinesFromTracksAreasAndSpans) {
  const auto r = itemRects("grid-template-columns:[a] 10px [b c] 20px [a] 30px [d]", {"grid-column:b", "grid-column:a 2", "grid-column:a / d", "grid-column:span a / d", "grid-column:c / span d"});
  EXPECT_NEAR(r[0].x, 10, 0.02);
  EXPECT_NEAR(r[1].x, 30, 0.02);
  EXPECT_NEAR(r[2].width, 60, 0.02);
  EXPECT_NEAR(r[3].x, 30, 0.02);
  EXPECT_NEAR(r[3].width, 30, 0.02);
  EXPECT_NEAR(r[4].x, 10, 0.02);
  EXPECT_NEAR(r[4].width, 50, 0.02);
}

TEST(GridPlacement, ConflictHandling) {
  // §8.3.1: start past end swaps, equal lines lose the end line, two spans lose the end span, a named span against auto is 1.
  const auto r = itemRects("grid-template-columns:10px 20px 30px", {"grid-column:3/1", "grid-column:2/2", "grid-column:span 2/span 3;grid-row:5", "grid-column:span foo;grid-row:6"});
  EXPECT_NEAR(r[0].x, 0, 0.02);
  EXPECT_NEAR(r[0].width, 30, 0.02);
  EXPECT_NEAR(r[1].x, 10, 0.02);
  EXPECT_NEAR(r[1].width, 20, 0.02);
  EXPECT_NEAR(r[2].width, 30, 0.02);
  EXPECT_NEAR(r[3].width, 10, 0.02);
}

TEST(GridPlacement, ImplicitTracksCycleOutwardFromTheExplicitGrid) {
  // §7.6: forward from the first entry after the explicit grid, backward from the last before it.
  const auto r = itemRects("grid-template-columns:50px;grid-auto-columns:10px 20px 30px", {"grid-column:2", "grid-column:3", "grid-column:4", "grid-column:5", "grid-column:-2", "grid-column:-3", "grid-column:-4", "grid-column:-5"});
  EXPECT_NEAR(r[4].width, 50, 0.02);  // line -2 is the start of the explicit track
  EXPECT_NEAR(r[5].width, 30, 0.02);
  EXPECT_NEAR(r[6].width, 20, 0.02);
  EXPECT_NEAR(r[7].width, 10, 0.02);
  EXPECT_NEAR(r[0].width, 10, 0.02);
  EXPECT_NEAR(r[1].width, 20, 0.02);
  EXPECT_NEAR(r[2].width, 30, 0.02);
  EXPECT_NEAR(r[3].width, 10, 0.02);
  EXPECT_NEAR(r[7].x, 0, 0.02);
}

TEST(GridPlacement, SparseCursorOnlyMovesForwardDenseFillsHoles) {
  const std::vector<std::string> items = {"grid-column:span 2", "", "grid-column:span 3", "", ""};
  const auto sparse = itemRects("grid-template-columns:repeat(3,10px);grid-auto-rows:10px", items);
  EXPECT_NEAR(sparse[1].x, 20, 0.02);
  EXPECT_NEAR(sparse[2].y, 10, 0.02);
  EXPECT_NEAR(sparse[3].y, 20, 0.02);
  const std::vector<std::string> holes = {"grid-column:span 2", "grid-column:span 2", "", ""};
  const auto dense = itemRects("grid-template-columns:repeat(3,10px);grid-auto-rows:10px;grid-auto-flow:dense", holes);
  EXPECT_NEAR(dense[2].x, 20, 0.02);
  EXPECT_NEAR(dense[2].y, 0, 0.02);
  EXPECT_NEAR(dense[3].x, 20, 0.02);
  EXPECT_NEAR(dense[3].y, 10, 0.02);
  const auto sparse2 = itemRects("grid-template-columns:repeat(3,10px);grid-auto-rows:10px", holes);
  EXPECT_NEAR(sparse2[2].x, 20, 0.02);
  EXPECT_NEAR(sparse2[2].y, 10, 0.02);
}

TEST(GridPlacement, OrderIsDocumentOrderOfTheFlow) {
  const auto r = itemRects("grid-template-columns:repeat(3,10px)", {"order:2", "order:-1", ""});
  EXPECT_NEAR(r[1].x, 0, 0.02);
  EXPECT_NEAR(r[2].x, 10, 0.02);
  EXPECT_NEAR(r[0].x, 20, 0.02);
}

TEST(GridPlacement, HugeLinesAndSpansStayBounded) {
  // Lines are clamped to what the engine honours, spans follow: no huge allocation, and all items placed.
  const std::vector<std::string> items = {"grid-column:9999999", "grid-column:-9999999", "grid-row:span 9999999", "grid-column:1/9999999;grid-row:-9999999/9999999", "grid-column:foo 9999999", "grid-column:span foo 9999999/foo -9999999"};
  const auto r = itemRects("grid-template-columns:repeat(9999,1px)", items);
  EXPECT_EQ(r.size(), items.size());
  EXPECT_GE(r[0].x, 0.0);
}

// --- Track sizing (§12) --------------------------------------------------------------------------------------------------

TEST(GridTracks, FlexShareLeftoverIsCarriedToTheNextTrack) {
  // Chrome: 100 / 3 in 1/64 px: 33.328125, 33.328125, 33.34375; the tracks add up to the container.
  Page p("<div class=g id=g style='width:100px;grid-template-columns:1fr 1fr 1fr'><i></i><i></i><i></i></div>");
  const GridLayoutData& d = gridData(p, "g");
  ASSERT_EQ(d.columnSizes.size(), 3u);
  EXPECT_EQ(d.columnSizes[0] + d.columnSizes[1] + d.columnSizes[2], LayoutUnit(100));
  EXPECT_EQ(d.columnSizes[0], LayoutUnit::fromRawValue(2133));
  EXPECT_EQ(d.columnSizes[2], LayoutUnit::fromRawValue(2134));
}

TEST(GridTracks, LayoutDataHasWhatResolvedValuesNeed) {
  Page p("<div class=g id=g style='width:320px;height:90px;grid-template-columns:100px 1fr;grid-template-rows:20px 30px;gap:10px 20px;justify-content:start;padding:5px;border:1px solid'><i></i><i style='grid-row:2;grid-column:2'></i></div>");
  const GridLayoutData& d = gridData(p, "g");
  ASSERT_EQ(d.columnSizes.size(), 2u);
  ASSERT_EQ(d.rowSizes.size(), 2u);
  EXPECT_EQ(d.columnSizes[0], LayoutUnit(100));
  EXPECT_EQ(d.columnSizes[1], LayoutUnit(188));  // 320 - 12 (borders and padding) - 100 - 20
  EXPECT_EQ(d.rowSizes[1], LayoutUnit(30));
  EXPECT_EQ(d.columnPositions[1], LayoutUnit(126));
  EXPECT_EQ(d.rowPositions[1], LayoutUnit(36));
  EXPECT_EQ(d.columnGap, LayoutUnit(20));
  EXPECT_EQ(d.rowGap, LayoutUnit(10));
  ASSERT_EQ(d.itemAreas.size(), 2u);
  EXPECT_EQ(d.itemAreas[1], (std::pair<int, int>{1, 1}));
}

TEST(GridTracks, ResolvedTrackListsAsChrome) {
  Page p("<div class=g id=a style='width:300px;grid-template-columns:[a] 1fr [b] repeat(2,[c] 20% [d]);grid-auto-rows:40px'><i></i><i></i><i></i><i></i></div>"
         "<div class=g id=b style='width:300px;height:100px;grid-template-columns:repeat(auto-fit,50px) 30px;gap:10px'><i></i></div>"
         "<div class=g id=c style='width:300px;grid-template-columns:50px'><i style='grid-column:-3'></i></div>"
         "<div class=g id=d style='width:300px;grid-template-columns:subgrid [a] [b]'><i></i></div>"
         "<div class=g style='grid-template-columns:50px 50px [z] 50px'><div class=g id=e style='grid-column:1/-1;grid-template-columns:subgrid [a] [b]'><i></i></div></div>"
         "<div class=g id=f style='width:300px'></div>");
  EXPECT_EQ(resolved(p, "a", true), "[a] 180px [b c] 60px [d c] 60px [d]");
  EXPECT_EQ(resolved(p, "a", false), "40px 40px");
  EXPECT_EQ(resolved(p, "b", true), "50px 0px 0px 0px 30px");
  EXPECT_EQ(resolved(p, "c", true), "250px 50px");
  EXPECT_EQ(resolved(p, "d", true), "none");  // `subgrid` without a parent grid, whatever tracks it has made
  EXPECT_EQ(resolved(p, "e", true), "subgrid [a] [b] [] []");
  EXPECT_EQ(resolved(p, "f", true), "(none)");
}

TEST(GridTracks, ScrollContainerReachesItsTracksAndThePaddingAfterThem) {
  // Chrome's scrollWidth and scrollHeight: 320 and 420. A grid that does not scroll passes nothing on.
  Page p("<div class=g id=g style='width:100px;height:100px;overflow:auto;padding:10px;grid-template-columns:300px;grid-template-rows:400px'></div>"
         "<div id=o style='overflow:auto;width:100px;height:100px'><div class=g id=v style='width:50px;height:50px;padding:10px;grid-template-columns:300px;grid-template-rows:400px'></div></div>"
         "<div class=g id=r style='width:100px;height:100px;overflow:auto;direction:rtl;grid-template-columns:300px'></div>"
         "<div class=g id=c style='width:100px;height:100px;overflow:auto;grid-template-columns:repeat(auto-fit,300px)'></div>");
  EXPECT_EQ(fragmentOf(p, "g").scrollableOverflow().width(), LayoutUnit(320));
  EXPECT_EQ(fragmentOf(p, "g").scrollableOverflow().height(), LayoutUnit(420));
  EXPECT_EQ(fragmentOf(p, "o").scrollableOverflow().width(), LayoutUnit(100));
  EXPECT_EQ(fragmentOf(p, "r").scrollableOverflow().width(), LayoutUnit(300));
  EXPECT_EQ(fragmentOf(p, "r").scrollableOverflow().x(), LayoutUnit(-200));
  EXPECT_EQ(fragmentOf(p, "c").scrollableOverflow().width(), LayoutUnit(100));
}

// --- Alignment and baselines (§10) -----------------------------------------------------------------------------------------

TEST(GridBaselines, ContainerBaselinesComeFromTheFirstAndLastItems) {
  Page p("<div class=g id=g style='grid-template-columns:100px 100px'><div style='height:40px'></div><div>x</div><div>y</div><div style='height:50px'></div></div>"
         "<div class=g id=e style='grid-template-columns:100px'></div>");
  const PhysicalBoxFragment& f = fragmentOf(p, "g");
  ASSERT_TRUE(f.firstBaseline().has_value());
  EXPECT_EQ(*f.firstBaseline(), LayoutUnit(40));  // the first item has no line: its box
  ASSERT_TRUE(f.lastBaseline().has_value());
  EXPECT_EQ(*f.lastBaseline(), LayoutUnit(90));
  EXPECT_FALSE(fragmentOf(p, "e").firstBaseline().has_value());
}

TEST(GridBaselines, LayoutContainmentHasNone) {
  Page p("<div class=g id=g style='contain:layout;grid-template-columns:100px'><div>x</div></div>");
  EXPECT_FALSE(fragmentOf(p, "g").firstBaseline().has_value());
}

// --- Absolutely positioned boxes (§10.1-§10.2) -------------------------------------------------------------------------------

TEST(GridAbspos, CandidatesGoPastAGridThatIsNotTheContainingBlock) {
  Page p("<div id=c style='position:relative;width:500px;height:500px'><div class=g style='grid-template-columns:100px;grid-template-rows:60px'><div id=a style='position:absolute;grid-column:1;left:5px;top:6px;width:10px;height:10px'></div></div></div>");
  EXPECT_RECT(p.rect("a"), 5, 6, 10, 10);
}

TEST(GridAbspos, DescendantInAGridArea) {
  // §10.1 goes by the containing block, not the parent.
  Page p("<div class=g style='position:relative;grid-template-columns:100px 100px;grid-template-rows:60px'><div><div id=a style='position:absolute;grid-column:2/3;left:0;right:0;top:0;bottom:0'></div></div></div>");
  EXPECT_RECT(p.rect("a"), 100, 0, 100, 60);
}

TEST(GridAnchors, AnchorsInItemsAndAreasReachTheGridFragment) {
  // CSS Anchor Positioning 1 §2: anchors of the items' subtrees and of out-of-flow boxes the grid places in its areas, in the
  // grid's coordinates, for OutOfFlowLayoutPart further up.
  Page p("<div class=g id=g style='position:relative;grid-template-columns:100px 100px;grid-template-rows:60px 60px;padding:5px'>"
         "<div></div><div style='padding:7px'><span id=x style='display:block;height:4px;anchor-name:--x'></span></div>"
         "<div id=y style='position:absolute;grid-column:2/3;grid-row:2/3;inset:0;anchor-name:--y'></div></div>");
  const AnchorQuery* query = fragmentOf(p, "g").anchorQuery();
  ASSERT_TRUE(query != nullptr);
  const AnchorReference* x = query->find(AtomicString("--x"));
  ASSERT_TRUE(x != nullptr);
  EXPECT_EQ(x->anchor, p.el("x").layoutObject());
  EXPECT_EQ(x->rect, (PhysicalRect{{LayoutUnit(112), LayoutUnit(12)}, {LayoutUnit(86), LayoutUnit(4)}}));
  const AnchorReference* y = query->find(AtomicString("--y"));
  ASSERT_TRUE(y != nullptr);
  EXPECT_TRUE(y->isOutOfFlow);
  EXPECT_EQ(y->rect, (PhysicalRect{{LayoutUnit(105), LayoutUnit(65)}, {LayoutUnit(100), LayoutUnit(60)}}));
}

TEST(GridAbspos, StaticPositionAgainstAnOuterContainingBlock) {
  TEST_SKIP_UNTIL("layout-positioned");  // the wave-0 OutOfFlowLayoutPart does not read StaticPosition::edges
  Page p("<div class=g style='width:300px;height:200px;grid-template-columns:100px;grid-template-rows:60px'><div id=a style='position:absolute;width:10px;height:10px;justify-self:center;align-self:center'></div></div>");
  EXPECT_RECT(p.rect("a"), 145, 95, 10, 10);
}

// --- Subgrids (§9) -----------------------------------------------------------------------------------------------------------

TEST(GridSubgrid, NewParentTracksReachAnUnchangedSubgrid) {
  // The subgrid's own space stays the same: only the tracks it shares say what has changed.
  Page p("<div class=g id=g style='grid-template-columns:100px 100px;width:200px'><div class=g id=s style='grid-column:span 2;grid-template-columns:subgrid'><div id=a></div><div id=b></div></div></div>");
  EXPECT_RECT(p.rect("b"), 100, 0, 100, 0);
  p.setStyle("g", "grid-template-columns:50px 150px;width:200px");
  EXPECT_RECT(p.rect("a"), 0, 0, 50, 0);
  EXPECT_RECT(p.rect("b"), 50, 0, 150, 0);
}

TEST(GridSubgrid, MeasuringWithOtherTracksLeavesTheFragmentTreeAlone) {
  // A measuring pass of the parent in a flex container or a grid must leave the subgrid's result to what the tree still holds.
  Page p("<div class=g id=o style='grid-template-columns:auto;grid-template-rows:auto'><div class=g id=g style='grid-template-columns:1fr 1fr'><div class=g id=s style='grid-column:span 2;grid-template-columns:subgrid'><div id=a>x</div><div id=b>y</div></div></div></div>");
  const gfx::DoubleRect before = p.rect("b");
  EXPECT_RECT(before, 640, 0, 640, 20);
  // The inner grid at another width, in the Measure slot.
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, WritingDirectionMode(WritingMode::HorizontalTb, TextDirection::Ltr), true);
  b.setAvailableSize({LayoutUnit(100), kIndefiniteSize});
  b.setPercentageResolutionSize({LayoutUnit(100), kIndefiniteSize});
  b.setCacheSlot(CacheSlot::Measure);
  (void)BlockNode(&p.box("g")).layout(b.toConstraintSpace());
  EXPECT_TRUE(p.box("s").firstFragment() != nullptr);
  EXPECT_RECT(p.rect("b"), 640, 0, 640, 20);
}

TEST(GridSubgrid, MarginBorderPaddingAndGapsCountForTheSharedTracks) {
  Page p("<div class=g id=g style='grid-template-columns:auto auto;width:max-content;column-gap:10px'><div class=g id=s style='grid-column:span 2;grid-template-columns:subgrid;column-gap:30px;padding:0 5px;margin:0 3px'><div id=a style='width:50px'></div><div id=b style='width:60px'></div></div></div>");
  // Track 1: 3 + 5 + 50 + (30 - 10) / 2. Track 2: 10 + 60 + 5 + 3. Gap 10.
  EXPECT_EQ(gridData(p, "g").columnSizes[0], LayoutUnit(68));
  EXPECT_EQ(gridData(p, "g").columnSizes[1], LayoutUnit(78));
  EXPECT_RECT(p.rect("a"), 8, 0, 50, 0);
  EXPECT_RECT(p.rect("b"), 88, 0, 60, 0);
}

TEST(GridSubgrid, ForcedIndependentMeansNoSubgrid) {
  Page p("<div class=g style='grid-template-columns:50px 60px'><div class=g id=s style='grid-column:span 2;grid-template-columns:subgrid;contain:layout'><div id=a></div><div id=b></div></div></div>");
  EXPECT_RECT(p.rect("s"), 0, 0, 110, 0);
  EXPECT_RECT(p.rect("a"), 0, 0, 110, 0);
}

TEST(GridSubgrid, DeepChainSharesOneAxis) {
  std::string open, close;
  for (int i = 0; i < 40; ++i) {
    open += "<div class=g style='grid-column:span 2;grid-template-columns:subgrid'>";
    close += "</div>";
  }
  Page p("<div class=g id=g style='grid-template-columns:auto auto;width:max-content'>" + open + "<div id=a style='width:70px'></div><div id=b style='width:30px'></div>" + close + "</div>");
  EXPECT_EQ(gridData(p, "g").columnSizes[0], LayoutUnit(70));
  EXPECT_RECT(p.rect("b"), 70, 0, 30, 0);
}

// --- Incremental layout ---------------------------------------------------------------------------------------------------

namespace {

constexpr const char* kContainerStyles[] = {
    "grid-template-columns:100px 1fr;width:400px",
    "grid-template-columns:repeat(auto-fit,minmax(80px,1fr));width:300px;gap:5px",
    "grid-template-columns:auto auto;grid-template-rows:auto auto;height:200px",
    "grid-template-columns:1fr 1fr;align-items:baseline;justify-content:center;width:300px",
    "grid-template-rows:30px 30px;grid-auto-flow:column;grid-auto-columns:max-content",
    "display:inline-grid;grid-template-columns:50% 50%",
    "direction:rtl;grid-template-columns:50px 80px;width:200px",
    "writing-mode:vertical-rl;grid-template-columns:50px 80px;height:300px",
};
constexpr const char* kItemStyles[] = {
    "", "width:50px", "height:40px", "grid-column:2", "grid-row:2", "grid-column:span 2", "justify-self:center", "align-self:end",
    "margin:5px", "padding:3px", "position:relative;left:3px", "position:absolute;grid-column:1;left:0;top:0;width:5px;height:5px",
    "display:none", "order:2", "aspect-ratio:2/1", "min-width:0;overflow:hidden", "font-size:30px", "writing-mode:vertical-rl",
};

uint32_t nextRandom(uint32_t& seed) {
  seed = seed * 1664525u + 1013904223u;
  return seed >> 8;
}

std::string pageMarkup(const std::string& container, const std::string (&items)[5]) {
  std::string markup = "<div class=g id=g style='position:relative;" + container + "'>";
  for (int i = 0; i < 4; ++i) markup += "<div id=i" + std::to_string(i) + " style='" + items[i] + "'>text</div>";
  markup += "<div class=g id=s style='grid-column:1/-1;grid-template-columns:subgrid'><div id=i4>a</div><div id=i5>b</div></div>";
  markup += "<div class=g id=n><div class=g id=m><div id=i6 style='" + items[4] + "'>text</div></div></div>";
  return markup + "</div>";
}

}  // namespace

// Changing styles one by one has to end up where a fresh layout of the result does.
TEST(GridIncremental, RandomStyleChangesMatchAFreshLayout) {
  for (uint32_t startSeed : {1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u}) {
    uint32_t seed = startSeed;
    std::string container = kContainerStyles[0];
    std::string items[5];
    Page live(pageMarkup(container, items));
    for (int step = 0; step < 30; ++step) {
      const uint32_t what = nextRandom(seed) % 6;
      if (what == 0) {
        container = kContainerStyles[nextRandom(seed) % std::size(kContainerStyles)];
        live.setStyle("g", "position:relative;" + container);
      } else if (what <= 4) {
        const int index = static_cast<int>(nextRandom(seed) % 5);
        items[index] = kItemStyles[nextRandom(seed) % std::size(kItemStyles)];
        live.setStyle(index == 4 ? "i6" : ("i" + std::to_string(index)).c_str(), items[index]);
      } else {
        live.setStyle("s", std::string("grid-column:1/-1;grid-template-columns:subgrid;padding:") + std::to_string(nextRandom(seed) % 8) + "px");
        live.setStyle("s", "grid-column:1/-1;grid-template-columns:subgrid");
      }
      Page fresh(pageMarkup(container, items));
      for (const char* id : {"g", "i0", "i1", "i2", "i3", "s", "i4", "i5", "n", "m", "i6"}) {
        if (!fresh.el(id).layoutObject() || !live.el(id).layoutObject()) continue;
        const gfx::DoubleRect a = live.rect(id), b = fresh.rect(id);
        const bool same = std::abs(a.x - b.x) < 0.02 && std::abs(a.y - b.y) < 0.02 && std::abs(a.width - b.width) < 0.02 && std::abs(a.height - b.height) < 0.02;
        if (!same) printf("seed %u step %d %s live [%g %g %g %g] fresh [%g %g %g %g]\n  %s\n", startSeed, step, id, a.x, a.y, a.width, a.height, b.x, b.y, b.width, b.height, pageMarkup(container, items).c_str());
        EXPECT_TRUE(same);
      }
    }
  }
}

TEST(GridIncremental, ItemStyleChangeRelaysOutTheGrid) {
  Page p("<div class=g id=g style='grid-template-columns:auto 1fr'><div id=a style='width:50px'></div><div id=b></div></div>");
  EXPECT_RECT(p.rect("b"), 50, 0, 1230, 0);
  p.setStyle("a", "width:100px");
  EXPECT_RECT(p.rect("b"), 100, 0, 1180, 0);
  p.setStyle("a", "width:100px;grid-column:2");
  EXPECT_RECT(p.rect("a"), 0, 0, 100, 0);  // the auto track is empty, and what comes first takes the next free cell
}

// --- Hostile input ----------------------------------------------------------------------------------------------------------

TEST(GridHostile, ExtremeValuesDoNotCrash) {
  const char* const pages[] = {
      "<div class=g style='grid-template-columns:repeat(10000,1fr);grid-template-rows:repeat(10000,1px)'><div style='grid-column:1/-1;grid-row:1/-1'>x</div></div>",
      "<div class=g style='grid-template-columns:repeat(auto-fill,0.001px);width:1e7px'><div>x</div></div>",
      "<div class=g style='grid-template-columns:repeat(auto-fill,minmax(1px,1fr));width:100000px;gap:1px'><div>x</div></div>",
      "<div class=g style='grid-template-columns:1e30px 1e30px;gap:1e30px;padding:1e30px'><div style='margin:1e30px;width:1e30px;height:1e30px'>x</div></div>",
      "<div class=g style='grid-template-columns:1e30fr 1e-30fr;width:100px'><div>x</div><div>y</div></div>",
      "<div class=g style='display:inline-grid;grid-template-columns:1e30fr 1e-30fr'><div style='width:100px'>x</div><div style='width:100px'>y</div></div>",
      "<div class=g style='grid-template-columns:0fr 0fr;width:100px'><div>x</div><div>y</div></div>",
      "<div class=g style='grid-template-columns:minmax(1e30px,0px);grid-template-rows:minmax(-5px,5px)'><div>x</div></div>",
      "<div class=g style='grid-template-columns:calc(100% - 1e30px) calc(1e30px + 100%);width:0'><div>x</div></div>",
      "<div class=g style='grid-template-columns:fit-content(1e30px) fit-content(0);width:0;height:0'><div>x</div><div>y</div></div>",
      "<div class=g style='width:-1px;height:-1px;grid-template-rows:50% 50%;gap:50%'><div>x</div><div>y</div></div>",
      "<div class=g style='gap:1000%;grid-template-columns:repeat(100,1%)'><div>x</div></div>",
      "<div class=g style='grid-template-columns:50px;grid-template-rows:50px;writing-mode:vertical-rl;direction:rtl'><div style='writing-mode:sideways-lr;direction:rtl;justify-self:baseline;align-self:last baseline'>x</div></div>",
      "<div class=g style='grid-template-areas:\"a a\" \"a b\"'><div style='grid-area:a'>x</div></div>",
      "<div class=g style='grid-area:a;position:absolute;grid-column:-99999/99999;top:-1e30px;bottom:1e30px'><div style='position:absolute;grid-area:9999/9999/-9999/-9999;inset:1e30px'>x</div></div>",
      "<div class=g style='position:relative'><div style='position:absolute;grid-column:foo;grid-row:bar 5 / baz -5;width:1e30px;margin:auto;inset:0;aspect-ratio:1e30/1'>x</div></div>",
      "<div class=g style='grid-template-columns:subgrid subgrid repeat(auto-fill,[a]) repeat(3,[b])'><div class=g style='grid-template-rows:subgrid repeat(auto-fill,[x] [y]);grid-template-columns:subgrid'><div class=g style='grid-template-columns:subgrid;grid-template-rows:subgrid'>x</div></div></div>",
      "<div class=g style='grid-template-columns:1fr'><div class=g style='grid-column:1/99;grid-template-columns:subgrid;writing-mode:vertical-rl;grid-template-rows:subgrid;direction:rtl'><div class=g style='grid-area:1/1/99/99;grid-template-columns:subgrid;grid-template-rows:subgrid;margin:-1e30px;padding:1e30px;gap:1e30px'><div style='grid-area:-99/-99/99/99;justify-self:baseline;align-self:baseline'>x</div></div></div></div>",
      "<div class=g style='contain:size;content-visibility:hidden;grid-template-columns:repeat(auto-fill,1px)'><div>x</div></div>",
      "<div class=g style='aspect-ratio:1e30/1e-30;grid-template-rows:1fr'><div style='aspect-ratio:1e-30/1e30;align-self:stretch'></div></div>",
  };
  for (const char* markup : pages) {
    Page p(markup);
    EXPECT_TRUE(p.doc->body()->layoutObject() != nullptr);
  }
}

TEST(GridHostile, ManyItemsStayFast) {
  // No quadratic placement and no quadratic sizing: each of these takes well under a second when things are right.
  const auto items = [](int count, const std::string& style) {
    std::string markup;
    for (int i = 0; i < count; ++i) markup += "<div style='" + style + "'></div>";
    return markup;
  };
  const std::string pages[] = {
      "<div class=g style='grid-template-columns:repeat(3,1fr)'>" + items(3000, "") + "</div>",
      "<div class=g style='grid-template-columns:repeat(3,1fr);grid-auto-flow:dense'>" + items(3000, "grid-column:1") + "</div>",
      "<div class=g style='grid-template-columns:repeat(3,auto);grid-auto-flow:dense'>" + items(3000, "grid-column:span 2") + "</div>",
      "<div class=g style='grid-auto-flow:column'>" + items(3000, "") + "</div>",
      "<div class=g style='grid-template-columns:repeat(1000,auto)'>" + items(1000, "grid-column:1/-1") + "</div>",
      "<div class=g style='grid-template-rows:repeat(1000,auto)'>" + items(1000, "grid-row:1/-1") + "</div>",
      "<div class=g>" + items(500, "grid-row:span 1000") + "</div>",
  };
  for (const std::string& markup : pages) {
    const auto start = std::chrono::steady_clock::now();
    Page p(markup);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    EXPECT_LT(seconds, 20.0);
  }
}

TEST(GridHostile, DeepNestingStaysLinear) {
  // Items that stretch have two spaces: measured with an indefinite block size, laid out with a definite one. A measuring pass
  // must not lay its items out as well, or each level doubles the work.
  std::string open, close;
  for (int i = 0; i < 60; ++i) {
    open += "<div class=g style='align-items:stretch'>";
    close += "</div>";
  }
  const auto start = std::chrono::steady_clock::now();
  Page p(open + "<div id=a>x</div>" + close);
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 20.0);
  EXPECT_RECT(p.rect("a"), 0, 0, 1280, 20);
}

TEST(GridHostile, NestingThatDependsOnItsRowsStaysBounded) {
  // Min- and max-content sizes that go by the block size are not cached on the box, and §12.1 asks for them again in a second pass.
  const auto nest = [](const std::string& open, const std::string& leaf, int depth) {
    std::string markup, close;
    for (int i = 0; i < depth; ++i) {
      markup += open;
      close += "</div>";
    }
    return markup + leaf + close;
  };
  const std::string pages[] = {
      nest("<div class=g>", "<div style='aspect-ratio:2/1'>x</div>", 40),
      nest("<div class=g style='grid-template-columns:auto auto'>", "<div style='aspect-ratio:2/1'>x</div>", 40),
      nest("<div class=g style='display:inline-grid'>", "<div style='aspect-ratio:2/1'>x</div>", 40),
      nest("<div class=g><div>", "<div style='aspect-ratio:2/1'>x</div></div>", 20),
      nest("<div class=g>", "<div style='writing-mode:vertical-rl'>x</div>", 40),
      nest("<div class=g style='align-items:baseline'>", "<div style='writing-mode:vertical-rl'>x</div>", 40),
      nest("<div class=g style='grid-column:span 2;grid-template-columns:subgrid;grid-template-rows:auto auto'>", "<div>x</div>", 30),
      nest("<div class=g style='grid-row:span 2;grid-column:span 2;grid-template-rows:subgrid'>", "<div>x</div>", 30),
  };
  for (const std::string& markup : pages) {
    const auto start = std::chrono::steady_clock::now();
    Page p(markup);
    EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 20.0);
  }
}

TEST(GridHostile, SubgridsTakingTurnsInTheirAxes) {
  std::string markup, close;
  for (int i = 0; i < 24; ++i) {
    markup += i % 2 ? "<div class=g style='grid-row:span 2;grid-template-rows:subgrid;grid-template-columns:auto auto'>"
                    : "<div class=g style='grid-column:span 2;grid-template-columns:subgrid;grid-template-rows:auto auto'>";
    close += "</div>";
  }
  const auto start = std::chrono::steady_clock::now();
  Page p("<div class=g style='grid-template-columns:auto auto;grid-template-rows:auto auto'>" + markup + "<div>x</div><div>y</div><div>z</div>" + close + "</div>");
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 20.0);
}

// --- Fragmentation (§13) -------------------------------------------------------------------------------------------------

namespace {

struct FragmentCase {
  std::string markup;
  bool needsBlockBreaks = false;  // '!': block items break inside in Chrome
  std::vector<std::vector<double>> fragments;
  std::vector<std::pair<std::string, std::vector<std::vector<double>>>> items;
};

std::vector<FragmentCase> readFragmentCases() {
  std::string error;
  const std::optional<JsonValue> probe = JsonValue::parse(readProbe("grid_fragmentation.chrome.json"), &error);
  std::vector<FragmentCase> out;
  if (!probe) return out;
  for (const JsonValue& entry : probe->asArray()) {
    const std::vector<std::string> lines = split(entry.asString(), '\n');
    if (lines.size() != 3) continue;
    FragmentCase c;
    c.needsBlockBreaks = !lines[0].empty() && lines[0][0] == '!';
    c.markup = c.needsBlockBreaks ? lines[0].substr(1) : lines[0];
    for (const std::string& rect : split(lines[1], ';')) c.fragments.push_back(parseNumbers(rect));
    for (const std::string& item : split(lines[2], ';')) {
      const size_t equals = item.find('=');
      if (equals == std::string::npos) continue;
      std::vector<std::vector<double>> rects;
      for (const std::string& rect : split(item.substr(equals + 1), '/')) rects.push_back(parseNumbers(rect));
      c.items.emplace_back(item.substr(0, equals), std::move(rects));
    }
    out.push_back(std::move(c));
  }
  return out;
}

ConstraintSpace columnSpace(LayoutUnit offset, FragmentationType type = FragmentationType::Columns, LayoutUnit fragmentainer = LayoutUnit(50),
                            CacheSlot slot = CacheSlot::Layout) {
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, WritingDirectionMode(WritingMode::HorizontalTb, TextDirection::Ltr), true);
  b.setAvailableSize({LayoutUnit(100), kIndefiniteSize});
  b.setPercentageResolutionSize({LayoutUnit(100), kIndefiniteSize});
  b.setInlineAutoBehavior(AutoSizeBehavior::StretchImplicit);
  b.setFragmentationType(type);
  b.setFragmentainerBlockSize(fragmentainer);
  b.setFragmentainerOffset(offset);
  b.setCacheSlot(slot);
  return b.toConstraintSpace();
}

// What a multicol container of 100px wide columns would do with the grid: lay it out once per column until it is done, the
// first one taken up to `offset` already.
std::vector<RefPtr<const LayoutResult>> layOutInColumns(LayoutBox& grid, LayoutUnit offset, FragmentationType type = FragmentationType::Columns,
                                                        LayoutUnit fragmentainer = LayoutUnit(50), size_t limit = 50) {
  std::vector<RefPtr<const LayoutResult>> out;
  RefPtr<const BlockBreakToken> token;
  while (out.size() < limit) {
    out.push_back(BlockNode(&grid).layout(columnSpace(out.empty() ? offset : LayoutUnit(), type, fragmentainer), token.get()));
    token = out.back()->fragment().breakToken();
    if (!token) break;
  }
  return out;
}

int comparedWithFragmentProbe(const FragmentCase& c) {
  Page p("<div style='width:100px'>" + c.markup + "</div>");
  const std::vector<RefPtr<const LayoutResult>> results = layOutInColumns(p.box("g"), LayoutUnit(c.fragments[0][1]));
  int failures = 0;
  const auto fail = [&](const std::string& what) {
    if (++failures <= 10) printf("%s: %s\n", c.markup.c_str(), what.c_str());
  };
  const auto near = [](double a, double b) { return std::abs(a - b) < 0.02; };
  if (results.size() != c.fragments.size()) fail("ours has " + std::to_string(results.size()) + " fragments, chrome " + std::to_string(c.fragments.size()));
  for (size_t k = 0; k < results.size() && k < c.fragments.size(); ++k) {
    const PhysicalSize size = results[k]->fragment().size();
    if (!near(size.width.toDouble(), c.fragments[k][2]) || !near(size.height.toDouble(), c.fragments[k][3]))
      fail("fragment " + std::to_string(k) + " is " + std::to_string(size.width.toDouble()) + "x" + std::to_string(size.height.toDouble()));
  }
  for (const auto& [id, rects] : c.items) {
    const LayoutObject* object = p.el(id.c_str()).layoutObject();
    // Our fragments of the item where Chrome's columns put the grid's.
    std::vector<std::vector<double>> ours;
    for (size_t k = 0; k < results.size() && k < c.fragments.size(); ++k) {
      for (const PhysicalFragmentLink& link : results[k]->fragment().children()) {
        if (link.fragment->layoutObject() != object) continue;
        ours.push_back({c.fragments[k][0] + link.offset.left.toDouble(), c.fragments[k][1] + link.offset.top.toDouble(),
                        link.fragment->size().width.toDouble(), link.fragment->size().height.toDouble()});
      }
    }
    // An item Chrome breaks that cannot break here yet is compared where it starts.
    const bool whole = ours.size() == rects.size();
    if (!whole && !(ours.size() == 1 && rects.size() > 1)) {
      fail(id + ": ours has " + std::to_string(ours.size()) + " fragments, chrome " + std::to_string(rects.size()));
      continue;
    }
    for (size_t r = 0; r < (whole ? ours.size() : 1); ++r) {
      const std::vector<double>& o = ours[r];
      const std::vector<double>& e = rects[r];
      if (!near(o[0], e[0]) || !near(o[1], e[1]) || !near(o[2], e[2]) || (whole && !near(o[3], e[3]))) {
        char buffer[160];
        snprintf(buffer, sizeof buffer, "%s[%zu] ours [%g %g %g %g] chrome [%g %g %g %g]", id.c_str(), r, o[0], o[1], o[2], o[3], e[0], e[1], e[2], e[3]);
        fail(buffer);
      }
    }
  }
  return failures;
}

}  // namespace

TEST(GridFragmentation, RowsInColumnsAsChrome) {
  const std::vector<FragmentCase> cases = readFragmentCases();
  EXPECT_GT(cases.size(), 40u);
  int failures = 0;
  for (const FragmentCase& c : cases) {
    if (!c.needsBlockBreaks) failures += comparedWithFragmentProbe(c);
  }
  EXPECT_EQ(failures, 0);
}

TEST(GridFragmentation, BlockItemsBreakingInsideAsChrome) {
  TEST_SKIP_UNTIL("layout-multicol-fragmentation");  // block flow does not break yet: Chrome's extra fragments hold the rest of the items
  int failures = 0;
  for (const FragmentCase& c : readFragmentCases()) {
    if (c.needsBlockBreaks) failures += comparedWithFragmentProbe(c);
  }
  EXPECT_EQ(failures, 0);
}

TEST(GridFragmentation, ItemsThatBreakGoOnInTheNextFragment) {
  // A grid item that is a grid breaks between its own rows; its break token is a child token of the outer grid's, and the
  // outer grid lays out the rest of it at the top of the next fragment.
  Page p("<div style='width:100px'><div class=g id=g style='grid-template-rows:30px 30px'><div id=a></div>"
         "<div class=g id=b style='grid-template-rows:15px 15px'><div id=b1 style='overflow:auto'></div><div id=b2 style='overflow:auto'></div></div></div></div>");
  const std::vector<RefPtr<const LayoutResult>> results = layOutInColumns(p.box("g"), LayoutUnit());
  ASSERT_EQ(results.size(), 2u);
  const BlockBreakToken* token = results[0]->fragment().breakToken();
  ASSERT_TRUE(token != nullptr);
  EXPECT_EQ(token->consumedBlockSize(), LayoutUnit(50));
  EXPECT_EQ(token->sequenceNumber(), 1u);
  ASSERT_EQ(token->childBreakTokens().size(), 1u);
  EXPECT_EQ(&dynamic_cast<const BlockBreakToken&>(*token->childBreakTokens()[0]).box(), &p.box("b"));
  // b2 (monolithic) does not fit after b1: it goes to the next column, with the rest of b.
  EXPECT_EQ(p.box("b").layoutResults().size(), 2u);
  const PhysicalBoxFragment& second = results[1]->fragment();
  ASSERT_EQ(second.children().size(), 1u);
  EXPECT_EQ(second.children()[0].fragment->layoutObject(), p.el("b").layoutObject());
  EXPECT_EQ(second.children()[0].offset, (PhysicalOffset{LayoutUnit(), LayoutUnit()}));
  EXPECT_FALSE(second.isFirstForNode());
  EXPECT_TRUE(second.isLastForNode());
}

TEST(GridFragmentation, EdgesAndTrackPositionsPerFragment) {
  // CSS Fragmentation 3 §5.4 slice: the block-start border and padding are in the first fragment, the block-end ones in the last.
  Page p("<div style='width:100px'><div class=g id=g style='grid-template-rows:30px 30px;border:2px solid;padding:3px'><div></div><div style='overflow:auto'></div></div></div>");
  const std::vector<RefPtr<const LayoutResult>> results = layOutInColumns(p.box("g"), LayoutUnit());
  ASSERT_EQ(results.size(), 2u);
  EXPECT_EQ(results[0]->fragment().borders().top, LayoutUnit(2));
  EXPECT_EQ(results[0]->fragment().borders().bottom, LayoutUnit());
  EXPECT_EQ(results[1]->fragment().borders().top, LayoutUnit());
  EXPECT_EQ(results[1]->fragment().padding().bottom, LayoutUnit(3));
  // The second row is pushed: in the second fragment it starts at the top.
  const auto& data = *dynamic_cast<const GridLayoutData*>(results[1]->fragment().extensionData());
  ASSERT_EQ(data.rowPositions.size(), 2u);
  EXPECT_EQ(data.rowPositions[1], LayoutUnit());
  EXPECT_EQ(results[1]->fragment().size().height, LayoutUnit(35));
}

TEST(GridFragmentation, ForcedBreaksGoByTheKindOfFragmentainer) {
  // CSS Fragmentation 3 §3.1: `page` forces a break between pages only, `column` between columns only.
  Page p("<div style='width:100px'><div class=g id=g style='grid-template-rows:10px 10px'><div></div><div style='break-before:page'></div></div></div>");
  EXPECT_EQ(layOutInColumns(p.box("g"), LayoutUnit(), FragmentationType::Columns).size(), 1u);
  const std::vector<RefPtr<const LayoutResult>> pages = layOutInColumns(p.box("g"), LayoutUnit(), FragmentationType::Pages);
  ASSERT_EQ(pages.size(), 2u);
  EXPECT_TRUE(pages[0]->fragment().breakToken()->isForcedBreak());
  EXPECT_EQ(pages[0]->fragment().size().height, LayoutUnit(50));
  EXPECT_EQ(pages[1]->fragment().size().height, LayoutUnit(10));
}

TEST(GridFragmentation, WhatDoesNotBreakIsOnePiece) {
  // CSS Fragmentation 3 §4.4: a scroll container does not break; a measuring pass is never fragmented.
  Page p("<div style='width:100px'><div class=g id=g style='grid-template-rows:40px 40px;overflow:auto'><div></div><div></div></div>"
         "<div class=g id=h style='grid-template-rows:40px 40px'><div></div><div></div></div></div>");
  const std::vector<RefPtr<const LayoutResult>> results = layOutInColumns(p.box("g"), LayoutUnit());
  ASSERT_EQ(results.size(), 1u);
  EXPECT_TRUE(results[0]->fragment().isMonolithic());
  EXPECT_EQ(results[0]->fragment().size().height, LayoutUnit(80));
  const RefPtr<const LayoutResult> measured =
      BlockNode(&p.box("h")).layout(columnSpace(LayoutUnit(), FragmentationType::Columns, LayoutUnit(50), CacheSlot::Measure));
  EXPECT_TRUE(measured->fragment().breakToken() == nullptr);
  EXPECT_EQ(measured->fragment().size().height, LayoutUnit(80));
}

TEST(GridFragmentation, ATokenFromElsewhereResumesWhereTheRowsAre) {
  // A break token this grid did not make (or has forgotten) resumes at the first row at or after what was consumed.
  Page p("<div style='width:100px'><div class=g id=g style='grid-template-rows:30px 30px 30px'><div id=a></div><div id=b></div><div id=c></div></div></div>");
  BlockBreakToken::Init init;
  init.box = &p.box("g");
  init.consumedBlockSize = LayoutUnit(55);
  init.sequenceNumber = 1;
  const RefPtr<const BlockBreakToken> token = BlockBreakToken::create(std::move(init));
  const RefPtr<const LayoutResult> result = BlockNode(&p.box("g")).layout(columnSpace(LayoutUnit()), token.get());
  ASSERT_EQ(result->fragment().children().size(), 1u);
  EXPECT_EQ(result->fragment().children()[0].fragment->layoutObject(), p.el("c").layoutObject());
  EXPECT_EQ(result->fragment().children()[0].offset.top, LayoutUnit(5));
  EXPECT_EQ(result->fragment().size().height, LayoutUnit(35));
}

TEST(GridFragmentation, ManyFragmentsStayFast) {
  // Fragments after the first go by the tracks the first sized: no sizing per fragment, which would take items times fragments.
  std::string items;
  for (int i = 0; i < 1500; ++i) items += "<div>" + std::to_string(i) + "</div>";
  Page p("<div style='width:100px'><div class=g id=g style='grid-template-columns:1fr 1fr;grid-auto-rows:20px'>" + items + "</div></div>");
  const auto start = std::chrono::steady_clock::now();
  const std::vector<RefPtr<const LayoutResult>> results = layOutInColumns(p.box("g"), LayoutUnit(), FragmentationType::Columns, LayoutUnit(50), 5000);
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 10.0);
  ASSERT_EQ(results.size(), 300u);  // 750 rows of 20px
  LayoutUnit total;
  for (const RefPtr<const LayoutResult>& r : results) total += r->fragment().size().height;
  EXPECT_EQ(total, LayoutUnit(15000));
  // The last fragment holds the rows that start in it: at 14960 and 14980.
  EXPECT_EQ(results.back()->fragment().children().size(), 4u);
}

TEST(GridFragmentation, TinyFragmentainersComeToAnEnd) {
  // Every fragment after the first takes at least a pixel; rows of monolithic items grow theirs.
  std::string items;
  for (int i = 0; i < 40; ++i) items += i % 3 ? "<div></div>" : "<div style='overflow:auto;height:7px'></div>";
  Page p("<div style='width:100px'><div class=g id=g style='grid-auto-rows:5px;row-gap:3px;height:400px;padding:9px 0;border-bottom:60px solid'>" + items + "</div></div>");
  for (int fragmentainer : {0, 1, 4, 13}) {
    const std::vector<RefPtr<const LayoutResult>> results =
        layOutInColumns(p.box("g"), LayoutUnit(), FragmentationType::Columns, LayoutUnit(fragmentainer), 2000);
    ASSERT_LT(results.size(), 2000u);
    LayoutUnit total;
    for (const RefPtr<const LayoutResult>& r : results) total += r->fragment().size().height;
    EXPECT_GE(total, LayoutUnit(400));
  }
}

// Random grids in random fragmentainers: every one comes to an end, with its content laid out; a box that ends before its
// content still lets that go on (the case that did not end before).
TEST(GridHostile, FragmentingRandomGridsComesToAnEnd) {
  const char* containers[] = {"grid-template-rows:30px 30px 30px", "grid-auto-rows:minmax(10px,auto);row-gap:7px", "grid-template-rows:repeat(5,1fr);height:300px",
                              "grid-template-columns:1fr 1fr;row-gap:20px;padding:13px;border:3px solid", "grid-template-rows:auto 1fr auto;min-height:200px",
                              "grid-template-areas:'a a' 'b c';align-content:center;height:250px", "grid-auto-flow:column;grid-template-rows:20px 40px",
                              "writing-mode:vertical-rl;grid-template-columns:30px 30px", "grid-template-rows:subgrid", "grid-template-columns:repeat(auto-fill,30px);gap:3px", "height:1px;grid-auto-rows:40px", "row-gap:900px;grid-auto-rows:5px", "padding:700px 0 300px;grid-template-rows:minmax(0,1fr)", "grid-template-rows:repeat(40,3px);max-height:20px", "display:inline-grid;grid-template-rows:masonry", "contain:size;grid-template-rows:100px 100px", "content-visibility:hidden;grid-template-rows:60px", "direction:rtl;grid-template-rows:[a] 10px [b] 10px"};
  const char* items[] = {"", "height:45px", "overflow:auto;height:70px", "break-before:column", "break-after:column", "break-inside:avoid;height:35px",
                         "grid-row:span 2", "grid-row:2/4", "position:absolute;grid-row:3;inset:0", "align-self:end;height:10px", "display:grid;grid-template-rows:12px 12px 12px",
                         "margin-top:15px", "writing-mode:vertical-rl", "grid-area:b", "display:grid;grid-row:span 3;grid-template-rows:subgrid", "aspect-ratio:1", "height:1500px", "margin-top:-80px", "grid-row:span 50", "break-before:always;break-after:page", "padding-bottom:70px", "contain:size;height:0", "display:none", "grid-row:-1/-3", "break-inside:avoid-column;height:200px", "float:left;height:30px", "position:fixed;grid-row:2", "overflow:hidden;display:grid;grid-template-rows:repeat(9,7px)"};
  uint32_t seed = 987654;
  for (int round = 0; round < 150; ++round) {
    std::string markup = std::string("<div style='width:100px'><div class=g id=g style='position:relative;") + containers[nextRandom(seed) % 18] + "'>";
    const int n = 1 + nextRandom(seed) % 9;
    for (int i = 0; i < n; ++i) {
      markup += std::string("<div style='") + items[nextRandom(seed) % 28] + ";" + items[nextRandom(seed) % 28] + "'>";
      if (nextRandom(seed) % 3 == 0) markup += "<div style='height:17px'></div><div style='overflow:hidden;height:9px'></div>";
      else markup += "x y";
      markup += "</div>";
    }
    markup += "</div></div>";
    Page p(markup);
    for (int k = 0; k < 3; ++k) {
      const LayoutUnit size(static_cast<int>(nextRandom(seed) % 120));
      const LayoutUnit offset(static_cast<int>(nextRandom(seed) % 60));
      const auto results = layOutInColumns(p.box("g"), offset, k == 2 ? FragmentationType::Pages : FragmentationType::Columns, size, 20000);
      EXPECT_LT(results.size(), 20000u);
    }
  }
}

// --- What other packages have to finish --------------------------------------------------------------------------------------

TEST(GridSeams, RowsPushedToTheNextColumn) {
  TEST_SKIP_UNTIL("layout-multicol-fragmentation");  // nothing drives fragmentainers on a page yet
  Page p("<div style='columns:2;column-gap:0;column-fill:auto;height:50px;width:200px'><div class=g id=g style='grid-template-rows:30px 30px'><div id=a></div><div id=b style='overflow:auto'></div></div></div>");
  EXPECT_RECT(p.rect("b"), 100, 0, 100, 30);
}

TEST(GridSeams, FlexContainersAsItemsAndContainers) {
  TEST_SKIP_UNTIL("layout-flex");
  Page p("<div class=g style='grid-template-columns:100px 1fr;width:400px'><div></div><div style='display:flex;gap:4px'><div id=a style='width:10px'></div><div id=b style='flex:1'></div></div></div>"
         "<div style='display:flex;width:300px'><div class=g id=c style='flex:1;grid-template-columns:1fr 1fr'><div id=d></div><div id=e></div></div></div>");
  EXPECT_RECT(p.rect("b"), 114, 0, 286, 0);
  EXPECT_RECT(p.rect("e"), 150, 0, 150, 0);
}

TEST(GridIntrinsic, InlineSizeContainmentKeepsTheExplicitTracks) {
  // CSS Contain 2 §3.2: as if empty, the explicit tracks stay; contain-intrinsic-inline-size takes the place of all of it.
  Page p("<div class=g id=g style='display:inline-grid;contain:inline-size;grid-template-columns:100px auto;padding:0 3px'><div style='width:300px'></div><div style='width:50px'></div></div>"
         "<div class=g id=h style='display:inline-grid;contain:inline-size;contain-intrinsic-inline-size:70px;grid-template-columns:100px'></div>");
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, WritingDirectionMode(WritingMode::HorizontalTb, TextDirection::Ltr), true);
  b.setAvailableSize({kIndefiniteSize, kIndefiniteSize});
  b.setPercentageResolutionSize({kIndefiniteSize, kIndefiniteSize});
  const ConstraintSpace space = b.toConstraintSpace();
  const MinMaxSizesResult g = computeMinMaxSizesGrid(BlockNode(&p.box("g")), space, MinMaxSizesType::Content);
  EXPECT_EQ(g.sizes.minSize, LayoutUnit(106));
  EXPECT_EQ(g.sizes.maxSize, LayoutUnit(106));
  const MinMaxSizesResult h = computeMinMaxSizesGrid(BlockNode(&p.box("h")), space, MinMaxSizesType::Content);
  EXPECT_EQ(h.sizes.maxSize, LayoutUnit(70));
}

TEST(GridSeams, ContainedInlineSizeStillHasItsTracks) {
  TEST_SKIP_UNTIL("proto2-followups");  // BlockNode::computeIntrinsicSizes answers for size containment without asking the grid
  Page p("<div class=g id=g style='display:inline-grid;contain:inline-size;grid-template-columns:100px'></div>");
  EXPECT_RECT(p.rect("g"), 0, 15, 100, 0);
}

TEST(GridSeams, AspectRatioInBlockFlowBesideIt) {
  TEST_SKIP_UNTIL("proto2-followups");  // length_utils.cpp computeInlineSizeForFragment: usesRatio goes the wrong way for StretchImplicit
  Page p("<div id=a style='height:100px;aspect-ratio:2'></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 200, 100);
}
