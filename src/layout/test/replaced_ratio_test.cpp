// Replaced boxes with a natural aspect ratio but no natural width or height (an <svg viewBox> without width and height, an
// <img> of such an SVG): with width and height auto they fill the available inline size (CSS 2.1 §10.3.2's suggestion,
// Blink's stretch-fit in ComputeReplacedSize) and contribute nothing to min-content and max-content sizes. Expected
// boxes were read from Chrome 157 (tests/probes/replaced-ratio/chrome*.json, ratio 2:1).
//
// The layout module does not link the SVG module or decode images, so the test registers a layout object factory for the
// SVG namespace that gives every outermost <svg> a replaced box with only the ratio of its viewBox: kind Foreign like
// LayoutSVGRoot, or, with data-kind=img, kind Replaced like the box of an <img>, which also loses the UA sheet's
// overflow:hidden of an <svg>.
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/foreign_layout.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

const AtomicString& svgNamespace() {
  static const AtomicString ns("http://www.w3.org/2000/svg");
  return ns;
}

// A ratio-only replaced box: the ratio of viewBox="x y w h", no natural size; no viewBox gives no ratio either.
class RatioOnlyBox final : public LayoutReplaced {
 public:
  RatioOnlyBox(dom::Element& e, std::shared_ptr<const style::ComputedStyle> s, bool imgLike, std::optional<float> ratio)
      : LayoutReplaced(&e, std::move(s), ReplacedKind::Other), imgLike_(imgLike), ratio_(ratio) {}
  gfx::IntrinsicSize intrinsicSize() const override {
    gfx::IntrinsicSize natural;
    natural.aspectRatio = ratio_;
    return natural;
  }
  FormattingContextKind formattingContextKind() const override {
    return imgLike_ ? FormattingContextKind::Replaced : FormattingContextKind::Foreign;
  }

 private:
  bool imgLike_;
  std::optional<float> ratio_;
};

std::unique_ptr<LayoutObject> createRatioOnlyBox(dom::Element& e, const style::ComputedStyle&) {
  const dom::Node* parent = e.parentNode();
  if (parent && parent->isElementNode() && static_cast<const dom::Element*>(parent)->namespaceURI() == svgNamespace())
    return nullptr;
  std::optional<float> ratio;
  const AtomicString& viewBox = e.getAttribute(AtomicString("viewBox"));
  float x = 0, y = 0, w = 0, h = 0;
  if (!viewBox.isNull() && std::sscanf(viewBox.string().toUtf8().c_str(), "%f %f %f %f", &x, &y, &w, &h) == 4 && w > 0 && h > 0)
    ratio = w / h;
  const bool imgLike = e.getAttribute(AtomicString("data-kind")) == AtomicString("img");
  return std::make_unique<RatioOnlyBox>(e, e.computedStyle(), imgLike, ratio);
}

std::u16string widen(const std::string& s) {
  std::u16string out;
  for (unsigned char c : s) out.push_back(static_cast<char16_t>(c));
  return out;
}

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;
  explicit Page(const std::string& body) {
    html::registerHTMLElements();
    registerLayoutObjectFactory(svgNamespace(), createRatioOnlyBox);
    const std::u16string wide =
        widen("<!doctype html><html><meta charset=utf-8><style>body{margin:8px;font:12px sans-serif}</style><body>" + body);
    doc = html::parseHTMLString(String(StringView(wide)), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<LayoutView>(*doc, *engine);
    view->setViewportSize({LayoutUnit(800), LayoutUnit(600)});
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
    registerLayoutObjectFactory(svgNamespace(), nullptr);  // the other tests see <svg> without the SVG module
  }
  gfx::DoubleRect rect(const char* id) {
    dom::Element* e = doc->getElementById(AtomicString(id));
    if (!e || !e->layoutObject()) return {};
    std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(*e->layoutObject());
    return quads.empty() ? gfx::DoubleRect() : quads[0].boundingBox();
  }
};

// The markup `tpl` with {X} replaced by a ratio-only svg (id s) or an img-like one (id i) with style `style` and the given
// viewBox (none when empty).
std::string fill(std::string tpl, const char* id, const std::string& style, const std::string& viewBox, bool img) {
  std::string el = std::string("<svg id=") + id + (img ? " data-kind=img style='overflow:visible;" : " style='") + style + "'" +
                   (viewBox.empty() ? "" : " viewBox='" + viewBox + "'") + "></svg>";
  const size_t at = tpl.find("{X}");
  if (at != std::string::npos) tpl.replace(at, 3, el);
  return "<section>" + tpl + "</section>";
}

