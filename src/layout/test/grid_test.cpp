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

// --- What other packages have to finish --------------------------------------------------------------------------------------

TEST(GridSeams, InAFragmentationContextAGridIsOnePiece) {
  Page p("<div class=g id=g style='grid-template-columns:100px'><div>x</div></div>");
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, WritingDirectionMode(WritingMode::HorizontalTb, TextDirection::Ltr), true);
  b.setAvailableSize({LayoutUnit(500), LayoutUnit(500)});
  b.setPercentageResolutionSize({LayoutUnit(500), LayoutUnit(500)});
  b.setFragmentationType(FragmentationType::Columns);
  b.setFragmentainerBlockSize(LayoutUnit(5));
  const RefPtr<const LayoutResult> result = BlockNode(&p.box("g")).layout(b.toConstraintSpace());
  EXPECT_TRUE(result->fragment().isMonolithic());
}

TEST(GridSeams, BreaksInsideRowsAcrossFragmentainers) {
  TEST_SKIP_UNTIL("layout-multicol-fragmentation");  // nothing drives fragmentainers yet: a grid breaks between its rows then
  Page p("<div style='columns:2;height:50px;width:200px'><div class=g id=g style='grid-template-rows:40px 40px'><div id=a></div><div id=b></div></div></div>");
  EXPECT_RECT(p.rect("b"), 100, 0, 95, 40);
}

TEST(GridSeams, FlexContainersAsItemsAndContainers) {
  TEST_SKIP_UNTIL("layout-flex");
  Page p("<div class=g style='grid-template-columns:100px 1fr;width:400px'><div></div><div style='display:flex;gap:4px'><div id=a style='width:10px'></div><div id=b style='flex:1'></div></div></div>"
         "<div style='display:flex;width:300px'><div class=g id=c style='flex:1;grid-template-columns:1fr 1fr'><div id=d></div><div id=e></div></div></div>");
  EXPECT_RECT(p.rect("b"), 114, 0, 286, 0);
  EXPECT_RECT(p.rect("e"), 150, 0, 150, 0);
}

TEST(GridSeams, ContainedInlineSizeStillHasItsTracks) {
  TEST_SKIP_UNTIL("proto2-followups");  // BlockNode::computeIntrinsicSizes answers for size containment without asking the grid
  Page p("<div class=g id=g style='display:inline-grid;contain:inline-size;grid-template-columns:100px'></div>");
  EXPECT_RECT(p.rect("g"), 0, 0, 100, 0);
}

TEST(GridSeams, AspectRatioInBlockFlowBesideIt) {
  TEST_SKIP_UNTIL("proto2-followups");  // length_utils.cpp computeInlineSizeForFragment: usesRatio goes the wrong way for StretchImplicit
  Page p("<div id=a style='height:100px;aspect-ratio:2'></div>");
  EXPECT_RECT(p.rect("a"), 0, 0, 200, 100);
}
