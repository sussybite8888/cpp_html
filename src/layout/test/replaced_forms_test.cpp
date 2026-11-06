// Tests of replaced element sizing, the image fallback, object-fit, form control sizes and the fieldset algorithm
// (WORKPLAN.md layout-replaced-forms). Expected boxes marked "Chrome" were read from Chrome 156 (tests/pages/forms and
// tests/pages/images references, tests/probes/layout-replaced-forms).
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/forms/fieldset_layout.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/forms/metrics.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/replaced/replaced_sizing.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;

namespace {

std::u16string widen(const std::string& s) {
  std::u16string out;
  for (unsigned char c : s) out.push_back(static_cast<char16_t>(c));
  return out;
}

// The body font is Helvetica 14px as in the form corpus; controls take their own UA font (Arial 13.3333px).
constexpr const char* kPrelude =
    "<!doctype html><html><meta charset=utf-8><style>body{margin:0;font:14px/1.3 Helvetica,Arial,sans-serif}</style><body>";

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;
  explicit Page(const std::string& body, bool quirks = false) {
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
    view->setViewportSize({LayoutUnit(800), LayoutUnit(600)});
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  LayoutBox* box(const char* id) { return el(id).layoutObject() ? static_cast<LayoutBox*>(el(id).layoutObject()) : nullptr; }
  gfx::DoubleRect rect(const char* id) {
    std::vector<gfx::DoubleQuad> quads = mapLocalQuadsToViewport(*el(id).layoutObject());
    return quads.empty() ? gfx::DoubleRect() : quads[0].boundingBox();
  }
  double w(const char* id) { return rect(id).width; }
  double h(const char* id) { return rect(id).height; }
  void relayout() {
    engine->recalcStyle();
    view->treeBuilder().update(*doc, engine->takeRecalcChanges());
    view->layout();
  }
  void setAttr(const char* id, const char* name, const char* value) {
    ExceptionState es;
    el(id).setAttribute(AtomicString(name), String(value), es);
    relayout();
  }
};

PhysicalSize psize(int w, int h) { return {LayoutUnit(w), LayoutUnit(h)}; }

}  // namespace

// --- natural sizes (HTML §15.4.2, CSS Images 3 §4) -------------------------------------------------------------------

TEST(Replaced, CanvasUsesItsBitmapSizeAndRatio) {
  Page p("<canvas id=a></canvas><canvas id=b width=120 height=40></canvas><canvas id=c width=120 height=40 style='width:60px'></canvas>"
         "<canvas id=d width=120 height=40 style='height:20px'></canvas><canvas id=e width=0 height=10></canvas>");
  EXPECT_EQ(p.w("a"), 300.0);
  EXPECT_EQ(p.h("a"), 150.0);
  EXPECT_EQ(p.w("b"), 120.0);
  EXPECT_EQ(p.h("b"), 40.0);
  EXPECT_EQ(p.w("c"), 60.0);  // the ratio carries the other side (CSS 2.1 §10.3.2)
  EXPECT_EQ(p.h("c"), 20.0);
  EXPECT_EQ(p.w("d"), 60.0);
  EXPECT_EQ(p.h("d"), 20.0);
  EXPECT_EQ(p.w("e"), 0.0);
  EXPECT_EQ(p.h("e"), 10.0);
}

TEST(Replaced, FramesVideoAndEmbedDefaultTo300x150WithoutARatio) {
  Page p("<iframe id=f></iframe><iframe id=g style='width:600px'></iframe><video id=v></video><embed id=e>"
         "<video id=w style='width:150px'></video><audio id=a controls></audio>");
  EXPECT_EQ(p.w("f"), 304.0);  // html.css gives an iframe a 2px inset border
  EXPECT_EQ(p.h("f"), 154.0);
  EXPECT_EQ(p.w("g"), 604.0);
  EXPECT_EQ(p.h("g"), 154.0);  // no ratio: the height stays the default (Chrome)
  EXPECT_EQ(p.w("v"), 300.0);
  EXPECT_EQ(p.h("v"), 150.0);
  EXPECT_EQ(p.w("e"), 300.0);
  EXPECT_EQ(p.h("e"), 150.0);
  EXPECT_EQ(p.w("w"), 150.0);
  EXPECT_EQ(p.h("w"), 75.0);  // a video has the 2:1 ratio of its default size
  EXPECT_EQ(p.w("a"), 300.0);
  EXPECT_EQ(p.h("a"), 54.0);
}

