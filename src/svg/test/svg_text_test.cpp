// svg-text tests: the SVG 2 §11.8.3 text layout algorithm (positions, dx/dy, rotate, textLength, text-anchor with bidi,
// baselines, textPath, vertical text, white space), the SVGTextContentElement queries against Chrome
// (tests/probes/svg-text/queries.chrome.json), painting through glyph runs and outlines, decorations, hit testing, the
// geometry provider's text quads, the layout cache, and hostile input (docs/design/svg.md §3, §4).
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

// Every number of tests/probes/svg-text/queries.chrome.json (Chrome 156 on the same page): getBBox, getNumberOfChars,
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
  for (const auto& [id, value] : chrome->asObject()) {
    if (id == "charAt") continue;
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
  const JsonValue& charAt = (*chrome)["charAt"];
  RefPtr<SVGPoint> p0 = p.text("plain").getStartPositionOfChar(1, *std::make_unique<ExceptionState>());
  check("charAt.0", p.text("plain").getCharNumAtPosition({p0->x() + 1, p0->y() - 5, 0, 1}), charAt[0].asNumber(), 0);
  check("charAt.1", p.text("plain").getCharNumAtPosition({0, 0, 0, 1}), charAt[1].asNumber(), 0);
  check("charAt.2", p.text("nested").getCharNumAtPosition({30, 232, 0, 1}), charAt[2].asNumber(), 0);
  std::cerr << "  queries: " << matched << " of " << compared << " within tolerance\n";
  EXPECT_GE(matched, compared * 95 / 100);
}

