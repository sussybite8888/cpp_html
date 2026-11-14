// svg-text tests: the SVG 2 §11.8.3 text layout algorithm (positions, dx/dy, rotate, textLength, text-anchor with bidi,
// baselines, textPath, vertical text, white space), the SVGTextContentElement queries against Chrome
// (tests/probes/svg-text/queries.chrome.json), painting through glyph runs and outlines, decorations, hit testing, the
// geometry provider's text quads, the layout cache, and hostile input (docs/design/svg.md §3, §4).
#include <chrono>
#include <cmath>
#include <iostream>
#include <map>
#include <string>

#include "base/file.h"
#include "base/json.h"
#include "canvas.h"
#include "dom/character_data.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/foreign_layout.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "paint/display_list.h"
#include "paint/hit_test/hit_test.h"
#include "paint/painter.h"
#include "paint/raster.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "svg/elements/svg_elements.h"
#include "svg/layout/svg_geometry.h"
#include "svg/layout/svg_text_hooks.h"
#include "svg/layout/text/svg_text_layout.h"
#include "svg/layout/text/svg_text_path.h"
#include "svg/registration.h"
#include "svg/svg_image.h"

using namespace web;
using namespace web::svg;

namespace {

// A document rendered through style, layout and paint like a frame does (no host: lifecycle driven here).
struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  int width, height;
  explicit Page(const std::string& body, int w = 400, int h = 300, bool wholeDocument = false) : width(w), height(h) {
    html::registerHTMLElements();
    registerSVGModule();
    std::string markup = wholeDocument ? body
                                       : "<!doctype html><html><head><style>html,body{margin:0}svg{display:block}</style></head><body>" + body +
                                             "</body></html>";
    doc = html::parseHTMLString(String::fromUtf8(markup).view(), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<layout::LayoutView>(*doc, *engine);
    view->setViewportSize({gfx::LayoutUnit(w), gfx::LayoutUnit(h)});
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  void update() {
    engine->recalcStyle();
    std::vector<style::StyleRecalcChange> changes = engine->takeRecalcChanges();
    view->treeBuilder().update(*doc, changes);
    view->layout();
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  SVGTextContentElement& text(const char* id) { return static_cast<SVGTextContentElement&>(el(id)); }
  RefPtr<const paint::DisplayList> displayList(float dsf = 1) {
    paint::PaintOptions options;
    options.deviceScaleFactor = dsf;
    return paint::paintDocument(*view, options);
  }
  RefPtr<gfx::Bitmap> paint(float dsf = 1) {
    RefPtr<const paint::DisplayList> list = displayList(dsf);
    const int w = static_cast<int>(width * dsf), h = static_cast<int>(height * dsf);
    ::Canvas canvas(w, h);
    gfx::ExtCanvas ext(canvas);
    paint::RasterOptions raster;
    raster.deviceScaleFactor = dsf;
    paint::rasterize(*list, ext, raster);
    return ext.readPixels(gfx::IntRect(0, 0, w, h));
  }
  dom::Element* hit(double x, double y) {
    paint::HitTestResult r;
    paint::hitTest(*view, {gfx::LayoutUnit(x), gfx::LayoutUnit(y)}, paint::HitTestRequest{}, r);
    return r.innerElement;
  }
};

std::shared_ptr<const SVGTextLayout> layoutOf(Page& p, const char* id) { return svgTextLayoutFor(static_cast<SVGElement&>(p.el(id))); }

gfx::DoubleRect bbox(SVGTextContentElement& e) {
  RefPtr<dom::DOMRect> r = e.getBBox();
  return {r->x(), r->y(), r->width(), r->height()};
}

// Ink of a bitmap region: how many pixels differ from white.
int inkIn(const gfx::Bitmap& b, int x0, int y0, int x1, int y1) {
  int n = 0;
  for (int y = std::max(0, y0); y < std::min(b.height(), y1); ++y)
    for (int x = std::max(0, x0); x < std::min(b.width(), x1); ++x) {
      gfx::Color c = b.pixel(x, y);
      if (c.a > 0.1f && (c.r < 0.9f || c.g < 0.9f || c.b < 0.9f)) ++n;
    }
  return n;
}

}  // namespace

// --- Chrome parity of the SVGTextContentElement queries -----------------------------------------------------------------

// Every number of tests/probes/svg-text/queries.chrome.json (Chrome on the same page): getBBox, getNumberOfChars,
// getComputedTextLength, getSubStringLength, getStart/EndPositionOfChar, getExtentOfChar, getRotationOfChar.
TEST(SvgText, ChromeProbeQueries) {
  std::optional<std::string> html = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/svg-text/queries.html");
  std::optional<std::string> ref = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/svg-text/queries.chrome.json");
  ASSERT_TRUE(html && ref);
  std::optional<JsonValue> chrome = JsonValue::parse(*ref);
  ASSERT_TRUE(chrome.has_value());
  Page p(*html, 800, 600, true);
  int compared = 0, matched = 0;
  std::map<std::string, int> misses;
  auto check = [&](const std::string& what, double ours, double theirs, double tolerance) {
    ++compared;
    if (std::fabs(ours - theirs) <= tolerance) {
      ++matched;
      return;
    }
    if (misses[what.substr(0, what.find('.'))]++ < 3) std::cerr << "  " << what << ": ours " << ours << " chrome " << theirs << "\n";
  };
  for (const auto& [id, entry] : chrome->asObject()) {
    if (id == "charAt") continue;
    const std::optional<JsonValue> parsed = JsonValue::parse(entry.asString());
    ASSERT_TRUE(parsed.has_value());
    const JsonValue& value = *parsed;
    dom::Element* found = p.doc->getElementById(AtomicString(String::fromUtf8(id)));
    ASSERT_TRUE(found != nullptr);
    auto& e = static_cast<SVGTextContentElement&>(*found);
    const gfx::DoubleRect b = bbox(e);
    const JsonValue& rb = value["bbox"];
    const double tol = 0.05;
    check(id + ".bbox.x", b.x, rb[0].asNumber(), tol);
    check(id + ".bbox.y", b.y, rb[1].asNumber(), tol);
    check(id + ".bbox.w", b.width, rb[2].asNumber(), tol);
    check(id + ".bbox.h", b.height, rb[3].asNumber(), tol);
    const int n = e.getNumberOfChars();
    check(id + ".n", n, value["n"].asNumber(), 0);
    check(id + ".len", e.getComputedTextLength(), value["len"].asNumber(), tol);
    ExceptionState es;
    if (value.has("sub12")) check(id + ".sub12", e.getSubStringLength(1, 2, es), value["sub12"].asNumber(), tol);
    const JsonValue& chars = value["chars"];
    for (size_t i = 0; i < chars.size() && static_cast<int>(i) < n; ++i) {
      const JsonValue& c = chars[i];
      const unsigned u = static_cast<unsigned>(i);
      const std::string at = id + ".char" + std::to_string(i);
      RefPtr<SVGPoint> s = e.getStartPositionOfChar(u, es), en = e.getEndPositionOfChar(u, es);
      RefPtr<SVGRect> x = e.getExtentOfChar(u, es);
      if (!s || !en || !x) continue;
      check(at + ".start.x", s->x(), c[0].asNumber(), tol);
      check(at + ".start.y", s->y(), c[1].asNumber(), tol);
      check(at + ".end.x", en->x(), c[2].asNumber(), tol);
      check(at + ".end.y", en->y(), c[3].asNumber(), tol);
      check(at + ".extent.x", x->x(), c[4][0].asNumber(), tol);
      check(at + ".extent.y", x->y(), c[4][1].asNumber(), tol);
      check(at + ".extent.w", x->width(), c[4][2].asNumber(), tol);
      check(at + ".extent.h", x->height(), c[4][3].asNumber(), tol);
      check(at + ".rotation", e.getRotationOfChar(u, es), c[5].asNumber(), 0.05);
    }
  }
  const std::optional<JsonValue> charAtParsed = JsonValue::parse((*chrome)["charAt"].asString());
  ASSERT_TRUE(charAtParsed.has_value());
  const JsonValue& charAt = *charAtParsed;
  RefPtr<SVGPoint> p0 = p.text("plain").getStartPositionOfChar(1, *std::make_unique<ExceptionState>());
  check("charAt.0", p.text("plain").getCharNumAtPosition({p0->x() + 1, p0->y() - 5, 0, 1}), charAt[0].asNumber(), 0);
  check("charAt.1", p.text("plain").getCharNumAtPosition({0, 0, 0, 1}), charAt[1].asNumber(), 0);
  check("charAt.2", p.text("nested").getCharNumAtPosition({30, 232, 0, 1}), charAt[2].asNumber(), 0);
  std::cerr << "  queries: " << matched << " of " << compared << " within tolerance\n";
  EXPECT_GE(matched, compared * 95 / 100);
}



// getBBox covers glyph ink beyond the cells (tests/probes/svg-text/ink.chrome.json).
TEST(SvgText, ChromeProbeInkInBoundingBox) {
  std::optional<std::string> html = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/svg-text/ink.html");
  std::optional<std::string> ref = readTextFile(std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/svg-text/ink.chrome.json");
  ASSERT_TRUE(html && ref);
  std::optional<JsonValue> chrome = JsonValue::parse(*ref);
  ASSERT_TRUE(chrome.has_value());
  Page p(*html, 800, 400, true);
  for (const auto& [id, entry] : chrome->asObject()) {
    const std::optional<JsonValue> parsed = JsonValue::parse(entry.asString());
    ASSERT_TRUE(parsed.has_value());
    const JsonValue& value = *parsed;
    const gfx::DoubleRect b = bbox(p.text(id.c_str()));
    EXPECT_NEAR(b.x, value["bbox"][0].asNumber(), 0.3) << id;
    EXPECT_NEAR(b.y, value["bbox"][1].asNumber(), 0.3) << id;
    EXPECT_NEAR(b.width, value["bbox"][2].asNumber(), 0.5) << id;
    EXPECT_NEAR(b.height, value["bbox"][3].asNumber(), 0.5) << id;
  }
}

// --- layout algorithm ------------------------------------------------------------------------------------------------


// SVG 2 §11.4 / CSS Text 3 §4.1: collapsing, xml:space, and which content is addressable.
TEST(SvgText, WhiteSpaceAndAddressableCharacters) {
  Page p("<svg width=400 height=200 font-family=Times font-size=20>"
         "<text id=a>  one \n\t two  <tspan>  three </tspan> </text>"
         "<text id=b xml:space=preserve> a\tb\nc </text>"
         "<text id=c>x<tspan style='display:none'>hidden</tspan><title>tip</title><foo>unknown</foo>y</text>"
         "<text id=d>x<textPath href='#p'>on<textPath href='#p'>nested</textPath></textPath></text>"
         "<text id=e>a&#x1F600;&#x301;b</text>"
         "<text id=f style='white-space: pre'>  pre  </text>"
         "<defs><path id=p d='M0 0 H 300'/></defs></svg>");
  EXPECT_EQ(p.text("a").getNumberOfChars(), 13);   // "one two three"
  EXPECT_EQ(p.text("b").getNumberOfChars(), 7);    // " a b c " with every space kept
  EXPECT_EQ(p.text("c").getNumberOfChars(), 2);
  EXPECT_EQ(p.text("d").getNumberOfChars(), 3);    // the nested textPath does not render
  EXPECT_EQ(p.text("e").getNumberOfChars(), 5);    // UTF-16 units: the emoji is two
  EXPECT_EQ(p.text("f").getNumberOfChars(), 7);
  // text-transform maps characters one to one.
  Page t("<svg width=400 height=100 font-family=Helvetica font-size=20><text id=u style='text-transform: uppercase'>abc</text>"
         "<text id=c style='text-transform: capitalize'>ab cd</text></svg>");
  std::shared_ptr<const SVGTextLayout> u = layoutOf(t, "u"), c = layoutOf(t, "c");
  EXPECT_EQ(u->chars[0].code, uint32_t('A'));
  EXPECT_EQ(u->chars[2].code, uint32_t('C'));
  EXPECT_EQ(c->chars[0].code, uint32_t('A'));
  EXPECT_EQ(c->chars[1].code, uint32_t('b'));
  EXPECT_EQ(c->chars[3].code, uint32_t('C'));
  std::shared_ptr<const SVGTextLayout> e = layoutOf(p, "e");
  ASSERT_TRUE(e != nullptr);
  ASSERT_EQ(e->chars.size(), 4u);               // a, the emoji, the combining acute, b
  EXPECT_TRUE(e->chars[2].middle);              // the acute continues the emoji's grapheme cluster
  EXPECT_EQ(e->chars[1].units, 2);
  ExceptionState es;
  RefPtr<SVGPoint> s1 = p.text("e").getStartPositionOfChar(1, es), s2 = p.text("e").getStartPositionOfChar(2, es);
  EXPECT_EQ(s1->x(), s2->x());                  // both units of a surrogate pair report the same character
  (void)p.text("e").getStartPositionOfChar(5, es);
  EXPECT_TRUE(es.hadException());               // IndexSizeError past the end
}

// SVG 2 §11.8.3 step 2: list values go to addressable characters in order, inner elements override, rotate's last
// value repeats; x moves the current text position, dx/dy shift relatively.
TEST(SvgText, PositioningListsAndRotate) {
  Page p("<svg width=400 height=200 font-family=Times font-size=20>"
         "<text id=a x='10 50 90' y='30' rotate='5 10'>abcd<tspan id=t x='200' rotate='-30'>ef</tspan>g</text>"
         "<text id=b x=10 y=80 dx='0 10 10' dy='0 5'>abcd</text></svg>");
  std::shared_ptr<const SVGTextLayout> a = layoutOf(p, "a");
  ASSERT_TRUE(a && a->chars.size() == 7u);
  EXPECT_NEAR(a->chars[0].position.x, 10, 1e-6);
  EXPECT_NEAR(a->chars[1].position.x, 50, 1e-6);
  EXPECT_NEAR(a->chars[2].position.x, 90, 1e-6);
  EXPECT_NEAR(a->chars[3].position.x, 90 + a->chars[2].advance, 0.02);
  EXPECT_NEAR(a->chars[4].position.x, 200, 1e-6);   // the tspan's x
  EXPECT_NEAR(a->chars[0].angle, 5, 1e-9);
  EXPECT_NEAR(a->chars[1].angle, 10, 1e-9);
  EXPECT_NEAR(a->chars[3].angle, 10, 1e-9);           // the last value repeats
  EXPECT_NEAR(a->chars[4].angle, -30, 1e-9);          // the tspan's own list
  EXPECT_NEAR(a->chars[6].angle, 10, 1e-9);           // back in the text's list
  EXPECT_TRUE(a->chars[4].anchored && a->chars[1].anchored && !a->chars[3].anchored);
  std::shared_ptr<const SVGTextLayout> b = layoutOf(p, "b");
  ASSERT_TRUE(b && b->chars.size() == 4u);
  EXPECT_NEAR(b->chars[1].position.x, 10 + b->chars[0].advance + 10, 0.02);
  EXPECT_NEAR(b->chars[3].position.x, b->chars[2].position.x + b->chars[2].advance, 0.02);
  EXPECT_NEAR(b->chars[1].position.y, 85, 1e-6);
  EXPECT_NEAR(b->chars[3].position.y, 85, 1e-6);       // dy accumulates
  ExceptionState es;
  EXPECT_NEAR(p.text("a").getRotationOfChar(1, es), 10, 1e-6);
}

// SVG 2 §11.8.3 step 7 with bidi: each anchored chunk lines up start, middle or end in its direction; right-to-left
// characters report their right edge as the start position.
TEST(SvgText, TextAnchorAndBidi) {
  Page p("<svg width=400 height=300 font-family=Times font-size=20>"
         "<text id=s x=200 y=30>abc</text><text id=m x=200 y=60 text-anchor=middle>abc</text>"
         "<text id=e x=200 y=90 text-anchor=end>abc</text><text id=r x=200 y=120 direction=rtl>abc</text>"
         "<text id=h x=200 y=150>&#x5d0;&#x5d1; x</text>"
         "<text id=o x=200 y=180 direction=rtl unicode-bidi=bidi-override>abc</text></svg>");
  const double w = bbox(p.text("s")).width;
  EXPECT_NEAR(bbox(p.text("s")).x, 200, 1e-6);
  EXPECT_NEAR(bbox(p.text("m")).x, 200 - w / 2, 0.02);
  EXPECT_NEAR(bbox(p.text("e")).x, 200 - w, 0.02);
  EXPECT_NEAR(bbox(p.text("r")).x + bbox(p.text("r")).width, 200, 0.02);   // rtl start is the right end
  // The Hebrew run sits reversed at the start of the left-to-right paragraph: alef rightmost.
  std::shared_ptr<const SVGTextLayout> h = layoutOf(p, "h");
  ASSERT_TRUE(h && h->chars.size() == 4u);
  EXPECT_TRUE(h->chars[0].rtl && h->chars[1].rtl && !h->chars[3].rtl);
  EXPECT_GT(h->startPoint(0).x, h->startPoint(1).x);
  EXPECT_NEAR(std::min(h->endPoint(1).x, h->startPoint(1).x), 200, 0.02);
  EXPECT_GT(h->startPoint(3).x, h->startPoint(0).x);
  // bidi-override rtl: "abc" is drawn c b a, the a rightmost.
  std::shared_ptr<const SVGTextLayout> o = layoutOf(p, "o");
  ASSERT_TRUE(o && o->chars.size() == 3u);
  EXPECT_TRUE(o->chars[0].rtl);
  EXPECT_GT(o->cell(0).boundingBox().x, o->cell(2).boundingBox().x);
}

// SVG 2 §11.8.3 step 5: textLength with both lengthAdjust values; what follows the element moves on.
TEST(SvgText, TextLength) {
  Page p("<svg width=400 height=300 font-family=Helvetica font-size=20>"
         "<text id=a x=10 y=30 textLength=200>spread</text>"
         "<text id=b x=10 y=60 textLength=200 lengthAdjust=spacingAndGlyphs>stretch</text>"
         "<text id=c x=10 y=90>ab<tspan id=ct textLength=60>cd</tspan>ef</text>"
         "<text id=d x=10 y=120 textLength=-5>neg</text></svg>");
  EXPECT_NEAR(bbox(p.text("a")).width, 200, 0.05);
  EXPECT_NEAR(bbox(p.text("b")).width, 200, 0.05);
  EXPECT_NEAR(p.text("b").getComputedTextLength(), 200, 0.05);
  std::shared_ptr<const SVGTextLayout> b = layoutOf(p, "b");
  EXPECT_GT(b->chars[0].lengthAdjust, 1.5);
  EXPECT_NEAR(bbox(p.text("ct")).width, 60, 0.05);
  // An invalid (negative) textLength is ignored.
  EXPECT_LT(bbox(p.text("d")).width, 50);
  // The glyphs of a stretched text are painted stretched: ink spans the 200 units.
  RefPtr<gfx::Bitmap> bitmap = p.paint();
  EXPECT_GT(inkIn(*bitmap, 180, 40, 215, 62), 10);
  EXPECT_EQ(inkIn(*bitmap, 215, 40, 260, 62), 0);
}

// SVG 2 §11.10.2: dominant-baseline offsets inside the cell, baseline-shift and alignment-baseline in the position.
TEST(SvgText, Baselines) {
  Page p("<svg width=400 height=300 font-family=Times font-size=20>"
         "<text id=a x=10 y=100>A<tspan id=sup baseline-shift=super>2</tspan><tspan id=sub baseline-shift=sub>3</tspan>"
         "<tspan id=len baseline-shift=5px>4</tspan><tspan id=pct baseline-shift='-50%'>5</tspan></text>"
         "<text id=c x=10 y=200 dominant-baseline=central>c</text><text id=h x=50 y=200 dominant-baseline=hanging>h</text>"
         "<text id=t x=90 y=200 dominant-baseline=text-before-edge>t</text><text id=al x=130 y=200 alignment-baseline=middle>m</text></svg>");
  ExceptionState es;
  // Times 20: ascent 18, descent 5 (cell 23): super and sub move by half of it.
  EXPECT_NEAR(p.text("sup").getStartPositionOfChar(0, es)->y(), 100 - 11.5, 0.02);
  EXPECT_NEAR(p.text("sub").getStartPositionOfChar(0, es)->y(), 100 + 11.5, 0.02);
  EXPECT_NEAR(p.text("len").getStartPositionOfChar(0, es)->y(), 95, 0.02);
  EXPECT_NEAR(p.text("pct").getStartPositionOfChar(0, es)->y(), 110, 0.02);
  EXPECT_NEAR(bbox(p.text("c")).y, 200 - 11.5, 0.02);    // the central baseline halves the cell
  EXPECT_NEAR(bbox(p.text("t")).y, 200, 0.02);           // text-before-edge: the cell hangs from y
  EXPECT_NEAR(p.text("t").getStartPositionOfChar(0, es)->y(), 200, 0.02);   // and the position stays
  EXPECT_NEAR(bbox(p.text("h")).y, 200 + 14.4 - 18, 0.02);
  EXPECT_GT(p.text("al").getStartPositionOfChar(0, es)->y(), 200);          // alignment-baseline moves the position
}

// SVG 2 §11.8.2 / §11.8.3 step 8: text on a path, startOffset, side, pathLength, the path's transform, characters
// off the path, and invalid references.
TEST(SvgText, TextPath) {
  Page p("<svg width=400 height=300 font-family=Times font-size=16><defs>"
         "<path id=line d='M 20 100 H 220'/><path id=down d='M 300 20 V 220'/><path id=moved d='M 0 0 H 200' transform='translate(10 200)'/>"
         "<path id=scaled d='M 20 260 H 220' pathLength='10'/><rect id=notpath width=10 height='10'/></defs>"
         "<text id=a><textPath id=ap href='#line' startOffset=10>abc</textPath></text>"
         "<text id=b><textPath href='#down'>abc</textPath></text>"
         "<text id=c><textPath href='#line' startOffset='50%' text-anchor=middle>mid</textPath></text>"
         "<text id=d><textPath href='#moved'>t</textPath></text>"
         "<text id=e><textPath href='#line' side=right>r</textPath></text>"
         "<text id=f><textPath href='#scaled' startOffset=5>s</textPath></text>"
         "<text id=g><textPath href='#notpath'>x</textPath><textPath href='#missing'>y</textPath></text>"
         "<text id=h><textPath href='#line' startOffset=195>abcdef</textPath>after</text></svg>");
  std::shared_ptr<const SVGTextLayout> a = layoutOf(p, "a");
  ASSERT_TRUE(a && a->chars.size() == 3u);
  EXPECT_NEAR(a->chars[0].position.x, 30, 0.02);
  EXPECT_NEAR(a->chars[0].position.y, 100, 0.02);
  EXPECT_NEAR(a->chars[0].angle, 0, 1e-6);
  std::shared_ptr<const SVGTextLayout> b = layoutOf(p, "b");
  EXPECT_NEAR(b->chars[0].angle, 90, 1e-6);           // the tangent turns the glyphs
  EXPECT_NEAR(b->chars[0].position.x, 300, 0.02);
  EXPECT_NEAR(b->chars[1].position.y, 20 + b->chars[0].advance, 0.05);
  const gfx::DoubleRect c = bbox(p.text("c"));
  EXPECT_NEAR(c.x + c.width / 2, 120, 0.1);            // centred on the path's middle
  EXPECT_NEAR(layoutOf(p, "d")->chars[0].position.y, 200, 0.02);
  EXPECT_NEAR(layoutOf(p, "d")->chars[0].position.x, 10, 0.02);
  std::shared_ptr<const SVGTextLayout> e = layoutOf(p, "e");
  EXPECT_NEAR(e->chars[0].position.x, 220, 0.02);      // side=right runs the path backwards
  EXPECT_NEAR(std::fabs(e->chars[0].angle), 180, 1e-6);
  EXPECT_NEAR(layoutOf(p, "f")->chars[0].position.x, 20 + 100, 0.02);   // 5 of 10 path units
  std::shared_ptr<const SVGTextLayout> g = layoutOf(p, "g");
  EXPECT_TRUE(g->chars[0].hidden && g->chars[1].hidden);
  EXPECT_FALSE(g->boundingBox(0).has_value());
  std::shared_ptr<const SVGTextLayout> h = layoutOf(p, "h");
  EXPECT_FALSE(h->chars[0].hidden);
  EXPECT_TRUE(h->chars[5].hidden && h->chars[5].offPath);
  ExceptionState es;
  RefPtr<SVGRect> hidden = p.text("h").getExtentOfChar(5, es);
  EXPECT_EQ(hidden->width(), 0.0);
  // The text after the path continues from where the last glyph on it ends.
  EXPECT_GT(h->chars[6].position.x, 210);
}

// Vertical text (writing-mode tb): the inline axis is y, sideways glyphs turn 90 degrees, ideographs stay upright, the
// cell is centred on the central baseline.
TEST(SvgText, VerticalText) {
  Page p("<svg width=400 height=300 font-family=Times font-size=20><text id=v x=100 y=20 writing-mode=tb>Ab&#x6c34;</text>"
         "<text id=m x=200 y=20 writing-mode=vertical-rl text-anchor=middle>mid</text></svg>");
  std::shared_ptr<const SVGTextLayout> v = layoutOf(p, "v");
  ASSERT_TRUE(v && v->vertical && v->chars.size() == 3u);
  EXPECT_NEAR(v->chars[1].position.y, 20 + v->chars[0].advance, 0.02);
  EXPECT_FALSE(v->chars[0].upright);
  EXPECT_TRUE(v->chars[2].upright);
  ExceptionState es;
  EXPECT_NEAR(p.text("v").getRotationOfChar(0, es), 90, 1e-6);
  EXPECT_NEAR(p.text("v").getRotationOfChar(2, es), 0, 1e-6);
  const gfx::DoubleRect b = bbox(p.text("v"));
  EXPECT_NEAR(b.x + b.width / 2, 100, 0.02);
  EXPECT_NEAR(b.width, 23, 0.02);
  const gfx::DoubleRect m = bbox(p.text("m"));
  EXPECT_NEAR(m.y + m.height / 2, 20, 0.05);
  RefPtr<gfx::Bitmap> bitmap = p.paint();
  EXPECT_GT(inkIn(*bitmap, 88, 20, 112, 80), 30);
  EXPECT_EQ(inkIn(*bitmap, 120, 0, 180, 100), 0);
}

// Fonts are made at the screen size: text under a 10x viewBox measures like text ten times its size, divided back.
TEST(SvgText, ScreenSizeFonts) {
  Page p("<svg width=400 height=100 viewBox='0 0 40 10' font-family=Helvetica><text id=s x=1 y=8 font-size=2>Scaled text</text></svg>"
         "<svg width=400 height=100 font-family=Helvetica><text id=b x=10 y=80 font-size=20>Scaled text</text></svg>");
  std::shared_ptr<const SVGTextLayout> s = layoutOf(p, "s");
  ASSERT_TRUE(s != nullptr);
  EXPECT_NEAR(s->scale, 10, 1e-6);
  EXPECT_NEAR(s->elements[0].fontScale, 10, 1e-6);
  const gfx::DoubleRect small = bbox(p.text("s")), big = bbox(p.text("b"));
  EXPECT_NEAR(small.width * 10, big.width, 0.05);
  EXPECT_NEAR(small.height * 10, big.height, 0.05);
  // Painted at the screen size: same ink as the unscaled twin.
  RefPtr<gfx::Bitmap> bitmap = p.paint();
  const int scaledInk = inkIn(*bitmap, 0, 0, 400, 100), plainInk = inkIn(*bitmap, 0, 100, 400, 200);
  EXPECT_GT(plainInk, 200);
  EXPECT_NEAR(scaledInk, plainInk, plainInk / 10);
}

// --- painting ----------------------------------------------------------------------------------------------------------

namespace {

struct ItemCounts {
  int glyphs = 0, strokedGlyphs = 0, fills = 0, gradientFills = 0, strokes = 0;
};

void count(const paint::DisplayList& list, ItemCounts& c, int depth = 0) {
  for (const paint::DisplayItem& item : list.items()) {
    if (const auto* g = std::get_if<paint::DrawGlyphsItem>(&item)) (g->stroke ? c.strokedGlyphs : c.glyphs)++;
    if (const auto* f = std::get_if<paint::FillPathItem>(&item)) (f->paint.kind == gfx::Paint::Kind::Gradient ? c.gradientFills : c.fills)++;
    if (std::get_if<paint::StrokePathItem>(&item)) c.strokes++;
    if (const auto* frame = std::get_if<paint::DrawChildFrameItem>(&item); frame && frame->list && depth < 8) count(*frame->list, c, depth + 1);
  }
}

}  // namespace

TEST(SvgText, PaintsThroughGlyphRunsAndOutlines) {
  {
    Page p("<svg width=400 height=100 font-family=Helvetica font-size=40><text x=10 y=50 fill='#00f'>Solid</text></svg>");
    ItemCounts c;
    count(*p.displayList(), c);
    EXPECT_EQ(c.glyphs, 1);
    RefPtr<gfx::Bitmap> b = p.paint();
    EXPECT_GT(inkIn(*b, 10, 15, 120, 55), 300);
    EXPECT_EQ(inkIn(*b, 10, 60, 120, 100), 0);
  }
  {
    Page p("<svg width=400 height=100 font-family=Helvetica font-size=40><defs><linearGradient id=g><stop offset=0 stop-color=red />"
           "<stop offset=1 stop-color=blue /></linearGradient></defs><text x=10 y=50 fill='url(#g)'>Grad</text>"
           "<text x=200 y=50 fill=none stroke=green stroke-width=2>Line</text></svg>");
    ItemCounts c;
    count(*p.displayList(), c);
    EXPECT_EQ(c.strokedGlyphs, 1);   // a solid stroke is a stroked glyph run
    EXPECT_EQ(c.glyphs, 0);          // the gradient paints the glyph outlines through the SVG painter
    RefPtr<gfx::Bitmap> b = p.paint();
    // The gradient runs over the text's bounding box: red at its left end, blue at its right.
    double leftRed = 0, rightBlue = 0;
    for (int y = 15; y < 52; ++y) {
      for (int x = 10; x < 30; ++x) leftRed += b->pixel(x, y).r - b->pixel(x, y).b;
      for (int x = 80; x < 105; ++x) rightBlue += b->pixel(x, y).b - b->pixel(x, y).r;
    }
    EXPECT_GT(leftRed, 20);
    EXPECT_GT(rightBlue, 20);
  }
  {
    // Hidden characters, fill none, and zero opacity paint nothing; the hidden tspan still takes its place.
    Page p("<svg width=400 height=100 font-family=Helvetica font-size=40><text id=t x=10 y=50>a<tspan visibility=hidden>bbb</tspan>c</text>"
           "<text x=200 y=50 fill=none>none</text><text x=300 y=50 fill-opacity=0>zero</text></svg>");
    RefPtr<gfx::Bitmap> b = p.paint();
    EXPECT_EQ(inkIn(*b, 40, 10, 95, 60), 0);
    EXPECT_GT(inkIn(*b, 95, 10, 130, 60), 20);
    EXPECT_EQ(inkIn(*b, 200, 0, 400, 100), 0);
  }
}

// SVG 2 §11.10.1.1: underline, overline and line-through drawn with the decorating element's fill.
TEST(SvgText, Decorations) {
  Page p("<svg width=400 height=200 font-family=Helvetica font-size=40>"
         "<text x=10 y=60 text-decoration=underline fill='rgb(0,0,255)'>____</text>"
         "<text id=t x=10 y=150 fill='rgb(255,0,0)'><tspan text-decoration=line-through fill='rgb(0,128,0)'>abc</tspan></text></svg>");
  RefPtr<gfx::Bitmap> b = p.paint();
  // The underline lies a few pixels under the baseline, the line-through through the x-height, green (the tspan's).
  int blueUnder = 0;
  for (int y = 61; y < 68; ++y)
    if (b->pixel(60, y).b > 0.8f && b->pixel(60, y).r < 0.3f) ++blueUnder;
  EXPECT_GT(blueUnder, 1);
  bool green = false;
  for (int y = 125; y < 145; ++y)
    if (b->pixel(30, y).g > 0.3f && b->pixel(30, y).r < 0.2f) green = true;
  EXPECT_TRUE(green);
}

// SVG 2 §15.6: pointer-events on text hit the character cells of the element owning the characters.
TEST(SvgText, HitTesting) {
  Page p("<svg width=400 height=200 font-family=Helvetica font-size=40>"
         "<text id=t x=10 y=50>ab<tspan id=s fill=red>cd</tspan></text>"
         "<text id=n x=10 y=120 pointer-events=none>none</text>"
         "<text id=f x=200 y=120 fill=none>nofill</text>"
         "<text id=bb x=10 y=180 pointer-events=bounding-box>i  i</text></svg>");
  EXPECT_TRUE(p.hit(15, 40) == &p.el("t"));
  EXPECT_TRUE(p.hit(60, 40) == &p.el("s"));
  EXPECT_TRUE(p.hit(15, 110) != &p.el("n"));
  EXPECT_TRUE(p.hit(220, 110) != &p.el("f"));   // visiblePainted needs a fill or a stroke
  EXPECT_TRUE(p.hit(30, 170) == &p.el("bb"));   // between the glyphs, inside the box
  EXPECT_TRUE(p.hit(300, 40) != &p.el("t"));
  EXPECT_EQ(p.text("t").getCharNumAtPosition({60, 40, 0, 1}), 2);
  EXPECT_EQ(p.text("s").getCharNumAtPosition({60, 40, 0, 1}), 0);
  EXPECT_EQ(p.text("s").getCharNumAtPosition({15, 40, 0, 1}), -1);
}

// layout::ForeignGeometryProvider::textQuads: one quad per text fragment, in the root box's space.
TEST(SvgText, TextQuadsOfTheGeometryProvider) {
  Page p("<svg width=400 height=200 viewBox='0 0 200 100' font-family=Times font-size=20>"
         "<text id=t x='10 50' y=40>abc</text><text id=r x=10 y=80 transform='rotate(90 10 80)'>rotated</text></svg>");
  const layout::LayoutObject* object = p.el("t").layoutObject();
  ASSERT_TRUE(object != nullptr);
  const layout::ForeignGeometryProvider* provider = layout::foreignGeometryProviderFor(*object);
  ASSERT_TRUE(provider != nullptr);
  const auto* text = static_cast<const dom::Text*>(p.el("t").firstChild());
  std::vector<gfx::DoubleQuad> quads = provider->textQuads(*object, *text, 0, 3);
  ASSERT_EQ(quads.size(), 2u);   // "a" at x=10, then "bc" from x=50
  EXPECT_NEAR(quads[0].boundingBox().x, 20, 0.05);   // viewBox scale 2
  EXPECT_NEAR(quads[1].boundingBox().x, 100, 0.05);
  EXPECT_NEAR(quads[0].boundingBox().height, 46, 0.05);
  EXPECT_EQ(provider->textQuads(*object, *text, 1, 2).size(), 1u);
  const layout::LayoutObject* rotated = p.el("r").layoutObject();
  std::vector<gfx::DoubleQuad> rq = provider->textQuads(*rotated, *static_cast<const dom::Text*>(p.el("r").firstChild()), 0, 7);
  ASSERT_EQ(rq.size(), 1u);
  EXPECT_GT(rq[0].boundingBox().height, rq[0].boundingBox().width);   // turned by the transform
}

// The layout follows DOM, attribute and style changes (the cache never answers stale geometry).
TEST(SvgText, LayoutFollowsChanges) {
  Page p("<svg width=400 height=200 font-family=Helvetica font-size=20><text id=t x=10 y=40>abc</text></svg>");
  const double before = p.text("t").getComputedTextLength();
  static_cast<dom::CharacterData*>(p.el("t").firstChild())->setData(String("abcdef"));
  p.update();
  EXPECT_GT(p.text("t").getComputedTextLength(), before * 1.5);
  ExceptionState es;
  p.el("t").setAttribute(AtomicString("x"), AtomicString("100"), es);
  p.update();
  EXPECT_NEAR(bbox(p.text("t")).x, 100, 1e-6);
  p.el("t").setAttribute(AtomicString("style"), AtomicString("font-size: 40px"), es);
  p.update();
  EXPECT_NEAR(bbox(p.text("t")).height, 2 * 23, 1.01);
  p.el("t").setAttribute(AtomicString("style"), AtomicString("display: none"), es);
  p.update();
  // Without a layout the SVG DOM's own answers stand (svg_bridges.h; Chrome would answer 0 characters).
  EXPECT_EQ(p.text("t").getNumberOfChars(), 6);
  EXPECT_EQ(p.text("t").getComputedTextLength(), 0.0);
  EXPECT_LE(svgTextLayoutCacheSize(), 256u);
}

// Without rendering the SVG DOM's own answers stand; text inside a clipPath gives its glyph outlines to clipping.
TEST(SvgText, BridgeFallbackAndClipOutline) {
  html::registerHTMLElements();
  registerSVGModule();
  RefPtr<dom::Document> doc = html::parseHTMLString(String::fromUtf8("<svg><text id=t>  a  b </text></svg>").view(),
                                                     url::URL::parse(std::string_view("about:blank")));
  auto& t = static_cast<SVGTextContentElement&>(*doc->getElementById(AtomicString("t")));
  EXPECT_EQ(t.getNumberOfChars(), 3);           // the DOM fallback (no rendering host)
  EXPECT_EQ(t.getComputedTextLength(), 0.0);
  Page p("<svg width=200 height=200><clipPath id=c><text id=ct x=10 y=100 font-size=80 font-family=Helvetica>Hi</text></clipPath>"
         "<rect width=200 height=200 clip-path='url(#c)'/></svg>");
  SVGTextLayoutHooks* hooks = svgTextLayoutHooks();
  ASSERT_TRUE(hooks != nullptr);
  std::optional<gfx::Path> outline = hooks->clipOutline(static_cast<SVGElement&>(p.el("ct")));
  ASSERT_TRUE(outline.has_value());
  EXPECT_FALSE(outline->isEmpty());
  const gfx::Rect bounds = outline->bounds();
  EXPECT_GT(bounds.width, 40);
  EXPECT_NEAR(bounds.bottom(), 100, 2);
}

// CSS Masking 1 §6: text in a clipPath clips by its glyph outlines (not by its box).
TEST(SvgText, TextInClipPathClipsByGlyphs) {
  Page p("<svg width=200 height=100><clipPath id=c><text x=0 y=90 font-size=100 font-family=Helvetica font-weight=bold>I</text></clipPath>"
         "<rect width=200 height=100 fill='red' clip-path='url(#c)'/></svg>");
  RefPtr<gfx::Bitmap> b = p.paint();
  ASSERT_TRUE(b != nullptr);
  int ink = 0, inkRight = 0;
  for (int y = 0; y < b->height(); ++y)
    for (int x = 0; x < b->width(); ++x)
      if (b->pixel(x, y).a > 0.5f && b->pixel(x, y).r > 0.5f && b->pixel(x, y).g < 0.5f) {
        ++ink;
        if (x >= 100) ++inkRight;
      }
  EXPECT_GT(ink, 300);              // the stem of the glyph is painted
  EXPECT_LT(ink, 200 * 100 / 8);    // far less than the whole rect
  EXPECT_EQ(inkRight, 0);
}

// SVG as an image draws its text (an isolated document with the same hooks).
TEST(SvgText, TextInSvgImages) {
  html::registerHTMLElements();
  registerSVGModule();
  const std::string svg = "<svg xmlns='http://www.w3.org/2000/svg' width='100' height='40'><text x='5' y='30' font-family='Helvetica' "
                          "font-size='28' fill='#000'>Img</text></svg>";
  RefPtr<SVGImage> image = SVGImage::create(ByteSpan(reinterpret_cast<const uint8_t*>(svg.data()), svg.size()),
                                            url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(image != nullptr);
  RefPtr<gfx::Bitmap> b = image->render({100, 40}, 2);
  ASSERT_TRUE(b != nullptr);
  int ink = 0;
  for (int y = 0; y < b->height(); ++y)
    for (int x = 0; x < b->width(); ++x)
      if (b->pixel(x, y).a > 0.5f) ++ink;
  EXPECT_GT(ink, 300);
}

TEST(SvgText, PathMeasure) {
  gfx::Path line;
  line.moveTo({0, 0});
  line.lineTo({30, 40});
  SVGPathMeasure m(line);
  EXPECT_NEAR(m.length(), 50, 1e-9);
  gfx::DoublePoint p;
  double angle = 0;
  ASSERT_TRUE(m.pointAndTangent(25, p, angle));
  EXPECT_NEAR(p.x, 15, 1e-9);
  EXPECT_NEAR(p.y, 20, 1e-9);
  EXPECT_NEAR(angle, std::atan2(40.0, 30.0), 1e-9);
  gfx::Path arc;
  arc.moveTo({0, 0});
  arc.cubicTo({0, 55.228475f}, {44.771525f, 100}, {100, 100});   // a quarter circle of radius 100
  SVGPathMeasure q(arc);
  EXPECT_NEAR(q.length(), 157.08, 0.05);
  ASSERT_TRUE(q.pointAndTangent(q.length() / 2, p, angle));
  EXPECT_NEAR(std::hypot(p.x - 100, p.y), 100, 0.05);
  EXPECT_NEAR(angle, std::atan2(1.0, 1.0), 0.01);
  gfx::Path two;
  two.moveTo({0, 0});
  two.lineTo({10, 0});
  two.moveTo({100, 0});
  two.lineTo({100, 10});
  SVGPathMeasure t(two);
  EXPECT_NEAR(t.length(), 20, 1e-9);   // a moveto adds no length
  ASSERT_TRUE(t.pointAndTangent(15, p, angle));
  EXPECT_NEAR(p.x, 100, 1e-9);
  EXPECT_NEAR(p.y, 5, 1e-9);
  SVGPathMeasure back(SVGPathMeasure::reversed(two));
  ASSERT_TRUE(back.pointAndTangent(0, p, angle));
  EXPECT_NEAR(p.y, 10, 1e-6);
  SVGPathMeasure empty((gfx::Path()));
  EXPECT_FALSE(empty.pointAndTangent(0, p, angle));
}

// --- hostile input ---------------------------------------------------------------------------------------------------

// Hostile and corrupted text documents lay out, paint, hit test and answer queries without crashing, in bounded time.
TEST(SvgText, HostileTextStaysBounded) {
  std::string longText(20000, 'x');
  std::string rotate;
  for (int i = 0; i < 5000; ++i) rotate += std::to_string(i % 360) + " ";
  std::string deep;
  for (int i = 0; i < 300; ++i) deep += "<tspan dx='1'>";
  deep += "deep";
  for (int i = 0; i < 300; ++i) deep += "</tspan>";
  const std::string hostile =
      "<svg width=400 height=300 font-family=Times><defs><path id=p d='M 0 0 C 1e30 1e30 -1e30 1e30 5 5'/>"
      "<path id=nan d='M 0 0 L 1e39 0'/><path id=big d='M 0 0 " + std::string(4000, 'L') + "'/></defs>"
      "<text x=1 y=20 rotate='" + rotate + "' textLength=1e30>" + longText + "</text>"
      "<text font-size=1e6 x=1e30 y=-1e30>huge</text><text font-size=0>zero</text><text font-size=0.0001 textLength=100>tiny</text>"
      "<text x='1 2 3 nan' dx='1e308 1e308' dy='-1e308'>lists</text>"
      "<text><textPath href='#p' startOffset='1e20'>curve</textPath><textPath href='#nan'>nan</textPath>"
      "<textPath href='#big' startOffset='-50%'>big</textPath></text>"
      "<text>" + deep + "</text>"
      "<text>&#x202E;&#x202B;&#x05D0;&#x2066;abc&#x202C;&#xFFFF;&#xD800;</text>"
      "<text transform='scale(0)'>singular</text><text transform='matrix(1e30 0 0 1e30 0 0)'>inf</text>"
      "<text textLength=0 lengthAdjust=spacingAndGlyphs>zero length</text>"
      "<text writing-mode=tb textLength=50 text-anchor=end direction=rtl unicode-bidi=isolate-override>v&#x6c34;&#x0627;&#x0644;</text>"
      "</svg>";
  const auto start = std::chrono::steady_clock::now();
  Page p(hostile, 400, 300);
  (void)p.paint();
  for (int y = 0; y < 300; y += 37)
    for (int x = 0; x < 400; x += 41) (void)p.hit(x, y);
  for (dom::Element* e = dom::ElementTraversal::firstWithin(*p.doc); e; e = dom::ElementTraversal::next(*e)) {
    auto* t = dynamic_cast<SVGTextContentElement*>(e);
    if (!t) continue;
    ExceptionState es;
    const int n = t->getNumberOfChars();
    (void)t->getComputedTextLength();
    (void)bbox(*t);
    for (int i : {0, n / 2, n - 1}) {
      if (i < 0) continue;
      (void)t->getStartPositionOfChar(static_cast<unsigned>(i), es);
      (void)t->getExtentOfChar(static_cast<unsigned>(i), es);
      (void)t->getRotationOfChar(static_cast<unsigned>(i), es);
      (void)t->getSubStringLength(static_cast<unsigned>(i), 0xFFFFFFFFu, es);
    }
    (void)t->getCharNumAtPosition({1e300, -1e300, 0, 1});
  }
  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
  std::cerr << "  hostile text: " << seconds << " s\n";
  EXPECT_LT(seconds, 30.0);

  // Truncation and corruption sweep over a text document using every feature.
  const std::string base =
      "<svg width=200 height=100 font-family=Helvetica><defs><path id=q d='M10 80 Q 100 0 190 80'/></defs>"
      "<text x='5 20' y=30 dx=2 rotate='10 20' textLength=150 text-decoration=underline>Ab<tspan baseline-shift=super "
      "dominant-baseline=central fill=red>cd</tspan><a href=x>ef</a></text><text><textPath href='#q' startOffset=50% "
      "text-anchor=middle side=right>path text</textPath></text><text writing-mode=tb x=180 y=5 xml:space=preserve>v  t</text></svg>";
  uint32_t seed = 12345;
  auto next = [&] { return seed = seed * 1103515245u + 12345u; };
  for (size_t cut = 0; cut <= base.size(); cut += 7) {
    std::string doc = base.substr(0, cut);
    if (next() % 2) doc[next() % std::max<size_t>(1, doc.size())] = "<>'\"=x0-# &;"[next() % 12];
    Page q(doc, 200, 100);
    (void)q.paint();
    (void)q.hit(50, 30);
    for (dom::Element* e = dom::ElementTraversal::firstWithin(*q.doc); e; e = dom::ElementTraversal::next(*e))
      if (auto* t = dynamic_cast<SVGTextContentElement*>(e)) {
        (void)t->getComputedTextLength();
        (void)bbox(*t);
      }
  }
}