TEST(Replaced, MinMaxAndBordersApplyToTheContentBox) {
  Page p("<canvas id=a width=100 height=50 style='border:3px solid;padding:2px;max-width:60px'></canvas>"
         "<canvas id=b width=100 height=50 style='box-sizing:border-box;width:40px'></canvas>");
  EXPECT_EQ(p.w("a"), 60.0 + 10.0);  // max-width bounds the content box: 60 + 2 * (3 + 2)
  EXPECT_EQ(p.h("a"), 30.0 + 10.0);
  EXPECT_EQ(p.w("b"), 40.0);
  EXPECT_EQ(p.h("b"), 20.0);
}

TEST(Replaced, ImagePixelsOfZoomedElementScale) {
  Page p("<canvas id=a width=100 height=50 style='zoom:2'></canvas>");
  EXPECT_EQ(p.w("a"), 200.0);
  EXPECT_EQ(p.h("a"), 100.0);
}

// --- <img> fallback (HTML §15.4.1) ----------------------------------------------------------------------------------

TEST(ImageFallback, AltTextWrapsAnInlineBoxWithTheIcon) {
  Page p("<img id=a alt='alt text'><img id=b alt='alt text' width=100 height=40>");
  // Chrome: 16px icon + the text; the dimension attributes do not apply to the inline fallback. The text is "alt text".
  EXPECT_NEAR(p.w("a"), 16 + 41.25, 0.6);
  EXPECT_NEAR(p.h("a"), 18.1875, 0.01);
  EXPECT_NEAR(p.w("b"), p.w("a"), 0.01);
  EXPECT_NEAR(p.h("b"), p.h("a"), 0.01);
}

TEST(ImageFallback, ModeDependsOnAltDimensionsAndQuirks) {
  Page p("<img id=a alt='x'><img id=b><img id=c alt=''><img id=d alt='x' width=30 height=20 style='display:inline-block'>");
  const auto mode = [&](const char* id) { return imageFallbackModeOf(static_cast<const LayoutReplaced&>(*p.box(id))); };
  EXPECT_EQ(mode("a"), ImageFallbackMode::AltText);
  EXPECT_EQ(mode("b"), ImageFallbackMode::Replaced);  // nothing to show but the icon
  EXPECT_EQ(mode("c"), ImageFallbackMode::Replaced);
  EXPECT_EQ(mode("d"), ImageFallbackMode::AltText);   // alt text and standards mode: dimensions do not make it replaced
  // The icon is 16x16 without alt, nothing for the decorative alt="".
  EXPECT_EQ(p.w("b"), 16.0);
  EXPECT_EQ(p.h("b"), 16.0);
  EXPECT_EQ(p.w("c"), 0.0);
  EXPECT_EQ(p.h("c"), 0.0);
  // A block or inline-block alt-text image keeps the sizes CSS gives it.
  EXPECT_EQ(p.w("d"), 30.0);
  EXPECT_EQ(p.h("d"), 20.0);
  Page quirks("<img id=a alt='x' width=30 height=20>", true);
  EXPECT_EQ(imageFallbackModeOf(static_cast<const LayoutReplaced&>(*quirks.box("a"))), ImageFallbackMode::Replaced);
  EXPECT_EQ(quirks.w("a"), 30.0);
  EXPECT_EQ(quirks.h("a"), 20.0);
}

TEST(ImageFallback, ImageThatHasNotLoadedIsEmptyUntilItHasASize) {
  // Blink's LayoutImage without content: 0x0, not the 300x150 of embedded content; the dimension attributes still size it.
  Page p("<img id=a src='nothing-loaded-yet.png'><img id=b src='nothing-loaded-yet.png' width=50 height=30><img id=c src='x.png' width=50>"
         "<input id=d type=image>");
  EXPECT_EQ(p.w("a"), 0.0);
  EXPECT_EQ(p.h("a"), 0.0);
  EXPECT_EQ(p.w("b"), 50.0);
  EXPECT_EQ(p.h("b"), 30.0);
  EXPECT_EQ(p.w("c"), 50.0);
  EXPECT_EQ(p.h("c"), 0.0);
}

TEST(ImageFallback, AltTextHasTheTextBaseline) {
  Page p("<div style='font:14px/20px Helvetica'>text <img id=a alt='alt'> more</div>");
  const gfx::DoubleRect r = p.rect("a");
  // The inline box sits on the text baseline: its top is the line's top plus the half leading, not hanging below.
  EXPECT_NEAR(r.height, 20.0, 0.5);
  EXPECT_NEAR(r.y, 0.0, 0.5);
}

