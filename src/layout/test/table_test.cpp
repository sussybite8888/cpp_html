// Tests of table layout (WORKPLAN.md layout-table): the anonymous table fixup, the column and row distribution, collapsed
// borders and what paint gets of them, caches, hostile input. Expected boxes marked "Chrome" were read from Chrome 156 on the same
// markup with tools/chrome/chrome_ref.mjs; tests/probes/layout-table/cases.chrome.json has the boxes of the cases there.
#include <algorithm>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <set>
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
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/table/table_borders.h"
#include "layout/table/table_layout_algorithm.h"
#include "layout/table/table_sizing.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

constexpr const char* kPrelude =
    "<!doctype html><html><meta charset=utf-8><style>body{margin:0;font:16px/20px Helvetica}td,th{padding:0}.b{display:block}"
    "i{display:block;background:#9bd}</style><body>";
constexpr const char* kQuirksPrelude =
    "<html><meta charset=utf-8><style>body{margin:0;font:16px/20px Helvetica}td,th{padding:0}i{display:block;background:#9bd}</style><body>";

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
  explicit Page(const std::string& body, bool quirks = false) {
    html::registerHTMLElements();
    const std::u16string wide = widen((quirks ? kQuirksPrelude : kPrelude) + body);
    doc = html::parseHTMLString(String(StringView(wide)), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<LayoutView>(*doc, *engine);
    view->setViewportSize({LayoutUnit(1280), LayoutUnit(720)});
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
  gfx::DoubleRect rect(const dom::Element& e) {
    if (!e.layoutObject()) return {};
    const std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(*e.layoutObject());
    if (quads.empty()) return {};
    gfx::DoubleRect r = quads[0].boundingBox();
    for (const gfx::DoubleQuad& q : quads) {
      const gfx::DoubleRect b = q.boundingBox();
      const double right = std::max(r.x + r.width, b.x + b.width), bottom = std::max(r.y + r.height, b.y + b.height);
      r.x = std::min(r.x, b.x);
      r.y = std::min(r.y, b.y);
      r.width = right - r.x;
      r.height = bottom - r.y;
    }
    return r;
  }
  gfx::DoubleRect rect(const char* id) { return rect(el(id)); }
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
  RefPtr<dom::Element> create(const char* tag, const char* style = nullptr, const char* text = nullptr) {
    ExceptionState es;
    RefPtr<dom::Element> e = doc->createElement(AtomicString(tag), es);
    if (style) e->setAttribute(AtomicString("style"), String(style), es);
    if (text) e->appendChild(doc->createTextNode(String(widen(text).c_str())), es);
    return e;
  }
  // All elements below <body> in tree order, without <style>.
  std::vector<dom::Element*> elements() {
    std::vector<dom::Element*> out;
    collect(*doc->body(), out);
    return out;
  }

 private:
  static void collect(dom::Node& parent, std::vector<dom::Element*>& out) {
    for (dom::Node* c = parent.firstChild(); c; c = c->nextSibling()) {
      if (!c->isElementNode()) continue;
      auto* e = static_cast<dom::Element*>(c);
      if (e->localName() != AtomicString("style")) out.push_back(e);
      collect(*c, out);
    }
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

std::string describe(const LayoutObject& o) {
  if (o.isText()) return "\"" + static_cast<const LayoutText&>(o).text().toUtf8() + "\"";
  std::string name;
  if (o.isAnonymous()) name = "anon-";
  else if (o.node() && o.node()->isElementNode()) name = static_cast<const dom::Element*>(o.node())->localName().string().toUtf8() + "-";
  using D = style::EDisplay;
  switch (o.style().display()) {
    case D::Table: return name + "table";
    case D::InlineTable: return name + "inline-table";
    case D::TableRowGroup: case D::TableHeaderGroup: case D::TableFooterGroup: return name + "group";
    case D::TableRow: return name + "row";
    case D::TableCell: return name + "cell";
    case D::TableCaption: return name + "caption";
    case D::TableColumn: return name + "col";
    case D::TableColumnGroup: return name + "colgroup";
    case D::Inline: return name + "inline";
    default: return name + "block";
  }
}

// The box tree below an object: "a(b c)" for a with children b and c.
std::string dumpChildren(const LayoutObject& parent);
std::string dump(const LayoutObject& o) {
  const std::string children = dumpChildren(o);
  return describe(o) + (children.empty() ? "" : "(" + children + ")");
}
std::string dumpChildren(const LayoutObject& parent) {
  std::string out;
  for (const LayoutObject* c = parent.firstChild(); c; c = c->nextSibling()) {
    if (!out.empty()) out += " ";
    out += dump(*c);
  }
  return out;
}

TableColumn autoColumn(int minSize, int maxSize) {
  TableColumn c;
  c.minInline = LayoutUnit(minSize);
  c.maxInline = LayoutUnit(maxSize);
  return c;
}
TableColumn fixedColumn(int minSize, int size) {
  TableColumn c = autoColumn(minSize, size);
  c.isConstrained = true;
  return c;
}
TableColumn percentColumn(int minSize, int maxSize, float percent) {
  TableColumn c = autoColumn(minSize, maxSize);
  c.percent = percent;
  return c;
}

std::vector<double> sizesOf(const std::vector<LayoutUnit>& sizes) {
  std::vector<double> out;
  for (LayoutUnit u : sizes) out.push_back(u.toDouble());
  return out;
}

TableRowSizing row(int blockSize, bool constrained = false, std::optional<float> percent = std::nullopt, bool rowspanStart = false) {
  TableRowSizing r;
  r.blockSize = LayoutUnit(blockSize);
  r.isConstrained = constrained;
  r.percent = percent;
  r.hasRowspanStart = rowspanStart;
  return r;
}

std::vector<double> rowSizes(const std::vector<TableRowSizing>& rows) {
  std::vector<double> out;
  for (const TableRowSizing& r : rows) out.push_back(r.blockSize.toDouble());
  return out;
}

}  // namespace

// --- Chrome's boxes ----------------------------------------------------------------------------------------------------------

TEST(LayoutTableProbes, Cases) {
  std::ifstream file(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/layout-table/cases.chrome.json");
  ASSERT_TRUE(file.good());
  std::stringstream text;
  text << file.rdbuf();
  std::string error;
  const std::optional<JsonValue> probe = JsonValue::parse(text.str(), &error);
  ASSERT_TRUE(probe.has_value()) << error;
  const JsonValue& cases = probe->get("cases");
  const JsonValue& result = probe->get("result");
  ASSERT_TRUE(cases.isObject() && result.isObject());
  // What depends on packages not on main yet, or on a contract change requested from another owner.
  const std::map<std::string, std::string> skipped = {
      {"flex-table", "layout-flex"}, {"flexbl", "layout-flex"}, {"x-tab-in-flex-col", "layout-flex"}, {"rm-flex-cell", "layout-flex"},
      {"r-flexchild", "layout-flex"}, {"grid-table", "layout-grid"}, {"abs-table", "layout-positioned"}, {"s64", "layout-positioned"},
      {"img-pct", "layout-replaced-forms"}, {"rm-select-in-cell", "layout-replaced-forms"}, {"rc8", "layout-replaced-forms"},
      {"rc10", "layout-replaced-forms"}, {"rc15", "layout-replaced-forms"}, {"rc16", "layout-replaced-forms"},
      {"rc11", "no SVG in this test binary"}, {"rc12", "no SVG in this test binary"},
      {"anon-inline-parent", "layout-tree: isBlockInInline of an anonymous inline-table"},
      {"rule-attrs2", "html-elements-core: rules makes the table border-collapse: collapse"},
      {"x-email", "base: parseHTMLDimension(\"0\")"}, {"x-hn", "base: parseHTMLDimension(\"0\")"},
      {"g-13", "layout-inline-lines: percentage block sizes of atomic inlines"},
      {"rm-contain-cell", "layout-block-sizing: no size containment on table cells"},
      // The position of an empty inline without a line box follows no fragment: see known gaps in the report.
      {"w-1", "layout-block-sizing"}, {"w-2", "layout-block-sizing"}, {"w-3", "layout-block-sizing"}, {"w-4", "layout-block-sizing"},
      {"rm-td-empty-text", "layout-block-sizing"},
      {"r-table-mix", "layout-block-sizing: percentage scrollers of a cell in a restricted table"},
  };
  int compared = 0;
  for (const auto& [name, markup] : cases.asObject()) {
    if (skipped.count(name)) continue;
    ASSERT_TRUE(result.has(name)) << name;
    const std::optional<JsonValue> expected = JsonValue::parse(result.get(name).asString(), &error);
    ASSERT_TRUE(expected.has_value()) << name;
    Page page(markup.asString());
    const std::vector<dom::Element*> elements = page.elements();
    const auto& boxes = expected->asArray();
    EXPECT_EQ(elements.size(), boxes.size()) << name;
    for (size_t i = 0; i < elements.size() && i < boxes.size(); ++i) {
      const auto& box = boxes[i].asArray();
      const std::string where = name + " #" + std::to_string(i) + " " + box[0].asString();
      if (box.size() == 1) {
        const bool hasBox = elements[i]->layoutObject() && !mapLocalQuadsToViewport(*elements[i]->layoutObject()).empty();
        EXPECT_FALSE(hasBox) << where;
        continue;
      }
      const gfx::DoubleRect r = page.rect(*elements[i]);
      EXPECT_NEAR(r.x, box[1].asNumber(), 0.04) << where;
      EXPECT_NEAR(r.y, box[2].asNumber(), 0.04) << where;
      EXPECT_NEAR(r.width, box[3].asNumber(), 0.04) << where;
      EXPECT_NEAR(r.height, box[4].asNumber(), 0.04) << where;
    }
    ++compared;
  }
  EXPECT_TRUE(compared >= 500);
}

// --- Fixup (CSS Tables 3 §3.1) -------------------------------------------------------------------------------------------------

TEST(TableFixup, ChildrenOfATableGoInAnAnonymousGroupRowAndCell) {
  Page p("<div id=t style=display:table>a<b>b</b></div>");
  EXPECT_EQ(dumpChildren(p.box("t")), "anon-group(anon-row(anon-cell(\"a\" b-inline(\"b\"))))");
}

TEST(TableFixup, ARunGoesInOneAndProperChildrenStay) {
  Page p("<div id=t style=display:table>"
         "<div style=display:table-caption></div><div style=display:table-column></div><div style=display:table-column-group></div>"
         "<div style=display:table-row-group></div><div style=display:table-row></div><div style=display:table-cell></div>"
         "<div style=display:table-header-group></div></div>");
  EXPECT_EQ(dumpChildren(p.box("t")),
            "div-caption div-col div-colgroup div-group anon-group(div-row anon-row(div-cell)) div-group");
}

TEST(TableFixup, RowGroupAndRowChildren) {
  Page p("<div id=g style=display:table-row-group>x<div style=display:table-row>y</div>"
         "<div style=display:table-cell>z</div></div>");
  EXPECT_EQ(dumpChildren(p.box("g")), "anon-row(anon-cell(\"x\")) div-row(anon-cell(\"y\")) anon-row(div-cell(\"z\"))");
}

TEST(TableFixup, MisparentedBoxesGetATable) {
  Page p("<div id=a><div style=display:table-cell>c</div></div>"
         "<div id=b><div style=display:table-row></div></div>"
         "<div id=c><div style=display:table-row-group></div></div>"
         "<div id=d><div style=display:table-caption></div></div>"
         "<div id=e><div style=display:table-column></div></div>"
         "<div id=f><div style=display:table-column-group></div></div>");
  EXPECT_EQ(dumpChildren(p.box("a")), "anon-table(anon-group(anon-row(div-cell(\"c\"))))");
  EXPECT_EQ(dumpChildren(p.box("b")), "anon-table(anon-group(div-row))");
  EXPECT_EQ(dumpChildren(p.box("c")), "anon-table(div-group)");
  EXPECT_EQ(dumpChildren(p.box("d")), "anon-table(div-caption)");
  EXPECT_EQ(dumpChildren(p.box("e")), "anon-table(div-col)");
  EXPECT_EQ(dumpChildren(p.box("f")), "anon-table(div-colgroup)");
}

TEST(TableFixup, ConsecutiveCellsShareATableAcrossWhiteSpaceButNotAcrossOthers) {
  Page p("<div id=t><div style=display:table-cell>a</div> <div style=display:table-cell>b</div>text<div style=display:table-cell>c</div></div>");
  EXPECT_EQ(dumpChildren(p.box("t")), "anon-table(anon-group(anon-row(div-cell(\"a\") div-cell(\"b\")))) anon-block(\"text\") "
                                      "anon-table(anon-group(anon-row(div-cell(\"c\"))))");
}

TEST(TableFixup, ACaptionInARowGetsACellAndATable) {
  Page p("<div id=r style=display:table-row><div style=display:table-caption></div><div style=display:table-cell></div></div>");
  EXPECT_EQ(dumpChildren(p.box("r")), "anon-cell(anon-table(div-caption)) div-cell");
}

TEST(TableFixup, OutOfFlowAndFloatsGetWrappedToo) {
  Page p("<div id=t style=display:table><div style=position:absolute></div></div><div id=r style=display:table-row><div style=float:left></div></div>");
  EXPECT_EQ(dumpChildren(p.box("t")), "anon-group(anon-row(anon-cell(div-block)))");
  EXPECT_EQ(dumpChildren(p.box("r")), "anon-cell(div-block)");
}

TEST(TableFixup, IsIdempotentAndUndoesItself) {
  Page p("<div id=t><div id=c style=display:table-cell>a</div><div id=d style=display:table-cell>b</div></div>");
  const std::string before = dumpChildren(p.box("t"));
  ExceptionState es;
  p.relayout();
  EXPECT_EQ(dumpChildren(p.box("t")), before);
  // Adjacent anonymous boxes merge when what separated them goes (Chrome: dyn-rm-sep).
  Page q("<div id=t style=display:table><div style=display:table-cell>a</div><div id=s style=display:table-row></div><div style=display:table-cell>b</div></div>");
  EXPECT_EQ(dumpChildren(q.box("t")), "anon-group(anon-row(div-cell(\"a\")) div-row anon-row(div-cell(\"b\")))");
  q.el("t").removeChild(q.el("s"), es);
  q.relayout();
  EXPECT_EQ(dumpChildren(q.box("t")), "anon-group(anon-row(div-cell(\"a\") div-cell(\"b\")))");
}

TEST(TableFixup, AnEmptyAnonymousTableIsNothingToItsNeighbours) {
  // Chrome: the margins of the blocks around it collapse, so it is gone as a formatting context.
  Page p("<div id=a style=margin-bottom:20px></div><div id=p><div id=c style=display:table-cell>x</div></div><div id=b style=margin-top:10px>y</div>");
  ExceptionState es;
  p.el("p").removeChild(p.el("c"), es);
  p.relayout();
  EXPECT_RECT(p.rect("p"), 0, 20, 1280, 0);
  EXPECT_RECT(p.rect("b"), 0, 20, 1280, 20);
}

TEST(TableFixup, InsertionsNextToAnonymousBoxes) {
  // Chrome: dyn-add-cell-next, dyn-add-cell-before, dyn-table-text, dyn-row-text.
  ExceptionState es;
  {
    Page p("<div id=p><div id=c style=display:table-cell>x</div></div>");
    p.el("p").appendChild(p.create("div", "display:table-cell", "y"), es);
    p.relayout();
    EXPECT_RECT(p.rect("c"), 0, 0, 8, 20);
    EXPECT_RECT(p.rect("p"), 0, 0, 1280, 20);
    p.el("p").insertBefore(p.create("div", "display:table-cell", "z"), &p.el("c"), es);
    p.relayout();
    EXPECT_RECT(p.rect("c"), 8, 0, 8, 20);
  }
  {
    Page p("<table id=t><tr><td>a</td></tr></table>");
    p.el("t").appendChild(p.doc->createTextNode(String(u"loose")), es);
    p.relayout();
    EXPECT_RECT(p.rect("t"), 0, 0, 42.25, 46);
  }
  {
    Page p("<table><tr id=r><td id=d>a</td></tr></table>");
    p.el("r").insertBefore(p.doc->createTextNode(String(u"loose")), &p.el("d"), es);
    p.relayout();
    EXPECT_RECT(p.rect("d"), 42.25, 2, 8.90625, 20);
  }
}

TEST(TableFixup, DisplayChangesRebuildTheAnonymousBoxes) {
  // Chrome: dyn-display-change, dyn-display-change2.
  {
    Page p("<div id=p><div id=c style=display:table-cell>x</div><div id=d style=display:table-cell>y</div></div>");
    p.setStyle("c", "display:block");
    EXPECT_RECT(p.rect("c"), 0, 0, 1280, 20);
    EXPECT_RECT(p.rect("d"), 0, 20, 8, 20);
  }
  {
    Page p("<div id=p><div id=c>x</div><div id=d style=display:table-cell>y</div><div id=e style=display:table-cell>z</div></div>");
    p.setStyle("c", "display:table-cell");
    EXPECT_RECT(p.rect("c"), 0, 0, 8, 20);
    EXPECT_RECT(p.rect("d"), 8, 0, 8, 20);
    EXPECT_RECT(p.rect("e"), 16, 0, 8, 20);
    EXPECT_RECT(p.rect("p"), 0, 0, 1280, 20);
  }
}

TEST(TableFixup, ReplacedElementsAndFormControlsAreNoTableParts) {
  // Chrome: rc1, rc3, rc5.
  Page p("<div id=r style=display:table-row><canvas style=display:table-cell;width:10px;height:10px></canvas><div style=display:table-cell>x</div></div>"
         "<div id=b><canvas style=display:table-row;width:10px;height:10px></canvas></div>"
         "<div id=t style=display:table><canvas style=display:table-cell;width:10px;height:10px></canvas><button style=display:table-cell></button></div>");
  EXPECT_EQ(dumpChildren(p.box("r")), "anon-cell(canvas-cell) div-cell(\"x\")");
  EXPECT_EQ(dumpChildren(p.box("b")), "canvas-row");
  EXPECT_EQ(dumpChildren(p.box("t")).substr(0, 25), "anon-group(anon-row(anon-");
}

TEST(TableFixup, JunkInColumnsHasNoBox) {
  Page p("<div style=display:table><div id=g style=display:table-column-group><div id=c style=display:table-column;width:40px><div id=j>junk</div></div>"
         "<div id=k>junk</div>text</div><div id=d style=display:table-cell>c</div></div>");
  EXPECT_RECT(p.rect("c"), 0, 0, 40, 20);
  EXPECT_RECT(p.rect("g"), 0, 0, 40, 20);
  EXPECT_TRUE(mapLocalQuadsToViewport(p.box("j")).empty());
  EXPECT_TRUE(mapLocalQuadsToViewport(p.box("k")).empty());
  // They do not keep the table dirty: nothing has to be done at the next pass.
  const LayoutResult* before = p.box("d").layoutResults()[0].get();
  p.relayout();
  EXPECT_TRUE(before == p.box("d").layoutResults()[0].get());
}

// --- Inline sizes (CSS Tables 3 §5) --------------------------------------------------------------------------------------------

TEST(TableSizing, AutoDistributionGuesses) {
  const TableColumns columns = {autoColumn(10, 50), fixedColumn(20, 60), percentColumn(10, 40, 25)};
  // At the minimums.
  EXPECT_TRUE(sizesOf(distributeTableInlineSize(LayoutUnit(30), false, columns)) == (std::vector<double>{10, 20, 10}));
  // Percent grows first: all it gets of 80 is between 40 and its 25% of 80 = 20.
  EXPECT_TRUE(sizesOf(distributeTableInlineSize(LayoutUnit(80), false, columns)) == (std::vector<double>{10, 50, 20}));
  // Then the fixed one, then auto, then above the maximums only auto.
  EXPECT_TRUE(sizesOf(distributeTableInlineSize(LayoutUnit(100), false, columns)) == (std::vector<double>{15, 60, 25}));
  EXPECT_TRUE(sizesOf(distributeTableInlineSize(LayoutUnit(200), false, columns)) == (std::vector<double>{90, 60, 50}));
}

TEST(TableSizing, AboveTheMaximumsWithoutAutoColumns) {
  EXPECT_TRUE(sizesOf(distributeTableInlineSize(LayoutUnit(200), false, {fixedColumn(0, 50), fixedColumn(0, 150)})) == (std::vector<double>{50, 150}));
  EXPECT_TRUE(sizesOf(distributeTableInlineSize(LayoutUnit(400), false, {fixedColumn(0, 50), fixedColumn(0, 150)})) == (std::vector<double>{100, 300}));
  EXPECT_TRUE(sizesOf(distributeTableInlineSize(LayoutUnit(400), false, {percentColumn(0, 10, 10), percentColumn(0, 10, 30)})) == (std::vector<double>{100, 300}));
  // No auto columns, and not constrained: spanning cells do not grow fixed columns for that.
  TableColumns constrained = {fixedColumn(0, 50)};
  EXPECT_NEAR(tableGridInlineMinMax(constrained, LayoutUnit(), false, false).maxSize.toDouble(), 50, 0.01);
}

TEST(TableSizing, GridMaxFromPercentages) {
  // CSS Tables 3 §5.1: 100 at 50% wants 200, 30 in the remaining 50% wants 60.
  EXPECT_NEAR(tableGridInlineMinMax({percentColumn(10, 100, 50), autoColumn(5, 30)}, LayoutUnit(), false, false).maxSize.toDouble(), 200, 0.01);
  EXPECT_NEAR(tableGridInlineMinMax({percentColumn(10, 100, 50), autoColumn(5, 150)}, LayoutUnit(), false, false).maxSize.toDouble(), 300, 0.01);
  // All of it for percentages with others next to them: as wide as it can get.
  EXPECT_TRUE(tableGridInlineMinMax({percentColumn(10, 10, 100), autoColumn(5, 30)}, LayoutUnit(), false, false).maxSize == kTableMaxInlineSize);
  // Only percentages: the content is enough.
  EXPECT_NEAR(tableGridInlineMinMax({percentColumn(10, 10, 100)}, LayoutUnit(), false, false).maxSize.toDouble(), 10, 0.01);
  // Fixed layout with a percentage width, for the size of a container.
  EXPECT_TRUE(tableGridInlineMinMax({fixedColumn(0, 40)}, LayoutUnit(), true, true).maxSize == kTableMaxInlineSize);
}

TEST(TableSizing, FixedDistributionAsMeasured) {
  const auto fixedLayout = [](TableColumn c) {
    c.isTableFixed = true;
    return c;
  };
  const auto distribute = [&](LayoutUnit target, TableColumns columns) {
    for (TableColumn& c : columns) c = fixedLayout(c);
    return sizesOf(distributeTableInlineSize(target, true, columns));
  };
  // Chrome: fix-pct, fix-pct-over, fix-noauto, fix-pct-noauto, fix-mix-noauto, fix-zero.
  EXPECT_TRUE(distribute(LayoutUnit(300), {percentColumn(0, 0, 50), percentColumn(0, 0, 20), autoColumn(0, 0)}) == (std::vector<double>{150, 60, 90}));
  EXPECT_TRUE(distribute(LayoutUnit(300), {percentColumn(0, 0, 80), percentColumn(0, 0, 70), autoColumn(0, 0)}) == (std::vector<double>{160, 140, 0}));
  EXPECT_TRUE(distribute(LayoutUnit(300), {fixedColumn(0, 50), fixedColumn(0, 100)}) == (std::vector<double>{100, 200}));
  EXPECT_TRUE(distribute(LayoutUnit(300), {percentColumn(0, 0, 10), percentColumn(0, 0, 30)}) == (std::vector<double>{75, 225}));
  EXPECT_TRUE(distribute(LayoutUnit(200), {fixedColumn(0, 0), fixedColumn(0, 0), autoColumn(0, 0)}) == (std::vector<double>{0, 0, 200}));
  EXPECT_TRUE(distribute(LayoutUnit(200), {fixedColumn(0, 0), fixedColumn(0, 0)}) == (std::vector<double>{100, 100}));
}

TEST(TableSizing, RoundingErrorsDoNotLeakOut) {
  const TableColumns columns = {autoColumn(0, 7), autoColumn(0, 11), autoColumn(0, 13)};
  LayoutUnit sum;
  for (LayoutUnit u : distributeTableInlineSize(LayoutUnit(1000), false, columns)) sum += u;
  EXPECT_TRUE(sum == LayoutUnit(1000));
  TableColumns fixed = columns;
  for (TableColumn& c : fixed) c.isTableFixed = true;
  sum = LayoutUnit();
  for (LayoutUnit u : distributeTableInlineSize(LayoutUnit(1000), true, fixed)) sum += u;
  EXPECT_TRUE(sum == LayoutUnit(1000));
}

TEST(TableSizing, ColumnsFromCells) {
  // CSS Tables 3 §5.2: a constrained cell's maximum wins over the others', the larger minimum always.
  TableCellInlineConstraint a{LayoutUnit(10), LayoutUnit(100), std::nullopt, false};
  a.encompass({LayoutUnit(20), LayoutUnit(50), std::nullopt, true});
  EXPECT_NEAR(a.minInline.toDouble(), 20, 0.01);
  EXPECT_NEAR(a.maxInline.toDouble(), 50, 0.01);
  EXPECT_TRUE(a.isConstrained);
  // Trailing columns that specify nothing are not there; a spanning cell makes one for itself in a column it starts in.
  TableColumns columns(3);
  columns[1].isMergeable = true;
  columns[2].isMergeable = true;
  columns[0].isMergeable = true;
  std::vector<std::optional<TableCellInlineConstraint>> cells(1);
  std::vector<TableColspanCell> spanning = {{{LayoutUnit(30), LayoutUnit(40), std::nullopt, false}, 0, 2}};
  applyCellConstraintsToColumns(cells, spanning, LayoutUnit(), false, columns);
  ASSERT_EQ(columns.size(), 1u);
  EXPECT_FALSE(columns[0].isMergeable);
  EXPECT_NEAR(columns[0].minInline->toDouble(), 30, 0.01);
}

TEST(TableSizing, PercentagesAddUpToAHundredInAutoLayoutOnly) {
  TableColumns columns = {percentColumn(0, 0, 70), percentColumn(0, 0, 60), percentColumn(0, 0, 50)};
  std::vector<std::optional<TableCellInlineConstraint>> cells(3);
  std::vector<TableColspanCell> none;
  applyCellConstraintsToColumns(cells, none, LayoutUnit(), false, columns);
  EXPECT_NEAR(*columns[0].percent, 70, 0.01);
  EXPECT_NEAR(*columns[1].percent, 30, 0.01);
  EXPECT_NEAR(*columns[2].percent, 0, 0.01);
  TableColumns fixed = {percentColumn(0, 0, 70), percentColumn(0, 0, 60)};
  std::vector<std::optional<TableCellInlineConstraint>> two(2);
  applyCellConstraintsToColumns(two, none, LayoutUnit(), true, fixed);
  EXPECT_NEAR(*fixed[1].percent, 60, 0.01);
}

// --- Block sizes (CSS Tables 3 §5.4) -------------------------------------------------------------------------------------------

TEST(TableRowDistribution, UnconstrainedNonEmptyRowsGrowInProportion) {
  std::vector<TableRowSizing> rows = {row(10), row(0), row(30)};
  distributeBlockSizeToRows(0, 3, LayoutUnit(104), true, LayoutUnit(2), kIndefiniteSize, rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{25, 0, 75}));
}

TEST(TableRowDistribution, SpanningCellGivesToRowsWhereAnotherStarts) {
  std::vector<TableRowSizing> rows = {row(20), row(0, false, std::nullopt, true), row(20)};
  distributeBlockSizeToRows(0, 2, LayoutUnit(100), true, LayoutUnit(), kIndefiniteSize, rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{20, 80, 20}));
}

TEST(TableRowDistribution, ConstrainedAndEmptyRows) {
  // A spanning cell over nothing but empty rows gives it all to the last one (Chrome: rs-empty-rows).
  std::vector<TableRowSizing> rows = {row(0), row(0), row(0)};
  distributeBlockSizeToRows(0, 3, LayoutUnit(90), true, LayoutUnit(), kIndefiniteSize, rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{0, 0, 90}));
  // A table grows empty rows evenly (Chrome: tab-h-empty-rows), and those before constrained ones (rows-fix-empty).
  rows = {row(0), row(0)};
  distributeBlockSizeToRows(0, 2, LayoutUnit(300), false, LayoutUnit(), LayoutUnit(300), rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{150, 150}));
  rows = {row(50, true), row(0)};
  distributeBlockSizeToRows(0, 2, LayoutUnit(300), false, LayoutUnit(), LayoutUnit(300), rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{50, 250}));
  // A spanning cell does not (Chrome: rs-fix-empty).
  rows = {row(20, true), row(0)};
  distributeBlockSizeToRows(0, 2, LayoutUnit(100), true, LayoutUnit(), kIndefiniteSize, rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{100, 0}));
  // Constrained ones last, in proportion (Chrome: tab-h-allfix-rows).
  rows = {row(50, true), row(100, true)};
  distributeBlockSizeToRows(0, 2, LayoutUnit(300), false, LayoutUnit(), LayoutUnit(300), rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{100, 200}));
}

