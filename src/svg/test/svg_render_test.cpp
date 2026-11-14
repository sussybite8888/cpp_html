// svg-layout-paint tests: LayoutSVGRoot sizing and the SVG layout objects, painting of shapes, strokes, paint servers,
// clipping, masking, markers, opacity groups, nested viewports and use instances (pixels through the real raster),
// hit testing, the geometry provider and the SVGLayoutBridge (getBBox, getScreenCTM), SVG as an image at device scale,
// use-instance styling, and robustness against hostile documents (docs/design/svg.md §3, §4, §7).
#include <chrono>
#include <cmath>
#include <iostream>
#include <string>

#include "canvas.h"
#include "dom/document.h"
#include "dom/geometry/dom_matrix.h"
#include "dom/geometry/dom_rect.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/cssom_view.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "paint/hit_test/hit_test.h"
#include "paint/painter.h"
#include "paint/raster.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "style/types/svg.h"
#include "svg/elements/svg_elements.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/layout/layout_svg_foreign_object.h"
#include "svg/layout/layout_svg_root.h"
#include "svg/layout/svg_geometry.h"
#include "svg/paint/svg_paint_server.h"
#include "svg/paint/svg_painter.h"
#include "svg/registration.h"
#include "svg/svg_image.h"

using namespace web;
using namespace web::svg;