// --- concrete object size and object-fit (CSS Images 3 §5) ----------------------------------------------------------

TEST(ObjectFit, ConcreteObjectSizeFollowsTheDefaultSizingAlgorithm) {
  gfx::IntrinsicSize both;
  both.width = 40;
  both.height = 20;
  EXPECT_EQ(concreteObjectSize(both, psize(100, 100)), psize(40, 20));
  gfx::IntrinsicSize widthOnly;
  widthOnly.width = 40;
  widthOnly.aspectRatio = 2.f;
  EXPECT_EQ(concreteObjectSize(widthOnly, psize(100, 100)), psize(40, 20));
  gfx::IntrinsicSize ratioOnly;
  ratioOnly.aspectRatio = 2.f;
  EXPECT_EQ(concreteObjectSize(ratioOnly, psize(100, 100)), psize(100, 50));  // contained in the default size
  EXPECT_EQ(concreteObjectSize(ratioOnly, psize(100, 20)), psize(40, 20));
  EXPECT_EQ(concreteObjectSize(gfx::IntrinsicSize(), psize(30, 10)), psize(30, 10));  // neither: the default size
}

TEST(ObjectFit, KeywordsAndPosition) {
  Page p("<style>canvas{width:100px;height:50px;display:block}</style>"
         "<canvas id=fill width=40 height=40 style='object-fit:fill'></canvas>"
         "<canvas id=contain width=40 height=40 style='object-fit:contain'></canvas>"
         "<canvas id=cover width=40 height=40 style='object-fit:cover'></canvas>"
         "<canvas id=none width=40 height=40 style='object-fit:none'></canvas>"
         "<canvas id=down width=200 height=40 style='object-fit:scale-down'></canvas>"
         "<canvas id=pos width=40 height=40 style='object-fit:none;object-position:left 10px top 5px'></canvas>");
  const auto rectOf = [&](const char* id) {
    const LayoutBox& b = *p.box(id);
    gfx::IntrinsicSize natural = static_cast<const LayoutReplaced&>(b).intrinsicSize();
    return objectFitRect(b.style(), psize(100, 50), natural);
  };
  PhysicalRect r = rectOf("fill");
  EXPECT_EQ(r.size, psize(100, 50));
  r = rectOf("contain");
  EXPECT_EQ(r.size, psize(50, 50));
  EXPECT_EQ(r.offset.left, LayoutUnit(25));  // centered
  r = rectOf("cover");
  EXPECT_EQ(r.size, psize(100, 100));
  EXPECT_EQ(r.offset.top, LayoutUnit(-25));  // overflows equally on both sides; paint clips
  r = rectOf("none");
  EXPECT_EQ(r.size, psize(40, 40));
  EXPECT_EQ(r.offset.left, LayoutUnit(30));
  EXPECT_EQ(r.offset.top, LayoutUnit(5));
  r = rectOf("down");  // 200x40 is larger than the box: scaled down like contain, 100x20
  EXPECT_EQ(r.size, psize(100, 20));
  EXPECT_EQ(r.offset.top, LayoutUnit(15));
  r = rectOf("pos");
  EXPECT_EQ(r.offset.left, LayoutUnit(10));
  EXPECT_EQ(r.offset.top, LayoutUnit(5));
  EXPECT_TRUE(objectFitRect(p.box("fill")->style(), psize(0, 50), gfx::IntrinsicSize()).isEmpty());
}

// --- list marker images (Chrome probe marker.chrome.json) -----------------------------------------------------------

TEST(Replaced, MarkerImageWithoutNaturalSizeIsHalfTheAscent) {
  Page p("<ul style='list-style:none;margin:0;padding:0'><li id=a style='list-style-position:inside;"
         "list-style-image:linear-gradient(red,blue);font:16px Helvetica'>text</li></ul>");
  // Text starts after the image and the 7px marker gap: at 14px for a 16px Helvetica (probe: textLeft 14).
  const LayoutBox* li = p.box("a");
  ASSERT_TRUE(li != nullptr);
  const LayoutObject* image = nullptr;
  for (const LayoutObject* o = li->firstChild(); o; o = o->nextInPreOrder(li))
    if (o->isReplaced()) image = o;
  ASSERT_TRUE(image != nullptr);
  const double side = static_cast<const LayoutBox*>(image)->size().width.toDouble();
  EXPECT_NEAR(side, std::round(image->style().primaryFontMetrics().ascent) / 2.0, 0.5);
  EXPECT_EQ(static_cast<const LayoutBox*>(image)->size().width, static_cast<const LayoutBox*>(image)->size().height);
}