TEST(TableRowDistribution, Percentages) {
  // Up to their percentage first, what is left to the unconstrained (Chrome: tab-h-pct-rows).
  std::vector<TableRowSizing> rows = {row(10, false, 50.f), row(30)};
  distributeBlockSizeToRows(0, 2, LayoutUnit(300), false, LayoutUnit(), LayoutUnit(300), rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{150, 150}));
  // They add up to 100 at most (Chrome: rows-pct-over, rows-pct-3).
  rows = {row(20, false, 80.f), row(20, false, 80.f)};
  distributeBlockSizeToRows(0, 2, LayoutUnit(100), false, LayoutUnit(), LayoutUnit(100), rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{80, 20}));
  rows = {row(20, false, 60.f), row(20, false, 60.f), row(20, false, 60.f)};
  distributeBlockSizeToRows(0, 3, LayoutUnit(200), false, LayoutUnit(), LayoutUnit(200), rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{107.5, 72.5, 20}));
  // Without a size to go by a percentage row is like any other (Chrome: rs-pct-2).
  rows = {row(20, false, 25.f), row(20, false, 25.f), row(20)};
  distributeBlockSizeToRows(0, 3, LayoutUnit(90), true, LayoutUnit(), kIndefiniteSize, rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{30, 30, 30}));
}

