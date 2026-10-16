// Unit tests for the wave-0 paint core (WORKPLAN.md w0-paint acceptance): display list building and raster, property
// tree state materialization, opacity folding and culling, and document painting through the PaintLayer tree and
// property trees (effects along layout-tree ancestry, clips along the containing-block chain).
#include <cmath>
#include <functional>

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
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/display_list.h"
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