struct Case {
  double svgW, svgH, imgW, imgH;
};

void check(const char* name, const std::string& tpl, const std::string& style, Case want,
           const std::string& viewBox = "0 0 40 20") {
  Page p(fill(tpl, "s", style, viewBox, false) + fill(tpl, "i", style, viewBox, true));
  const gfx::DoubleRect s = p.rect("s"), i = p.rect("i");
  std::printf("  %-24s svg %gx%g img %gx%g\n", name, s.width, s.height, i.width, i.height);
  EXPECT_NEAR(s.width, want.svgW, 0.5);
  EXPECT_NEAR(s.height, want.svgH, 0.5);
  EXPECT_NEAR(i.width, want.imgW, 0.5);
  EXPECT_NEAR(i.height, want.imgH, 0.5);
}

void same(const char* name, const std::string& tpl, const std::string& style, double w, double h,
          const std::string& viewBox = "0 0 40 20") {
  check(name, tpl, style, {w, h, w, h}, viewBox);
}

}  // namespace

// --- the available inline size, minus margins, borders and padding ----------------------------------------------------

TEST(ReplacedRatio, FillsTheAvailableInlineSizeInFlow) {
  same("block", "<div style='width:500px'>{X}</div>", "", 500, 250);
  same("sized-div", "<div style='width:68px;height:21px'>{X}</div>", "", 68, 34);
  same("span-in-block", "<div style='width:400px'><span>{X}</span></div>", "", 400, 200);
  same("inline-text", "<div style='width:400px'>abc {X} def</div>", "", 400, 200);
  same("self-block", "<div style='width:400px'>{X}</div>", "display:block", 400, 200);
  same("self-block-margin", "<div style='width:400px'>{X}</div>", "display:block;margin:0 50px", 300, 150);
  same("padding-box", "<div style='width:400px'>{X}</div>", "padding:10px;border:2px solid", 400, 212);
  same("ib-block-child", "<div style='display:inline-block'><div style='width:120px'>{X}</div></div>", "", 120, 60);
}

TEST(ReplacedRatio, FillsTheAvailableInlineSizeWhenShrinkToFitItself) {
  same("self-float", "<div style='width:400px'>{X}</div>", "float:left", 400, 200);
  same("float-margin", "<div style='width:400px'>{X}</div>", "float:left;margin-left:20px", 380, 190);
  same("self-inline-block", "<div style='width:400px'>{X}</div>", "display:inline-block", 400, 200);
  const std::string cb = "<div style='position:relative;width:400px;height:250px'>{X}</div>";
  same("self-abspos", cb, "position:absolute", 400, 200);
  same("self-abspos-lr", cb, "position:absolute;left:10px;right:10px", 380, 190);
  same("abspos-left", cb, "position:absolute;left:50px", 350, 175);
}

TEST(ReplacedRatio, VerticalWritingModeFillsTheVerticalInlineAxis) {
  same("vertical-wm", "<div style='writing-mode:vertical-rl;height:300px'>{X}</div>", "", 600, 300);
}

// --- min-content and max-content contributions are zero ---------------------------------------------------------------

TEST(ReplacedRatio, ShrinkToFitAncestorsCollapseIt) {
  same("inline-block", "<div style='width:400px'><div style='display:inline-block'>{X}</div></div>", "", 0, 0);
  same("float", "<div style='width:400px'><div style='float:left'>{X}</div></div>", "", 0, 0);
  same("abspos", "<div style='position:relative;width:400px;height:250px'><div style='position:absolute'>{X}</div></div>", "", 0, 0);
  same("fit-content-div", "<div style='width:fit-content'>{X}</div>", "", 0, 0);
  same("min-content-div", "<div style='width:min-content'>{X}</div>", "", 0, 0);
  same("flex-row-wrapped", "<div style='display:flex;width:400px'><div>{X}</div></div>", "", 0, 0);
  same("inline-flex-alone", "<div style='display:inline-flex'>{X}</div>", "", 0, 0);
  same("grid-auto-col", "<div style='display:grid;grid-template-columns:auto 1fr;width:400px'>{X}<b>x</b></div>", "", 0, 0);
  same("auto-table", "<table><tr><td>{X}</td><td>x</td></tr></table>", "", 0, 0);
  same("button", "<button>{X}</button>", "", 0, 0);
}