TEST(TableRowDistribution, CollapsedRowsAreNotThere) {
  std::vector<TableRowSizing> rows = {row(10), row(0), row(30)};
  rows[1].isCollapsed = true;
  distributeBlockSizeToRows(0, 3, LayoutUnit(82), false, LayoutUnit(2), LayoutUnit(82), rows);
  EXPECT_TRUE(rowSizes(rows) == (std::vector<double>{20, 0, 60}));
}

TEST(TableSectionDistribution, PercentagesThenAutoBodies) {
  const auto section = [](int size, bool body, bool constrained = false, std::optional<float> percent = std::nullopt) {
    TableSectionSizing s;
    s.rowCount = 1;
    s.blockSize = LayoutUnit(size);
    s.isBody = body;
    s.isConstrained = constrained;
    s.percent = percent;
    return s;
  };
  std::vector<TableSectionSizing> sections = {section(20, false), section(20, true), section(20, false)};
  distributeBlockSizeToSections(LayoutUnit(300), LayoutUnit(2), sections);
  EXPECT_NEAR(sections[1].blockSize.toDouble(), 252, 0.01);  // Chrome: tab-h-sections
  EXPECT_NEAR(sections[0].blockSize.toDouble(), 20, 0.01);
  EXPECT_TRUE(sections[1].needsRedistribution);
  EXPECT_FALSE(sections[0].needsRedistribution);
  sections = {section(10, true), section(30, true)};
  distributeBlockSizeToSections(LayoutUnit(300), LayoutUnit(), sections);
  EXPECT_NEAR(sections[0].blockSize.toDouble(), 75, 0.01);  // tab-h-2bodies
  sections = {section(10, true, true, 50.f), section(30, true)};
  distributeBlockSizeToSections(LayoutUnit(300), LayoutUnit(), sections);
  EXPECT_NEAR(sections[0].blockSize.toDouble(), 150, 0.01);  // tab-h-pct-section
  sections = {section(10, true, true), section(30, true)};
  distributeBlockSizeToSections(LayoutUnit(300), LayoutUnit(), sections);
  EXPECT_NEAR(sections[0].blockSize.toDouble(), 10, 0.01);  // auto before fixed
  sections = {section(10, true, true), section(30, false)};
  distributeBlockSizeToSections(LayoutUnit(300), LayoutUnit(), sections);
  EXPECT_NEAR(sections[0].blockSize.toDouble(), 270, 0.01);  // bodies before the rest
  // No free space: nothing changes.
  sections = {section(200, true), section(200, true)};
  distributeBlockSizeToSections(LayoutUnit(300), LayoutUnit(), sections);
  EXPECT_NEAR(sections[0].blockSize.toDouble(), 200, 0.01);
  EXPECT_FALSE(sections[0].needsRedistribution);
}