// --- form controls (macOS metrics of Chrome 156, tests/pages/forms) --------------------------------------------------

TEST(Forms, TextFieldWidthFollowsSizeAndFont) {
  Page p("<input id=a value='text value' style='display:block'><input id=b size=40 style='display:block'>"
         "<input id=c size=5 style='display:block'><input id=d style='display:block;font:20px Arial'>");
  EXPECT_NEAR(p.w("a"), 153.0, 1.0);  // Chrome: 145px content + 2 * (2 + 2)
  EXPECT_NEAR(p.h("a"), 21.0, 0.01);
  EXPECT_NEAR(p.w("b"), 285.0 + 8, 1.0);  // size=40
  EXPECT_NEAR(p.w("c"), 40.0 + 8, 1.0);   // size=5
  EXPECT_GT(p.w("d"), p.w("a"));
  const style::ComputedStyle& s = p.box("a")->style();
  EXPECT_NEAR(textFieldContentWidth(s, 20), 145.0, 1.0);
  // Chrome (tests/probes/layout-replaced-forms/textfield.chrome.json, Arial 13.3333px): 7px per character + 5px.
  EXPECT_EQ(textFieldContentWidth(s, 1), 12.f);
  EXPECT_EQ(textFieldContentWidth(s, 10), 75.f);
  EXPECT_EQ(textFieldContentWidth(s, 40), 285.f);
  EXPECT_EQ(textFieldContentWidth(s, 100), 705.f);
}

TEST(Forms, EmptyTextFieldKeepsOneLine) {
  Page p("<input id=a style='display:block'><input id=b type=password style='display:block'><input id=c type=search style='display:block'>");
  for (const char* id : {"a", "b", "c"}) {
    EXPECT_NEAR(p.h(id), 21.0, 0.01);
    EXPECT_NEAR(p.w(id), 153.0, 1.0);
  }
}

TEST(Forms, TextFieldCenteredInTallerBox) {
  Page p("<input id=a value=v style='display:block;height:41px;box-sizing:border-box'>");
  EXPECT_EQ(p.h("a"), 41.0);
  // The inner editor is centered: (41 - 4 - 2 - 15) / 2 = 10 below the padding edge.
  const LayoutBox* a = p.box("a");
  const PhysicalBoxFragment* f = a->firstFragment();
  ASSERT_TRUE(f != nullptr);
  ASSERT_TRUE(!f->children().empty());
  EXPECT_NEAR(f->children()[0].offset.top.toDouble(), 2 + 1 + 10, 0.6);
}

TEST(Forms, CheckboxRadioRangeColorFileHaveThemeSizes) {
  Page p("<input id=c type=checkbox style='display:block'><input id=r type=radio style='display:block'>"
         "<input id=g type=range style='display:block'><input id=k type=color style='display:block'>"
         "<input id=f type=file style='display:block'><input id=n type=checkbox style='display:block;appearance:none'>"
         "<input id=s type=checkbox style='display:block;width:30px;height:30px'>");
  EXPECT_EQ(p.w("c"), 13.0);
  EXPECT_EQ(p.h("c"), 13.0);
  EXPECT_EQ(p.w("r"), 13.0);
  EXPECT_EQ(p.h("r"), 13.0);
  EXPECT_EQ(p.w("g"), 129.0);
  EXPECT_EQ(p.h("g"), 16.0);
  EXPECT_EQ(p.w("k"), 50.0);
  EXPECT_EQ(p.h("k"), 27.0);
  EXPECT_EQ(p.w("f"), 253.0);
  EXPECT_EQ(p.h("f"), 21.0);
  EXPECT_EQ(p.w("n"), 0.0);  // no appearance, no theme size
  EXPECT_EQ(p.w("s"), 30.0);
  EXPECT_EQ(p.h("s"), 30.0);
}