TEST(ReplacedRatio, ContributionsKeepBordersPaddingAndMinWidth) {
  same("ib-padding", "<div style='display:inline-block'>{X}</div>", "padding:10px;border:2px solid", 24, 24);
  same("ib-minw", "<div style='display:inline-block'>{X}</div>", "min-width:50px", 50, 25);
}

// --- flex and grid --------------------------------------------------------------------------------------------------

TEST(ReplacedRatio, FlexItems) {
  same("flex-row", "<div style='display:flex;width:400px'>{X}</div>", "", 400, 200);
  same("flex-none", "<div style='display:flex;width:400px'>{X}<b>x</b></div>", "flex:none", 400, 200);
  same("flex-row-center", "<div style='display:flex;align-items:center;width:400px'>{X}</div>", "", 400, 200);
  same("flex-row-height", "<div style='display:flex;width:400px;height:24px'>{X}</div>", "", 48, 24);
  same("flex-col", "<div style='display:flex;flex-direction:column;width:400px'>{X}</div>", "", 400, 200);
  same("flex-col-center", "<div style='display:flex;flex-direction:column;align-items:center;width:400px'>{X}</div>", "", 400, 200);
  same("flex-col-stretch-pad", "<div style='display:flex;flex-direction:column;width:400px'>{X}</div>", "padding:5px", 400, 205);
  // The automatic minimum size of an img is what fills the container (Chrome); the UA sheet's overflow:hidden on an svg
  // leaves it none, and it can shrink to nothing.
  check("flex-fixed-sib", "<div style='display:flex;width:400px'>{X}<div style='width:100px;flex:none;height:5px'></div></div>", "",
        {300, 150, 400, 200});
  same("flex-fixed-sib-minw0", "<div style='display:flex;width:400px'>{X}<div style='width:100px;flex:none;height:5px'></div></div>",
       "min-width:0", 300, 150);
  same("flex-fixed-sib-clip", "<div style='display:flex;width:400px'>{X}<div style='width:100px;flex:none;height:5px'></div></div>",
       "overflow:clip", 400, 200);
}

TEST(ReplacedRatio, GridItems) {
  same("grid", "<div style='display:grid;width:400px'>{X}</div>", "", 400, 200);
  same("grid-start", "<div style='display:grid;width:400px'>{X}</div>", "justify-self:start", 400, 200);
  same("grid-center", "<div style='display:grid;width:400px'>{X}</div>", "justify-self:center", 400, 200);
}

TEST(ReplacedRatio, TableCellsShareTheTableWidth) {
  // The cell takes no width for it: a fixed-width neighbour leaves it the rest of the table.
  same("table-cell", "<table style='width:400px;border-spacing:0'><tr><td style='padding:0'>{X}</td>"
       "<td style='padding:0;width:300px'></td></tr></table>", "", 100, 50);
}

// --- unchanged: no ratio, a specified size or a percentage --------------------------------------------------------------

TEST(ReplacedRatio, SpecifiedSizesAndNoRatioAreUnchanged) {
  same("no-ratio", "<div style='width:400px'><div style='display:inline-block'>{X}</div></div>", "", 300, 150, "");
  same("no-ratio-flex-col", "<div style='display:flex;flex-direction:column;width:400px'>{X}</div>", "", 400, 150, "");
  same("css-height", "<div style='width:400px'>{X}</div>", "height:14px", 28, 14);
  same("css-width", "<div style='width:400px'>{X}</div>", "width:24px", 24, 12);
  same("max-width", "<div style='width:400px'>{X}</div>", "max-width:100px", 100, 50);
  same("flex-row-height-auto-w", "<div style='display:flex;width:400px'>{X}</div>", "height:24px", 48, 24);
  // A percentage of an indefinite size behaves as auto for the contributions, with the 300px default object size.
  same("percent-in-inline-block", "<div style='width:400px'><div style='display:inline-block'>{X}</div></div>", "width:100%", 300, 150);
  same("percent-in-block", "<div style='width:68px;height:21px'>{X}</div>", "width:100%", 68, 34);
}