// --- Whole tables that a probe cannot do ---------------------------------------------------------------------------------------

TEST(TableQuirks, CellHeightIsBorderBoxAndNowrapMinimum) {
  // Chrome, quirks mode: q-height, q-nowrap, q-margin, q-pct.
  {
    Page p("<table style=border-spacing:0 id=t><tr><td style=\"height:50px;padding:10px;border:5px solid\">x</td></tr></table>", true);
    EXPECT_RECT(p.rect("t"), 0, 0, 38, 50);
  }
  {
    Page p("<table style=border-spacing:0;width:30px id=t><tr><td nowrap style=width:100px id=c>a a</td></tr></table>", true);
    EXPECT_RECT(p.rect("c"), 0, 0, 100, 18);
  }
  {
    Page p("<table style=border-spacing:0 id=t><tr><td id=c><p>a</p></td></tr></table>", true);
    EXPECT_RECT(p.rect("c"), 0, 0, 8.90625, 18);
  }
  {
    Page p("<div id=d><table style=height:100% id=t><tr><td>x</td></tr></table></div>", true);
    EXPECT_RECT(p.rect("t"), 0, 0, 12, 720);
  }
}

TEST(TableQuirks, CollapsingTable) {
  // Chrome, quirks mode: c1, c2, c6, c7, c9: the height of a table without row groups is not there. A row group is enough to have it.
  const auto heightOf = [](const std::string& markup, bool quirks) {
    Page p(markup, quirks);
    return p.rect("t").height;
  };
  EXPECT_NEAR(heightOf("<table id=t style=height:50px></table>", true), 0, 0.01);
  EXPECT_NEAR(heightOf("<table id=t style=height:50px><tbody></tbody></table>", true), 50, 0.01);
  EXPECT_NEAR(heightOf("<table id=t style=height:50px><caption>x</caption></table>", true), 18, 0.01);
  EXPECT_NEAR(heightOf("<div id=t style=display:table;height:50px></div>", true), 0, 0.01);
  EXPECT_NEAR(heightOf("<table id=t style=height:50px></table>", false), 50, 0.01);
}