TEST(Forms, TextAreaFromColsAndRows) {
  Page p("<textarea id=a style='display:block'></textarea><textarea id=b rows=2 cols=10 style='display:block'></textarea>"
         "<textarea id=c rows=3 cols=10 style='display:block;overflow-y:hidden'></textarea>"
         "<textarea id=d style='display:block;width:200px;height:60px'></textarea>");
  // Chrome probe textfield.chrome.json (monospace 13.3333px, Menlo): cols 1, 10, 40, 100 give 24, 96, 337, 818.
  const style::ComputedStyle& ta = p.box("a")->style();
  EXPECT_EQ(textAreaContentWidth(ta, 1), 24.f);
  EXPECT_EQ(textAreaContentWidth(ta, 10), 96.f);
  EXPECT_EQ(textAreaContentWidth(ta, 40), 337.f);
  EXPECT_EQ(textAreaContentWidth(ta, 100), 818.f);
  EXPECT_NEAR(p.w("a"), 182.0, 1.0);  // Chrome: 20 cols (Menlo 8.03px) + 15px scrollbar + 4 padding + 2 border
  EXPECT_NEAR(p.h("a"), 36.0, 0.01);  // 2 rows of 15px + 4 + 2
  EXPECT_NEAR(p.w("b"), 102.0, 1.0);
  EXPECT_NEAR(p.h("b"), 36.0, 0.01);
  EXPECT_NEAR(p.w("c"), 102.0 - formmetrics::kScrollbarThickness, 1.0);
  EXPECT_NEAR(p.h("c"), 51.0, 0.01);
  EXPECT_EQ(p.w("d"), 206.0);
  EXPECT_EQ(p.h("d"), 66.0);
}

TEST(Forms, MenuListWidthFromTheWidestLabel) {
  Page p("<select id=a style='display:block'><option>One<option selected>Two<option>Three</select>"
         "<select id=b disabled style='display:block'><option>Disabled</select>"
         "<select id=c style='display:block;width:200px;height:40px;font-size:20px'><option>large</select>");
  EXPECT_NEAR(p.w("a"), 57.0, 1.0);  // Chrome: ceil("Three") + 20 + 2
  EXPECT_NEAR(p.h("a"), 19.0, 0.01);
  EXPECT_NEAR(p.w("b"), 74.0, 1.0);
  EXPECT_EQ(p.w("c"), 200.0);
  EXPECT_EQ(p.h("c"), 40.0);
  // Options of a drop-down have no boxes (HTMLOptionElement::LayoutObjectIsNeeded).
  Page q("<select><option id=o>x</select>");
  EXPECT_TRUE(q.box("o") == nullptr);
}

TEST(Forms, ListBoxHeightIsItsRows) {
  Page p("<select id=a multiple style='display:block'><option>A<option>B<option>C</select>"
         "<select id=b size=3 style='display:block'><option>A<option>B<option>C</select>"
         "<select id=c size=2 style='display:block'><option>A<option>B<option>C</select>");
  EXPECT_NEAR(p.h("a"), 4 * 17 + 2, 0.01);  // Chrome: default 4 rows of 17px + 1px borders
  EXPECT_NEAR(p.h("b"), 3 * 17 + 2, 0.01);
  EXPECT_NEAR(p.h("c"), 2 * 17 + 2, 0.01);
  EXPECT_NEAR(p.w("a"), 15.64, 0.1);  // widest option ("C") + 2 * 2 padding + 2 borders
}

TEST(Forms, ButtonContentCenteredAndSized) {
  Page p("<button id=a style='display:block'>Button</button><button id=b style='display:block;width:200px;height:50px'>sized</button>");
  EXPECT_NEAR(p.h("a"), 21.0, 0.01);
  EXPECT_EQ(p.w("b"), 200.0);
  EXPECT_EQ(p.h("b"), 50.0);
  const LayoutBox* b = p.box("b");
  const PhysicalBoxFragment* f = b->firstFragment();
  ASSERT_TRUE(f != nullptr && !f->children().empty());
  // Chrome: the text line sits at (50 - 6 - 15) / 2 = 14.5 below the padding edge (button-03: 52.5 - 35 - 3).
  EXPECT_NEAR(f->children()[0].offset.top.toDouble(), 3 + 14.5, 1.0);
}

TEST(Forms, DateTimeFieldsGetAWidthAndHeight) {
  Page p("<input id=t type=time style='display:block'><input id=d type=date style='display:block'>");
  EXPECT_NEAR(p.w("t"), 104.0, 4.0);  // Chrome: 104x24
  EXPECT_NEAR(p.h("t"), 24.0, 1.0);
  EXPECT_GT(p.w("d"), p.w("t"));
}

