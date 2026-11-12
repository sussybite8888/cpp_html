// Unit tests for the paint core (WORKPLAN.md paint-core): display list building and raster, property tree state
// materialization, opacity folding and culling, and document painting through the PaintLayer tree and property trees
// (effects along layout-tree ancestry, clips along the containing-block chain), effects, transforms, stacking and frames.
#include <cmath>
#include <functional>
#include <string>

#include "canvas.h"
#include "css/values/css_value.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "gfx/canvas_ext.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/layout_object.h"
#include "layout/layout_tree_builder.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/display_list.h"
#include "paint/foreign_paint.h"
#include "paint/paint_layer.h"
#include "paint/painter.h"
#include "paint/property_trees.h"
#include "paint/raster.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::paint;
using style::ComputedStyleBuilder;
using style::Length;

namespace {

const gfx::Color kRed(1, 0, 0), kGreen(0, 1, 0), kBlue(0, 0, 1);

RefPtr<gfx::Bitmap> raster(const DisplayList& list, int w, int h, float dsf = 1) {
  ::Canvas canvas(w, h);
  gfx::ExtCanvas ext(canvas);
  RasterOptions options;
  options.deviceScaleFactor = dsf;
  rasterize(list, ext, options);
  return ext.readPixels(gfx::IntRect(0, 0, w, h));
}

bool near(gfx::Color a, gfx::Color b, int tolerance = 3) {
  return std::abs(a.r8() - b.r8()) <= tolerance && std::abs(a.g8() - b.g8()) <= tolerance &&
         std::abs(a.b8() - b.b8()) <= tolerance && std::abs(a.a8() - b.a8()) <= tolerance;
}

#define EXPECT_PIXEL(bitmap, x, y, ...) \
  EXPECT_TRUE(near((bitmap)->pixel(x, y), __VA_ARGS__)) << "pixel (" << (x) << "," << (y) << ") = " << (bitmap)->pixel(x, y).serialize()

size_t countType(const DisplayList& list, DisplayItemType t) {
  size_t n = 0;
  for (const DisplayItem& i : list.items()) n += typeOf(i) == t;
  return n;
}

}  // namespace

TEST(PaintRaster, RedRectLandsWhereRecorded) {
  DisplayListBuilder b;
  b.fillRect(gfx::Rect(10, 5, 10, 10), gfx::Paint::solid(kRed));
  RefPtr<const DisplayList> list = b.finish();
  ASSERT_EQ(list->items().size(), 1u);
  EXPECT_EQ(list->bounds(), gfx::Rect(10, 5, 10, 10));
  RefPtr<gfx::Bitmap> px = raster(*list, 40, 30);
  EXPECT_PIXEL(px, 15, 10, kRed);
  EXPECT_PIXEL(px, 10, 5, kRed);
  EXPECT_PIXEL(px, 19, 14, kRed);
  EXPECT_PIXEL(px, 5, 5, gfx::Color::white());    // base background
  EXPECT_PIXEL(px, 20, 15, gfx::Color::white());
  // The device scale factor is the base transform.
  RefPtr<gfx::Bitmap> hi = raster(*list, 80, 60, 2);
  EXPECT_PIXEL(hi, 21, 11, kRed);
  EXPECT_PIXEL(hi, 39, 29, kRed);
  EXPECT_PIXEL(hi, 41, 31, gfx::Color::white());
}

TEST(PaintRaster, OpacityLayerAndFolding) {
  DisplayListBuilder b;
  LayerParams half;
  half.opacity = 0.5f;
  b.beginLayer(half);   // two items: a real layer
  b.fillRect(gfx::Rect(0, 0, 10, 10), gfx::Paint::solid(kRed));
  b.fillRect(gfx::Rect(5, 0, 10, 10), gfx::Paint::solid(kBlue));
  b.endLayer();
  b.beginLayer(half);   // one item: folded into its alpha
  b.fillRect(gfx::Rect(20, 0, 10, 10), gfx::Paint::solid(kGreen));
  b.endLayer();
  b.beginLayer(half);   // nothing inside: dropped
  b.endLayer();
  RefPtr<const DisplayList> list = b.finish();
  EXPECT_EQ(countType(*list, DisplayItemType::BeginLayer), 1u);
  EXPECT_EQ(countType(*list, DisplayItemType::EndLayer), 1u);
  const auto& begin = std::get<BeginLayerItem>(list->items()[0]);
  EXPECT_EQ(begin.params.bounds, gfx::Rect(-1, -1, 17, 12));   // item union, inflated for anti-aliasing
  RefPtr<gfx::Bitmap> px = raster(*list, 40, 12);
  EXPECT_PIXEL(px, 2, 5, gfx::Color::fromRGBA8(255, 128, 128), 4);
  EXPECT_PIXEL(px, 8, 5, gfx::Color::fromRGBA8(128, 128, 255), 4);   // group opacity: blue over red inside the group
  EXPECT_PIXEL(px, 25, 5, gfx::Color::fromRGBA8(128, 255, 128), 4);
}

TEST(PaintDisplayList, CullsOutsideTheCullRect) {
  DisplayListBuilder b(nullptr, gfx::Rect(0, 0, 100, 100));
  b.fillRect(gfx::Rect(10, 10, 5, 5), gfx::Paint::solid(kRed));
  b.fillRect(gfx::Rect(200, 10, 5, 5), gfx::Paint::solid(kRed));
  RefPtr<const DisplayList> list = b.finish();
  EXPECT_EQ(list->items().size(), 1u);
  EXPECT_GT(list->byteSize(), 0u);
}

TEST(PaintDisplayList, MaterializesPropertyTreeState) {
  PropertyTrees trees;
  TransformNode t;
  t.matrix = gfx::Transform::translation(20, 10);
  uint32_t tid = trees.addTransform(t);
  uint32_t cid = trees.addClip(ClipNode{0, tid, gfx::RoundedRect{gfx::Rect(0, 0, 5, 5), {}, {}, {}, {}}, std::nullopt});
  EXPECT_EQ(trees.transformToAncestor(tid, 0).mapRect(gfx::Rect(0, 0, 1, 1)), gfx::Rect(20, 10, 1, 1));
  EXPECT_EQ(trees.clipRectInTransformSpace(cid, tid), gfx::Rect(0, 0, 5, 5));
  DisplayListBuilder b(&trees);
  b.setState(PropertyTreeState{tid, cid, 0});
  b.fillRect(gfx::Rect(0, 0, 10, 10), gfx::Paint::solid(kRed));
  b.setState(PropertyTreeState{});
  b.fillRect(gfx::Rect(0, 0, 2, 2), gfx::Paint::solid(kBlue));
  RefPtr<const DisplayList> list = b.finish();
  // Save, ClipRect (document space), Transform, FillRect, Restore, FillRect.
  ASSERT_EQ(list->items().size(), 6u);
  EXPECT_EQ(typeOf(list->items()[0]), DisplayItemType::Save);
  EXPECT_EQ(std::get<ClipRectItem>(list->items()[1]).rect, gfx::Rect(20, 10, 5, 5));
  EXPECT_EQ(typeOf(list->items()[2]), DisplayItemType::Transform);
  EXPECT_EQ(typeOf(list->items()[4]), DisplayItemType::Restore);
  EXPECT_EQ(list->states()[3], (PropertyTreeState{tid, cid, 0}));
  RefPtr<gfx::Bitmap> px = raster(*list, 40, 30);
  EXPECT_PIXEL(px, 22, 12, kRed);
  EXPECT_PIXEL(px, 27, 17, gfx::Color::white());   // clipped
  EXPECT_PIXEL(px, 1, 1, kBlue);
}

TEST(PaintRaster, BorderEdgesWithDiagonalJoins) {
  DisplayListBuilder b;
  DrawBorderItem border;
  border.outer.rect = gfx::Rect(0, 0, 30, 30);
  border.inner.rect = gfx::Rect(5, 5, 20, 20);
  border.edges = {BorderEdge{kRed, css::Keyword::Solid, 5}, BorderEdge{kGreen, css::Keyword::Solid, 5},
                  BorderEdge{kBlue, css::Keyword::Solid, 5}, BorderEdge{kRed, css::Keyword::None, 5}};
  EXPECT_FALSE(border.edges[3].isPresent());
  b.drawBorder(border);
  RefPtr<gfx::Bitmap> px = raster(*b.finish(), 40, 40);
  EXPECT_PIXEL(px, 15, 2, kRed);
  EXPECT_PIXEL(px, 27, 15, kGreen);
  EXPECT_PIXEL(px, 15, 27, kBlue);
  EXPECT_PIXEL(px, 2, 15, gfx::Color::white());   // style none
  EXPECT_PIXEL(px, 15, 15, gfx::Color::white());  // inside the ring
}

TEST(PaintRaster, LayerParamsToDeviceSpace) {
  LayerParams p;
  p.opacity = 0.25f;
  p.blend = gfx::BlendMode::SourceOver;
  p.bounds = gfx::Rect(1.5f, 2, 10, 10);
  gfx::FilterOp blur;
  blur.kind = gfx::FilterOp::Kind::Blur;
  blur.amount = 3;
  p.filters.push_back(blur);
  p.backdropFilters.push_back(blur);
  gfx::LayerOptions o = toLayerOptions(p, gfx::AffineTransform::scaling(2, 2));
  EXPECT_EQ(o.opacity, 0.25f);
  EXPECT_TRUE(o.blend == gfx::BlendMode::Normal);
  EXPECT_EQ(o.bounds, gfx::IntRect(3, 4, 20, 20));
  EXPECT_EQ(o.filters[0].amount, 6.0f);
  EXPECT_TRUE(o.backdropFilters[0].edge == gfx::EdgeMode::Mirror);
}

// --- document painting through the layer tree and property trees ---------------------------------------------------

namespace {

struct Doc {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  explicit Doc(const char16_t* markup) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(markup, url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<layout::LayoutView>(*doc, *engine);
    view->setViewportSize({gfx::LayoutUnit(100), gfx::LayoutUnit(100)});
    auto zero = [](ComputedStyleBuilder& b) {
      b.setMarginTop(Length::fixed(0));
      b.setMarginRight(Length::fixed(0));
      b.setMarginBottom(Length::fixed(0));
      b.setMarginLeft(Length::fixed(0));
    };
    restyle(*doc->documentElement(), zero);
    if (dom::Element* body = doc->body()) restyle(*body, zero);
  }
  ~Doc() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  void restyle(dom::Element& e, const std::function<void(ComputedStyleBuilder&)>& f) {
    ComputedStyleBuilder b(*e.computedStyle());
    f(b);
    e.setComputedStyle(b.build());
  }
  void restyle(const char* id, const std::function<void(ComputedStyleBuilder&)>& f) { restyle(el(id), f); }
  RefPtr<gfx::Bitmap> paint() {
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
    list = paintDocument(*view, PaintOptions{});
    return raster(*list, 100, 100);
  }
  RefPtr<const DisplayList> list;
};

void box(ComputedStyleBuilder& b, float w, float h, gfx::Color c) {
  b.setWidth(Length::fixed(w));
  b.setHeight(Length::fixed(h));
  b.setBackgroundColor(style::StyleColor::absolute(c));
}

void at(ComputedStyleBuilder& b, style::EPosition p, float left, float top) {
  b.setPosition(p);
  b.setLeft(Length::fixed(left));
  b.setTop(Length::fixed(top));
}

}  // namespace

TEST(PaintDocument, BackgroundsAndBorders) {
  Doc d(u"<!doctype html><html><body><div id=a></div><div id=b></div></body></html>");
  d.restyle("a", [](ComputedStyleBuilder& b) { box(b, 40, 20, kRed); });
  d.restyle("b", [](ComputedStyleBuilder& b) {
    box(b, 30, 30, kGreen);
    b.setBorderLeftWidth(4);
    b.setBorderLeftStyle(style::EBorderStyle::Solid);
    b.setBorderLeftColor(style::StyleColor::absolute(kBlue));
  });
  RefPtr<gfx::Bitmap> px = d.paint();
  EXPECT_PIXEL(px, 20, 10, kRed);
  EXPECT_PIXEL(px, 50, 10, gfx::Color::white());
  EXPECT_PIXEL(px, 2, 30, kBlue);     // b's left border
  EXPECT_PIXEL(px, 20, 30, kGreen);   // b's padding box (content-box width 30 + 4 border)
  EXPECT_PIXEL(px, 20, 60, gfx::Color::white());
}