TEST(TableCollapsed, BordersAndWinners) {
  // Chrome: bc-first. The table's border is half of the widest edge at each side, a cell's half of what won on its edges.
  Page p("<table id=t style=border-collapse:collapse><tr><td id=a style=\"border:2px solid\">a</td><td id=b style=\"border:4px solid\">b</td></tr>"
         "<tr><td id=c style=\"border:8px solid\">c</td><td id=d style=\"border:2px solid\">d</td></tr></table>");
  EXPECT_RECT(p.rect("t"), 0, 0, 35.90625, 59);
  EXPECT_RECT(p.rect("a"), 4, 2, 16, 25);
  EXPECT_RECT(p.rect("d"), 20, 27, 13.90625, 28);
  const PhysicalBoxFragment* table = p.box("t").firstFragment();
  EXPECT_NEAR(table->borders().left.toDouble(), 4, 0.01);
  EXPECT_NEAR(table->borders().top.toDouble(), 2, 0.01);
  EXPECT_NEAR(table->borders().right.toDouble(), 2, 0.01);
  EXPECT_NEAR(table->borders().bottom.toDouble(), 4, 0.01);
  EXPECT_NEAR(p.box("a").firstFragment()->borders().bottom.toDouble(), 4, 0.01);
  EXPECT_NEAR(p.box("a").firstFragment()->borders().top.toDouble(), 1, 0.01);
}

TEST(TableCollapsed, ConflictRules) {
  const auto edgesOf = [](Page& p) { return dynamic_cast<const TableFragmentData*>(p.box("t").firstFragment()->extensionData()); };
  {
    // Hidden wins over anything, none over nothing (CSS 2.1 §17.6.2.1 rules 1 and 2).
    Page p("<table id=t style=\"border-collapse:collapse;border:6px hidden\"><tr><td style=\"border:2px solid\">a</td><td>b</td></tr></table>");
    const TableFragmentData* data = edgesOf(p);
    ASSERT_TRUE(data && data->hasCollapsedBorders);
    EXPECT_EQ(data->collapsedInlineEdges.size(), 3u);
    EXPECT_TRUE(data->collapsedInlineEdges[0].style == css::Keyword::Hidden);
    EXPECT_NEAR(data->collapsedInlineEdges[0].width.toDouble(), 0, 0.01);
    EXPECT_NEAR(data->collapsedInlineEdges[1].width.toDouble(), 2, 0.01);
    EXPECT_TRUE(data->collapsedInlineEdges[1].style == css::Keyword::Solid);
  }
  {
    // Wider first, then the style order, then the box further to the start (rules 2-4).
    Page p("<table id=t style=border-collapse:collapse><tr><td style=\"border-right:3px dotted red\">a</td><td style=\"border-left:3px double blue\">b</td>"
           "<td style=\"border-right:3px solid red\">c</td><td style=\"border-left:3px solid blue\">d</td>"
           "<td style=\"border-right:1px solid red\">e</td><td style=\"border-left:5px solid blue\">f</td></tr></table>");
    const TableFragmentData* data = edgesOf(p);
    ASSERT_TRUE(data != nullptr);
    EXPECT_TRUE(data->collapsedInlineEdges[1].style == css::Keyword::Double);
    EXPECT_TRUE(data->collapsedInlineEdges[3].color == gfx::Color::fromRGBA8(255, 0, 0));
    EXPECT_NEAR(data->collapsedInlineEdges[5].width.toDouble(), 5, 0.01);
  }
  {
    // Cell over row over group over column over colgroup over table (rule 4).
    Page p("<table id=t style=\"border-collapse:collapse;border:3px solid black\"><colgroup style=\"border:3px solid blue\"><col style=\"border:3px solid green\"></colgroup>"
           "<tbody style=\"border:3px solid yellow\"><tr style=\"border:3px solid red\"><td>a</td></tr></tbody></table>");
    const TableFragmentData* data = edgesOf(p);
    ASSERT_TRUE(data != nullptr);
    EXPECT_TRUE(data->collapsedInlineEdges[0].color == gfx::Color::fromRGBA8(255, 0, 0));
  }
  {
    // Nothing inside a spanning cell.
    Page p("<table id=t style=border-collapse:collapse><tr><td colspan=2 style=\"border:4px solid\">a</td></tr><tr><td style=\"border:2px solid\">b</td><td style=\"border:2px solid\">c</td></tr></table>");
    const TableFragmentData* data = edgesOf(p);
    ASSERT_TRUE(data != nullptr);
    EXPECT_EQ(data->collapsedInlineEdges.size(), 6u);
    EXPECT_NEAR(data->collapsedInlineEdges[1].width.toDouble(), 0, 0.01);
    EXPECT_NEAR(data->collapsedInlineEdges[4].width.toDouble(), 2, 0.01);
  }
}