// Chrome (tests/pages: inl-01..03 of the replaced-forms session): inline controls share a line with text by baseline.
TEST(Forms, ControlsAlignOnTheTextBaselineInALine) {
  Page p("<p>Name <input id=i> Email <input type=email size=10> <button id=b>Go</button> <select id=s><option>One<option>Three words</select> text after</p>"
         "<p><label><input id=c type=checkbox> check</label> <input id=g type=range> <input id=k type=color> <input id=n type=number value=3></p>"
         "<p>Text <textarea id=t rows=3 cols=20>hi</textarea> after <input id=u type=submit value=Send> <input id=f type=file></p>");
  // One line: every control's text baseline is the line's, so the tops differ only by the baseline offsets.
  EXPECT_NEAR(p.rect("b").y, p.rect("i").y, 0.01);
  EXPECT_NEAR(p.rect("s").y - p.rect("i").y, 1.0, 0.01);  // Chrome: select 15, input 14
  EXPECT_NEAR(p.h("s"), 19.0, 0.01);
  // Checkbox, slider and color well sit on / above the baseline by their own rules; the line is 27px tall (color well).
  EXPECT_NEAR(p.rect("c").y + 13, p.rect("g").y + 16, 0.01);
  EXPECT_NEAR(p.rect("k").y + 21, p.rect("g").y + 16, 0.01);
  EXPECT_NEAR(p.w("n"), 153.0, 1.0);  // no room for a spin button
  // A textarea is a scroll container: its bottom edge is on the baseline.
  EXPECT_NEAR(p.rect("t").y + p.h("t"), p.rect("u").y + 15, 0.5);
  // Input buttons are as wide as their label: 31.14px "Send" at 13.3333px Arial + 12px padding + 4px border.
  EXPECT_NEAR(p.w("u"), 47.14, 0.1);
  EXPECT_NEAR(p.h("u"), 21.0, 0.01);
}

TEST(Forms, SelectAndInputButtonsDefaultLabels) {
  Page p("<input id=a type=submit style='display:block'><input id=b type=reset style='display:block'><input id=c type=button style='display:block'>"
         "<input id=d type=button value='A longer button' style='display:block'>");
  EXPECT_NEAR(p.w("a"), 4 + 12 + 40.0, 6.0);  // "Submit"
  EXPECT_LT(p.w("b"), p.w("a"));              // "Reset"
  EXPECT_NEAR(p.w("c"), 16.0, 0.01);          // no label: padding and border only
  EXPECT_NEAR(p.w("d"), 105.69, 0.1);
}

TEST(Forms, DateTimeSizesAreChromes) {
  Page p("<input id=d type=date style='display:block'><input id=m type=month style='display:block'><input id=w type=week style='display:block'>"
         "<input id=l type=datetime-local style='display:block'><input id=t type=time style='display:block'>");
  EXPECT_NEAR(p.w("d"), 125.33, 0.1);
  EXPECT_NEAR(p.h("d"), 21.33, 0.1);
  EXPECT_NEAR(p.w("m"), 155.33, 0.1);
  EXPECT_NEAR(p.w("w"), 147.33, 0.1);
  EXPECT_NEAR(p.w("l"), 211.33, 0.1);
  EXPECT_NEAR(p.w("t"), 104.0, 0.1);
  EXPECT_NEAR(p.h("t"), 24.0, 0.1);
}

TEST(Forms, SelectUsesNormalLineHeight) {
  Page p("<style>select{font:14px/30px Helvetica}</style><select id=a style='display:block'><option>x</select>");
  EXPECT_NEAR(p.h("a"), 16 + 4, 0.01);  // the menulist ignores the element's line-height (Chrome: 20 for 14px Helvetica)
}

TEST(Forms, ControlsAreNewFormattingContextsAndInlineBlocks) {
  Page p("<p>a <input id=a> b <button id=b>x</button> c <select id=c><option>s</select> d</p>");
  for (const char* id : {"a", "b", "c"}) {
    ASSERT_TRUE(p.box(id) != nullptr);
    EXPECT_TRUE(p.box(id)->establishesNewFormattingContext());
    EXPECT_GT(p.w(id), 10.0);
  }
}

// --- fieldset (HTML §15.5.14) ------------------------------------------------------------------------------------------