namespace {

const gfx::Color kRed = gfx::Color::fromRGBA8(255, 0, 0), kGreen = gfx::Color::fromRGBA8(0, 128, 0),
                 kBlue = gfx::Color::fromRGBA8(0, 0, 255), kWhite = gfx::Color::white();

bool near(gfx::Color a, gfx::Color b, int tolerance = 6) {
  return std::abs(a.r8() - b.r8()) <= tolerance && std::abs(a.g8() - b.g8()) <= tolerance && std::abs(a.b8() - b.b8()) <= tolerance &&
         std::abs(a.a8() - b.a8()) <= tolerance;
}

#define EXPECT_PIXEL(bitmap, x, y, ...)                                                                                   \
  EXPECT_TRUE(near((bitmap)->pixel(x, y), __VA_ARGS__)) << "pixel (" << (x) << "," << (y) << ") = " << (bitmap)->pixel(x, y).serialize()

// A document rendered through style, layout and paint like a frame does (no host: lifecycle driven here).
struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  int width, height;
  explicit Page(const std::string& body, const std::string& css = "", int w = 200, int h = 120) : width(w), height(h) {
    html::registerHTMLElements();
    registerSVGModule();
    std::string markup = "<!doctype html><html><head><style>html,body{margin:0}svg{display:block}" + css + "</style></head><body>" + body +
                         "</body></html>";
    doc = html::parseHTMLString(String::fromUtf8(markup).view(), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    instantiateUses();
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
  void instantiateUses() {
    for (dom::Element* e = dom::ElementTraversal::firstWithin(*doc); e; e = dom::ElementTraversal::next(*e))
      if (auto* use = dynamic_cast<SVGUseElement*>(e)) use->updateInstanceTree();
  }
  void update() {
    instantiateUses();
    engine->recalcStyle();
    std::vector<style::StyleRecalcChange> changes = engine->takeRecalcChanges();
    view->treeBuilder().update(*doc, changes);
    view->layout();
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  SVGElement& svgEl(const char* id) { return static_cast<SVGElement&>(el(id)); }
  RefPtr<gfx::Bitmap> paint(float dsf = 1) {
    paint::PaintOptions options;
    options.deviceScaleFactor = dsf;
    RefPtr<const paint::DisplayList> list = paint::paintDocument(*view, options);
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
  std::vector<dom::Element*> hitList(double x, double y) {
    paint::HitTestResult r;
    paint::hitTest(*view, {gfx::LayoutUnit(x), gfx::LayoutUnit(y)}, paint::HitTestRequest{paint::HitTestRequest::ListBased}, r);
    return r.listBased;
  }
  // The element's quads mapped to the viewport, united (getBoundingClientRect without the lifecycle call).
  gfx::DoubleRect box(const char* id) {
    layout::LayoutObject* o = el(id).layoutObject();
    if (!o) return {-1, -1, -1, -1};
    std::vector<gfx::DoubleQuad> quads = layout::mapLocalQuadsToViewport(*o);
    if (quads.empty()) return {-1, -1, -1, -1};
    return quads[0].boundingBox();
  }
};

void expectRect(const gfx::DoubleRect& r, double x, double y, double w, double h, double eps = 0.02) {
  EXPECT_NEAR(r.x, x, eps);
  EXPECT_NEAR(r.y, y, eps);
  EXPECT_NEAR(r.width, w, eps);
  EXPECT_NEAR(r.height, h, eps);
}

}  // namespace

// --- layout ------------------------------------------------------------------------------------------------------------

TEST(SvgLayout, RootSizingFromAttributesAndViewBox) {
  Page p("<svg id=a width=100 height=50></svg><svg id=b viewBox='0 0 40 20'></svg><svg id=c></svg>"
         "<svg id=d width=60 viewBox='0 0 30 10'></svg>", "", 200, 400);
  // Absolute width/height: the natural size. viewBox only: no natural size, the ratio fills the containing block.
  // Nothing: 300x150 (CSS 2.1 §10.3.2 default object size). One dimension and a viewBox: the ratio gives the other.
  EXPECT_EQ(p.box("a").width, 100.0);
  EXPECT_EQ(p.box("a").height, 50.0);
  EXPECT_EQ(p.box("b").width, 200.0);
  EXPECT_EQ(p.box("b").height, 100.0);
  EXPECT_EQ(p.box("c").width, 300.0);
  EXPECT_EQ(p.box("c").height, 150.0);
  EXPECT_EQ(p.box("d").width, 60.0);
  EXPECT_EQ(p.box("d").height, 20.0);
  auto* root = dynamic_cast<LayoutSVGRoot*>(p.el("a").layoutObject());
  ASSERT_TRUE(root != nullptr);
  EXPECT_TRUE(root->intrinsicSize().width.has_value());
  EXPECT_FALSE(dynamic_cast<LayoutSVGRoot*>(p.el("b").layoutObject())->intrinsicSize().width.has_value());
  EXPECT_NEAR(*dynamic_cast<LayoutSVGRoot*>(p.el("b").layoutObject())->intrinsicSize().aspectRatio, 2.0, 1e-6);
}

TEST(SvgLayout, ObjectsForRenderedElementsOnly) {
  Page p("<svg id=s width=100 height=100><defs id=d><rect id=inDefs width=5 height='5'/></defs>"
         "<g id=g><rect id=r width=10 height='10'/><circle id=hidden r=4 style='display:none'/></g>"
         "<linearGradient id=lg><stop id=st offset='0'/></linearGradient><switch id=sw><rect id=no systemLanguage='xx' width=1 height='1'/>"
         "<rect id=yes width=1 height='1'/><rect id=later width=1 height='1'/></switch><text id=t>hi</text></svg>");
  EXPECT_TRUE(p.el("g").layoutObject() != nullptr);
  EXPECT_TRUE(p.el("r").layoutObject() != nullptr);
  EXPECT_TRUE(p.el("r").layoutObject()->isForeign());
  EXPECT_TRUE(p.el("r").layoutObject()->parent() == p.el("g").layoutObject());
  EXPECT_TRUE(p.el("g").layoutObject()->parent() == p.el("s").layoutObject());
  EXPECT_TRUE(p.el("d").layoutObject() == nullptr);
  EXPECT_TRUE(p.el("inDefs").layoutObject() == nullptr);
  EXPECT_TRUE(p.el("hidden").layoutObject() == nullptr);
  EXPECT_TRUE(p.el("lg").layoutObject() == nullptr);
  EXPECT_TRUE(p.el("st").layoutObject() == nullptr);
  EXPECT_TRUE(p.el("no").layoutObject() == nullptr);
  EXPECT_TRUE(p.el("yes").layoutObject() != nullptr);
  EXPECT_TRUE(p.el("later").layoutObject() == nullptr);   // SVG 2 §5.8: only the first passing child
  EXPECT_TRUE(p.el("t").layoutObject() != nullptr);
  // getBoundingClientRect of internal elements: the object bounding box through the CTM.
  expectRect(p.box("r"), 0, 0, 10, 10);
  expectRect(p.box("g"), 0, 0, 10, 10);
}

TEST(SvgLayout, DomChangesReachTheObjects) {
  Page p("<svg id=s width=100 height=100><g id=g></g></svg>");
  IgnoredExceptionState es;
  RefPtr<dom::Element> rect = p.doc->createElementNS(AtomicString("http://www.w3.org/2000/svg"), AtomicString("rect"), es);
  rect->setAttribute(AtomicString("id"), AtomicString("added"), es);
  rect->setAttribute(AtomicString("width"), AtomicString("30"), es);
  rect->setAttribute(AtomicString("height"), AtomicString("20"), es);
  rect->setAttribute(AtomicString("x"), AtomicString("5"), es);
  p.el("s").appendChild(rect, es);   // straight into the root, which the tree builder cannot reach
  EXPECT_TRUE(p.el("s").layoutObject()->needsLayout());   // the child list change invalidates the root
  p.update();   // the root's layout reconciles its objects
  ASSERT_TRUE(p.el("added").layoutObject() != nullptr);
  RefPtr<gfx::Bitmap> first = p.paint();
  EXPECT_PIXEL(first, 20, 10, gfx::Color::black());
  expectRect(p.box("added"), 5, 0, 30, 20);
  p.el("g").remove();
  p.update();
  EXPECT_TRUE(p.doc->getElementById(AtomicString("g")) == nullptr);
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 20, 10, gfx::Color::black());
}

// Frameworks update SVG charts and icons through setAttribute on non-presentation attributes: each such change must
// leave layout dirty (so the frame lays out and paints again), and the next paint must show it.
TEST(SvgLayout, NonPresentationAttributeChangesInvalidate) {
  Page p("<svg id=defs width=0 height=0 style='position:absolute'><linearGradient id=lg><stop id=st offset=1 stop-color='rgb(0,0,255)'/>"
         "<stop offset=1 stop-color='rgb(255,0,0)'/></linearGradient></svg>"
         "<svg id=s width=200 height=100 viewBox='0 0 200 100'><polygon id=pg points='0,0 10,0 10,10 0,10' fill='rgb(0,0,255)'/>"
         "<path id=pa d='M20 0h10v10h-10z' fill='rgb(0,0,255)'/><line id=ln x1=40 y1=5 x2=45 y2=5 stroke='rgb(0,0,255)' stroke-width='10'/>"
         "<rect x=60 width=40 height='10' fill='url(#lg)'/></svg>",
         "", 200, 100);
  RefPtr<gfx::Bitmap> before = p.paint();
  EXPECT_PIXEL(before, 15, 5, kWhite);
  EXPECT_PIXEL(before, 35, 5, kWhite);
  EXPECT_PIXEL(before, 55, 5, kWhite);
  EXPECT_PIXEL(before, 90, 5, kBlue);
  EXPECT_PIXEL(before, 150, 80, kWhite);
  IgnoredExceptionState es;
  struct Change { const char* id; const char* name; const char* value; };
  const Change changes[] = {{"pg", "points", "0,0 20,0 20,10 0,10"}, {"pa", "d", "M20 0h20v10h-20z"}, {"ln", "x2", "60"},
                            {"st", "offset", "0"}, {"s", "viewBox", "0 0 100 50"}};
  for (const Change& c : changes) {
    EXPECT_FALSE(p.view->selfOrDescendantNeedsLayout()) << c.name;
    p.el(c.id).setAttribute(AtomicString(c.name), AtomicString(c.value), es);
    EXPECT_TRUE(p.view->selfOrDescendantNeedsLayout()) << c.name;   // the frame runs layout and paint again
    p.update();
  }
  RefPtr<gfx::Bitmap> after = p.paint();   // viewBox 0 0 100 50: everything twice as large
  EXPECT_PIXEL(after, 30, 10, kBlue);      // the wider polygon
  EXPECT_PIXEL(after, 70, 10, kBlue);      // the wider path
  EXPECT_PIXEL(after, 110, 10, kBlue);     // the longer line
  EXPECT_GT(after->pixel(160, 10).r8(), 100);   // offset 0: blue to red across the bar, no longer all blue
  EXPECT_LT(static_cast<int>(after->pixel(160, 10).b8()), 160);
  // A stop added to a gradient (which has no layout object) also invalidates.
  RefPtr<dom::Element> stop = p.doc->createElementNS(AtomicString("http://www.w3.org/2000/svg"), AtomicString("stop"), es);
  p.el("lg").appendChild(stop, es);
  EXPECT_TRUE(p.view->selfOrDescendantNeedsLayout());
}

// --- painting ----------------------------------------------------------------------------------------------------------

TEST(SvgPaint, ShapesFillsAndStrokes) {
  Page p("<svg width=200 height=120>"
         "<rect x=10 y=10 width=40 height=30 fill='rgb(255,0,0)'/>"
         "<circle cx=100 cy=30 r=20 fill='blue'/>"
         "<rect x=150 y=10 width=30 height=30 rx=0 fill='none' stroke='rgb(0,128,0)' stroke-width='6'/>"
         "<path d='M10 60 H60 V100 H10 Z' fill='green' fill-opacity='0.5'/>"
         "<polygon points='100,60 140,60 140,100' fill='blue'/>"
         "<line x1=150 y1=80 x2=190 y2=80 stroke='red' stroke-width='4'/></svg>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 30, 25, kRed);
  EXPECT_PIXEL(px, 5, 5, kWhite);
  EXPECT_PIXEL(px, 100, 30, kBlue);
  EXPECT_PIXEL(px, 100, 52, kWhite);   // outside the circle
  EXPECT_PIXEL(px, 150, 25, kGreen);   // stroke straddles the edge
  EXPECT_PIXEL(px, 165, 25, kWhite);   // fill none
  EXPECT_PIXEL(px, 30, 80, gfx::Color::fromRGBA8(128, 191, 128));
  EXPECT_PIXEL(px, 135, 90, kBlue);
  EXPECT_PIXEL(px, 105, 90, kWhite);
  EXPECT_PIXEL(px, 170, 80, kRed);
  EXPECT_PIXEL(px, 170, 84, kWhite);
}

TEST(SvgPaint, ViewBoxPreserveAspectRatioAndNestedViewports) {
  Page p("<svg width=200 height=100 viewBox='0 0 20 20'><rect width=20 height=20 fill='red'/></svg>"
         "<svg width=200 height=100 viewBox='0 0 20 20' preserveAspectRatio='none'><rect width=20 height=20 fill='blue'/></svg>",
         "", 200, 200);
  RefPtr<gfx::Bitmap> px = p.paint();
  // xMidYMid meet: a 100x100 square centred.
  EXPECT_PIXEL(px, 100, 50, kRed);
  EXPECT_PIXEL(px, 40, 50, kWhite);
  EXPECT_PIXEL(px, 160, 50, kWhite);
  // none: stretched over the viewport.
  EXPECT_PIXEL(px, 5, 150, kBlue);
  EXPECT_PIXEL(px, 195, 150, kBlue);
  Page q("<svg width=200 height=100><svg x=50 y=10 width=40 height=40 viewBox='0 0 10 10'>"
         "<rect x=-5 y=-5 width=100 height=100 fill='blue'/></svg></svg>");
  px = q.paint();
  EXPECT_PIXEL(px, 70, 30, kBlue);
  EXPECT_PIXEL(px, 45, 30, kWhite);   // the nested viewport clips (overflow hidden)
  EXPECT_PIXEL(px, 95, 30, kWhite);
}

TEST(SvgPaint, LinearAndRadialGradientsWithUnitsAndSpread) {
  Page p("<svg width=200 height=120><defs>"
         "<linearGradient id=lg><stop offset=0 stop-color='rgb(255,0,0)'/><stop offset=1 stop-color='rgb(0,0,255)'/></linearGradient>"
         "<linearGradient id=user gradientUnits=userSpaceOnUse x1=0 x2=10 spreadMethod=repeat href='#lg'/>"
         "<radialGradient id=rg><stop offset=0 stop-color='white'/><stop offset=1 stop-color='black'/></radialGradient>"
         "<linearGradient id=one><stop offset=0.5 stop-color='green'/></linearGradient></defs>"
         "<rect x=0 y=0 width=100 height=20 fill='url(#lg)'/>"
         "<rect x=0 y=30 width=100 height=20 fill='url(#user)'/>"
         "<rect x=110 y=0 width=80 height=80 fill='url(#rg)'/>"
         "<rect x=0 y=60 width=40 height=20 fill='url(#one)'/>"
         "<rect x=0 y=90 width=40 height=20 fill='url(#missing) rgb(0,0,255)'/>"
         "<rect x=50 y=90 width=40 height=20 fill='url(#missing)'/></svg>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 1, 10, gfx::Color::fromRGBA8(253, 0, 2), 8);
  EXPECT_PIXEL(px, 50, 10, gfx::Color::fromRGBA8(128, 0, 127), 8);
  EXPECT_PIXEL(px, 98, 10, gfx::Color::fromRGBA8(3, 0, 252), 8);
  // userSpaceOnUse, 10 px period through href inheritance of the stops: the centre of pixel 25 is at t = 0.55.
  EXPECT_PIXEL(px, 25, 40, gfx::Color::fromRGBA8(115, 0, 140), 6);
  EXPECT_PIXEL(px, 35, 40, gfx::Color::fromRGBA8(115, 0, 140), 6);
  EXPECT_PIXEL(px, 150, 40, kWhite, 20);
  EXPECT_TRUE(px->pixel(185, 40).r8() < 80);
  EXPECT_PIXEL(px, 20, 70, kGreen);   // one stop: its color
  EXPECT_PIXEL(px, 20, 100, kBlue);   // invalid reference: the fallback color
  EXPECT_PIXEL(px, 70, 100, kWhite);  // invalid reference without fallback: none
}

TEST(SvgPaint, PatternsTileInUserSpace) {
  Page p("<svg width=200 height=100><defs><pattern id=pt width=20 height=20 patternUnits=userSpaceOnUse>"
         "<rect width=10 height=20 fill='red'/><rect x=10 width=10 height=20 fill='blue'/></pattern>"
         "<pattern id=self width=10 height=10 patternUnits=userSpaceOnUse><rect width=10 height=10 fill='url(#self)'/></pattern></defs>"
         "<rect width=100 height=50 fill='url(#pt)'/><rect x=110 width=50 height=50 fill='url(#self)'/></svg>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 5, 5, kRed);
  EXPECT_PIXEL(px, 15, 5, kBlue);
  EXPECT_PIXEL(px, 45, 25, kRed);
  EXPECT_PIXEL(px, 55, 25, kBlue);
  EXPECT_PIXEL(px, 120, 20, kWhite);   // a pattern that references itself paints nothing inside itself
  // At device scale 2 the tile renders at 2x (crisp edge at x = 10 CSS px).
  RefPtr<gfx::Bitmap> hi = p.paint(2);
  EXPECT_PIXEL(hi, 19, 10, kRed);
  EXPECT_PIXEL(hi, 20, 10, kBlue);
}

TEST(SvgPaint, ClipPathsMasksAndOpacity) {
  Page p("<svg width=200 height=120><defs>"
         "<clipPath id=c><circle cx=30 cy=30 r='20'/></clipPath>"
         "<clipPath id=cb clipPathUnits=objectBoundingBox><rect width=0.5 height='1'/></clipPath>"
         "<mask id=m><rect x=80 y=0 width=20 height=60 fill='white'/></mask>"
         "<mask id=ma style='mask-type:alpha'><rect x=130 y=0 width=10 height=60 fill='black'/></mask></defs>"
         "<rect width=60 height=60 fill='red' clip-path='url(#c)'/>"
         "<rect y=70 width=60 height=40 fill='blue' clip-path='url(#cb)'/>"
         "<rect x=70 width=40 height=60 fill='green' mask='url(#m)'/>"
         "<rect x=120 width=40 height=60 fill='blue' mask='url(#ma)'/>"
         "<g opacity='0.5'><rect x=170 y=0 width=20 height=40 fill='red'/><rect x=170 y=20 width=20 height=40 fill='red'/></g></svg>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 30, 30, kRed);
  EXPECT_PIXEL(px, 3, 3, kWhite);
  EXPECT_PIXEL(px, 10, 90, kBlue);
  EXPECT_PIXEL(px, 50, 90, kWhite);
  EXPECT_PIXEL(px, 90, 30, kGreen);
  EXPECT_PIXEL(px, 75, 30, kWhite);
  EXPECT_PIXEL(px, 135, 30, kBlue);
  EXPECT_PIXEL(px, 125, 30, kWhite);
  // Group opacity: the overlap is not darker than the rest.
  EXPECT_PIXEL(px, 180, 10, gfx::Color::fromRGBA8(255, 128, 128));
  EXPECT_PIXEL(px, 180, 30, gfx::Color::fromRGBA8(255, 128, 128));
}

TEST(SvgPaint, MarkersPaintOrderAndNonScalingStroke) {
  Page p("<svg width=200 height=120><defs><marker id=m markerWidth=10 markerHeight=10 refX=5 refY=5 markerUnits=userSpaceOnUse>"
         "<rect width=10 height=10 fill='blue'/></marker>"
         "<marker id=arrow viewBox='0 0 10 10' refX=10 refY=5 markerWidth=4 markerHeight=4 orient=auto>"
         "<path d='M0 0 L10 5 L0 10 z' fill='context-stroke'/></marker></defs>"
         "<path id=mp d='M20 20 L80 20 L80 80' fill='none' stroke='black' marker-start='url(#m)' marker-mid='url(#m)' marker-end='url(#m)'/>"
         "<line x1=100 y1=100 x2=150 y2=100 stroke='red' stroke-width=4 marker-end='url(#arrow)'/>"
         "<rect x=110 y=10 width=40 height=40 fill='blue' stroke='red' stroke-width=20 paint-order='stroke'/>"
         "<g transform='scale(4)'><line x1=40 y1=20 x2=48 y2=20 stroke='green' stroke-width=1 vector-effect='non-scaling-stroke'/></g></svg>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 18, 18, kBlue);   // start
  EXPECT_PIXEL(px, 82, 18, kBlue);   // mid
  EXPECT_PIXEL(px, 82, 82, kBlue);   // end
  // getBBox({markers: true}): the decorated bounding box takes the markers in.
  expectRect(*boundingBoxOf(p.svgEl("mp"), {true, false, true, false}), 15, 15, 70, 70);
  expectRect(*boundingBoxOf(p.svgEl("mp")), 20, 20, 60, 60);
  EXPECT_PIXEL(px, 145, 100, kRed);  // arrow tip painted with the context stroke, oriented along the line
  EXPECT_PIXEL(px, 130, 30, kBlue);  // paint-order stroke: the fill covers the inner half of the stroke
  EXPECT_PIXEL(px, 105, 30, kRed);
  // Non-scaling stroke: 1 px wide although the user space is scaled by 4.
  EXPECT_TRUE(px->pixel(176, 80).r8() < 200);
  EXPECT_PIXEL(px, 176, 81, kWhite, 10);
  EXPECT_PIXEL(px, 176, 78, kWhite, 10);
}

TEST(SvgPaint, UseInstancesAndUseStyling) {
  Page p("<svg width=200 height=100><defs><symbol id=sym viewBox='0 0 10 10'><rect class=st0 width=10 height=10 fill='red'/></symbol>"
         "<rect id=r class=c4 width=20 height='20'/></defs>"
         "<use href='#sym' x=10 y=10 width=40 height='40'/><use id=u href='#r' x=100 y=10 fill='blue'/></svg>",
         ".st0{fill:green} use rect.c4{fill:red}");
  RefPtr<gfx::Bitmap> px = p.paint();
  // The class rule of the document reaches the instance (Chrome: tests/probes/svg-layout-paint/use-styling.html).
  EXPECT_PIXEL(px, 30, 30, kGreen);
  // `use rect` does not match an instance element: the use's fill is inherited instead.
  EXPECT_PIXEL(px, 110, 20, kBlue);
  EXPECT_PIXEL(px, 125, 20, kWhite);
  // Hits inside an instance report the instance element; the list names the use (retargeted).
  dom::Element* hit = p.hit(110, 20);
  ASSERT_TRUE(hit != nullptr);
  EXPECT_TRUE(hit->containingShadowRoot() != nullptr);
  std::vector<dom::Element*> list = p.hitList(110, 20);
  ASSERT_GE(list.size(), 2u);
  EXPECT_TRUE(std::find(list.begin(), list.end(), &p.el("u")) != list.end());
  expectRect(p.box("u"), 100, 10, 20, 20);
}

// --- hit testing and geometry --------------------------------------------------------------------------------------------

TEST(SvgHitTest, PointerEventsFillStrokeAndClips) {
  Page p("<svg id=s width=200 height=100><defs><clipPath id=c><rect width=20 height='100'/></clipPath></defs>"
         "<rect id=a x=10 y=10 width=40 height=40 fill='red'/>"
         "<rect id=b x=60 y=10 width=40 height=40 fill='none' stroke='blue' stroke-width='4'/>"
         "<rect id=c2 x=110 y=10 width=40 height=40 fill='red' pointer-events='none'/>"
         "<rect id=d x=0 y=60 width=60 height=30 fill='red' clip-path='url(#c)'/>"
         "<rect id=e x=160 y=10 width=30 height=30 fill='none' pointer-events='all'/>"
         "<rect id=f x=160 y=60 width=30 height=30 fill='red' visibility='hidden'/></svg>");
  EXPECT_EQ(p.hit(20, 20), &p.el("a"));
  EXPECT_EQ(p.hit(61, 30), &p.el("b"));   // on the stroke
  EXPECT_EQ(p.hit(80, 30), &p.el("s"));   // fill none: the svg box answers
  EXPECT_EQ(p.hit(120, 20), &p.el("s"));
  EXPECT_EQ(p.hit(10, 70), &p.el("d"));
  EXPECT_EQ(p.hit(40, 70), &p.el("s"));   // clipped away
  EXPECT_EQ(p.hit(170, 20), &p.el("e"));
  EXPECT_EQ(p.hit(170, 70), &p.el("s"));
}

TEST(SvgGeometry, BBoxCTMAndBoundingClientRect) {
  Page p("<svg id=s width=200 height=100 viewBox='0 0 100 50' style='margin-left:10px'>"
         "<g id=g transform='translate(10 5)'><rect id=r x=5 y=5 width=10 height=20 stroke='black' stroke-width='4'/>"
         "<circle id=c cx=50 cy=20 r=10 transform='rotate(45 50 20)'/></g></svg>");
  SVGGraphicsElement& r = static_cast<SVGGraphicsElement&>(p.el("r"));
  std::optional<gfx::DoubleRect> fill = boundingBoxOf(r);
  ASSERT_TRUE(fill.has_value());
  expectRect(*fill, 5, 5, 10, 20);
  expectRect(*boundingBoxOf(r, {true, true, false, false}), 3, 3, 14, 24);
  // A container: its children's boxes mapped through their transforms (Blink maps the rect, so the circle rotated by
  // 45 degrees counts as a 28.3 px square).
  expectRect(*boundingBoxOf(static_cast<SVGElement&>(p.el("g"))), 5, 5, 59.142, 29.142, 0.01);
  // The CTM to the content box: viewBox scale 2, then the group translation; the box adds the margin.
  gfx::AffineTransform ctm = userToOutermostContent(r);
  EXPECT_NEAR(ctm.a, 2, 1e-9);
  EXPECT_NEAR(ctm.e, 20, 1e-9);
  EXPECT_NEAR(ctm.f, 10, 1e-9);
  expectRect(p.box("r"), 10 + 30, 20, 20, 40);
  expectRect(p.box("s"), 10, 0, 200, 100);
  SVGLayoutBridge* bridge = svgLayoutBridge();
  ASSERT_TRUE(bridge != nullptr);
  std::optional<gfx::DoubleSize> vp = bridge->viewportSize(static_cast<SVGSVGElement&>(p.el("s")));
  ASSERT_TRUE(vp.has_value());
  EXPECT_NEAR(vp->width, 200, 1e-9);
  // The SVG DOM viewport of percentages is the viewBox.
  EXPECT_NEAR(viewportSizeFor(r).width, 100, 1e-9);
  std::optional<bool> inStroke = bridge->isPointInStroke(static_cast<SVGGeometryElement&>(r), {5, 15});
  EXPECT_TRUE(inStroke.value_or(false));
  EXPECT_FALSE(bridge->isPointInStroke(static_cast<SVGGeometryElement&>(r), {10, 15}).value_or(true));
}

// Chrome 157, tests/probes/svg-layout-paint/ctm.chrome.json: a nested svg's own viewport transform is part of its
// getCTM and getScreenCTM; a use's x/y is in neither, and is in its getBBox.
TEST(SvgGeometry, NestedSvgAndUseCTMs) {
  Page p("<div style='padding:5px 0 0 3px'><svg width=200 height=100 viewBox='0 0 100 50'><defs><symbol id=s>"
         "<rect width=20 height='20'/></symbol></defs><svg id=n x=60 y=25 width=30 height=20 viewBox='0 0 10 10' "
         "preserveAspectRatio='xMaxYMin slice'><rect width=10 height='10'/></svg><use id=u href='#s' x=30 y='4'/></svg></div>");
  auto& n = static_cast<SVGGraphicsElement&>(p.el("n"));
  auto& u = static_cast<SVGGraphicsElement&>(p.el("u"));
  const auto expectMatrix = [](RefPtr<dom::DOMMatrix> m, std::initializer_list<double> want) {
    const double* w = want.begin();
    EXPECT_NEAR(m->a(), w[0], 1e-6);
    EXPECT_NEAR(m->b(), w[1], 1e-6);
    EXPECT_NEAR(m->c(), w[2], 1e-6);
    EXPECT_NEAR(m->d(), w[3], 1e-6);
    EXPECT_NEAR(m->e(), w[4], 1e-6);
    EXPECT_NEAR(m->f(), w[5], 1e-6);
  };
  expectMatrix(n.getCTM(), {6, 0, 0, 6, 120, 50});
  expectMatrix(n.getScreenCTM(), {6, 0, 0, 6, 123, 55});
  expectMatrix(u.getCTM(), {2, 0, 0, 2, 0, 0});
  expectMatrix(u.getScreenCTM(), {2, 0, 0, 2, 3, 5});
  RefPtr<dom::DOMRect> box = u.getBBox(SVGBoundingBoxOptions());
  EXPECT_NEAR(box->x(), 30, 1e-6);
  EXPECT_NEAR(box->y(), 4, 1e-6);
  EXPECT_NEAR(box->width(), 20, 1e-6);
  RefPtr<dom::DOMRect> nested = n.getBBox(SVGBoundingBoxOptions());
  EXPECT_NEAR(nested->width(), 10, 1e-6);
}

// Blink's svg.css `*:not(svg), *:not(foreignObject) > svg { transform-origin: 0 0 }`
// (tests/probes/svg-layout-paint/transform-origin.chrome.json): SVG content turns about the user-space origin, an
// outermost svg and an svg in a foreignObject about their centre; HTML is untouched. A CSS rotate without an author
// origin turns about (0, 0) as in Chrome.
TEST(SvgGeometry, UaTransformOriginOfSvgElements) {
  Page p("<div id=d></div><svg id=o width=100 height=100><g id=g><rect id=r width=10 height=10 fill='rgb(0,0,255)' "
         "style='transform:rotate(90deg)'/></g><svg id=n></svg><foreignObject width=50 height=50><svg id=f "
         "xmlns='http://www.w3.org/2000/svg'></svg></foreignObject></svg>");
  const style::TransformOrigin zero{style::Length::fixed(0), style::Length::fixed(0), 0};
  for (const char* id : {"g", "r", "n"}) EXPECT_TRUE(p.el(id).computedStyle()->transformOrigin() == zero) << id;
  for (const char* id : {"d", "o", "f"}) EXPECT_TRUE(p.el(id).computedStyle()->transformOrigin() == style::TransformOrigin()) << id;
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 5, 5, kWhite);   // rotated about (0, 0): the square is now left of the svg
  EXPECT_PIXEL(px, 15, 5, kWhite);
  EXPECT_PIXEL(px, 95, 5, kWhite);   // where a rotation about the view box centre would put it
}

TEST(SvgGeometry, ShapeRulesOfSvg2) {
  Page p("<svg width=200 height=100><rect id=a width=40 height=20 rx='30'/><rect id=b width=0 height='20'/>"
         "<ellipse id=e cx=10 cy=10 rx='5'/><circle id=z r='-1'/><path id=n d='M 0 0'/><polyline id=pl points='0,0 10,10 20'/></svg>");
  std::optional<gfx::Path> a = shapePath(p.svgEl("a"), *p.el("a").computedStyle());
  ASSERT_TRUE(a.has_value());
  expectRect(gfx::DoubleRect(a->bounds().x, a->bounds().y, a->bounds().width, a->bounds().height), 0, 0, 40, 20);
  EXPECT_FALSE(shapePath(p.svgEl("b"), *p.el("b").computedStyle()).has_value());   // zero width disables rendering
  std::optional<gfx::Path> e = shapePath(p.svgEl("e"), *p.el("e").computedStyle());
  ASSERT_TRUE(e.has_value());   // ry auto takes rx
  EXPECT_NEAR(e->bounds().height, 10, 0.01);
  EXPECT_FALSE(shapePath(p.svgEl("z"), *p.el("z").computedStyle()).has_value());
  std::optional<gfx::Path> pl = shapePath(p.svgEl("pl"), *p.el("pl").computedStyle());
  ASSERT_TRUE(pl.has_value());   // the odd trailing number is dropped
  EXPECT_NEAR(pl->bounds().width, 10, 0.01);
}

// --- SVG as an image ---------------------------------------------------------------------------------------------------

TEST(SvgImage, IntrinsicSizeAndRenderingAtDeviceScale) {
  html::registerHTMLElements();
  registerSVGModule();
  std::string svg = "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='10' viewBox='0 0 2 1'>"
                    "<rect width='1' height='1' fill='red'/><rect x='1' width='1' height='1' fill='blue'/></svg>";
  RefPtr<SVGImage> image = SVGImage::create(asBytes(svg), url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(image != nullptr);
  EXPECT_EQ(*image->intrinsicSize().width, 20.f);
  EXPECT_EQ(*image->intrinsicSize().height, 10.f);
  EXPECT_NEAR(*image->intrinsicSize().aspectRatio, 2.f, 1e-6);
  // viewBox only: a ratio, no natural size.
  RefPtr<SVGImage> ratio = SVGImage::create(asBytes(std::string("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 4 1'/>")),
                                            url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(ratio != nullptr);
  EXPECT_FALSE(ratio->intrinsicSize().width.has_value());
  EXPECT_NEAR(*ratio->intrinsicSize().aspectRatio, 4.f, 1e-6);
  EXPECT_TRUE(SVGImage::create(asBytes(std::string("<svg xmlns='http://www.w3.org/2000/svg'><rect></svg>")),
                               url::URL::parse(std::string_view("about:blank"))) == nullptr);   // not well-formed
  // Drawn at 40x20 CSS px on a 2x canvas: rendered at 80x40 device px, the colour edge exactly at the middle.
  ::Canvas canvas(100, 50);
  gfx::ExtCanvas ext(canvas);
  ext.clear(gfx::Color::white());
  ext.setTransform(gfx::AffineTransform::scaling(2, 2));
  image->draw(ext, gfx::Rect(0, 0, 40, 20), gfx::Rect(0, 0, 20, 10), true, 0);
  RefPtr<gfx::Bitmap> px = ext.readPixels(gfx::IntRect(0, 0, 100, 50));
  EXPECT_PIXEL(px, 39, 20, kRed);
  EXPECT_PIXEL(px, 40, 20, kBlue);
  EXPECT_PIXEL(px, 81, 20, kWhite);
  double used = 0;
  RefPtr<gfx::Bitmap> raster = image->render({40, 20}, 2, &used);
  ASSERT_TRUE(raster != nullptr);
  EXPECT_EQ(raster->width(), 80);
  EXPECT_EQ(used, 2.0);
  // Without a viewBox, a root with a width and height gets a synthesized viewBox with preserveAspectRatio none (Blink's
  // SVGSVGElement::CurrentViewBoxRect for SVGImage): the content scales to the container, non-uniformly when the
  // ratio differs.
  RefPtr<SVGImage> fixed = SVGImage::create(asBytes(std::string("<svg xmlns='http://www.w3.org/2000/svg' width='10' height='10'>"
                                                                "<rect width='10' height='10' fill='blue'/></svg>")),
                                            url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(fixed != nullptr);
  RefPtr<gfx::Bitmap> big = fixed->render({40, 40}, 1);
  ASSERT_TRUE(big != nullptr);
  EXPECT_PIXEL(big, 5, 5, kBlue);
  EXPECT_PIXEL(big, 35, 35, kBlue);
}

// Chrome 157 (tests/probes/svg-layout-paint/image-no-viewbox.html, DPR 1 and 2): a 40x20 image with no viewBox, left half
// red, right half blue. <img width=80> and background-size:80px 40px draw it at 80x40; an 80x80 box (object-fit fill or
// background-size 80px 80px) stretches it, red on the left half over the full height.
TEST(SvgImage, NoViewBoxScalesToItsBox) {
  registerSVGModule();
  RefPtr<SVGImage> image = SVGImage::create(asBytes(std::string("<svg xmlns='http://www.w3.org/2000/svg' width='40' height='20'>"
                                                                "<rect width='20' height='20' fill='red'/>"
                                                                "<rect x='20' width='20' height='20' fill='blue'/></svg>")),
                                            url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(image != nullptr);
  EXPECT_NEAR(*image->intrinsicSize().aspectRatio, 2.f, 1e-6);
  for (int dpr = 1; dpr <= 2; ++dpr) {
    for (int boxHeight : {40, 80}) {
      ::Canvas canvas(100 * dpr, 100 * dpr);
      gfx::ExtCanvas ext(canvas);
      ext.clear(gfx::Color::white());
      ext.setTransform(gfx::AffineTransform::scaling(dpr, dpr));
      image->draw(ext, gfx::Rect(0, 0, 80, static_cast<float>(boxHeight)), gfx::Rect(0, 0, 40, 20), true, 0);
      RefPtr<gfx::Bitmap> px = ext.readPixels(gfx::IntRect(0, 0, 100 * dpr, 100 * dpr));
      EXPECT_PIXEL(px, 38 * dpr, (boxHeight - 2) * dpr, kRed) << " dpr " << dpr << " box height " << boxHeight;
      EXPECT_PIXEL(px, 42 * dpr, (boxHeight - 2) * dpr, kBlue) << " dpr " << dpr << " box height " << boxHeight;
      EXPECT_PIXEL(px, 78 * dpr, 2 * dpr, kBlue) << " dpr " << dpr << " box height " << boxHeight;
      EXPECT_PIXEL(px, 82 * dpr, 2 * dpr, kWhite) << " dpr " << dpr << " box height " << boxHeight;
      EXPECT_PIXEL(px, 10 * dpr, (boxHeight + 2) * dpr, kWhite) << " dpr " << dpr << " box height " << boxHeight;
    }
  }
  // A percentage height takes its share of the container: width 40, height 50% in a 80x40 container is a viewBox of
  // 0 0 40 20 again.
  RefPtr<SVGImage> half = SVGImage::create(asBytes(std::string("<svg xmlns='http://www.w3.org/2000/svg' width='40' height='50%'>"
                                                               "<rect width='40' height='20' fill='blue'/></svg>")),
                                           url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(half != nullptr);
  RefPtr<gfx::Bitmap> full = half->render({80, 40}, 1);
  ASSERT_TRUE(full != nullptr);
  EXPECT_PIXEL(full, 78, 38, kBlue);
  // Chrome sizes <svg width='2em' height='1em' style='font-size:20px'> (no viewBox) 40x20: the lengths resolve against the
  // root's computed font-size, and the synthesized viewBox follows (the content scales with the container).
  RefPtr<SVGImage> em = SVGImage::create(asBytes(std::string("<svg xmlns='http://www.w3.org/2000/svg' width='2em' height='1em' style='font-size:20px'>"
                                                                "<rect width='20' height='20' fill='red'/><rect x='20' width='20' height='20' fill='blue'/></svg>")),
                                            url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(em != nullptr);
  ASSERT_TRUE(em->intrinsicSize().width && em->intrinsicSize().height);
  EXPECT_NEAR(*em->intrinsicSize().width, 40.f, 1e-3);
  EXPECT_NEAR(*em->intrinsicSize().height, 20.f, 1e-3);
  EXPECT_NEAR(*em->intrinsicSize().aspectRatio, 2.f, 1e-6);
  ::Canvas emCanvas(100, 50);
  gfx::ExtCanvas emExt(emCanvas);
  emExt.clear(gfx::Color::white());
  em->draw(emExt, gfx::Rect(0, 0, 80, 40), gfx::Rect(0, 0, 40, 20), true, 0);
  RefPtr<gfx::Bitmap> emPx = emExt.readPixels(gfx::IntRect(0, 0, 100, 50));
  EXPECT_PIXEL(emPx, 38, 38, kRed);
  EXPECT_PIXEL(emPx, 42, 38, kBlue);
  EXPECT_PIXEL(emPx, 78, 2, kBlue);
}

TEST(SvgImage, HostileImagesStayBounded) {
  registerSVGModule();
  RefPtr<SVGImage> image = SVGImage::create(asBytes(std::string("<svg xmlns='http://www.w3.org/2000/svg' width='1e30' height='5'/>")),
                                            url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(image != nullptr);
  EXPECT_TRUE(image->render({1e9, 1e9}, 4) == nullptr);
  RefPtr<gfx::Bitmap> capped = image->render({8000, 8000}, 2);   // scaled down to the raster budget
  ASSERT_TRUE(capped != nullptr);
  EXPECT_LE(static_cast<double>(capped->width()) * capped->height(), SVGImage::kMaxRasterPixels + 8192);
}

// --- robustness ----------------------------------------------------------------------------------------------------------

TEST(SvgRobustness, HostileDocumentsPaintAndHitWithoutCrashing) {
  std::string deep;
  for (int i = 0; i < 400; ++i) deep += "<g transform='scale(1.01)'>";
  deep += "<rect width=1 height='1'/>";
  for (int i = 0; i < 400; ++i) deep += "</g>";
  std::string dashes = "<line x2=100 stroke=black stroke-dasharray='";
  for (int i = 0; i < 3000; ++i) dashes += "0.001 ";
  dashes += "'/>";
  Page p("<svg width=200 height=100><defs><mask id=m mask='url(#m)'><rect width=10 height=10 fill=white mask='url(#m)'/></mask>"
         "<clipPath id=c clip-path='url(#c)'><rect width=5 height='5'/></clipPath>"
         "<marker id=mk><path d='M0 0 L1 1' marker-start='url(#mk)'/></marker>"
         "<linearGradient id=g1 href='#g2'/><linearGradient id=g2 href='#g1'/>"
         "<pattern id=pp width=1e9 height=1e9 patternUnits=userSpaceOnUse><rect width=1 height='1'/></pattern></defs>" +
         deep + dashes +
         "<rect width=10 height=10 mask='url(#m)' clip-path='url(#c)' fill='url(#g1)'/>"
         "<path d='M0 0 L1e30 1e30 L-1e30 5 Z' stroke=red marker-mid='url(#mk)'/>"
         "<rect width=1e-30 height=1e30 transform='scale(0)'/><rect width=50 height=50 fill='url(#pp)'/>"
         "<svg viewBox='0 0 0 10' width=10 height=10><rect width=10 height='10'/></svg>"
         "<use href='#nothing'/><image href='data:image/png;base64,AAAA' width=10 height='10'/>"
         "<rect width='NaN' height='Infinity'/><circle r='1e400'/></svg>");
  RefPtr<gfx::Bitmap> px = p.paint();
  ASSERT_TRUE(px != nullptr);
  (void)p.hit(5, 5);
  (void)p.hitList(50, 50);
  for (dom::Element* e = dom::ElementTraversal::firstWithin(*p.doc); e; e = dom::ElementTraversal::next(*e)) {
    if (!e->isSVGElement()) continue;
    (void)boundingBoxOf(static_cast<SVGElement&>(*e), {true, true, true, true});
    (void)userToOutermostContent(static_cast<SVGElement&>(*e));
  }
}

TEST(SvgRobustness, PaintServerImageWithoutUsableTransform) {
  SVGGradientServer g;
  g.gradient.stops = {{0, kRed}, {1, kBlue}};
  g.gradient.end = gfx::Point(10, 0);
  gfx::Path path;
  path.addRect(gfx::Rect(0, 0, 10, 10));
  RefPtr<SVGPaintServerImage> image = SVGPaintServerImage::create(g, path, gfx::FillRule::NonZero, std::nullopt, gfx::AffineTransform());
  EXPECT_FALSE(image->devicePaint(gfx::AffineTransform(0, 0, 0, 0, 0, 0)).has_value());
  EXPECT_TRUE(image->devicePaint(gfx::AffineTransform()).has_value());
}

TEST(SvgPaint, CssBoxesUseSvgClipPathsAndMasks) {
  // CSS Masking 1 §5.1 / §7: url(#id) from an HTML box; user space at the border box, objectBoundingBox on it.
  Page p("<svg width='0' height='0' style='position:absolute'><clipPath id=c clipPathUnits='objectBoundingBox'>"
         "<rect width='0.5' height='1'/></clipPath><mask id=m><rect x='10' y='0' width='20' height='40' fill='white'/></mask></svg>"
         "<div style='width:80px;height:40px;background:rgb(0,0,255);clip-path:url(#c)'></div>"
         "<div style='width:80px;height:40px;background:rgb(0,128,0);mask:url(#m)'></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 20, 20, kBlue);
  EXPECT_PIXEL(px, 60, 20, kWhite);
  EXPECT_PIXEL(px, 20, 60, kGreen);
  EXPECT_PIXEL(px, 5, 60, kWhite);
  EXPECT_PIXEL(px, 50, 60, kWhite);
}

TEST(SvgPaint, HiddenResourcesAreInvalidReferences) {
  // Blink treats a resource without a layout object (inside display:none) as an invalid reference. The same markup is
  // tests/probes/svg-layout-paint/hidden-resources.html; the expectations are Chrome 157's pixels at DPR 1 and 2.
  const std::string body =
      "<svg style='display:none' width='0' height='0'>"
      "<clipPath id=cp clipPathUnits=objectBoundingBox><rect width='0.5' height='1'/></clipPath>"
      "<mask id=mk><rect x='10' width='20' height='40' fill='white'/></mask>"
      "<linearGradient id=g><stop offset='0' stop-color='rgb(255,0,0)'/><stop offset='1' stop-color='rgb(0,0,255)'/></linearGradient>"
      "<symbol id=plain viewBox='0 0 80 40'><rect width='80' height='40' fill='url(#g)'/></symbol>"
      "<symbol id=own viewBox='0 0 80 40'><clipPath id=owncp><rect width='40' height='40'/></clipPath>"
      "<rect width='80' height='40' fill='rgb(0,128,0)' clip-path='url(#owncp)'/></symbol>"
      "<marker id=mh markerUnits=userSpaceOnUse markerWidth=20 markerHeight=20 refX=10 refY=10><rect width=20 height=20 fill='rgb(0,128,0)'/></marker></svg>"
      // Blink's rule is narrower than any display:none ancestor: a display:none g is transparent, a marker with display:none of
      // its own stays valid, display:none on defs or on the gradient itself is invalid.
      "<svg width='0' height='0' style='position:absolute'>"
      "<g display=none><linearGradient id=gA><stop offset='0' stop-color='rgb(255,0,0)'/><stop offset='1' stop-color='rgb(0,0,255)'/></linearGradient></g>"
      "<g style='display:none'><g><clipPath id=cpg><rect width='40' height='40'/></clipPath></g></g>"
      "<marker id=mdn style='display:none' markerUnits=userSpaceOnUse markerWidth=20 markerHeight=20 refX=10 refY=10><rect width=20 height=20 fill='rgb(0,128,0)'/></marker>"
      "<defs style='display:none'><linearGradient id=gd><stop offset='0' stop-color='rgb(255,0,0)'/><stop offset='1' stop-color='rgb(0,0,255)'/></linearGradient></defs>"
      "<linearGradient id=gn style='display:none'><stop offset='0' stop-color='rgb(255,0,0)'/><stop offset='1' stop-color='rgb(0,0,255)'/></linearGradient></svg>"
      "<svg width='0' height='0' style='position:absolute'><symbol id=own2 viewBox='0 0 80 40'><clipPath id=owncp2><rect width='40' height='40'/></clipPath>"
      "<rect width='80' height='40' fill='rgb(0,128,0)' clip-path='url(#owncp2)'/></symbol></svg>"
      "<div class=c style='left:0;top:0;background:rgb(0,0,255);clip-path:url(#cp)'></div>"
      "<svg class=c style='left:100px;top:0'><rect width='80' height='40' fill='rgb(0,128,0)' clip-path='url(#cp)'/></svg>"
      "<svg class=c style='left:0;top:40px'><rect width='80' height='40' fill='rgb(0,128,0)' mask='url(#mk)'/></svg>"
      "<svg class=c style='left:100px;top:40px'><rect width='80' height='40' fill='url(#g) rgb(255,165,0)'/></svg>"
      "<svg class=c style='left:0;top:80px'><rect width='80' height='40' fill='url(#g)'/></svg>"
      "<svg class=c style='left:100px;top:80px'><use id=u1 href='#plain'/></svg>"
      "<div class=c style='left:0;top:120px;background:rgb(0,128,0);mask:url(#mk)'></div>"
      "<svg class=c style='left:100px;top:120px'><use href='#own'/></svg>"
      "<svg class=c style='left:0;top:160px'><use href='#own2'/></svg>"
      "<svg class=c style='left:0;top:200px'><rect width='80' height='40' fill='url(#gA) rgb(255,165,0)'/></svg>"
      "<svg class=c style='left:100px;top:200px'><rect width='80' height='40' fill='rgb(0,128,0)' clip-path='url(#cpg)'/></svg>"
      "<svg class=c style='left:0;top:240px'><polyline points='10,20 70,20' fill=none marker-end='url(#mdn)'/></svg>"
      "<svg class=c style='left:100px;top:240px'><polyline points='10,20 70,20' fill=none marker-end='url(#mh)'/></svg>"
      "<svg class=c style='left:0;top:280px'><rect width='80' height='40' fill='url(#gd) rgb(255,165,0)'/></svg>"
      "<svg class=c style='left:100px;top:280px'><rect width='80' height='40' fill='url(#gn) rgb(255,165,0)'/></svg>";
  Page p(body, ".c{position:absolute;width:80px;height:40px}svg.c{display:block}", 200, 320);
  const gfx::Color orange = gfx::Color::fromRGBA8(255, 165, 0);
  for (int dpr = 1; dpr <= 2; ++dpr) {
    RefPtr<gfx::Bitmap> px = p.paint(static_cast<float>(dpr));
    for (int dx : {5, 20, 60, 75}) {
      const int x = dx * dpr;
      EXPECT_PIXEL(px, x, 20 * dpr, kBlue) << "(a) div clipped by a hidden clipPath is unclipped, dpr " << dpr;
      EXPECT_PIXEL(px, 100 * dpr + x, 20 * dpr, kGreen) << "(b) rect with a hidden clipPath is unclipped, dpr " << dpr;
      EXPECT_PIXEL(px, x, 60 * dpr, kGreen) << "(b) rect with a hidden mask is unmasked, dpr " << dpr;
      EXPECT_PIXEL(px, 100 * dpr + x, 60 * dpr, orange) << "(c) fill falls back to the colour, dpr " << dpr;
      EXPECT_PIXEL(px, x, 100 * dpr, kWhite) << "(c) fill without a fallback paints nothing, dpr " << dpr;
      EXPECT_PIXEL(px, 100 * dpr + x, 100 * dpr, kWhite) << "(d) hidden sprite gradient paints nothing, dpr " << dpr;
      EXPECT_PIXEL(px, x, 140 * dpr, kWhite) << "a CSS mask into a hidden svg hides the box, dpr " << dpr;
      EXPECT_PIXEL(px, 100 * dpr + x, 140 * dpr, kGreen) << "a clipPath of a hidden symbol is hidden too, dpr " << dpr;
    }
    // Blink's narrower rule (Chrome 157 probe): a display:none g is transparent.
    EXPECT_PIXEL(px, 2 * dpr, 220 * dpr, kRed, 20) << "gradient in a display:none g is valid, dpr " << dpr;
    EXPECT_PIXEL(px, 78 * dpr, 220 * dpr, kBlue, 20) << "gradient in a display:none g is valid, dpr " << dpr;
    EXPECT_PIXEL(px, 120 * dpr, 220 * dpr, kGreen) << "clipPath in a display:none g clips, dpr " << dpr;
    EXPECT_PIXEL(px, 160 * dpr, 220 * dpr, kWhite) << "clipPath in a display:none g clips, dpr " << dpr;
    EXPECT_PIXEL(px, 170 * dpr, 260 * dpr, kWhite) << "marker inside a display:none svg draws nothing, dpr " << dpr;
    EXPECT_PIXEL(px, 70 * dpr, 260 * dpr, kGreen) << "marker with its own display:none draws, dpr " << dpr;
    for (int dx : {5, 75}) {
      EXPECT_PIXEL(px, dx * dpr, 300 * dpr, orange) << "gradient in a display:none defs is invalid, dpr " << dpr;
      EXPECT_PIXEL(px, (100 + dx) * dpr, 300 * dpr, orange) << "gradient with its own display:none is invalid, dpr " << dpr;
    }
    // A clipPath inside a symbol of a visible sprite still clips through use.
    EXPECT_PIXEL(px, 20 * dpr, 180 * dpr, kGreen);
    EXPECT_PIXEL(px, 60 * dpr, 180 * dpr, kWhite);
  }
  // The cheap rendered-resource check: hidden targets are invalid, visible ones valid, the use href is not restricted.
  EXPECT_TRUE(!isRenderedResource(p.el("cp")));
  EXPECT_TRUE(isRenderedResource(p.el("owncp2")));
  EXPECT_TRUE(hrefTarget(p.el("u1")) != nullptr);
}

// --- nested resources stay linear (Blink caches each resource's content record) ------------------------------------------

namespace {
// Paints the outermost svg `id` straight through an SVGPainter, which reports what the paint used.
struct DirectPaint {
  size_t work = 0, instances = 0;
  double ms = 0;
};
DirectPaint paintDirect(Page& p, const char* id) {
  paint::DisplayListBuilder builder;
  SVGPainter painter(SVGPaintTarget{&builder});
  const auto start = std::chrono::steady_clock::now();
  painter.paintChildren(p.el(id), SVGPaintState{});
  RefPtr<const paint::DisplayList> list = builder.finish();
  DirectPaint out;
  out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  out.work = painter.work();
  out.instances = painter.resourceInstances();
  return out;
}
std::string fourRects(const std::string& attribute, const std::string& url, int size) {
  std::string out;
  for (int i = 0; i < 4; ++i)
    out += "<rect x='" + std::to_string(i * size) + "' width='" + std::to_string(size) + "' height='" + std::to_string(size) + "' " + (attribute == "fill" ? "" : "fill='white' ") +
           attribute + "='url(#" + url + ")'/>";
  return out;
}
}  // namespace

TEST(SvgRobustness, NestedMasksPatternsAndMarkersStayBounded) {
  // The verifier's cases: masks nested 9 deep with 4 masked rects per level (4^9 recordings without a bound), patterns
  // nested 10 deep in object-bounding-box units (no two tiles alike), markers nested 9 deep at 3 vertices per level.
  std::string masks = "<mask id=m0><rect width=400 height=400 fill='white'/></mask>";
  for (int k = 1; k <= 9; ++k) masks += "<mask id=m" + std::to_string(k) + " maskUnits=userSpaceOnUse x=-1000 y=-1000 width=4000 height=4000>" +
                                        fourRects("mask", "m" + std::to_string(k - 1), 10) + "</mask>";
  std::string patterns = "<pattern id=p0 width=0.5 height=0.5><rect width=2 height=2 fill='red'/></pattern>";
  for (int k = 1; k <= 10; ++k) patterns += "<pattern id=p" + std::to_string(k) + " width=0.5 height=0.5>" +
                                            fourRects("fill", "p" + std::to_string(k - 1), 5) + "</pattern>";
  std::string markers = "<marker id=k0 markerWidth=4 markerHeight=4><rect width=2 height=2 fill='blue'/></marker>";
  for (int k = 1; k <= 9; ++k) {
    const std::string inner = "url(#k" + std::to_string(k - 1) + ")";
    markers += "<marker id=k" + std::to_string(k) + " markerWidth=40 markerHeight=40 markerUnits=userSpaceOnUse><path d='M1 1 L5 5 L9 1' fill=none "
               "stroke=black marker-start='" + inner + "' marker-mid='" + inner + "' marker-end='" + inner + "'/></marker>";
  }
  Page p("<svg id=a width=200 height=100><defs>" + masks + "</defs><rect width=100 height=100 fill=blue mask='url(#m9)'/></svg>"
         "<svg id=b width=200 height=100><defs>" + patterns + "</defs><rect width=200 height=100 fill='url(#p10)'/></svg>"
         "<svg id=c width=200 height=100><defs>" + markers + "</defs><path d='M10 10 L50 50 L90 10' fill=none stroke=black marker-start='url(#k9)' "
         "marker-mid='url(#k9)' marker-end='url(#k9)'/></svg>", "", 200, 300);
  DirectPaint m = paintDirect(p, "a"), pt = paintDirect(p, "b"), mk = paintDirect(p, "c");
  std::cout << "masks: " << m.work << " work, " << m.instances << " recordings, " << m.ms << " ms; patterns: " << pt.work << ", "
            << pt.instances << ", " << pt.ms << " ms; markers: " << mk.work << ", " << mk.instances << ", " << mk.ms << " ms\n";
  EXPECT_LE(m.instances, SVGPainter::kMaxResourceInstances);
  EXPECT_LE(pt.instances, SVGPainter::kMaxResourceInstances);
  // Markers: one recording per (marker, content transform, marked shape): ten markers, ten recordings.
  EXPECT_EQ(mk.instances, 10u);
  EXPECT_LE(m.work, SVGPainter::kMaxElements + 1);
  // Through the whole pipeline, rasterized (run under memcap: no runaway memory).
  RefPtr<gfx::Bitmap> px = p.paint();
  ASSERT_TRUE(px != nullptr);
  int blue = 0;   // the innermost markers paint
  for (int y = 200; y < 300; ++y)
    for (int x = 0; x < 200; ++x) blue += near(px->pixel(x, y), kBlue, 40);
  EXPECT_GT(blue, 4);
}

// The verifier's slow case: masks fanning out 3 ways, nested 13 deep, each layer the size of the svg. Without an area
// budget the 10000 mask recordings rasterize as 10000 full-size layers (150 s at DPR 2); the layer area is bounded.
TEST(SvgRobustness, MaskFanOutRastersInBoundedTime) {
  std::string masks = "<mask id=m0 maskUnits=userSpaceOnUse x=0 y=0 width=400 height=300><rect width=400 height=300 fill='white'/></mask>";
  for (int k = 1; k <= 13; ++k) {
    masks += "<mask id=m" + std::to_string(k) + " maskUnits=userSpaceOnUse x=0 y=0 width=400 height=300>";
    for (int i = 0; i < 3; ++i) masks += "<rect width=400 height=300 fill='white' mask='url(#m" + std::to_string(k - 1) + ")'/>";
    masks += "</mask>";
  }
  Page p("<svg id=a width=400 height=300><defs>" + masks + "</defs><rect width=400 height=300 fill=blue mask='url(#m13)'/></svg>", "",
         400, 300);
  const auto start = std::chrono::steady_clock::now();
  RefPtr<gfx::Bitmap> px = p.paint(2);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::cout << "3-way mask fan-out, 13 deep, DPR 2: " << ms << " ms\n";
  ASSERT_TRUE(px != nullptr);
  EXPECT_LT(ms, 15000);   // about 3 s in a Release build
}

TEST(SvgRobustness, FlatMasksAreNotBudgeted) {
  // 100 masked rects, each with its own svg-sized userSpaceOnUse mask (Figma exports, lottie track mattes): Chrome
  // draws them all, and so must we, since flat masks do not fan out.
  std::string defs, rects;
  for (int i = 0; i < 100; ++i) {
    const std::string n = std::to_string(i);
    defs += "<mask id=m" + n + " maskUnits=userSpaceOnUse x=0 y=0 width=1200 height=800><rect width=1200 height=800 fill='white'/></mask>";
    rects += "<rect x=" + std::to_string(i % 10 * 120) + " y=" + std::to_string(i / 10 * 80) +
             " width=100 height=60 fill='rgb(0,0,255)' mask='url(#m" + n + ")'/>";
  }
  Page p("<svg width=1200 height=800><defs>" + defs + "</defs>" + rects + "</svg>", "", 1200, 800);
  RefPtr<gfx::Bitmap> px = p.paint(2);
  ASSERT_TRUE(px != nullptr);
  for (int i = 0; i < 100; ++i) {
    EXPECT_PIXEL(px, (i % 10 * 120 + 50) * 2, (i / 10 * 80 + 30) * 2, kBlue) << " rect " << i;
    EXPECT_PIXEL(px, (i % 10 * 120 + 110) * 2, (i / 10 * 80 + 30) * 2, kWhite) << " rect " << i;
  }
}

TEST(SvgRobustness, PatternTilesAndMarkerRecordsAreShared) {
  // One hatch pattern on many bars renders one tile; a marker on a long polyline is recorded once.
  std::string bars;
  for (int i = 0; i < 200; ++i) bars += "<rect x='" + std::to_string(i) + "' width=1 height=50 fill='url(#h)'/>";
  std::string points;
  for (int i = 0; i < 20000; ++i) points += std::to_string(i % 200) + "," + std::to_string(60 + (i % 7)) + " ";
  Page p("<svg id=a width=200 height=100><defs><pattern id=h width=4 height=4 patternUnits=userSpaceOnUse>"
         "<rect width=2 height=4 fill='rgb(0,0,255)'/></pattern></defs>" + bars + "</svg>"
         "<svg id=b width=200 height=100><defs><marker id=dot markerWidth=2 markerHeight=2><rect width=1 height=1 fill='red'/></marker></defs>"
         "<polyline fill=none stroke=black stroke-width=0.1 marker-mid='url(#dot)' points='" + points + "'/></svg>", "", 200, 200);
  DirectPaint a = paintDirect(p, "a"), b = paintDirect(p, "b");
  std::cout << "pattern bars: " << a.instances << " recordings, " << a.ms << " ms; 20000 markers: " << b.instances << " recordings, " << b.work
            << " work, " << b.ms << " ms\n";
  EXPECT_EQ(a.instances, 1u);
  EXPECT_EQ(b.instances, 1u);
  EXPECT_LT(b.work, 2 * 20000u + 100);   // each placement: the record's rect and the record itself
  const auto start = std::chrono::steady_clock::now();
  RefPtr<gfx::Bitmap> px = p.paint();
  std::cout << "paint + raster: " << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() << " ms\n";
  EXPECT_PIXEL(px, 0, 20, kBlue);
  EXPECT_PIXEL(px, 2, 20, kWhite);
  EXPECT_PIXEL(px, 100, 20, kBlue);
}

// --- foreignObject (SVG 2 §12.4) -----------------------------------------------------------------------------------------

TEST(SvgForeignObject, CssContentIsLaidOutPaintedAndHit) {
  Page p("<svg id=s width=200 height=100><foreignObject id=fo x=20 y=10 width=100 height=50>"
         "<div id=d style='background:rgb(0,0,255);width:60px;height:30px'>Hi</div>"
         "<div id=wide style='background:rgb(0,128,0);width:300px;height:10px'></div></foreignObject></svg>"
         "<svg id=t width=200 height=100 viewBox='0 0 100 50'><foreignObject x=10 y=5 width=50 height=20>"
         "<div id=e style='background:rgb(255,0,0);width:30px;height:15px'></div></foreignObject></svg>",
         "", 200, 200);
  // The CSS boxes exist, in the layout JSON's mapping: at the viewport origin, in user units.
  expectRect(p.box("d"), 20, 10, 60, 30);
  expectRect(p.box("fo"), 20, 10, 100, 50);
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 70, 35, kBlue);
  EXPECT_PIXEL(px, 85, 20, kWhite);
  EXPECT_PIXEL(px, 100, 45, kGreen);
  EXPECT_PIXEL(px, 130, 45, kWhite);   // overflow: hidden clips at the viewport
  // Under the viewBox scale (2): the div paints at (20, 110) and is 60 x 30.
  EXPECT_PIXEL(px, 22, 112, kRed);
  EXPECT_PIXEL(px, 78, 138, kRed);
  EXPECT_PIXEL(px, 82, 112, kWhite);
  // Hit testing reaches the CSS content; the rest of the viewport is the foreignObject.
  EXPECT_EQ(p.hit(30, 20), &p.el("d"));
  EXPECT_EQ(p.hit(100, 30), &p.el("fo"));
  EXPECT_EQ(p.hit(30, 130), &p.el("e"));
  // Content added later gets its boxes.
  ExceptionState es;
  RefPtr<dom::Element> late = p.doc->createElement(AtomicString("p"), es);
  late->setAttribute(dom::QualifiedName::attribute(AtomicString("id")), AtomicString("late"));
  late->setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("margin:0;height:5px;background:rgb(0,0,255)"));
  p.el("fo").appendChild(late, es);
  p.update();
  expectRect(p.box("late"), 20, 10 + 30 + 10, 100, 5);
}

TEST(SvgForeignObject, ElementStyleEffectsStayWithTheSvgPainter) {
  // The box style drops transform, opacity and overflow clipping (the SVG painter applies them), so CSS layers do not
  // paint the content a second time at the untransformed place.
  Page p("<svg width=200 height=100><foreignObject id=fo x=0 y=0 width=40 height=40 transform='translate(100 0)' opacity='0.999'>"
         "<div style='background:rgb(0,0,255);width:40px;height:40px'></div></foreignObject></svg>");
  auto* box = dynamic_cast<LayoutSVGForeignObject*>(p.el("fo").layoutObject());
  ASSERT_TRUE(box != nullptr);
  EXPECT_TRUE(box->style().transform().empty());
  EXPECT_EQ(box->style().overflowX(), style::EOverflow::Visible);
  EXPECT_EQ(box->sourceStyle().get(), p.el("fo").computedStyle().get());
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 110, 10, kBlue);
  EXPECT_PIXEL(px, 10, 10, kWhite);
}

TEST(SvgGeometry, DetachedElementsHaveAnEmptyBBox) {
  // tests/probes/svg-layout-paint/bbox.chrome.json "detached": Blink answers 0 for an element without layout.
  Page p("<svg width=10 height=10></svg>");
  ExceptionState es;
  RefPtr<dom::Element> r = p.doc->createElementNS(AtomicString("http://www.w3.org/2000/svg"), AtomicString("rect"), es);
  r->setAttribute(dom::QualifiedName::attribute(AtomicString("width")), AtomicString("7"));
  std::optional<gfx::DoubleRect> box = svgLayoutBridge()->boundingBox(static_cast<SVGGraphicsElement&>(*r), {});
  ASSERT_TRUE(box.has_value());
  EXPECT_EQ(box->width, 0.0);
}

TEST(SvgGeometry, PathDataRendersUpToTheFirstError) {
  // SVG 2 §9.5.4 (Chrome: getBBox of 'M0 0 L10 0 L5 x' is 10 wide): the attribute does not map to the d property.
  Page p("<svg width=100 height=50><path id=p d='M0 10 L60 10 L60 40 L0 40 L5 x' fill='blue'/></svg>");
  expectRect(*boundingBoxOf(p.svgEl("p")), 0, 10, 60, 30);
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 30, 25, kBlue);
}