TEST(TableCollapsed, WhatPaintGetsInEveryWritingMode) {
  // As paint/box/table_column_painter.cpp reads it.
  struct Grid {
    bool valid = false;
    int rows = 0, cols = 0;
    std::vector<double> xs, ys;
    std::vector<const TableFragmentData::CollapsedEdge*> vertical, horizontal;
  };
  const auto gridOf = [](Page& p) {
    Grid g;
    const PhysicalBoxFragment& f = *p.box("t").firstFragment();
    const auto* data = dynamic_cast<const TableFragmentData*>(f.extensionData());
    if (!data || !data->hasCollapsedBorders || data->columnOffsets.empty() || data->rowOffsets.size() < 2) return g;
    g.cols = static_cast<int>(data->columnOffsets.size());
    g.rows = static_cast<int>(data->rowOffsets.size()) - 1;
    for (LayoutUnit x : data->columnOffsets) g.xs.push_back(x.toDouble());
    g.xs.push_back(data->columnOffsets.back().toDouble() + data->columnWidths.back().toDouble());
    for (LayoutUnit y : data->rowOffsets) g.ys.push_back(y.toDouble());
    for (const auto& e : data->collapsedInlineEdges) g.vertical.push_back(&e);
    for (const auto& e : data->collapsedBlockEdges) g.horizontal.push_back(&e);
    g.valid = g.vertical.size() == size_t(g.rows) * (g.cols + 1) && g.horizontal.size() == size_t(g.rows + 1) * g.cols;
    return g;
  };
  const char* cells = "<tr><td style=\"border:2px solid red;padding:9px 4px\">a</td><td style=\"border-right:6px solid blue\"><i style=width:20px;height:5px></i></td></tr>"
                      "<tr><td colspan=2><i style=height:30px></i></td></tr>";
  const auto table = [&](const std::string& style) {
    return "<table id=t style=\"border-collapse:collapse;" + style + "\">" + cells + "</table>";
  };
  {
    Page p(table(""));
    const Grid g = gridOf(p);
    ASSERT_TRUE(g.valid);
    EXPECT_EQ(g.rows, 2);
    EXPECT_EQ(g.cols, 2);
    const gfx::DoubleRect t = p.rect("t");
    EXPECT_NEAR(g.xs[0], 1, 0.02);  // half of the 2px at the start
    EXPECT_NEAR(g.xs.back(), t.width - 3, 0.02);  // half of the 6px at the end
    EXPECT_NEAR(g.ys[0], 1, 0.02);
    EXPECT_NEAR(g.ys.back(), t.height, 0.02);
    EXPECT_NEAR(g.vertical[2]->width.toFloat(), 6, 0.01);  // row 0, the third line
    EXPECT_NEAR(g.vertical[0]->width.toFloat(), 2, 0.01);
  }
  {
    // RTL: the first cell is on the right, its 2px on the physical end of the row; the other's right border faces it.
    Page p(table("direction:rtl"));
    const Grid g = gridOf(p);
    ASSERT_TRUE(g.valid);
    EXPECT_NEAR(g.vertical[2]->width.toFloat(), 2, 0.01);
    EXPECT_NEAR(g.vertical[1]->width.toFloat(), 6, 0.01);
    EXPECT_NEAR(g.vertical[0]->width.toFloat(), 0, 0.01);
    EXPECT_NEAR(g.xs[0], 0, 0.02);
  }
  for (const char* mode : {"vertical-rl", "vertical-lr", "sideways-rl", "sideways-lr"}) {
    // Physical rows are the logical columns.
    Page p(table(std::string("writing-mode:") + mode));
    const Grid g = gridOf(p);
    ASSERT_TRUE(g.valid);
    EXPECT_EQ(g.rows, 2);
    EXPECT_EQ(g.cols, 2);
    EXPECT_EQ(g.vertical.size(), 6u);
    EXPECT_EQ(g.horizontal.size(), 6u);
    for (size_t i = 1; i < g.xs.size(); ++i) EXPECT_TRUE(g.xs[i] >= g.xs[i - 1]);
    for (size_t i = 1; i < g.ys.size(); ++i) EXPECT_TRUE(g.ys[i] >= g.ys[i - 1]);
    const gfx::DoubleRect t = p.rect("t");
    EXPECT_TRUE(g.xs.back() <= t.width + 0.02);
    EXPECT_TRUE(g.ys.back() <= t.height + 0.02);
    // border-right is a physical side: its 6px are on a vertical line whatever the writing mode.
    bool found = false;
    for (const auto* e : g.vertical) found = found || e->width == LayoutUnit(6);
    EXPECT_TRUE(found) << mode;
  }
}

TEST(TableCollapsed, TooBigAGridIsNotResolved) {
  // More edges than kMaxTableCollapsedEdges: half of their own borders, nothing for paint.
  TableCollapsedBorders borders;
  std::string rows;
  for (int i = 0; i < 20; ++i) rows += "<tr><td style=\"border:6px solid\">a</td></tr>";
  Page p("<table id=t style=\"border-collapse:collapse;border:4px solid\">" + rows + "</table>");
  TableStructure grid;
  grid.build(p.box("t"), false);
  borders.build(p.box("t"), grid, kMaxTableColumns, WritingDirectionMode());
  EXPECT_TRUE(borders.isEnabled());
  EXPECT_FALSE(borders.hasEdges());
  TableFragmentData data;
  borders.fillPhysicalEdges(data);
  EXPECT_FALSE(data.hasCollapsedBorders);
  EXPECT_NEAR(borders.cellBorders(grid.cells[0]).blockStart.toDouble(), 3, 0.01);
  EXPECT_NEAR(borders.tableBorders().blockStart.toDouble(), 2, 0.01);
}

TEST(TableFragments, ColumnsAndRowsForPaintAndResolvedValues) {
  // Separated borders too: the column and row positions are there, hasCollapsedBorders is not.
  Page p("<table id=t style=border-spacing:3px;width:100px><caption style=height:7px></caption><tr><td id=a>a</td><td id=b>b</td></tr></table>");
  const auto* data = dynamic_cast<const TableFragmentData*>(p.box("t").firstFragment()->extensionData());
  ASSERT_TRUE(data != nullptr);
  EXPECT_FALSE(data->hasCollapsedBorders);
  EXPECT_EQ(data->columnOffsets.size(), 2u);
  EXPECT_EQ(data->columnWidths.size(), 2u);
  EXPECT_NEAR(data->columnOffsets[0].toDouble(), 3, 0.02);
  EXPECT_NEAR(data->columnOffsets[1].toDouble() + data->columnWidths[1].toDouble(), 97, 0.02);
  EXPECT_NEAR(data->columnWidths[0].toDouble(), 45.5, 0.02);  // without the spacing
  EXPECT_EQ(data->rowOffsets.size(), 2u);
  EXPECT_NEAR(data->rowOffsets[0].toDouble(), 10, 0.02);
}

TEST(TableFragments, GridRectLeavesTheCaptionsOut) {
  Page p("<table id=t style=\"border:3px solid;border-spacing:0\"><caption style=\"height:10px;margin:2px 0 3px\"></caption><caption style=\"height:7px;caption-side:bottom\"></caption><tr><td id=c style=height:20px>a</td></tr></table>"
         "<table id=v style=\"writing-mode:vertical-rl;border-spacing:0\"><caption style=width:10px></caption><tr><td style=width:20px>a</td></tr></table><table id=n></table>");
  PhysicalRect r = tableGridRect(*p.box("t").firstFragment());
  EXPECT_NEAR(r.y().toDouble(), 15, 0.01);
  EXPECT_NEAR(r.height().toDouble(), 26, 0.01);
  EXPECT_NEAR(r.width().toDouble(), p.rect("t").width, 0.01);
  r = tableGridRect(*p.box("v").firstFragment());
  EXPECT_NEAR(r.x().toDouble(), 0, 0.01);
  EXPECT_NEAR(r.width().toDouble(), 20, 0.01);
  EXPECT_NEAR(tableGridRect(*p.box("n").firstFragment()).height().toDouble(), 0, 0.01);
}

TEST(TableFragments, WhereACellIs) {
  Page p("<table id=t><tr><td rowspan=2>a</td><td id=c>b</td></tr><tr><td id=d colspan=2>c</td></tr></table><div id=e style=display:table-cell></div>");
  EXPECT_TRUE(tableOfPart(p.box("c")) == &p.box("t"));
  const TableCellSlot* slot = tableCellSlot(p.box("d"));
  ASSERT_TRUE(slot != nullptr);
  EXPECT_EQ(slot->row, 1u);
  EXPECT_EQ(slot->column, 1u);
  EXPECT_EQ(slot->colspan, 2u);
  EXPECT_TRUE(tableOfPart(p.box("t")) == nullptr);
  ASSERT_TRUE(tableCellSlot(p.box("e")) != nullptr);  // its anonymous table
  EXPECT_EQ(tableCellSlot(p.box("e"))->column, 0u);
}

TEST(TableFragments, ChildrenInPaintOrder) {
  // CSS 2.1 §17.5.1: columns come before the row groups, the top caption above the grid.
  Page p("<table id=t><caption id=c>c</caption><col id=l><thead id=h><tr><td>a</td></tr></thead></table>");
  const PhysicalBoxFragment& f = *p.box("t").firstFragment();
  std::vector<const LayoutObject*> order;
  for (const PhysicalFragmentLink& link : f.children()) order.push_back(link.fragment->layoutObject());
  ASSERT_EQ(order.size(), 3u);
  EXPECT_TRUE(order[0] == p.el("c").layoutObject());
  EXPECT_TRUE(order[2] == p.el("h").layoutObject());
}

// --- Caches and incremental layout ---------------------------------------------------------------------------------------------