TEST(Fieldset, LegendOverTheBorderAndContentBelow) {
  // Chrome (tests/pages/forms/misc-02): the legend sits at the top of the fieldset, the content starts below it.
  Page p("<fieldset id=f style='display:block;margin:0 2px'><legend id=l>Disabled</legend><input id=i value=in><button id=b>b</button></fieldset>");
  const gfx::DoubleRect f = p.rect("f"), l = p.rect("l"), i = p.rect("i");
  EXPECT_NEAR(l.y, f.y, 0.01);
  EXPECT_NEAR(l.height, 18.1875, 0.01);
  EXPECT_NEAR(l.x - f.x, 2 + 10.5, 0.01);  // border 2px + padding 0.75em
  EXPECT_NEAR(i.y - f.y, 18.1875 + 4.9, 0.1);
  EXPECT_NEAR(f.height, 54.828, 0.1);
  EXPECT_NEAR(l.width, 54.4844 + 4, 0.1);  // the legend shrinks to its text (+ 2 * 2px padding)
}

TEST(Fieldset, ThinLegendIsCenteredOnTheBorder) {
  Page p("<fieldset id=f style='border-top-width:20px;padding:0'><legend id=l style='padding:0;line-height:10px'>x</legend><div id=d>content</div></fieldset>");
  const gfx::DoubleRect f = p.rect("f"), l = p.rect("l"), d = p.rect("d");
  EXPECT_NEAR(l.y - f.y, (20 - l.height) / 2.0, 0.01);
  EXPECT_NEAR(d.y - f.y, 20.0, 0.01);  // the border is thicker: the content starts below it
}

TEST(Fieldset, LegendAlignmentAndMargins) {
  Page p("<fieldset id=f style='width:300px;padding:0;border:0'><legend id=a style='padding:0'>left</legend></fieldset>"
         "<fieldset id=g style='width:300px;padding:0;border:0'><legend id=b align=right style='padding:0'>right</legend></fieldset>"
         "<fieldset id=h style='width:300px;padding:0;border:0'><legend id=c align=center style='padding:0'>center</legend></fieldset>"
         "<fieldset id=i style='width:300px;padding:0;border:0'><legend id=d style='padding:0;margin:0 auto'>auto</legend></fieldset>");
  EXPECT_NEAR(p.rect("a").x, 0.0 + 2.0, 0.01);  // fieldset margin-inline 2px
  EXPECT_NEAR(p.rect("b").x + p.rect("b").width, 2.0 + 300.0, 0.5);
  EXPECT_NEAR(p.rect("c").x + p.rect("c").width / 2, 2.0 + 150.0, 0.5);
  EXPECT_NEAR(p.rect("d").x + p.rect("d").width / 2, 2.0 + 150.0, 0.5);
}

TEST(Fieldset, BoxTreeShape) {
  Page p("<fieldset id=f>text<legend id=l1>one</legend><div id=d>div</div><legend id=l2>two</legend></fieldset>");
  LayoutBox* f = p.box("f");
  ASSERT_TRUE(f != nullptr);
  ASSERT_TRUE(isFieldsetBox(*f));
  // The rendered legend is the first child, everything else sits in one anonymous flow-root box.
  EXPECT_TRUE(renderedLegendOf(*f) == p.box("l1"));
  ASSERT_TRUE(f->firstChild() == p.box("l1"));
  LayoutObject* content = f->firstChild()->nextSibling();
  ASSERT_TRUE(content != nullptr);
  EXPECT_TRUE(content->isAnonymousBox());
  EXPECT_TRUE(content->style().display() == style::EDisplay::FlowRoot);
  EXPECT_TRUE(content->nextSibling() == nullptr);
  EXPECT_TRUE(p.box("d")->parent() == content);
  EXPECT_TRUE(p.box("l2")->parent() == content);  // a second legend is ordinary content
  // The fragment records where the legend is, for painting its gap in the border.
  const FragmentExtensionData* data = f->firstFragment()->extensionData();
  ASSERT_TRUE(data != nullptr);
  EXPECT_TRUE(static_cast<const FieldsetFragmentData*>(data)->hasLegend);
}

TEST(Fieldset, RemovingTheRenderedLegendPromotesTheNextOne) {
  Page p("<fieldset id=f><legend id=l1>one</legend><legend id=l2>two</legend></fieldset>");
  EXPECT_TRUE(renderedLegendOf(*p.box("f")) == p.box("l1"));
  p.el("l1").remove();
  p.relayout();
  ASSERT_TRUE(p.box("l2") != nullptr);
  EXPECT_TRUE(renderedLegendOf(*p.box("f")) == p.box("l2"));
  EXPECT_TRUE(p.box("f")->firstChild() == p.box("l2"));
}

