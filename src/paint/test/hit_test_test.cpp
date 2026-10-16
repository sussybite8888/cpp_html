// Unit tests for the wave-0 hit-test stub: the point is mapped through the property trees and the deepest box under
// it wins, in reverse paint order.
#include <functional>

#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "paint/hit_test/hit_test.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using style::ComputedStyleBuilder;
using style::Length;

namespace {

struct HitDoc {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  explicit HitDoc(const char16_t* markup) {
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
  ~HitDoc() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  dom::Element* el(const char* id) { return doc->getElementById(AtomicString(id)); }
  void restyle(dom::Element& e, const std::function<void(ComputedStyleBuilder&)>& f) {
    ComputedStyleBuilder b(*e.computedStyle());
    f(b);
    e.setComputedStyle(b.build());
  }
  void build() {
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  dom::Element* hit(double x, double y) {
    paint::HitTestResult r;
    paint::hitTest(*view, {gfx::LayoutUnit(x), gfx::LayoutUnit(y)}, paint::HitTestRequest{}, r);
    return r.innerElement;
  }
};

}  // namespace

TEST(PaintHitTest, DeepestBoxAndPositionedOrder) {
  HitDoc d(u"<!doctype html><html><body><div id=outer><div id=inner></div></div><div id=abs></div></body></html>");
  d.restyle(*d.el("outer"), [](ComputedStyleBuilder& b) { b.setHeight(Length::fixed(50)); });
  d.restyle(*d.el("inner"), [](ComputedStyleBuilder& b) {
    b.setWidth(Length::fixed(20));
    b.setHeight(Length::fixed(20));
  });
  d.restyle(*d.el("abs"), [](ComputedStyleBuilder& b) {
    b.setPosition(style::EPosition::Absolute);
    b.setLeft(Length::fixed(10));
    b.setTop(Length::fixed(10));
    b.setWidth(Length::fixed(5));
    b.setHeight(Length::fixed(5));
  });
  d.build();
  EXPECT_EQ(d.hit(15, 5), d.el("inner"));
  EXPECT_EQ(d.hit(12, 12), d.el("abs"));      // positioned content is above normal flow
  EXPECT_EQ(d.hit(40, 30), d.el("outer"));
  EXPECT_EQ(paint::elementFromPoint(*d.doc, 40, 30), d.el("outer"));
  EXPECT_EQ(paint::elementFromPoint(*d.doc, 50, 90), d.doc->documentElement());   // nothing but the canvas
  EXPECT_EQ(paint::elementFromPoint(*d.doc, -1, 5), nullptr);                     // outside the viewport
  std::vector<dom::Element*> all = paint::elementsFromPoint(*d.doc, 12, 12);
  ASSERT_GE(all.size(), 2u);
  EXPECT_EQ(all.front(), d.el("abs"));
  EXPECT_EQ(all.back(), d.doc->documentElement());
}