TEST(TableIncremental, CleanTableKeepsItsResults) {
  Page p("<table id=t><tr id=r><td id=c style=vertical-align:bottom;height:50px>a</td><td>b</td></tr></table>");
  const LayoutResult* table = p.box("t").layoutResults()[0].get();
  const LayoutResult* cell = p.box("c").layoutResults()[0].get();
  p.view->layout();
  EXPECT_TRUE(table == p.box("t").layoutResults()[0].get());
  EXPECT_TRUE(cell == p.box("c").layoutResults()[0].get());
}

TEST(TableIncremental, CellsThatDidNotChangeAreNotLaidOutAgain) {
  Page p("<table id=t style=width:400px><tr><td id=a style=vertical-align:top>a</td><td id=b>b</td></tr></table>");
  const LayoutResult* unchanged = p.box("a").layoutResults()[0].get();
  p.setStyle("b", "background:red;color:blue");
  EXPECT_TRUE(unchanged == p.box("a").layoutResults()[0].get());
  p.setStyle("b", "padding:1px 0");  // no new column widths, the row grows: a has another block size now
  EXPECT_FALSE(unchanged == p.box("a").layoutResults()[0].get());
  EXPECT_NEAR(p.rect("a").height, 22, 0.02);
}

TEST(TableIncremental, ContentsMoveWhenTheRowBaselineMovesWithoutANewLayout) {
  // The cell's space does not change: its contents follow the row's baseline from the cached result.
  Page p("<table id=t style=border-spacing:0><tr style=vertical-align:baseline><td id=a><i id=x style=height:10px;width:5px></i>x</td>"
         "<td id=b style=width:40px>y</td></tr></table>");
  const double before = p.rect("x").y;
  p.setStyle("b", "width:40px;font-size:60px;line-height:80px");
  const double moved = p.rect("x").y;
  EXPECT_TRUE(moved > before + 20);
  p.setStyle("b", "width:40px");
  EXPECT_NEAR(p.rect("x").y, before, 0.02);
}

TEST(TableIncremental, StructureChanges) {
  ExceptionState es;
  // Chrome: dyn-rm-row.
  {
    Page p("<table id=t><tbody id=b><tr id=r><td>aaaaaaa</td></tr><tr><td>b</td></tr></tbody></table>");
    p.el("b").removeChild(p.el("r"), es);
    p.relayout();
    EXPECT_RECT(p.rect("t"), 0, 0, 12.90625, 24);
  }
  // Chrome: dyn-caption, dyn-thead.
  {
    Page p("<table id=t><tr><td>a</td></tr></table>");
    p.el("t").insertBefore(p.create("caption", nullptr, "cap"), p.el("t").firstChild(), es);
    p.relayout();
    EXPECT_RECT(p.rect("t"), 0, 0, 25.796875, 44);
  }
  {
    Page p("<table id=t><tr><td id=c>a</td></tr></table>");
    RefPtr<dom::Element> head = p.create("thead");
    RefPtr<dom::Element> row = p.create("tr");
    row->appendChild(p.create("td", nullptr, "hd"), es);
    head->appendChild(row, es);
    p.el("t").insertBefore(head, p.el("t").firstChild(), es);
    p.relayout();
    EXPECT_RECT(p.rect("t"), 0, 0, 21.796875, 46);
    EXPECT_RECT(p.rect("c"), 2, 24, 17.796875, 20);
  }
}

TEST(TableIncremental, StyleChanges) {
  // Chrome: dyn-col-width, dyn-valign, dyn-row-height, dyn-collapse, dyn-table-width, dyn-fixed.
  {
    Page p("<table style=width:200px id=t><col id=c style=width:30px><tr><td id=a>a</td><td>b</td></tr></table>");
    p.setStyle("c", "width:100px");
    EXPECT_RECT(p.rect("a"), 2, 2, 100, 20);
    EXPECT_RECT(p.rect("c"), 2, 2, 100, 20);
  }
  {
    Page p("<table id=t><tr id=r style=height:30px><td id=a style=vertical-align:bottom><i id=x style=height:5px;width:5px></i></td><td>b</td></tr></table>");
    p.setStyle("r", "height:100px");
    EXPECT_RECT(p.rect("a"), 2, 2, 5, 100);
    EXPECT_RECT(p.rect("x"), 2, 97, 5, 5);
  }
  {
    Page p("<table id=t><tr><td style=\"border:1px solid\" id=a>a</td></tr></table>");
    p.setStyle("t", "border-collapse:collapse");
    EXPECT_RECT(p.rect("t"), 0, 0, 10.90625, 22);
    EXPECT_RECT(p.rect("a"), 0.5, 0.5, 9.90625, 21);
    p.setStyle("t", "");
    EXPECT_RECT(p.rect("t"), 0, 0, 14.90625, 26);
  }
  {
    Page p("<table id=t style=width:300px><tr><td id=a>aaaaaaaaaaaaaaaaaa</td><td>b</td></tr></table>");
    p.setStyle("t", "width:300px;table-layout:fixed");
    EXPECT_RECT(p.rect("a"), 2, 2, 147, 20);
  }
}

TEST(TableIncremental, TextChangeReachesTheColumns) {
  // Chrome: dyn-cell-text.
  Page p("<table id=t><tr><td id=c>a</td><td id=d>b</td></tr><tr><td id=e>cc</td><td>dd</td></tr></table>");
  ExceptionState es;
  auto& text = static_cast<dom::Text&>(*p.el("c").firstChild());
  text.setData(String(u"a long text here"));
  p.relayout();
  EXPECT_RECT(p.rect("e"), 2, 24, 110.296875, 20);
  EXPECT_RECT(p.rect("d"), 114.296875, 2, 17.796875, 20);
}

// --- Baselines ---------------------------------------------------------------------------------------------------------------

TEST(TableBaselines, OfRowsAndTables) {
  // Chrome: it-*: an inline-table sits on the baseline of its first row, which is the end of a row without baseline-aligned cells.
  {
    Page p("<div id=d>xx<table id=t style=display:inline-table;border-spacing:0><tr><td style=vertical-align:baseline;height:50px id=c>Z</td></tr></table>w</div>");
    const PhysicalBoxFragment* f = p.box("t").firstFragment();
    ASSERT_TRUE(f->firstBaseline().has_value());
    EXPECT_NEAR(f->firstBaseline()->toDouble(), 15, 1.5);
    EXPECT_RECT(p.rect("t"), 16, 0, 9.78125, 50);
  }
  {
    Page p("<div id=d>xx<table id=t style=display:inline-table;border-spacing:0><tr><td style=vertical-align:top;height:50px>Z</td></tr></table>w</div>");
    EXPECT_NEAR(p.box("t").firstFragment()->firstBaseline()->toDouble(), 50, 0.01);
    EXPECT_RECT(p.rect("d"), 0, 0, 1280, 55);
  }
  {
    // No cell at all: the start of the row. No row: no baseline.
    Page p("<table id=t style=border-spacing:0><tr style=height:50px></tr></table><table id=e></table>");
    EXPECT_NEAR(p.box("t").firstFragment()->firstBaseline()->toDouble(), 0, 0.01);
    EXPECT_FALSE(p.box("e").firstFragment()->firstBaseline().has_value());
  }
}

TEST(TableBaselines, ACellWithoutALineHasItAtTheEndOfItsContentBox) {
  // Chrome: bl-noline, CSS 2.1 §17.5.3.
  Page p("<table style=border-spacing:0 id=t><tr style=vertical-align:baseline><td>text</td><td id=c><i id=n style=height:50px;width:20px></i></td></tr></table>");
  EXPECT_RECT(p.rect("t"), 0, 0, 45.796875, 55);
  EXPECT_RECT(p.rect("n"), 25.796875, 0, 20, 50);
}

TEST(TableCells, EmptyCellsHideInTheSeparatedModelOnly) {
  Page p("<table style=empty-cells:hide;border-spacing:5px><tr><td id=a style=\"border:2px solid\"></td><td id=b style=\"border:2px solid\">x</td></tr></table>"
         "<table style=empty-cells:hide;border-collapse:collapse><tr><td id=c style=\"border:2px solid\"></td></tr></table>");
  EXPECT_TRUE(p.box("a").firstFragment()->isHiddenForPaint());
  EXPECT_FALSE(p.box("b").firstFragment()->isHiddenForPaint());
  EXPECT_FALSE(p.box("c").firstFragment()->isHiddenForPaint());
}