TEST(PaintDocument, CanvasBackgroundFromBody) {
  Doc d(u"<!doctype html><html><body><div id=a></div></body></html>");
  d.restyle(*d.doc->body(), [](ComputedStyleBuilder& b) {
    b.setBackgroundColor(style::StyleColor::absolute(kBlue));
    b.setHeight(Length::fixed(10));
  });
  RefPtr<gfx::Bitmap> px = d.paint();
  EXPECT_PIXEL(px, 50, 90, kBlue);   // propagated to the whole canvas, not just the 10px body
}

TEST(PaintDocument, AbsposUnderNonContainingBlockOpacityIsInsideTheEffect) {
  Doc d(u"<!doctype html><html><body><div id=o><div id=abs></div></div></body></html>");
  d.restyle("o", [](ComputedStyleBuilder& b) {
    b.setOpacity(0.5f);
    b.setHeight(Length::fixed(10));
  });
  d.restyle("abs", [](ComputedStyleBuilder& b) {
    box(b, 20, 20, kRed);
    at(b, style::EPosition::Absolute, 50, 50);   // containing block: the initial containing block
  });
  RefPtr<gfx::Bitmap> px = d.paint();
  const layout::LayoutObject* abs = d.el("abs").layoutObject();
  ASSERT_TRUE(abs);
  EXPECT_TRUE(abs->containingBlock() == nullptr || abs->containingBlock()->isView() ||
              abs->containingBlock()->node() != &d.el("o"));
  PaintLayerTree layers;
  layers.update(*d.view);
  const PaintLayer* absLayer = layers.layerOwnedBy(*abs);
  ASSERT_TRUE(absLayer);
  EXPECT_EQ(absLayer->parent(), layers.layerOwnedBy(*d.el("o").layoutObject()));   // layout-tree order
  EXPECT_PIXEL(px, 60, 60, gfx::Color::fromRGBA8(255, 128, 128), 4);
  EXPECT_PIXEL(px, 75, 75, gfx::Color::white());
}

TEST(PaintDocument, AbsposEscapesNonContainingBlockOverflowClip) {
  Doc d(u"<!doctype html><html><body><div id=clip><div id=abs></div><div id=flow></div></div></body></html>");
  d.restyle("clip", [](ComputedStyleBuilder& b) {
    b.setHeight(Length::fixed(10));
    b.setOverflowX(style::EOverflow::Hidden);
    b.setOverflowY(style::EOverflow::Hidden);
  });
  d.restyle("abs", [](ComputedStyleBuilder& b) {
    box(b, 20, 20, kRed);
    at(b, style::EPosition::Absolute, 60, 40);
  });
  d.restyle("flow", [](ComputedStyleBuilder& b) { box(b, 30, 40, kGreen); });   // in flow: clipped at 10px
  RefPtr<gfx::Bitmap> px = d.paint();
  EXPECT_PIXEL(px, 70, 50, kRed);
  EXPECT_PIXEL(px, 10, 5, kGreen);
  EXPECT_PIXEL(px, 10, 20, gfx::Color::white());
}

TEST(PaintDocument, AbsposInsideRelativeOverflowClipIsClipped) {
  Doc d(u"<!doctype html><html><body><div id=clip><div id=abs></div></div></body></html>");
  d.restyle("clip", [](ComputedStyleBuilder& b) {
    b.setHeight(Length::fixed(10));
    b.setPosition(style::EPosition::Relative);
    b.setOverflowX(style::EOverflow::Hidden);
    b.setOverflowY(style::EOverflow::Hidden);
  });
  d.restyle("abs", [](ComputedStyleBuilder& b) {
    box(b, 20, 20, kRed);
    at(b, style::EPosition::Absolute, 0, 0);
  });
  RefPtr<gfx::Bitmap> px = d.paint();
  EXPECT_PIXEL(px, 5, 5, kRed);
  EXPECT_PIXEL(px, 5, 15, gfx::Color::white());   // its containing block clips it
}

TEST(PaintDocument, ZIndexOrder) {
  Doc d(u"<!doctype html><html><body><div id=a></div><div id=b></div><div id=c></div></body></html>");
  d.restyle("a", [](ComputedStyleBuilder& b) {
    box(b, 30, 30, kRed);
    at(b, style::EPosition::Absolute, 0, 0);
    b.setZIndex(2);
  });
  d.restyle("b", [](ComputedStyleBuilder& b) {
    box(b, 30, 30, kGreen);
    at(b, style::EPosition::Absolute, 10, 10);
    b.setZIndex(1);
  });
  d.restyle("c", [](ComputedStyleBuilder& b) {
    box(b, 30, 30, kBlue);
    at(b, style::EPosition::Absolute, 20, 20);
    b.setZIndex(-1);
  });
  RefPtr<gfx::Bitmap> px = d.paint();
  EXPECT_PIXEL(px, 15, 15, kRed);     // z 2 over z 1
  EXPECT_PIXEL(px, 35, 35, kGreen);   // z 1 over z -1
  EXPECT_PIXEL(px, 45, 45, kBlue);
  PaintLayerTree layers;
  layers.update(*d.view);
  EXPECT_EQ(layers.root().positiveZOrderList().size(), 2u);
  EXPECT_EQ(layers.root().negativeZOrderList().size(), 1u);
}

TEST(PaintDocument, TranslatedBoxWithOpacity) {
  Doc d(u"<!doctype html><html><body><div id=t></div></body></html>");
  d.restyle("t", [](ComputedStyleBuilder& b) {
    box(b, 20, 20, kRed);
    css::CSSValueVector args{css::CSSNumericValue::create(10, css::Unit::Px), css::CSSNumericValue::create(5, css::Unit::Px)};
    css::CSSValueVector list{css::CSSFunctionValue::create(css::FunctionName::Translate, std::move(args))};
    b.setTransform(style::StyleValueRef(css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(list))));
    b.setOpacity(0.5f);
  });
  RefPtr<gfx::Bitmap> px = d.paint();
  EXPECT_PIXEL(px, 25, 20, gfx::Color::fromRGBA8(255, 128, 128), 4);   // CSS Transforms 1: translate(10px, 5px)
  EXPECT_PIXEL(px, 5, 2, gfx::Color::white());
  EXPECT_PIXEL(px, 29, 24, gfx::Color::fromRGBA8(255, 128, 128), 4);
  PaintLayerTree layers;
  layers.update(*d.view);
  PropertyTrees trees;
  PaintPropertyTreeBuilder().update(*d.view, layers, trees);
  const BoxPaintProperties* p = trees.propertiesFor(*d.el("t").layoutObject());
  ASSERT_TRUE(p);
  EXPECT_NE(p->ownTransform, 0u);
  EXPECT_NE(p->ownEffect, 0u);
  EXPECT_EQ(trees.effect(p->ownEffect).opacity, 0.5f);
  EXPECT_EQ(trees.transformToAncestor(p->local.transform, 0).mapRect(gfx::Rect(0, 0, 20, 20)), gfx::Rect(10, 5, 20, 20));
}

TEST(PaintDocument, ScrollOffsetsAndFixedPosition) {
  Doc d(u"<!doctype html><html><body><div id=s><div id=c></div></div><div id=f></div><div id=tall></div></body></html>");
  d.restyle("s", [](ComputedStyleBuilder& b) {
    b.setWidth(Length::fixed(40));
    b.setHeight(Length::fixed(20));
    b.setOverflowX(style::EOverflow::Scroll);
    b.setOverflowY(style::EOverflow::Scroll);
  });
  d.restyle("c", [](ComputedStyleBuilder& b) {
    box(b, 40, 10, kGreen);
    b.setMarginTop(Length::fixed(10));
    b.setHeight(Length::fixed(30));
  });
  d.restyle("f", [](ComputedStyleBuilder& b) {
    box(b, 10, 10, kBlue);
    at(b, style::EPosition::Fixed, 80, 0);
  });
  d.restyle("tall", [](ComputedStyleBuilder& b) { b.setHeight(Length::fixed(400)); });
  d.view->treeBuilder().rebuildAll(*d.doc);
  d.view->layout();
  auto& scroller = static_cast<layout::LayoutBox&>(*d.el("s").layoutObject());
  ASSERT_TRUE(scroller.scrollableArea());
  scroller.scrollableArea()->setScrollOffset(gfx::Point(0, 10), layout::ScrollType::Programmatic);
  d.view->viewportScroller().setScrollOffset(gfx::Point(0, 5), layout::ScrollType::Programmatic);
  EXPECT_EQ(scroller.scrollableArea()->scrollOffset(), gfx::Point(0, 10));
  EXPECT_EQ(d.view->viewportScroller().scrollOffset(), gfx::Point(0, 5));
  RefPtr<gfx::Bitmap> px = raster(*paintDocument(*d.view, PaintOptions{}), 100, 100);
  // c sits at document y 10..40 inside the scroller (0..20): scrolled by 10 and then by the viewport's 5 it covers
  // viewport y -5..25, clipped by the scroller's padding box at viewport y -5..15.
  EXPECT_PIXEL(px, 20, 2, kGreen);
  EXPECT_PIXEL(px, 20, 13, kGreen);
  EXPECT_PIXEL(px, 20, 17, gfx::Color::white());
  EXPECT_PIXEL(px, 85, 5, kBlue);   // fixed: outside every scroll translation
  EXPECT_PIXEL(px, 85, 12, gfx::Color::white());
}

TEST(PaintDocument, TextGlyphRuns) {
  Doc d(u"<!doctype html><html><body><div id=t>Hello</div></body></html>");
  d.restyle("t", [](ComputedStyleBuilder& b) { b.setColor(style::StyleColor::absolute(kRed)); });
  RefPtr<gfx::Bitmap> px = d.paint();
  size_t glyphRuns = 0;
  for (const DisplayItem& item : d.list->items())
    if (const auto* g = std::get_if<DrawGlyphsItem>(&item)) {
      ++glyphRuns;
      EXPECT_EQ(g->glyphs.size(), 5u);
      EXPECT_TRUE(g->paint.color == kRed);
      EXPECT_LT(g->glyphs[0].position.x, g->glyphs[4].position.x);
    }
  if (glyphRuns == 0) TEST_SKIP_UNTIL("fonts-database");   // no system font resolved in this environment
  EXPECT_EQ(glyphRuns, 1u);
  int inked = 0;
  for (int y = 0; y < 30; ++y)
    for (int x = 0; x < 60; ++x) inked += px->pixel(x, y).r8() > 200 && px->pixel(x, y).g8() < 120;
  EXPECT_GT(inked, 20);   // glyph outlines filled with the text color
}

// --- paint-core: documents styled by CSS --------------------------------------------------------------------------------