TEST(Fieldset, LegendMarginsFollowChrome) {
  // Chrome (f1-07): a tall legend with margin 5px 15px and padding 10px sits at the very top (the block-start margin is
  // not applied); its block-end margin pushes the content down.
  Page p("<fieldset id=f style='padding:20px;border:5px solid red'><legend id=l style='margin:5px 15px;padding:10px'>Big</legend>content</fieldset>");
  const gfx::DoubleRect f = p.rect("f"), l = p.rect("l");
  EXPECT_NEAR(l.y, f.y, 0.01);
  EXPECT_NEAR(l.x - f.x, 5 + 20 + 15, 0.01);
  EXPECT_NEAR(f.height, (l.height + 5) + 20 + 18.1875 + 20 + 5, 0.1);
}

TEST(Fieldset, EmptyFieldsetAndDynamicContent) {
  Page p("<fieldset id=f></fieldset><fieldset id=g><legend>only</legend></fieldset>");
  EXPECT_NEAR(p.h("f"), 4.9 + 8.75 + 4, 0.2);  // padding-block 0.35em 0.625em at 14px + 2 * 2px border
  EXPECT_GT(p.h("g"), p.h("f"));
  {
    ExceptionState es;
    p.el("f").setTextContent(String(u"hello world"), es);
  }
  p.relayout();
  EXPECT_GT(p.h("f"), 4.9 + 8.75 + 4 + 10);
  {
    ExceptionState es;
    p.el("f").setTextContent(String(u""), es);
  }
  p.relayout();
  EXPECT_NEAR(p.h("f"), 4.9 + 8.75 + 4, 0.2);
}

TEST(Fieldset, HeightWidthAndFloats) {
  Page p("<fieldset id=f style='height:100px;width:200px'><legend>l</legend><div id=d style='float:left;width:50px;height:30px'></div>"
         "<div id=e style='height:10px'></div></fieldset>");
  // Chrome: height is the content height of the border box as styled (padding 0.35em + 0.625em, 2px borders); the
  // legend, taller than the border, takes from the content box instead of adding to it.
  EXPECT_NEAR(p.h("f"), 100.0 + 4.9 + 8.75 + 4.0, 0.1);
  EXPECT_NEAR(p.w("f"), 200.0 + 4 + 21, 0.1);
  EXPECT_NEAR(p.w("e"), 200.0, 0.1);  // content box inline size
  EXPECT_NEAR(p.w("d"), 50.0, 0.01);
}

// --- robustness ---------------------------------------------------------------------------------------------------------

TEST(Forms, HostileMarkupLaysOutWithoutCrashing) {
  const char* types[] = {"text", "search", "tel", "url", "email", "password", "number", "date", "month", "week", "time",
                         "datetime-local", "range", "color", "checkbox", "radio", "file", "submit", "reset", "button", "image", "hidden", "bogus"};
  const char* styles[] = {"", "display:block", "display:flex", "display:inline", "width:0;height:0", "font-size:0", "font-size:1000px",
                          "zoom:0.01", "writing-mode:vertical-rl", "appearance:none", "width:calc(100% + 1e9px)", "padding:1e6px",
                          "display:none", "position:absolute", "float:left", "contain:size"};
  std::string body;
  int n = 0;
  for (const char* t : types)
    for (const char* s : styles) body += "<input type=" + std::string(t) + " size=" + std::to_string((n++ % 7) * 100000) + " style='" + s + "'>";
  body += "<textarea cols=999999999 rows=999999999></textarea><textarea cols=0 rows=0 style='font-size:0'></textarea>";
  body += "<select multiple size=99999999><option>a</select><select size=0></select><select><optgroup label=x><option>y</optgroup></select>";
  body += "<fieldset><fieldset><legend></legend></fieldset><legend>a</legend><legend>b</legend>t<img alt='" + std::string(2000, 'w') + "'></fieldset>";
  body += "<fieldset style='display:flex'><legend>f</legend>c</fieldset><fieldset style='display:grid'><legend>g</legend></fieldset>";
  body += "<img alt='a  b' style='width:1px'><img alt style='display:block'><img style='display:inline-block' alt=x><canvas width=99999999 height=99999999></canvas>";
  Page p(body);
  EXPECT_TRUE(p.view->rootFragment() != nullptr);
}