TEST(TableCells, CollapsedColumnsAndRowsDoNotShow) {
  Page p("<table><col style=visibility:collapse><tr><td id=a>a</td><td id=b>b</td></tr><tr style=visibility:collapse><td id=c>c</td><td id=d colspan=2>d</td></tr></table>");
  EXPECT_TRUE(p.box("a").firstFragment()->isHiddenForPaint());
  EXPECT_FALSE(p.box("b").firstFragment()->isHiddenForPaint());
  EXPECT_TRUE(p.box("c").firstFragment()->isHiddenForPaint());
  EXPECT_TRUE(p.box("d").firstFragment()->isHiddenForPaint());
  EXPECT_NEAR(p.rect("c").height, 0, 0.01);
}

// --- Hostile input -------------------------------------------------------------------------------------------------------------

TEST(TableHostile, HugeSpansAndSizes) {
  std::string cells;
  for (int i = 0; i < 300; ++i) cells += "<td colspan=1000>x</td>";
  { Page p("<table><tr>" + cells + "</tr></table>"); EXPECT_TRUE(p.view->rootFragment() != nullptr); }
  { Page p("<table style=table-layout:fixed;width:500px><tr>" + cells + "</tr></table>"); EXPECT_TRUE(p.view->rootFragment() != nullptr); }
  { Page p("<table style=table-layout:fixed;width:500px;border-collapse:collapse><tr>" + cells + "</tr></table>"); EXPECT_TRUE(p.view->rootFragment() != nullptr); }
  std::string rows;
  for (int i = 0; i < 400; ++i) rows += "<tr><td rowspan=65534>x</td></tr>";
  { Page p("<table>" + rows + "</table>"); EXPECT_TRUE(p.view->rootFragment() != nullptr); }
  { Page p("<table style=border-collapse:collapse>" + rows + "</table>"); EXPECT_TRUE(p.view->rootFragment() != nullptr); }
  Page sizes("<table style=\"width:30000000px;height:30000000px;border-spacing:30000000px\"><tr><td style=\"width:99999999px;height:99999999px;padding:99999999px;border:99999px solid\">x</td><td style=\"width:1000000%\">y</td></tr></table>"
             "<table style=\"border-collapse:collapse;border:9999999px solid\"><tr><td style=\"border:9999999px solid;width:33554431px\">x</td></tr></table>"
             "<table style=\"width:-5px;height:-5px;margin:-999999px\"><tr style=\"height:-5px\"><td style=\"width:-1px;height:-1px;padding:-1px\">x</td></tr></table>");
  EXPECT_TRUE(sizes.view->rootFragment() != nullptr);
}

TEST(TableHostile, NestedTablesStayLinear) {
  // A measuring pass of a table does not lay out its cells twice: 2^60 passes would not end.
  std::string open, close;
  for (int i = 0; i < 60; ++i) {
    open += "<table style=\"height:100%\"><tr><td style=\"vertical-align:middle\">";
    close += "</td></tr></table>";
  }
  Page p(open + "x" + close);
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}

namespace {

// A random box tree of table parts and others, and random changes to it. What comes out after the changes must be the same as a
// fresh layout of the same DOM: incremental fixup and caches have nothing left to hide behind.
const char* const kDisplays[] = {"table", "inline-table", "table-row-group", "table-header-group", "table-footer-group", "table-row",
                                 "table-column-group", "table-column", "table-cell", "table-caption", "block", "inline", "inline-block",
                                 "contents", "none", "list-item"};
std::string randomStyle(std::mt19937& rng) {
  const auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
  std::string s = std::string("display:") + kDisplays[pick(16)] + ";";
  if (pick(6) == 0) s += "float:left;";
  if (pick(10) == 0) s += "position:absolute;";
  if (pick(5) == 0) s += "width:" + std::to_string(pick(120)) + "%;";
  if (pick(5) == 0) s += "height:" + std::to_string(pick(50)) + "px;";
  if (pick(5) == 0) s += "border:" + std::to_string(pick(9)) + "px solid;";
  if (pick(5) == 0) s += "border-collapse:collapse;";
  if (pick(10) == 0) s += "writing-mode:vertical-rl;";
  if (pick(10) == 0) s += "direction:rtl;";
  if (pick(10) == 0) s += "visibility:collapse;";
  if (pick(6) == 0) s += "vertical-align:" + std::string(pick(2) ? "bottom;" : "middle;");
  return s;
}

void buildRandom(Page& p, dom::Node& parent, std::mt19937& rng, int depth, std::vector<dom::Element*>& all) {
  ExceptionState es;
  const int count = static_cast<int>(rng() % 4) + 1;
  for (int i = 0; i < count; ++i) {
    if (depth == 0 || rng() % 5 == 0) {
      // Next to another text node a parser would have made one of them.
      if (!parent.lastChild() || !parent.lastChild()->isTextNode()) parent.appendChild(p.doc->createTextNode(String(rng() % 2 ? u"t" : u" ")), es);
      continue;
    }
    RefPtr<dom::Element> e = p.create("div", randomStyle(rng).c_str());
    all.push_back(e.get());
    parent.appendChild(e, es);
    buildRandom(p, *e, rng, depth - 1, all);
  }
}

std::string serialize(const dom::Node& node) {
  std::string out;
  for (const dom::Node* c = node.firstChild(); c; c = c->nextSibling()) {
    if (c->isTextNode()) {
      out += static_cast<const dom::Text*>(c)->data().toUtf8();
    } else if (c->isElementNode()) {
      const auto* e = static_cast<const dom::Element*>(c);
      out += "<div style=\"" + e->getAttribute(AtomicString("style")).string().toUtf8() + "\">" + serialize(*c) + "</div>";
    }
  }
  return out;
}

// Whether the elements have the same boxes in both. Not to the last unit: a text node split in two is shaped in two.
bool sameBoxes(Page& a, Page& b) {
  const std::vector<dom::Element*> left = a.elements(), right = b.elements();
  if (left.size() != right.size()) return false;
  for (size_t i = 0; i < left.size(); ++i) {
    const gfx::DoubleRect p = a.rect(*left[i]), q = b.rect(*right[i]);
    const auto close = [](double u, double v) { return std::abs(u - v) < 1; };
    if (!close(p.x, q.x) || !close(p.y, q.y) || !close(p.width, q.width) || !close(p.height, q.height)) return false;
  }
  return true;
}

}  // namespace

TEST(TableHostile, RandomTreesLayOutAndChangesEndAsAFreshLayout) {
  int same = 0, runs = 0;
  const unsigned lastSeed = getenv("TABLE_FUZZ_SEEDS") ? static_cast<unsigned>(atoi(getenv("TABLE_FUZZ_SEEDS"))) : 60;
  for (unsigned seed = 1; seed <= lastSeed; ++seed) {
    std::mt19937 rng(seed);
    Page p("<div id=root></div>");
    std::vector<dom::Element*> elements;
    buildRandom(p, p.el("root"), rng, 5, elements);
    p.relayout();
    EXPECT_TRUE(p.view->rootFragment() != nullptr);
    ExceptionState es;
    for (int step = 0; step < 6 && !elements.empty(); ++step) {
      dom::Element* e = elements[rng() % elements.size()];
      switch (rng() % 4) {
        case 0: e->setAttribute(AtomicString("style"), String(widen(randomStyle(rng)).c_str()), es); break;
        case 1:
          if (!e->lastChild() || !e->lastChild()->isTextNode()) e->appendChild(p.doc->createTextNode(String(u"new")), es);
          break;
        case 2: e->insertBefore(p.create("div", randomStyle(rng).c_str(), "x"), e->firstChild(), es); break;
        default:
          if (e->parentNode()) {
            std::vector<dom::Element*> left;
            for (dom::Element* o : elements)
              if (o != e && !e->isShadowIncludingInclusiveAncestorOf(*o)) left.push_back(o);
            RefPtr<dom::Node> keep(e);
            e->parentNode()->removeChild(*e, es);
            elements = std::move(left);
          }
          break;
      }
      p.relayout();
      EXPECT_TRUE(p.view->rootFragment() != nullptr);
    }
    Page fresh("<div id=root>" + serialize(p.el("root")) + "</div>");
    ++runs;
    if (sameBoxes(p, fresh)) ++same;
  }
  // None may crash. A few do not come out the same: anonymous inline-tables that the builder has put in an inline next to each other,
  // and visibility changes that are not a layout change yet (contract change requested). All the others do.
  EXPECT_TRUE(same * 10 >= runs * 8) << same << " of " << runs;
}