namespace {

const gfx::Color kWhite = gfx::Color::white(), kYellow(1, 1, 0);

struct Page {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  RefPtr<const DisplayList> list;
  PaintOptions options;
  float dsf = 1;
  explicit Page(const std::string& css, const std::string& body) {
    html::registerHTMLElements();
    std::string markup = "<!doctype html><html><head><style>html,body{margin:0}" + css + "</style></head><body>" + body + "</body></html>";
    std::u16string wide(markup.begin(), markup.end());
    doc = html::parseHTMLString(wide.c_str(), url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<layout::LayoutView>(*doc, *engine);
    view->setViewportSize({gfx::LayoutUnit(200), gfx::LayoutUnit(200)});
  }
  ~Page() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  layout::LayoutBox& box(const char* id) { return static_cast<layout::LayoutBox&>(*el(id).layoutObject()); }
  void layoutOnly() {
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  RefPtr<gfx::Bitmap> paint() {
    layoutOnly();
    return repaint();
  }
  RefPtr<gfx::Bitmap> repaint() {
    list = paintDocument(*view, options);
    return raster(*list, static_cast<int>(200 * dsf), static_cast<int>(200 * dsf), dsf);
  }
  size_t layers() const {
    size_t n = 0;
    for (const DisplayItem& item : list->items()) n += typeOf(item) == DisplayItemType::BeginLayer;
    return n;
  }
  // The first group with a given property, for looking at its parameters.
  const LayerParams* findLayer(const std::function<bool(const LayerParams&)>& f) const {
    for (const DisplayItem& item : list->items())
      if (const auto* begin = std::get_if<BeginLayerItem>(&item))
        if (f(begin->params)) return &begin->params;
    return nullptr;
  }
};

const gfx::Color kHalfRedOnWhite = gfx::Color::fromRGBA8(255, 128, 128);

}  // namespace

// The review's regression cases (paint.md §3.2): an effect on a DOM ancestor that is not the containing block still applies.
TEST(PaintEffects, AbsposUnderOpacityFilterBlendMaskAndClipPathAncestorsIsInsideTheEffect) {
  const char* abs = "#a{position:absolute;left:50px;top:50px;width:40px;height:40px;background:#f00}";
  {
    Page p(std::string("#o{opacity:.5;height:10px}") + abs, "<div id=o><div id=a></div></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_PIXEL(px, 60, 60, kHalfRedOnWhite, 4);
  }
  {
    Page p(std::string("#o{filter:grayscale(1);height:10px}") + abs, "<div id=o><div id=a></div></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_NEAR(px->pixel(60, 60).r8(), px->pixel(60, 60).g8(), 2);   // red became a gray
  }
  {
    Page p(std::string("body{background:#ff0}#o{mix-blend-mode:multiply;height:10px}") + abs + "#a{background:#0ff}", "<div id=o><div id=a></div></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_PIXEL(px, 60, 60, kGreen);    // cyan times yellow
    EXPECT_PIXEL(px, 150, 150, kYellow);
  }
  {
    Page p(std::string("#o{mask-image:linear-gradient(rgba(0,0,0,.5),rgba(0,0,0,.5));mask-clip:no-clip;height:10px}") + abs, "<div id=o><div id=a></div></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_PIXEL(px, 60, 60, kHalfRedOnWhite, 4);
  }
  {
    // The clip-path of the ancestor clips the abspos box: only its first 10 px are inside the shape.
    Page p(std::string("#o{clip-path:inset(0 0 -55px 0);height:10px;width:200px}") + abs, "<div id=o><div id=a></div></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_PIXEL(px, 60, 60, kRed);
    EXPECT_PIXEL(px, 60, 70, kWhite);
  }
}

TEST(PaintScroll, AbsposEscapesAnOverflowClipThatIsNotItsContainingBlockEvenInsideAnEffect) {
  Page p("#s{overflow:hidden;height:20px;width:100px}#o{opacity:.5}#a{position:absolute;left:50px;top:50px;width:40px;height:40px;background:#f00}",
         "<div id=s><div id=o><div id=a></div></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 60, 60, kHalfRedOnWhite, 4);
}

TEST(PaintScroll, FixedBoxUnderAScrollerDoesNotScroll) {
  Page p("#s{overflow:scroll;width:100px;height:50px}#c{height:300px;background:#0f0}"
         "#f{position:fixed;left:120px;top:10px;width:30px;height:30px;background:#00f}#tall{height:1000px}",
         "<div id=s><div id=f></div><div id=c></div></div><div id=tall></div>");
  p.layoutOnly();
  p.box("s").scrollableArea()->setScrollOffset(gfx::Point(0, 40), layout::ScrollType::Programmatic);
  p.view->viewportScroller().setScrollOffset(gfx::Point(0, 25), layout::ScrollType::Programmatic);
  RefPtr<gfx::Bitmap> px = p.repaint();
  EXPECT_PIXEL(px, 130, 20, kBlue);
  EXPECT_PIXEL(px, 130, 5, kWhite);
  EXPECT_PIXEL(px, 50, 10, kGreen);    // the scroller itself moved up by the viewport's 25 px
  EXPECT_PIXEL(px, 50, 30, kWhite);
}

TEST(PaintScroll, FixedBoxInATransformedContainerScrollsWithIt) {
  Page p("#t{transform:translate(10px,10px);width:100px;height:100px}#f{position:fixed;left:0;top:0;width:30px;height:30px;background:#00f}#tall{height:1000px}",
         "<div id=t><div id=f></div></div><div id=tall></div>");
  p.layoutOnly();
  p.view->viewportScroller().setScrollOffset(gfx::Point(0, 5), layout::ScrollType::Programmatic);
  RefPtr<gfx::Bitmap> px = p.repaint();
  EXPECT_PIXEL(px, 12, 7, kBlue);       // (10, 10) translated, 5 scrolled away
  EXPECT_PIXEL(px, 12, 3, kWhite);
}

TEST(PaintScroll, RoundedOverflowClipAndScrollOffset) {
  Page p("#s{overflow:hidden;width:100px;height:100px;border-radius:30px}#c{height:300px;background:#0f0}", "<div id=s><div id=c></div></div>");
  p.layoutOnly();
  p.box("s").scrollableArea()->setScrollOffset(gfx::Point(0, 50), layout::ScrollType::Programmatic);
  RefPtr<gfx::Bitmap> px = p.repaint();
  EXPECT_PIXEL(px, 50, 50, kGreen);
  EXPECT_PIXEL(px, 2, 2, kWhite);      // outside the rounded corner
  PaintLayerTree layers;
  layers.update(*p.view);
  PropertyTrees trees;
  PaintPropertyTreeBuilder().update(*p.view, layers, trees);
  const BoxPaintProperties* props = trees.propertiesFor(p.box("s"));
  ASSERT_TRUE(props);
  ASSERT_TRUE(props->ownClip != 0);
  EXPECT_TRUE(trees.clip(props->ownClip).clipRect.isRounded());
  EXPECT_EQ(trees.scroll(props->ownScroll).offset, gfx::Point(0, 50));
}

TEST(PaintScroll, OverflowClipMarginAndAxes) {
  Page p("#a{overflow:clip;overflow-clip-margin:20px;width:50px;height:50px;margin:30px}#ca{width:200px;height:200px;background:#0f0}",
         "<div id=a><div id=ca></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 95, 95, kGreen);    // 15 px beyond the box: inside the margin
  EXPECT_PIXEL(px, 105, 55, kWhite);   // 25 px beyond it
  Page q("#a{overflow-x:clip;width:50px;height:50px}#ca{width:200px;height:150px;background:#0f0}", "<div id=a><div id=ca></div></div>");
  px = q.paint();
  EXPECT_PIXEL(px, 40, 120, kGreen);   // y stays visible
  EXPECT_PIXEL(px, 60, 20, kWhite);
}

TEST(PaintScroll, PaintContainmentClipsItsDescendantsAndContainsFixedOnes) {
  Page p("#a{contain:paint;width:50px;height:50px;margin:30px}#c{width:200px;height:20px;background:#0f0}#f{position:fixed;left:0;top:0;width:150px;height:10px;background:#00f}",
         "<div id=a><div id=c></div><div id=f></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 40, 35, kBlue);    // positioned against #a, drawn over #c
  EXPECT_PIXEL(px, 40, 45, kGreen);
  EXPECT_PIXEL(px, 90, 35, kWhite);   // clipped at the padding edge
}

TEST(PaintScroll, RootAndBodyOverflowApplyToTheViewportNotToTheBox) {
  Page p("html{overflow:hidden;height:20px}#c{height:150px;width:50px;background:#0f0}", "<div id=c></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 10, 100, kGreen);
  Page q("body{overflow:hidden;height:20px}#c{height:150px;width:50px;background:#0f0}", "<div id=c></div>");
  px = q.paint();
  EXPECT_PIXEL(px, 10, 100, kGreen);
  // With an overflow on the root, the body keeps its own.
  Page r("html{overflow:hidden}body{overflow:hidden;height:20px}#c{height:150px;width:50px;background:#0f0}", "<div id=c></div>");
  px = r.paint();
  EXPECT_PIXEL(px, 10, 10, kGreen);
  EXPECT_PIXEL(px, 10, 100, kWhite);
}

TEST(PaintScroll, StickyOffsetComesFromLayout) {
  Page p("#s{position:sticky;top:0;height:30px;background:#00f}#c{height:1000px}", "<div id=s></div><div id=c></div>");
  p.layoutOnly();
  p.view->viewportScroller().setScrollOffset(gfx::Point(0, 100), layout::ScrollType::Programmatic);
  RefPtr<gfx::Bitmap> px = p.repaint();
  PaintLayerTree layers;
  layers.update(*p.view);
  PropertyTrees trees;
  PaintPropertyTreeBuilder().update(*p.view, layers, trees);
  const BoxPaintProperties* props = trees.propertiesFor(p.box("s"));
  ASSERT_TRUE(props);
  ASSERT_TRUE(props->ownSticky != 0);   // layout filled the StickyConstraints
  EXPECT_PIXEL(px, 10, 10, kBlue);
}

TEST(PaintScroll, OverlayScrollbarsOnlyWhenInteractive) {
  Page p("#s{overflow:auto;width:100px;height:100px;background:#fff;scrollbar-color:#f00 #000}#c{height:300px}", "<div id=s><div id=c></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 95, 10, kWhite);    // headless: --hide-scrollbars
  p.options.headless = false;
  px = p.repaint();
  EXPECT_PIXEL(px, 94, 10, kRed);      // the thumb, 2 px from the edge, in scrollbar-color
  EXPECT_PIXEL(px, 94, 90, kWhite);    // a third of the track
  p.options.scrollbarOpacity = 0;
  px = p.repaint();
  EXPECT_PIXEL(px, 94, 10, kWhite);
  // The viewport's: in viewport space, gone when its overflow is hidden.
  Page q("html{background:#fff;scrollbar-color:#00f #000}#c{height:1000px}", "<div id=c></div>");
  q.options.headless = false;
  px = q.paint();
  EXPECT_PIXEL(px, 194, 10, kBlue);
  q.view->viewportScroller().setScrollOffset(gfx::Point(0, 800), layout::ScrollType::Programmatic);
  px = q.repaint();
  EXPECT_PIXEL(px, 194, 10, kWhite);
  EXPECT_PIXEL(px, 194, 190, kBlue);
  Page r("html{background:#fff;overflow:hidden;scrollbar-color:#00f #000}#c{height:1000px}", "<div id=c></div>");
  r.options.headless = false;
  px = r.paint();
  EXPECT_PIXEL(px, 194, 10, kWhite);
}

// --- stacking ------------------------------------------------------------------------------------------------------------

TEST(PaintStacking, ZOrderListsCollectThroughNonStackingLayers) {
  Page p("div{width:20px;height:20px}#ctx{position:relative;z-index:0}#plain{position:relative}.n{position:absolute;z-index:-1}.z{position:absolute}.p{position:absolute;z-index:1}#over{overflow:hidden}",
         "<div id=ctx><div id=plain><div id=n1 class=n></div><div id=o class=z></div><div id=p1 class=p></div></div>"
         "<div id=over><div id=n2 class=n></div></div></div>");
  p.layoutOnly();
  PaintLayerTree layers;
  layers.update(*p.view);
  const PaintLayer* ctx = layers.layerOwnedBy(*p.el("ctx").layoutObject());
  ASSERT_TRUE(ctx);
  EXPECT_TRUE(ctx->isStackingContext());
  ASSERT_EQ(ctx->negativeZOrderList().size(), 2u);
  EXPECT_EQ(&ctx->negativeZOrderList()[0]->layoutObject(), p.el("n1").layoutObject());   // tree order among equals
  EXPECT_EQ(&ctx->negativeZOrderList()[1]->layoutObject(), p.el("n2").layoutObject());
  ASSERT_EQ(ctx->positiveZOrderList().size(), 1u);
  EXPECT_EQ(ctx->normalFlowAndZeroList().size(), 2u);    // #plain and #o; the scroll container paints in flow
  const PaintLayer* over = layers.layerOwnedBy(*p.el("over").layoutObject());
  ASSERT_TRUE(over);
  EXPECT_FALSE(over->isSelfPaintingLayer());
  EXPECT_TRUE(over->isScrollContainer());
  EXPECT_EQ(over->parent(), ctx);
}

// CSS 2.1 Appendix E: each step paints over the one before.
TEST(PaintStacking, AppendixEOrder) {
  Page p("#c{position:relative;z-index:0;display:flow-root;width:200px;height:200px;background:#eee}"
         "#neg{position:absolute;z-index:-1;left:0;top:0;width:100px;height:20px;background:#f00}"   // over the context's background
         "#block{height:40px;margin-top:10px;background:#0f0;width:100px}"                             // over the negative one
         "#fl{float:left;width:50px;height:50px;background:#00f;margin-top:-30px}"                     // over the block
         "#ib{display:inline-block;width:30px;height:40px;background:#ff0;vertical-align:top;margin-top:-20px}"   // over the float
         "#pos{position:absolute;left:10px;top:40px;width:10px;height:50px;background:#0ff}"           // over the inline
         "#pz{position:absolute;z-index:1;left:0;top:0;width:15px;height:60px;background:#f0f}",       // over the z-index 0
         "<div id=c><div id=neg></div><div id=block></div><div id=fl></div><span id=ib></span><div id=pos></div><div id=pz></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 90, 5, kRed);        // negative z over the context background
  EXPECT_PIXEL(px, 90, 15, kGreen);     // block background over negative z
  EXPECT_PIXEL(px, 40, 25, kBlue);      // float over the block background
  EXPECT_PIXEL(px, 90, 45, gfx::Color(0, 1, 0));   // the block, right of the float and the inline-block
  EXPECT_PIXEL(px, 18, 45, gfx::Color(0, 1, 1));   // the abspos z-auto over floats and inlines
  EXPECT_PIXEL(px, 5, 45, gfx::Color(1, 0, 1));    // the z-index 1 over everything
}

TEST(PaintStacking, FlexItemsPaintAtomically) {
  // An item's descendants paint with it: the second item's background covers the first item's overflowing child's background.
  Page p("#f{display:flex}#a,#b{width:50px;height:50px}#a{background:#ddd}#ca{width:100px;height:20px;background:#f00}#b{background:#00f}",
         "<div id=f><div id=a><div id=ca></div></div><div id=b></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  if (p.box("b").offsetInContainerFragment(0).left != gfx::LayoutUnit(50)) TEST_SKIP_UNTIL("layout-flex");
  EXPECT_PIXEL(px, 75, 10, kBlue);
  EXPECT_PIXEL(px, 25, 10, kRed);
}

TEST(PaintStacking, OutlinesPaintBeforeStackedChildrenAsChromeDoes) {
  Page p("#o{position:relative;outline:6px solid #f00;width:50px;height:50px;margin:20px}#c{position:absolute;left:-10px;top:-10px;width:30px;height:30px;background:#00f}",
         "<div id=o><div id=c></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 17, 17, kBlue);     // on the outline's band: the positioned child wins
  EXPECT_PIXEL(px, 17, 60, kRed);
}

TEST(PaintStacking, NegativeZOverCanvasBackgroundImagesFromTheRootAndBody) {
  for (const char* css : {"html{background:linear-gradient(#ff0,#ff0)}", "body{background:linear-gradient(#ff0,#ff0)}", "html{position:relative;background:linear-gradient(#ff0,#ff0)}"}) {
    Page p(std::string(css) + "html{height:200px}#n{position:absolute;z-index:-1;left:10px;top:10px;width:30px;height:30px;background:#f00}", "<div id=n></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_PIXEL(px, 20, 20, kRed);
    EXPECT_PIXEL(px, 100, 100, kYellow);
  }
}

TEST(PaintStacking, CanvasBackgroundFollowsTheRootsEffects) {
  Page p("html{opacity:.5;background:#f00}", "");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 100, 100, kHalfRedOnWhite, 4);
  Page q("body{background:#f00;background-image:none}html{background:#00f;height:10px}", "");
  px = q.paint();
  EXPECT_PIXEL(px, 100, 100, kBlue);   // the root's own background wins, the body keeps its box
  Page r("html{background-image:linear-gradient(#0f0,#0f0)}body{background:#f00;height:10px}", "");
  px = r.paint();
  EXPECT_PIXEL(px, 100, 100, kGreen);  // a root background image counts: no propagation from the body
  EXPECT_PIXEL(px, 100, 5, kRed);
}

TEST(PaintStacking, TopLayerAboveEverythingAndOutsideAncestorEffects) {
  Page p("#o{opacity:.5;overflow:hidden;width:10px;height:10px}#d{position:fixed;left:20px;top:20px;width:50px;height:50px;background:#0f0}"
         "#d::backdrop{position:fixed;left:0;top:0;width:200px;height:200px;background:#00f}"
         "#z{position:relative;z-index:9999;width:100px;height:100px;background:#f00}",
         "<div id=o><div id=d></div></div><div id=z></div>");
  p.doc->addToTopLayer(p.el("d"));
  p.engine->recalcStyle();
  (void)p.engine->takeRecalcChanges();
  RefPtr<gfx::Bitmap> px = p.paint();
  ASSERT_TRUE(p.el("d").layoutObject());
  EXPECT_PIXEL(px, 30, 30, kGreen);    // over z-index 9999, not inside the opacity or the overflow clip
  EXPECT_PIXEL(px, 90, 90, kBlue);     // the ::backdrop over everything else
  PaintLayerTree layers;
  layers.update(*p.view);
  EXPECT_EQ(layers.topLayerList().size(), 2u);
  EXPECT_TRUE(layers.layerOwnedBy(*p.el("d").layoutObject())->isInTopLayer());
}

// --- inline layers -------------------------------------------------------------------------------------------------------

TEST(PaintInline, OpacityGroupsTheInlineAcrossLines) {
  Page p("span{opacity:.5;background:#f00;color:#f00}p{margin:0;font:20px/20px Helvetica;width:60px}", "<p>ab <span id=s>xxxx<br>xxxx</span> cd</p>");
  RefPtr<gfx::Bitmap> px = p.paint();
  PaintLayerTree layers;
  layers.update(*p.view);
  EXPECT_TRUE(layers.hasInlineLayers());
  const PaintLayer* layer = layers.layerOwnedBy(*p.el("s").layoutObject());
  ASSERT_TRUE(layer);
  EXPECT_TRUE(layer->isStackingContext());
  EXPECT_TRUE(layer->isInline());
  EXPECT_EQ(p.layers(), 1u);
  // The second line's piece of the span is at the left edge, half transparent.
  EXPECT_PIXEL(px, 2, 25, kHalfRedOnWhite, 4);
}

TEST(PaintInline, PositionedInlinePaintsAboveFloatsAndFollowsZIndex) {
  Page p("span{position:relative;z-index:2;background:#0f0;font:20px/20px Helvetica}#a{position:absolute;left:0;top:0;width:100px;height:100px;background:#f00;z-index:1}",
         "<div>xxxxxx <span id=s>yyyy</span></div><div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 5, 5, kRed);                  // the plain text is under #a
  const layout::LayoutObject* inlineBox = p.el("s").layoutObject();
  ASSERT_TRUE(inlineBox);
  auto refs = static_cast<const layout::LayoutInline&>(*inlineBox).fragmentRefs();
  ASSERT_FALSE(refs.empty());
  layout::PhysicalRect rect;
  ASSERT_TRUE(layout::resolveInlineFragmentRef(refs[0], &rect));
  int x = rect.offset.left.toInt() + 1, y = rect.offset.top.toInt() + 3;
  EXPECT_PIXEL(px, x, y, kGreen);                // the span's background over #a
}

TEST(PaintInline, BlendAndFilterAndClipPathApplyToInlines) {
  Page p("body{background:#0ff}span{mix-blend-mode:multiply;background:#ff0;font:20px/20px Helvetica}", "<div><span id=s>xxxxxxxxxx</span></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 2, 1, kGreen);
  Page q("span{clip-path:inset(0 0 0 50%);background:#f00;font:20px/20px Helvetica}", "<div><span id=s>xxxxxxxxxx</span></div>");
  px = q.paint();
  const auto& object = static_cast<const layout::LayoutInline&>(*q.el("s").layoutObject());
  layout::PhysicalRect rect;
  ASSERT_TRUE(layout::resolveInlineFragmentRef(object.fragmentRefs()[0], &rect));
  int width = rect.size.width.toInt();
  EXPECT_PIXEL(px, 2, 1, kWhite);
  EXPECT_PIXEL(px, width - 2, 1, kRed);
  ASSERT_TRUE(q.findLayer([](const LayerParams& l) { return l.clipPath.has_value(); }));
}

// --- effects ---------------------------------------------------------------------------------------------------------------

TEST(PaintInline, ManyLayeredInlinesOnOneLinePaintOnlyTheirOwnChildren) {
  std::string spans;
  for (int i = 0; i < 3000; ++i) spans += "<span class=s>x</span>";
  Page p("p{margin:0;white-space:nowrap;font:20px/20px Helvetica}.s{opacity:.5;background:#f00;color:#f00}", "<p>" + spans + "</p>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_EQ(p.layers(), 3000u);
  EXPECT_PIXEL(px, 3, 3, kHalfRedOnWhite, 4);
  // A layered inline inside another: each piece paints once, with its own layer, and non-layered inlines go with the outer one.
  Page q("p{margin:0;font:20px/20px Helvetica;color:transparent}#o{position:relative;background:#f00}#m{background:#ff0}#i{opacity:.5;background:#00f}#a{display:inline-block;width:10px;height:10px;background:#0f0}",
         "<p><span id=o>xx<span id=m>xx</span><span id=i>xx</span><span id=a></span></span></p>");
  px = q.paint();
  auto firstAt = [&](gfx::Color color) {
    for (int x = 0; x < 200; ++x)
      if (near(px->pixel(x, 10), color)) return x;
    return -1;
  };
  const int red = firstAt(kRed), yellow = firstAt(kYellow), purple = firstAt(gfx::Color::fromRGBA8(128, 0, 128)), green = firstAt(kGreen);
  EXPECT_EQ(red, 0);
  EXPECT_GT(yellow, red);
  EXPECT_GT(purple, yellow);   // half of the blue over the outer inline's red, once
  EXPECT_GT(green, purple);
}

TEST(PaintEffects, FilterChainsToGfx) {
  Page p("#a{width:50px;height:50px;background:#f00;filter:blur(3px) hue-rotate(180deg) drop-shadow(4px 5px 6px #00f) grayscale(.5) url(#missing)}", "<div id=a></div>");
  p.paint();
  const LayerParams* layer = p.findLayer([](const LayerParams& l) { return !l.filters.empty(); });
  ASSERT_TRUE(layer);
  ASSERT_EQ(layer->filters.size(), 4u);   // a missing url() reference is ignored
  EXPECT_TRUE(layer->filters[0].kind == gfx::FilterOp::Kind::Blur);
  EXPECT_EQ(layer->filters[0].amount, 3.0f);
  EXPECT_TRUE(layer->filters[1].kind == gfx::FilterOp::Kind::HueRotate);
  EXPECT_NEAR(layer->filters[1].amount, 3.14159f, 0.001f);
  EXPECT_TRUE(layer->filters[2].kind == gfx::FilterOp::Kind::DropShadow);
  EXPECT_EQ(layer->filters[2].amount, 6.0f);   // Chrome: the third length is the standard deviation
  EXPECT_EQ(layer->filters[2].offset, gfx::Point(4, 5));
  EXPECT_TRUE(layer->filters[2].color == kBlue);
  // The layer's bounds include what the filters spread.
  EXPECT_LE(layer->bounds.x, -20.0f);
  EXPECT_GE(layer->bounds.right(), 70.0f);
}

TEST(PaintEffects, ReferenceFilterComesFromTheForeignPainter) {
  struct Tint final : gfx::BitmapFilter {
    RefPtr<gfx::Bitmap> apply(const gfx::Bitmap& source, const gfx::Rect&, float) const override {
      RefPtr<gfx::Bitmap> out = source.clone();
      uint8_t* d = out->data();
      for (size_t i = 0, n = static_cast<size_t>(out->width()) * out->height(); i < n; ++i) {
        if (d[i * 4 + 3]) { d[i * 4] = 0; d[i * 4 + 1] = 0; d[i * 4 + 2] = 255; }
      }
      return out;
    }
  };
  struct Resources final : ForeignPainter {
    void paint(const layout::LayoutObject&, layout::PhysicalOffset, PaintPhase, PaintContext&) override {}
    bool hitTest(const layout::LayoutObject&, gfx::LayoutPoint, const HitTestRequest&, HitTestResult&) override { return false; }
    gfx::Rect inkOverflow(const layout::LayoutObject&) const override { return {}; }
    std::shared_ptr<const gfx::BitmapFilter> filterFor(const layout::LayoutObject&, const AtomicString& fragment) override {
      return fragment == AtomicString("f") ? std::make_shared<Tint>() : nullptr;
    }
    std::optional<gfx::Path> clipPathFor(const layout::LayoutObject&, const AtomicString& fragment, const gfx::Rect& box) override {
      if (fragment != AtomicString("c")) return std::nullopt;
      gfx::Path path;
      path.addRect(gfx::Rect(box.x, box.y, box.width / 2, box.height));
      return path;
    }
  } resources;
  registerForeignPainter(svgNamespace(), &resources);
  {
    Page p("#a{width:50px;height:50px;background:#f00;filter:url(#f)}#b{width:50px;height:50px;background:#f00;clip-path:url(#c)}", "<div id=a></div><div id=b></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_PIXEL(px, 25, 25, kBlue);
    EXPECT_PIXEL(px, 10, 75, kRed);
    EXPECT_PIXEL(px, 40, 75, kWhite);
  }
  registerForeignPainter(svgNamespace(), nullptr);
}

TEST(PaintEffects, FilterMovesPixelsAcrossAnAncestorsClipEdgeOnlyInsideIt) {
  Page p("#o{overflow:hidden;width:100px;height:100px;background:#ff0}#b{width:40px;height:40px;margin:80px 0 0 80px;background:#00f;filter:drop-shadow(-30px -30px 0 #f00)}",
         "<div id=o><div id=b></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 55, 55, kRed);       // the shadow of the part of #b outside #o still falls inside it
  EXPECT_PIXEL(px, 90, 90, kBlue);
  EXPECT_PIXEL(px, 110, 110, kWhite);   // the group's output is clipped
}

TEST(PaintEffects, BlurScalesWithTheTransformAroundIt) {
  Page p("#t{transform:scale(2);transform-origin:0 0;width:50px}#b{width:25px;height:25px;background:#00f;filter:blur(2px) drop-shadow(10px 0 0 #f00)}", "<div id=t><div id=b></div></div>");
  p.paint();
  const LayerParams* layer = p.findLayer([](const LayerParams& l) { return !l.filters.empty(); });
  ASSERT_TRUE(layer);
  EXPECT_EQ(layer->filters[0].amount, 4.0f);
  EXPECT_EQ(layer->filters[1].offset, gfx::Point(20, 0));
  EXPECT_FALSE(layer->transform3d.has_value());
}

TEST(PaintEffects, PixelMovingFilterUnderARotationWorksInTheBoxPlane) {
  Page p("#b{width:50px;height:20px;margin:60px;background:#00f;transform:rotate(90deg);filter:drop-shadow(20px 0 0 #f00)}", "<div id=b></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  const LayerParams* layer = p.findLayer([](const LayerParams& l) { return !l.filters.empty(); });
  ASSERT_TRUE(layer);
  EXPECT_TRUE(layer->transform3d.has_value());
  // The box's x axis points down after the rotation (it spans y 45..95 about its center), so the shadow's 20 px offset goes
  // down too: its end shows below the box.
  EXPECT_PIXEL(px, 85, 90, kBlue);
  EXPECT_PIXEL(px, 85, 105, kRed);
  EXPECT_PIXEL(px, 85, 40, kWhite);
  EXPECT_PIXEL(px, 105, 70, kWhite);    // not to the right, where it would be without the plane
}

TEST(PaintEffects, BackdropFilterGetsItsOwnLayerOverTheBorderBox) {
  Page p("#bg{position:absolute;left:0;top:0;width:200px;height:200px;background:#f00}#b{position:absolute;left:50px;top:50px;width:50px;height:50px;backdrop-filter:invert(1);opacity:.5;border-radius:10px}#c{position:relative;width:100px;height:10px;background:#0f0}",
         "<div id=bg></div><div id=b><div id=c></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  const LayerParams* backdrop = p.findLayer([](const LayerParams& l) { return !l.backdropFilters.empty(); });
  ASSERT_TRUE(backdrop);
  EXPECT_TRUE(backdrop->clipPath.has_value());     // rounded
  EXPECT_EQ(backdrop->bounds, gfx::Rect(49, 49, 52, 52));
  // Half of the inverted backdrop (cyan) over red.
  EXPECT_PIXEL(px, 75, 80, gfx::Color::fromRGBA8(128, 128, 128), 4);
  EXPECT_PIXEL(px, 40, 75, kRed);
  EXPECT_PIXEL(px, 75, 55, gfx::Color::fromRGBA8(64, 192, 64), 6);     // the content with the element's opacity, over the backdrop
}

TEST(PaintEffects, StackingContextIsolatesABlendingDescendant) {
  Page p("#w{background:#ff0;width:200px;height:200px}#i{position:relative;z-index:0;height:100px}#b{mix-blend-mode:multiply;background:#0ff;height:50px}#n{mix-blend-mode:multiply;background:#0ff;height:50px}",
         "<div id=w><div id=i><div id=b></div></div><div id=n></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 10, 10, gfx::Color(0, 1, 1));     // blends inside #i, whose group has nothing else: stays cyan
  EXPECT_PIXEL(px, 10, 120, kGreen);                 // blends with the yellow of #w
  PaintLayerTree layers;
  layers.update(*p.view);
  EXPECT_TRUE(layers.layerOwnedBy(*p.el("i").layoutObject())->needsIsolation());
}

TEST(PaintEffects, WillChangeMakesABackdropRootOnlyWhenABackdropAsksForIt) {
  // Filter Effects 2 §3: the backdrop stops at the will-change box, whose group has nothing else under #b.
  for (const char* property : {"filter", "opacity", "backdrop-filter", "clip-path", "mix-blend-mode", "mask-image"}) {
    Page p(std::string("#bg{position:absolute;left:0;top:0;width:200px;height:200px;background:#f00}#w{position:absolute;left:0;top:0;width:100px;height:100px;will-change:") + property +
               "}#b{width:50px;height:50px;backdrop-filter:invert(1)}",
           "<div id=bg></div><div id=w><div id=b></div></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_PIXEL(px, 25, 25, kRed) << property;
  }
  // Without it the backdrop is the page (cyan) ...
  Page none("#bg{position:absolute;left:0;top:0;width:200px;height:200px;background:#f00}#w{position:absolute;left:0;top:0;width:100px;height:100px;will-change:transform}#b{width:50px;height:50px;backdrop-filter:invert(1)}",
            "<div id=bg></div><div id=w><div id=b></div></div>");
  RefPtr<gfx::Bitmap> px = none.paint();
  EXPECT_PIXEL(px, 25, 25, gfx::Color(0, 1, 1));
  // ... and a will-change box with no backdrop inside stays free of a surface.
  Page plain("#w{width:100px;height:100px;background:#f00;will-change:filter}#x{width:10px;height:10px;background:#00f}", "<div id=w><div id=x></div></div>");
  plain.paint();
  EXPECT_EQ(plain.layers(), 0u);
}

TEST(PaintEffects, BlendingDoesNotSeeTheBaseBackgroundOnlyWhatThePagePainted) {
  Page p("#b{mix-blend-mode:difference;background:#f0f;width:50px;height:50px}", "<div id=b></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 10, 10, gfx::Color(1, 0, 1));     // Chrome: no blend against the default white
  Page q("html{background:#fff}#b{mix-blend-mode:difference;background:#f0f;width:50px;height:50px}", "<div id=b></div>");
  px = q.paint();
  EXPECT_PIXEL(px, 10, 10, kGreen);
}

TEST(PaintEffects, ClipPathShapes) {
  Page p("#a{width:100px;height:100px;background:#f00;clip-path:circle(10px at 50px 50px)}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 50, 50, kRed);
  EXPECT_PIXEL(px, 50, 65, kWhite);
  Page q("#a{width:100px;height:100px;background:#f00;clip-path:shape(from 0 0,hline to 100%,vline to 100%,close)}", "<div id=a></div>");
  px = q.paint();
  EXPECT_PIXEL(px, 80, 20, kRed);       // above the diagonal
  EXPECT_PIXEL(px, 20, 80, kWhite);
  Page r("#a{width:80px;height:80px;border:10px solid #f00;padding:10px;background:#0f0;clip-path:padding-box}", "<div id=a></div>");
  px = r.paint();
  EXPECT_PIXEL(px, 5, 5, kWhite);
  EXPECT_PIXEL(px, 50, 50, kGreen);
  Page s("#a{width:80px;height:80px;margin:10px;background:#f00;clip-path:inset(0) margin-box}", "<div id=a></div>");
  px = s.paint();
  EXPECT_PIXEL(px, 50, 50, kRed);
  Page t("#a{width:100px;height:100px;background:#f00;clip-path:url(#missing)}", "<div id=a></div>");
  px = t.paint();
  EXPECT_PIXEL(px, 50, 50, kRed);       // a missing reference is no clip
  Page u("#a{width:100px;height:100px;background:#f00;clip-path:polygon(0 0,0 0,0 0)}", "<div id=a></div>");
  px = u.paint();
  EXPECT_PIXEL(px, 50, 50, kWhite);     // an empty shape clips everything
}

TEST(PaintEffects, MaskImageLayersCompositeAndMode) {
  const std::string base = "#a{width:100px;height:100px;background:#f00;";
  const std::string left = "linear-gradient(90deg,#000 50%,transparent 50%)", top = "linear-gradient(#000 50%,transparent 50%)";
  Page add(base + "mask-image:" + left + "," + top + "}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = add.paint();
  EXPECT_PIXEL(px, 25, 75, kRed);
  EXPECT_PIXEL(px, 75, 25, kRed);
  EXPECT_PIXEL(px, 75, 75, kWhite);
  Page intersect(base + "mask-image:" + left + "," + top + ";mask-composite:intersect}", "<div id=a></div>");
  px = intersect.paint();
  EXPECT_PIXEL(px, 25, 25, kRed);
  EXPECT_PIXEL(px, 25, 75, kWhite);
  Page subtract(base + "mask-image:" + left + "," + top + ";mask-composite:subtract,add}", "<div id=a></div>");
  px = subtract.paint();
  EXPECT_PIXEL(px, 25, 75, kRed);
  EXPECT_PIXEL(px, 25, 25, kWhite);
  Page exclude(base + "mask-image:" + left + "," + top + ";mask-composite:exclude}", "<div id=a></div>");
  px = exclude.paint();
  EXPECT_PIXEL(px, 25, 25, kWhite);
  EXPECT_PIXEL(px, 75, 25, kRed);
  Page luminance(base + "mask-image:linear-gradient(90deg,#000 50%,#fff 50%);mask-mode:luminance}", "<div id=a></div>");
  px = luminance.paint();
  EXPECT_PIXEL(px, 25, 50, kWhite);
  EXPECT_PIXEL(px, 75, 50, kRed);
}

TEST(PaintEffects, MaskGeometryFollowsTheBackgroundRules) {
  Page size("#a{width:100px;height:100px;background:#f00;mask:linear-gradient(#000,#000) 10px 10px/20px 20px no-repeat}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = size.paint();
  EXPECT_PIXEL(px, 15, 15, kRed);
  EXPECT_PIXEL(px, 35, 15, kWhite);
  EXPECT_PIXEL(px, 5, 5, kWhite);
  Page repeat("#a{width:100px;height:100px;background:#f00;mask:linear-gradient(90deg,#000 50%,transparent 50%) 0 0/20px 20px repeat}", "<div id=a></div>");
  px = repeat.paint();
  EXPECT_PIXEL(px, 45, 50, kRed);
  EXPECT_PIXEL(px, 55, 50, kWhite);
  Page clip("#a{width:60px;height:60px;padding:20px;background:#f00;mask-image:linear-gradient(#000,#000);mask-clip:content-box}", "<div id=a></div>");
  px = clip.paint();
  EXPECT_PIXEL(px, 50, 50, kRed);
  EXPECT_PIXEL(px, 10, 10, kWhite);
  Page origin("#a{width:60px;height:60px;padding:20px;background:#f00;mask:linear-gradient(#000,#000) 0 0/10px 10px no-repeat content-box}", "<div id=a></div>");
  px = origin.paint();
  EXPECT_PIXEL(px, 25, 25, kRed);
  EXPECT_PIXEL(px, 15, 15, kWhite);
}

TEST(PaintEffects, MaskAReferenceToNothingHidesAndAnUnpaintableMaskShows) {
  Page missing("#a{width:100px;height:100px;background:#f00;mask:url(#nope)}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = missing.paint();
  EXPECT_PIXEL(px, 50, 50, kWhite);
  Page present("#a{width:100px;height:100px;background:#f00;mask:url(#m)}", "<div id=a></div><div id=m></div>");
  px = present.paint();
  EXPECT_PIXEL(px, 50, 50, kRed);       // deferred svg: nothing can paint the resource yet
}

TEST(PaintEffects, MaskBorderMasksTheLayer) {
  Page p("#a{width:100px;height:100px;background:#f00;-webkit-mask-box-image:linear-gradient(90deg,#000 50%,transparent 50%)}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 25, 50, kRed);
  EXPECT_PIXEL(px, 75, 50, kWhite);
}

TEST(PaintEffects, MaskOfAHugeBoxRendersForWhatIsVisible) {
  Page p("#a{width:100000px;height:100000px;background:#f00;mask-image:linear-gradient(90deg,#000 50%,transparent 50%)}#b{height:10px}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 100, 100, kRed);     // the mask's opaque half reaches far beyond the viewport
  EXPECT_EQ(p.layers(), 1u);
}

TEST(PaintEffects, MaskFollowsARotatedBox) {
  Page p("#a{width:100px;height:40px;margin:60px 50px;background:#f00;transform:rotate(90deg);mask-image:linear-gradient(90deg,transparent 50%,#000 50%)}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  // The box rotates about its center (100, 80): its right half ends up below the center.
  EXPECT_PIXEL(px, 100, 110, kRed);
  EXPECT_PIXEL(px, 100, 50, kWhite);
}

TEST(PaintEffects, BoxReflection) {
  Page below("#a{width:50px;height:30px;background:linear-gradient(#f00 50%,#00f 50%);-webkit-box-reflect:below 10px}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = below.paint();
  EXPECT_PIXEL(px, 10, 5, kRed);
  EXPECT_PIXEL(px, 10, 25, kBlue);
  EXPECT_PIXEL(px, 10, 35, kWhite);     // the 10 px gap
  EXPECT_PIXEL(px, 10, 45, kBlue);      // mirrored: the blue half is nearest
  EXPECT_PIXEL(px, 10, 65, kRed);
  Page right("#a{width:50px;height:30px;background:linear-gradient(90deg,#f00 50%,#00f 50%);-webkit-box-reflect:right}", "<div id=a></div>");
  px = right.paint();
  EXPECT_PIXEL(px, 60, 10, kBlue);
  EXPECT_PIXEL(px, 90, 10, kRed);
  Page above("#a{width:50px;height:30px;margin-top:40px;background:linear-gradient(#f00 50%,#00f 50%);-webkit-box-reflect:above}", "<div id=a></div>");
  px = above.paint();
  EXPECT_PIXEL(px, 10, 35, kRed);
  EXPECT_PIXEL(px, 10, 15, kBlue);
  Page left("#a{width:50px;height:30px;margin-left:60px;background:linear-gradient(90deg,#f00 50%,#00f 50%);-webkit-box-reflect:left 4px}", "<div id=a></div>");
  px = left.paint();
  EXPECT_PIXEL(px, 50, 10, kRed);
  EXPECT_PIXEL(px, 20, 10, kBlue);
}

TEST(PaintEffects, BoxReflectionMaskFadesTheMirroredCopyOnly) {
  Page p("#a{width:50px;height:40px;background:#f00;-webkit-box-reflect:below 0 linear-gradient(transparent 50%,#000 50%)}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 10, 10, kRed);       // the normal copy is not masked
  EXPECT_PIXEL(px, 10, 50, kRed);       // near the box: the mask's bottom half, opaque
  EXPECT_PIXEL(px, 10, 70, kWhite);     // far from it: the mask's top half, transparent
}

TEST(PaintEffects, LegacyClipRectOnPositionedBoxes) {
  Page p("#a{position:absolute;left:10px;top:10px;width:100px;height:100px;background:#f00;clip:rect(10px,50px,auto,auto)}"
         "#c{position:absolute;left:0;top:0;width:150px;height:20px;background:#0f0}#f{position:fixed;left:0;top:50px;width:150px;height:20px;background:#00f}"
         "#s{width:100px;height:30px;margin-top:150px;background:#ff0;clip:rect(0,10px,10px,0)}",
         "<div id=a><div id=c></div><div id=f></div></div><div id=s></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 40, 25, kGreen);     // clips the abspos descendant
  EXPECT_PIXEL(px, 70, 25, kWhite);
  EXPECT_PIXEL(px, 15, 15, kWhite);     // above the clip's top
  EXPECT_PIXEL(px, 40, 60, kBlue);      // and the fixed one, which is not in its containing-block chain
  EXPECT_PIXEL(px, 70, 60, kWhite);
  EXPECT_PIXEL(px, 40, 100, kRed);      // auto bottom: the border box edge
  EXPECT_PIXEL(px, 40, 115, kWhite);
  EXPECT_PIXEL(px, 50, 170, kYellow);   // on a box that is not absolutely positioned clip does nothing
}

// --- transforms ------------------------------------------------------------------------------------------------------------

TEST(PaintTransforms, TwoDimensionalOnesAreItemsNotLayers) {
  Page p("#a{width:50px;height:50px;margin:20px;background:#f00;transform:rotate(45deg)}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_EQ(p.layers(), 0u);
  EXPECT_GE(countType(*p.list, DisplayItemType::Transform), 1u);
  EXPECT_PIXEL(px, 45, 45, kRed);
  EXPECT_PIXEL(px, 22, 22, kWhite);     // the box's old corner
}

TEST(PaintTransforms, NonAffineOnesGoThroughALayerWithTheMatrix) {
  // perspective: x' = x / (1 + 0.005 x): the box's right side comes in.
  Page p("#a{width:100px;height:50px;background:#f00;transform-origin:0 0;transform:matrix3d(1,0,0,.005, 0,1,0,0, 0,0,1,0, 0,0,0,1)}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  const LayerParams* plane = p.findLayer([](const LayerParams& l) { return l.transform3d.has_value(); });
  ASSERT_TRUE(plane);
  EXPECT_FALSE(plane->transform3d->isAffine());
  EXPECT_PIXEL(px, 40, 5, kRed);
  EXPECT_PIXEL(px, 75, 5, kWhite);      // 100 / 1.5 = 66.7 is the new right edge
}

TEST(PaintTransforms, ThreeDimensionalPlaneInsideAScrollerStaysClippedAndScrolled) {
  Page p("#s{overflow:hidden;width:60px;height:60px;margin:10px}#c{height:300px}#a{width:100px;height:100px;background:#f00;transform-origin:0 0;transform:matrix3d(1,0,0,.0001, 0,1,0,0, 0,0,1,0, 0,0,0,1)}",
         "<div id=s><div id=c><div id=a></div></div></div>");
  p.layoutOnly();
  p.box("s").scrollableArea()->setScrollOffset(gfx::Point(0, 20), layout::ScrollType::Programmatic);
  RefPtr<gfx::Bitmap> px = p.repaint();
  EXPECT_PIXEL(px, 30, 30, kRed);
  EXPECT_PIXEL(px, 75, 30, kWhite);     // the scroller clips the plane's output
  EXPECT_PIXEL(px, 30, 5, kWhite);
}

TEST(PaintTransforms, Preserve3dPlanesSortByDepth) {
  std::string nearZ = "matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,50,1)", farZ = "matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,-50,1)";
  Page p("#r{transform-style:preserve-3d;position:relative;width:100px;height:100px}.a{position:absolute;left:0;top:0;width:50px;height:50px}"
         "#n{background:#f00;transform:" + nearZ + "}#f{background:#00f;transform:" + farZ + ";left:20px}",
         "<div id=r><div id=n class=a></div><div id=f class=a></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 30, 25, kRed);       // z 50 in front of z -50, although it comes first in tree order
  PaintLayerTree layers;
  layers.update(*p.view);
  PropertyTrees trees;
  PaintPropertyTreeBuilder().update(*p.view, layers, trees);
  const BoxPaintProperties* r = trees.propertiesFor(p.box("r"));
  const BoxPaintProperties* n = trees.propertiesFor(p.box("n"));
  ASSERT_TRUE(r && n);
  EXPECT_TRUE(r->contextRoot);
  EXPECT_NE(r->contentsContext, 0u);
  EXPECT_EQ(n->renderingContext, r->contentsContext);
  EXPECT_TRUE(n->plane);
  EXPECT_FALSE(trees.transform(n->ownTransform).flattensInheritedTransform);
  // Reversed with a stacking order that fights it, still by depth.
  Page q("#r{transform-style:preserve-3d;position:relative;width:100px;height:100px}.a{position:absolute;left:0;top:0;width:50px;height:50px}"
         "#f{background:#00f;transform:" + farZ + ";left:20px;z-index:5}#n{background:#f00;transform:" + nearZ + "}",
         "<div id=r><div id=f class=a></div><div id=n class=a></div></div>");
  px = q.paint();
  EXPECT_PIXEL(px, 30, 25, kRed);
}

TEST(PaintTransforms, ParallelPlanesOrderBySideNotByCenter) {
  // A tilted stack (rotateX(20deg)): #b is the nearer plane, but #a's center lies further along the tilt, which brings it nearer
  // than #b's center. Where they overlap on screen #b must be on top.
  const double c = std::cos(20 * 3.14159265358979 / 180), s = std::sin(20 * 3.14159265358979 / 180);
  const std::string tilt = "matrix3d(1,0,0,0, 0," + std::to_string(c) + "," + std::to_string(s) + ",0, 0," + std::to_string(-s) + "," + std::to_string(c) + ",0, 0,0,0,1)";
  auto lift = [](int z) { return "matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0," + std::to_string(z) + ",1)"; };
  const std::string css = "#r{transform-style:preserve-3d;position:relative;width:100px;height:140px;transform-origin:0 0;transform:" + tilt + "}.p{position:absolute;left:0;width:100px}"
                          "#a{top:40px;height:100px;background:#f00;transform-origin:0 0;transform:" + lift(10) + "}#b{top:0;height:60px;background:#00f;transform-origin:0 0;transform:" + lift(20) + "}";
  for (const char* order : {"<div id=a class=p></div><div id=b class=p></div>", "<div id=b class=p></div><div id=a class=p></div>"}) {
    Page p(css, std::string("<div id=r>") + order + "</div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_PIXEL(px, 50, 42, kBlue);     // both planes cover it (a from y 34, b up to y 50)
    EXPECT_PIXEL(px, 50, 20, kBlue);     // only b
    EXPECT_PIXEL(px, 50, 80, kRed);      // only a
  }
  // Planes that cut through each other stay in center-depth order and are not split.
  const std::string cross = "#r{transform-style:preserve-3d;position:relative;width:100px;height:100px}.p{position:absolute;left:0;top:0;width:100px;height:100px}"
                            "#a{background:#f00;transform:matrix3d(1,0,.5,0, 0,1,0,0, -.5,0,1,0, 0,0,-1,1)}#b{background:#00f;transform:matrix3d(1,0,-.5,0, 0,1,0,0, .5,0,1,0, 0,0,1,1)}";
  Page q(cross, "<div id=r><div id=a class=p></div><div id=b class=p></div></div>");
  RefPtr<gfx::Bitmap> px = q.paint();
  EXPECT_PIXEL(px, 50, 50, kBlue);
}

TEST(PaintTransforms, GroupingPropertiesFlattenPreserve3d) {
  Page p("#r{transform-style:preserve-3d;opacity:.5;width:100px;height:100px}#c{width:10px;height:10px;transform:translateX(0)}", "<div id=r><div id=c></div></div>");
  p.layoutOnly();
  PaintLayerTree layers;
  layers.update(*p.view);
  PropertyTrees trees;
  PaintPropertyTreeBuilder().update(*p.view, layers, trees);
  const BoxPaintProperties* r = trees.propertiesFor(p.box("r"));
  ASSERT_TRUE(r);
  EXPECT_FALSE(r->contextRoot);
  EXPECT_EQ(r->contentsContext, 0u);
}

TEST(PaintTransforms, BackfaceHidden) {
  std::string flip = "matrix3d(-1,0,0,0, 0,1,0,0, 0,0,-1,0, 100,0,0,1)";   // rotateY(180deg) about x = 50
  Page p("#a{width:100px;height:50px;background:#f00;transform-origin:0 0;backface-visibility:hidden;transform:" + flip + "}"
         "#b{width:100px;height:50px;background:#0f0;transform-origin:0 0;transform:" + flip + "}"
         "#c{width:100px;height:50px;background:#00f;backface-visibility:hidden}"
         "#d{width:100px;height:50px;background:#ff0;transform-origin:0 0;backface-visibility:hidden;transform:scaleX(-1) translateX(-100px)}",
         "<div id=a></div><div id=b></div><div id=c></div><div id=d></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 50, 25, kWhite);     // turned away: gone
  EXPECT_PIXEL(px, 50, 75, kGreen);     // turned away but visible backface
  EXPECT_PIXEL(px, 50, 125, kBlue);     // not turned
  EXPECT_PIXEL(px, 50, 175, kYellow);   // a 2D mirror keeps the forward normal
}

TEST(PaintTransforms, BackfaceInsideARenderingContextUsesTheAccumulatedTransform) {
  std::string flip = "matrix3d(-1,0,0,0, 0,1,0,0, 0,0,-1,0, 100,0,0,1)";
  Page p("#r{transform-style:preserve-3d;transform-origin:0 0;transform:" + flip + ";width:100px;height:100px;position:relative}"
         "#a{position:absolute;left:0;top:0;width:100px;height:40px;background:#f00;backface-visibility:hidden}"
         "#b{position:absolute;left:0;top:50px;width:100px;height:40px;background:#0f0}",
         "<div id=r><div id=a></div><div id=b></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 50, 20, kWhite);
  EXPECT_PIXEL(px, 50, 70, kGreen);
}

TEST(PaintTransforms, SingularAndHugeMatricesDoNotCrash) {
  Page p("#a{transform:scale(0);width:50px;height:50px;background:#f00}#b{transform:scale(1e30);width:50px;height:50px;background:#f00;opacity:.5}"
         "#c{transform:translate(1e30px,1e30px);filter:blur(1e10px);width:50px;height:50px;background:#f00}"
         "#d{transform:matrix3d(0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0);width:50px;height:50px;background:#f00}"
         "#e{transform:matrix3d(1,0,0,1e30, 0,1,0,1e30, 0,0,1,0, 0,0,0,0);width:50px;height:50px;background:#f00}",
         "<div id=a>x</div><div id=b>x</div><div id=c>x</div><div id=d>x</div><div id=e>x</div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_TRUE(px != nullptr);
}

TEST(PaintTransforms, TallPlanesWithAShapeStayBounded) {
  // A plane far taller than a canvas may be, with a clip shape over all of it, and one whose matrix has no area at all.
  Page p("#a{width:50px;height:100000px;background:#f00;transform-origin:0 0;clip-path:inset(0);"
         "transform:matrix3d(1,0,0,.0001, 0,1,0,0, 0,0,1,0, 0,0,0,1)}", "<div id=a></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 10, 10, kRed);
  Page q("body{backdrop-filter:blur(4px);transform:matrix3d(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,0)}#a{height:100000px;background:#f00}", "<div id=a></div>");
  px = q.paint();
  EXPECT_PIXEL(px, 10, 10, kWhite);
}

// --- child frames, foreign content, raster ------------------------------------------------------------------------------

TEST(PaintFrames, ChildFrameListDrawsAtTheContentBox) {
  Page child("html{background:#0f0}#l{position:absolute;left:5px;top:5px;width:10px;height:10px;background:#f00;opacity:.5}", "<div id=l></div>");
  child.paint();
  RefPtr<const DisplayList> childList = child.list;
  Page p("iframe{position:absolute;left:30px;top:30px;width:50px;height:50px;border:5px solid #00f;padding:5px;opacity:.99}", "<iframe id=f></iframe>");
  p.options.childFrameList = [&](const layout::LayoutObject& owner) -> RefPtr<const DisplayList> {
    return &owner == p.el("f").layoutObject() ? childList : nullptr;
  };
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_EQ(countType(*p.list, DisplayItemType::DrawChildFrame), 1u);
  EXPECT_PIXEL(px, 75, 75, kGreen, 5);   // inside the content box (40, 40, 50, 50)
  EXPECT_PIXEL(px, 37, 37, kWhite, 5);   // the padding is not the frame's
  EXPECT_PIXEL(px, 92, 75, kWhite, 5);   // clipped at the content box
  // The child's own layer is placed in the frame, not at the root's origin.
  EXPECT_PIXEL(px, 50, 50, gfx::Color::fromRGBA8(128, 128, 0), 8);
}

TEST(PaintFrames, ForeignPainterDispatch) {
  struct Painter final : ForeignPainter {
    int calls = 0;
    void paint(const layout::LayoutObject&, layout::PhysicalOffset offset, PaintPhase phase, PaintContext& ctx) override {
      if (phase != PaintPhase::Foreground) return;
      ++calls;
      ctx.builder().fillRect(gfx::Rect(offset.left.toFloat(), offset.top.toFloat(), 10, 10), gfx::Paint::solid(kRed));
    }
    bool hitTest(const layout::LayoutObject&, gfx::LayoutPoint, const HitTestRequest&, HitTestResult&) override { return false; }
    gfx::Rect inkOverflow(const layout::LayoutObject&) const override { return {}; }
  } painter;
  registerForeignPainter(AtomicString("http://www.w3.org/1999/xhtml"), &painter);
  {
    Page p("#r{width:50px;height:50px;margin:20px}", "<div id=r></div>");
    RefPtr<gfx::Bitmap> px = p.paint();
    EXPECT_GE(painter.calls, 1);
    EXPECT_PIXEL(px, 25, 25, kRed);
  }
  registerForeignPainter(AtomicString("http://www.w3.org/1999/xhtml"), nullptr);
}

TEST(PaintRaster, NestedLayersAwayFromTheOrigin) {
  DisplayListBuilder b;
  LayerParams group;
  group.isolate = true;
  b.beginLayer(group);
  LayerParams inner;
  inner.blend = gfx::BlendMode::Multiply;
  b.beginLayer(inner);
  b.fillRect(gfx::Rect(100, 100, 50, 50), gfx::Paint::solid(kRed));
  b.endLayer();
  b.endLayer();
  RefPtr<gfx::Bitmap> px = raster(*b.finish(), 200, 200);
  EXPECT_PIXEL(px, 110, 110, kRed);
}

TEST(PaintRaster, DamageLimitsWhatIsPainted) {
  DisplayListBuilder b;
  b.fillRect(gfx::Rect(0, 0, 50, 50), gfx::Paint::solid(kRed));
  b.fillRect(gfx::Rect(60, 0, 40, 40), gfx::Paint::solid(kBlue));
  LayerParams half;
  half.opacity = 0.5f;
  b.beginLayer(half);
  b.fillRect(gfx::Rect(60, 60, 10, 10), gfx::Paint::solid(kGreen));
  b.fillRect(gfx::Rect(70, 70, 10, 10), gfx::Paint::solid(kGreen));
  b.endLayer();
  RefPtr<const DisplayList> list = b.finish();
  ::Canvas canvas(100, 100);
  gfx::ExtCanvas ext(canvas);
  ext.clear(gfx::Color::black());
  RasterOptions options;
  options.damage = gfx::IntRect(0, 0, 40, 100);
  rasterize(*list, ext, options);
  RefPtr<gfx::Bitmap> px = ext.readPixels(gfx::IntRect(0, 0, 100, 100));
  EXPECT_PIXEL(px, 20, 20, kRed);
  EXPECT_PIXEL(px, 70, 20, gfx::Color::black());   // untouched: neither its item nor the base background
  EXPECT_PIXEL(px, 20, 60, kWhite);                // the base background inside the damage
  EXPECT_PIXEL(px, 65, 65, gfx::Color::black());
}

TEST(PaintRaster, DeviceScaleMapsLayersMasksAndFilters) {
  DisplayListBuilder b;
  LayerParams layer;
  gfx::Path shape;
  shape.addRect(gfx::Rect(10, 10, 20, 20));
  layer.clipPath = shape;
  b.beginLayer(layer);
  b.fillRect(gfx::Rect(0, 0, 40, 40), gfx::Paint::solid(kRed));
  b.endLayer();
  RefPtr<gfx::Bitmap> px = raster(*b.finish(), 100, 100, 2);
  EXPECT_PIXEL(px, 25, 25, kRed);
  EXPECT_PIXEL(px, 15, 15, kWhite);
  EXPECT_PIXEL(px, 65, 25, kWhite);
}

TEST(PaintRaster, RasterMaskPlacedAtItsRect) {
  auto mask = makeRef<gfx::Bitmap>(2, 1);
  mask->row(0)[3] = 255;   // left half opaque, right half transparent
  DisplayListBuilder b;
  LayerParams layer;
  layer.mask = mask;
  layer.maskRect = gfx::Rect(20, 0, 40, 40);
  b.beginLayer(layer);
  b.fillRect(gfx::Rect(0, 0, 100, 40), gfx::Paint::solid(kRed));
  b.endLayer();
  RefPtr<gfx::Bitmap> px = raster(*b.finish(), 100, 50);
  EXPECT_PIXEL(px, 30, 20, kRed);
  EXPECT_PIXEL(px, 50, 20, kWhite);
  EXPECT_PIXEL(px, 10, 20, kWhite);    // nothing shows outside the mask's rect
}

TEST(PaintRaster, TiledImagesCoverLargeAreasWithTinyTiles) {
  auto bitmap = makeRef<gfx::Bitmap>(1, 1);
  bitmap->row(0)[0] = 255;
  bitmap->row(0)[3] = 255;
  DisplayListBuilder b;
  DrawImageTiledItem tiled;
  tiled.image = gfx::BitmapImage::create(bitmap);
  tiled.tile = gfx::Rect(0, 0, 1, 1);
  tiled.area = gfx::Rect(0, 0, 400, 400);
  b.drawImageTiled(tiled);
  RefPtr<gfx::Bitmap> px = raster(*b.finish(), 400, 400);
  EXPECT_PIXEL(px, 399, 399, kRed);    // 160,000 tiles
}

// srcset 2x and image-set(): a bitmap decoded for density 2 has half its pixel size as intrinsic size, and the whole
// bitmap still fills the box (it once sampled only the top-left quarter, so Retina pages showed cropped, blurry images).
TEST(PaintRaster, HighDensityImagesDrawTheWholeBitmap) {
  auto bitmap = makeRef<gfx::Bitmap>(4, 4);
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 4; ++x) {
      uint8_t* p = bitmap->row(y) + x * 4;
      p[x < 2 ? 0 : 1] = 255;   // left half red, right half green
      p[3] = 255;
    }
  RefPtr<gfx::BitmapImage> image = gfx::BitmapImage::create(bitmap);
  image->density = 2;
  DisplayListBuilder b;
  DrawImageItem item;
  item.image = image;
  item.dest = gfx::Rect(0, 0, 40, 40);
  b.drawImage(std::move(item));
  DrawImageTiledItem tiled;
  tiled.image = image;
  tiled.tile = gfx::Rect(0, 50, 20, 20);
  tiled.area = gfx::Rect(0, 50, 40, 20);
  b.drawImageTiled(tiled);
  RefPtr<gfx::Bitmap> px = raster(*b.finish(), 40, 70);
  EXPECT_PIXEL(px, 5, 20, kRed);
  EXPECT_PIXEL(px, 35, 20, kGreen);
  EXPECT_PIXEL(px, 35, 35, kGreen);
  EXPECT_PIXEL(px, 3, 60, kRed);     // each tile holds the whole bitmap
  EXPECT_PIXEL(px, 17, 60, kGreen);
  EXPECT_PIXEL(px, 23, 60, kRed);
  EXPECT_PIXEL(px, 37, 60, kGreen);
}

// A nest of full-screen groups must not take memory without limit (hostile pages): past the budget, groups draw on what is there.
RefPtr<gfx::Bitmap> rasterWithBudget(const DisplayList& list, int w, int h, float dsf, int64_t budget, int64_t* peak) {
  ::Canvas canvas(w, h);
  gfx::ExtCanvas ext(canvas);
  RasterOptions options;
  options.deviceScaleFactor = dsf;
  options.surfaceBudget = budget;
  options.peakSurfacePixels = peak;
  rasterize(list, ext, options);
  return ext.readPixels(gfx::IntRect(0, 0, w, h));
}

std::string nestedGroups(int levels, const std::string& inner) {
  std::string open, close;
  for (int i = 0; i < levels; ++i) {
    open += "<div class=g>";
    close += "</div>";
  }
  return open + inner + close;
}

TEST(PaintRaster, NestedFullViewportGroupsStayInsideTheSurfaceBudget) {
  constexpr int kLevels = 100;
  const std::string inner = "<div style='width:40px;height:40px;background:#00f'></div>";
  // Far past the budget on a large canvas at DSF 2 ...
  Page big(".g{opacity:.99;width:1280px;height:720px;background:rgba(255,0,0,.1)}", nestedGroups(kLevels, inner));
  big.view->setViewportSize({gfx::LayoutUnit(1280), gfx::LayoutUnit(720)});
  big.layoutOnly();
  RefPtr<const DisplayList> bigList = paintDocument(*big.view, big.options);
  EXPECT_EQ(countType(*bigList, DisplayItemType::BeginLayer), static_cast<size_t>(kLevels));
  int64_t bigPeak = 0;
  RefPtr<gfx::Bitmap> bigPx = rasterWithBudget(*bigList, 2560, 1440, 2, 0, &bigPeak);
  EXPECT_LE(bigPeak, surfacePixelBudget(2560, 1440));
  EXPECT_GE(bigPeak, int64_t{10} * 2560 * 1440);   // the budget is there to be used
  EXPECT_PIXEL(bigPx, 300, 300, gfx::Color::fromRGBA8(255, 19, 19), 8);   // .1 red in 100 groups of .99: a limit of .92 red on white
  EXPECT_PIXEL(bigPx, 40, 40, gfx::Color::fromRGBA8(162, 19, 105), 8);    // and .99^100 blue over it
  // ... and well inside it on a small one, where every group gets its surface: only the group semantics of the deepest
  // opacities are lost, which stays within what the page metric tolerates (most of the difference is 8-bit rounding, 100 times).
  Page small(".g{opacity:.99;width:200px;height:200px;background:rgba(255,0,0,.1)}", nestedGroups(kLevels, inner));
  small.layoutOnly();
  RefPtr<const DisplayList> smallList = paintDocument(*small.view, small.options);
  int64_t smallPeak = 0;
  RefPtr<gfx::Bitmap> smallPx = rasterWithBudget(*smallList, 200, 200, 1, 0, &smallPeak);
  EXPECT_GE(smallPeak, int64_t{kLevels} * 200 * 200);
  EXPECT_TRUE(near(bigPx->pixel(40, 40), smallPx->pixel(20, 20), 24)) << bigPx->pixel(40, 40).serialize() << " vs " << smallPx->pixel(20, 20).serialize();
  EXPECT_TRUE(near(bigPx->pixel(300, 300), smallPx->pixel(150, 150), 24)) << bigPx->pixel(300, 300).serialize() << " vs " << smallPx->pixel(150, 150).serialize();
}

TEST(PaintRaster, EveryKindOfNestedGroupStaysInsideTheSurfaceBudget) {
  const std::string flat3d = "transform:matrix3d(1,0,0,.00001, 0,1,0,0, 0,0,1,0, 0,0,0,1)";
  for (const std::string& effect : {std::string("isolation:isolate;mix-blend-mode:multiply"), std::string("clip-path:inset(1px)"), std::string("mask-image:linear-gradient(#000,#000)"),
                                    std::string("filter:blur(1px)"), std::string("backdrop-filter:blur(1px)"), std::string("-webkit-box-reflect:below"), flat3d}) {
    Page p(".g{" + effect + ";width:300px;height:200px;background:rgba(255,0,0,.01)}", nestedGroups(30, "<div style='width:40px;height:40px;background:#00f'></div>"));
    p.view->setViewportSize({gfx::LayoutUnit(300), gfx::LayoutUnit(200)});
    p.layoutOnly();
    RefPtr<const DisplayList> list = paintDocument(*p.view, p.options);
    const int64_t budget = int64_t{8} * 600 * 400;
    int64_t peak = 0;
    RefPtr<gfx::Bitmap> px = rasterWithBudget(*list, 600, 400, 2, budget, &peak);
    EXPECT_GT(peak, 0) << effect;
    EXPECT_LE(peak, budget) << effect;
    EXPECT_TRUE(px != nullptr) << effect;
  }
}

TEST(PaintRaster, OutputClipsOfNestedGroupsCountAgainstTheBudget) {
  // A plane under a rounded overflow clip keeps that clip's mask alive around its surface, one mask per level.
  const std::string flat3d = "transform:matrix3d(1,0,0,.00001, 0,1,0,0, 0,0,1,0, 0,0,0,1)";
  Page p(".g{overflow:hidden;border-radius:9px;" + flat3d + ";width:300px;height:200px;background:rgba(255,0,0,.01)}", nestedGroups(100, "<div style='width:40px;height:40px;background:#00f'></div>"));
  p.view->setViewportSize({gfx::LayoutUnit(300), gfx::LayoutUnit(200)});
  p.layoutOnly();
  RefPtr<const DisplayList> list = paintDocument(*p.view, p.options);
  size_t clips = countType(*list, DisplayItemType::ClipRoundedRect) + countType(*list, DisplayItemType::ClipPath);
  EXPECT_GE(clips, 99u);
  const int64_t budget = int64_t{4} * 600 * 400;
  int64_t peak = 0;
  RefPtr<gfx::Bitmap> px = rasterWithBudget(*list, 600, 400, 2, budget, &peak);
  EXPECT_GT(peak, budget / 2);
  EXPECT_LE(peak, budget);
  // In budget the corner of the outermost clip still shows.
  int64_t small = 0;
  px = rasterWithBudget(*list, 600, 400, 2, 0, &small);
  EXPECT_PIXEL(px, 1, 1, kWhite);
}

TEST(PaintRaster, ANestOfReflectionsReplaysItsContentAFewTimes) {
  Page p(".g{-webkit-box-reflect:below;width:100px;height:40px}#i{width:10px;height:10px;background:#00f}", nestedGroups(4, "<div id=i></div>"));
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 5, 5, kBlue);
  EXPECT_PIXEL(px, 5, 75, kBlue);        // the mirror of the outermost group
  // The content of every level past the limit is drawn once per enclosing replay, not once per pair of levels: 2^2 runs.
  Page q(".g{-webkit-box-reflect:below;width:100px;height:40px}#i{width:10px;height:10px;background:#00f}", nestedGroups(40, "<div id=i></div>"));
  px = q.paint();
  EXPECT_PIXEL(px, 5, 5, kBlue);
}

TEST(PaintRaster, GroupsPastTheBudgetKeepOpacityPlaneAndClipPath) {
  int64_t peak = -1;
  // Opacity falls on each item.
  Page a("#a{opacity:.5;width:50px;height:50px;background:#f00}#b{width:10px;height:10px;background:#00f}", "<div id=a><div id=b></div></div>");
  a.layoutOnly();
  RefPtr<gfx::Bitmap> px = rasterWithBudget(*paintDocument(*a.view, a.options), 200, 200, 1, 1, &peak);
  EXPECT_EQ(peak, 0);
  EXPECT_PIXEL(px, 30, 30, kHalfRedOnWhite, 4);
  // A plane keeps the 2D part of its matrix.
  Page b("#a{width:50px;height:50px;background:#f00;transform:matrix3d(1,0,0,.00001, 0,1,0,0, 0,0,1,0, 60,0,0,1)}", "<div id=a></div>");
  b.layoutOnly();
  px = rasterWithBudget(*paintDocument(*b.view, b.options), 200, 200, 1, 1, &peak);
  EXPECT_PIXEL(px, 10, 10, kWhite);
  EXPECT_PIXEL(px, 80, 10, kRed);
  // A clip path clips while the budget has room for its coverage mask, a quarter of a surface.
  Page c("#a{clip-path:inset(10px);width:50px;height:50px;background:#00f}#b{width:50px;height:50px;background:#00f}", "<div id=a><div id=b></div></div>");
  c.layoutOnly();
  RefPtr<const DisplayList> list = paintDocument(*c.view, c.options);
  px = rasterWithBudget(*list, 200, 200, 1, 1000, &peak);
  EXPECT_GT(peak, 0);
  EXPECT_LE(peak, 1000);
  EXPECT_PIXEL(px, 5, 5, kWhite);
  EXPECT_PIXEL(px, 25, 25, kBlue);
  px = rasterWithBudget(*list, 200, 200, 1, 1, &peak);
  EXPECT_EQ(peak, 0);
  EXPECT_PIXEL(px, 5, 5, kBlue);
}

TEST(PaintDisplayList, OutputClipWrapsTheLayerAndContentClipsStayInside) {
  PropertyTrees trees;
  uint32_t outer = trees.addClip(ClipNode{0, 0, gfx::RoundedRect{gfx::Rect(0, 0, 50, 50), {}, {}, {}, {}}, std::nullopt});
  uint32_t inner = trees.addClip(ClipNode{outer, 0, gfx::RoundedRect{gfx::Rect(10, 10, 20, 20), {}, {}, {}, {}}, std::nullopt});
  DisplayListBuilder b(&trees);
  b.setState(PropertyTreeState{0, outer, 0});
  LayerParams layer;
  layer.isolate = true;
  LayerPlacement placement;
  placement.applyOutputClip = true;
  b.beginLayer(layer, placement);
  b.setState(PropertyTreeState{0, inner, 0});
  b.fillRect(gfx::Rect(0, 0, 100, 100), gfx::Paint::solid(kRed));
  b.endLayer();
  RefPtr<const DisplayList> list = b.finish();
  // Save, ClipRect(outer), BeginLayer, Save, ClipRect(inner), FillRect, Restore, EndLayer, Restore.
  ASSERT_EQ(list->items().size(), 9u);
  EXPECT_EQ(std::get<ClipRectItem>(list->items()[1]).rect, gfx::Rect(0, 0, 50, 50));
  EXPECT_EQ(typeOf(list->items()[2]), DisplayItemType::BeginLayer);
  EXPECT_EQ(std::get<ClipRectItem>(list->items()[4]).rect, gfx::Rect(10, 10, 20, 20));
  EXPECT_EQ(typeOf(list->items()[8]), DisplayItemType::Restore);
  EXPECT_EQ(std::get<BeginLayerItem>(list->items()[2]).params.bounds, gfx::Rect(9, 9, 22, 22));
  EXPECT_EQ(list->bounds(), gfx::Rect(9, 9, 22, 22));
}

TEST(PaintDisplayList, PlaneRecordsInItsOwnSpace) {
  PropertyTrees trees;
  TransformNode t;
  t.matrix = gfx::Transform::translation(100, 0);
  uint32_t plane = trees.addTransform(t);
  TransformNode child;
  child.parent = plane;
  child.matrix = gfx::Transform::translation(5, 0);
  uint32_t inPlane = trees.addTransform(child);
  DisplayListBuilder b(&trees);
  b.setState(PropertyTreeState{plane, 0, 0});
  LayerParams layer;
  layer.transform3d = trees.transformToAncestor(plane, 0);
  LayerPlacement placement;
  placement.plane = plane;
  b.beginLayer(layer, placement);
  EXPECT_EQ(b.plane(), plane);
  b.fillRect(gfx::Rect(0, 0, 10, 10), gfx::Paint::solid(kRed));   // no Transform: this is the plane's space
  b.setState(PropertyTreeState{inPlane, 0, 0});
  b.fillRect(gfx::Rect(0, 0, 10, 10), gfx::Paint::solid(kBlue));  // relative to the plane, not to the root
  b.endLayer();
  EXPECT_EQ(b.plane(), 0u);
  RefPtr<const DisplayList> list = b.finish();
  EXPECT_EQ(std::get<BeginLayerItem>(list->items()[0]).params.bounds, gfx::Rect(-1, -1, 17, 12));
  EXPECT_EQ(list->bounds(), gfx::Rect(99, -1, 17, 12));
  EXPECT_EQ(std::get<TransformItem>(list->items()[3]).transform, gfx::AffineTransform::translation(5, 0));
  RefPtr<gfx::Bitmap> px = raster(*list, 200, 20);
  EXPECT_PIXEL(px, 102, 5, kRed);
  EXPECT_PIXEL(px, 112, 5, kBlue);
}

TEST(PaintDisplayList, CullingThroughStatesAndLocalTransforms) {
  PropertyTrees trees;
  uint32_t clip = trees.addClip(ClipNode{0, 0, gfx::RoundedRect{gfx::Rect(0, 0, 10, 10), {}, {}, {}, {}}, std::nullopt});
  DisplayListBuilder b(&trees);
  b.setState(PropertyTreeState{0, clip, 0});
  b.fillRect(gfx::Rect(100, 100, 5, 5), gfx::Paint::solid(kRed));   // outside the clip: no item, and no state items either
  b.fillRect(gfx::Rect(1, 1, 5, 5), gfx::Paint::solid(kRed));
  b.save();
  b.transform(gfx::AffineTransform::translation(200, 0));
  b.fillRect(gfx::Rect(0, 0, 5, 5), gfx::Paint::solid(kRed));       // moved out by a painter's transform
  b.restore();
  RefPtr<const DisplayList> list = b.finish();
  EXPECT_EQ(countType(*list, DisplayItemType::FillRect), 1u);
  EXPECT_EQ(countType(*list, DisplayItemType::ClipRect), 1u);
}

TEST(PaintDisplayList, InvisibleAndEmptyGroupsAreDropped) {
  DisplayListBuilder b;
  LayerParams zero;
  zero.opacity = 0;
  b.beginLayer(zero);
  b.fillRect(gfx::Rect(0, 0, 10, 10), gfx::Paint::solid(kRed));
  b.endLayer();
  LayerParams empty;
  empty.clipPath = gfx::Path();
  b.beginLayer(empty);
  b.fillRect(gfx::Rect(0, 0, 10, 10), gfx::Paint::solid(kRed));
  b.endLayer();
  EXPECT_EQ(b.finish()->items().size(), 0u);
  // A backdrop filter paints with nothing inside it.
  DisplayListBuilder c;
  LayerParams backdrop;
  gfx::FilterOp invert;
  invert.kind = gfx::FilterOp::Kind::Invert;
  invert.amount = 1;
  backdrop.backdropFilters.push_back(invert);
  backdrop.keepWhenEmpty = true;
  backdrop.bounds = gfx::Rect(0, 0, 10, 10);
  c.beginLayer(backdrop);
  c.endLayer();
  EXPECT_EQ(c.finish()->items().size(), 2u);
}

TEST(PaintDocument, ContentVisibilityHiddenSkipsTheContents) {
  Page p("#a{content-visibility:hidden;width:50px;height:50px;background:#00f}#c{height:10px;background:#f00}#d{position:absolute;left:100px;top:0;width:10px;height:10px;background:#f00}", "<div id=a><div id=c></div><div id=d></div></div>");
  RefPtr<gfx::Bitmap> px = p.paint();
  EXPECT_PIXEL(px, 10, 5, kBlue);
  EXPECT_PIXEL(px, 105, 5, kWhite);
}
