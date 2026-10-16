// Unit tests for the wave-0 layout pipeline (WORKPLAN.md w0-layout acceptance): block stacking with margin
// collapsing, the geometry mapper through 2D transforms, paint-only style changes without relayout, the layout JSON
// schema, inline fragments and the destruction invariant.
#include <set>

#include "base/exception_state.h"
#include "css/values/css_value.h"
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "layout/cssom_view.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/layout_json.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::layout;
using style::ComputedStyleBuilder;
using style::Length;

namespace {

struct Fixture {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<LayoutView> view;
  explicit Fixture(const char16_t* markup) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(markup, url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<style::StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
    (void)engine->takeRecalcChanges();
    view = std::make_unique<LayoutView>(*doc, *engine);
    view->setViewportSize({LayoutUnit(800), LayoutUnit(600)});
    // Deterministic geometry independent of the UA sheet: no margins on html/body.
    restyle(*doc->documentElement(), [](ComputedStyleBuilder& b) { zeroMargins(b); });
    if (dom::Element* body = doc->body()) restyle(*body, [](ComputedStyleBuilder& b) { zeroMargins(b); });
  }
  ~Fixture() {
    view.reset();
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  static void zeroMargins(ComputedStyleBuilder& b) {
    b.setMarginTop(Length::fixed(0));
    b.setMarginRight(Length::fixed(0));
    b.setMarginBottom(Length::fixed(0));
    b.setMarginLeft(Length::fixed(0));
  }
  dom::Element& el(const char* id) { return *doc->getElementById(AtomicString(id)); }
  void restyle(dom::Element& e, const std::function<void(ComputedStyleBuilder&)>& f) {
    ComputedStyleBuilder b(*e.computedStyle());
    f(b);
    e.setComputedStyle(b.build());
  }
  void restyle(const char* id, const std::function<void(ComputedStyleBuilder&)>& f) { restyle(el(id), f); }
  void build() {
    view->treeBuilder().rebuildAll(*doc);
    view->layout();
  }
  LayoutBox& box(const char* id) { return static_cast<LayoutBox&>(*el(id).layoutObject()); }
};

RefPtr<const css::CSSValue> translateValue(double x, double y) {
  css::CSSValueVector args{css::CSSNumericValue::create(x, css::Unit::Px),
                           css::CSSNumericValue::create(y, css::Unit::Px)};
  css::CSSValueVector list{css::CSSFunctionValue::create(css::FunctionName::Translate, std::move(args))};
  return css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(list));
}

}  // namespace

TEST(LayoutGeometry, WritingModeConverterRoundTrips) {
  for (WritingMode m : {WritingMode::HorizontalTb, WritingMode::VerticalRl, WritingMode::VerticalLr,
                        WritingMode::SidewaysRl, WritingMode::SidewaysLr}) {
    for (TextDirection d : {TextDirection::Ltr, TextDirection::Rtl}) {
      WritingModeConverter c({m, d}, {LayoutUnit(100), LayoutUnit(50)});
      LogicalOffset o{LayoutUnit(7), LayoutUnit(3)};
      PhysicalSize inner{LayoutUnit(10), LayoutUnit(5)};
      EXPECT_EQ(c.toLogical(c.toPhysical(o, inner), inner), o);
      BoxStrut s{LayoutUnit(1), LayoutUnit(2), LayoutUnit(3), LayoutUnit(4)};
      EXPECT_EQ(s.toPhysical({m, d}).toLogical({m, d}), s);
    }
  }
  WritingModeConverter rl({WritingMode::VerticalRl, TextDirection::Ltr}, {LayoutUnit(100), LayoutUnit(50)});
  EXPECT_EQ(rl.toPhysical({LayoutUnit(0), LayoutUnit(0)}, {LayoutUnit(10), LayoutUnit(5)}).left, LayoutUnit(90));
}

TEST(LayoutBlock, ThreeStackedFixedHeightDivs) {
  Fixture f(u"<!doctype html><html><body><div id=a></div><div id=b></div><div id=c></div></body></html>");
  const float heights[] = {50, 30, 20};
  const char* ids[] = {"a", "b", "c"};
  for (int i = 0; i < 3; ++i) {
    f.restyle(ids[i], [&](ComputedStyleBuilder& b) {
      b.setHeight(Length::fixed(heights[i]));
      b.setMarginTop(Length::fixed(10));
      b.setMarginBottom(Length::fixed(10));
    });
  }
  f.build();
  LayoutBox& body = static_cast<LayoutBox&>(*f.doc->body()->layoutObject());
  // CSS 2.1 §8.3.1: a's top margin collapses through body; siblings collapse to 10px; c's bottom margin through body.
  EXPECT_EQ(body.offsetInContainerFragment(0), (PhysicalOffset{LayoutUnit(0), LayoutUnit(10)}));
  EXPECT_EQ(f.box("a").offsetInContainerFragment(0), (PhysicalOffset{LayoutUnit(0), LayoutUnit(0)}));
  EXPECT_EQ(f.box("b").offsetInContainerFragment(0), (PhysicalOffset{LayoutUnit(0), LayoutUnit(60)}));
  EXPECT_EQ(f.box("c").offsetInContainerFragment(0), (PhysicalOffset{LayoutUnit(0), LayoutUnit(100)}));
  EXPECT_EQ(f.box("b").fragmentContainer(), &body);
  EXPECT_EQ(body.size().height, LayoutUnit(120));
  EXPECT_EQ(f.box("a").size().width, LayoutUnit(800));
  RefPtr<dom::DOMRect> r = getBoundingClientRect(f.el("b"));
  EXPECT_EQ(r->x(), 0.0);
  EXPECT_EQ(r->y(), 70.0);
  EXPECT_EQ(r->width(), 800.0);
  EXPECT_EQ(r->height(), 30.0);
  EXPECT_EQ(offsetTop(f.el("c")), 110.0);
  EXPECT_EQ(fragmentOffsetInRoot(f.box("c"), 0).top, LayoutUnit(110));
}

TEST(LayoutGeometryMapper, MapsTranslatedBox) {
  Fixture f(u"<!doctype html><html><body><div id=t></div></body></html>");
  f.restyle("t", [](ComputedStyleBuilder& b) {
    b.setWidth(Length::fixed(100));
    b.setHeight(Length::fixed(20));
    b.setTransform(style::StyleValueRef(translateValue(10, 5)));
  });
  f.build();
  gfx::Transform t = transformForBox(f.box("t"));
  EXPECT_FALSE(t.isIdentity());
  RefPtr<dom::DOMRect> r = getBoundingClientRect(f.el("t"));
  EXPECT_EQ(r->x(), 10.0);
  EXPECT_EQ(r->y(), 5.0);
  EXPECT_EQ(r->width(), 100.0);
  EXPECT_EQ(r->height(), 20.0);
  // offset* ignore transforms (CSSOM View §7).
  EXPECT_EQ(offsetLeft(f.el("t")), 0.0);
}

TEST(LayoutInvalidation, PaintOnlyChangeKeepsTheCachedResult) {
  Fixture f(u"<!doctype html><html><body><div id=p></div></body></html>");
  f.restyle("p", [](ComputedStyleBuilder& b) {
    b.setHeight(Length::fixed(40));
    b.setColor(style::StyleColor::absolute(gfx::Color(1, 0, 0)));
  });
  f.build();
  LayoutBox& box = f.box("p");
  const LayoutResult* before = box.layoutResults()[0].get();
  const PhysicalBoxFragment* rootBefore = f.view->rootFragment();
  std::shared_ptr<const style::ComputedStyle> old = box.styleRef();
  ComputedStyleBuilder b(*old);
  b.setColor(style::StyleColor::absolute(gfx::Color(0, 0, 1)));
  std::shared_ptr<const style::ComputedStyle> blue = b.build();
  style::StyleDifference diff = old->diff(*blue);
  EXPECT_FALSE(diff.layout);
  EXPECT_FALSE(diff.reattach);
  box.setStyle(blue, diff);
  EXPECT_FALSE(box.needsLayout());
  EXPECT_TRUE(box.needsPaint());
  f.view->layout();
  EXPECT_EQ(box.layoutResults()[0].get(), before);
  EXPECT_EQ(f.view->rootFragment(), rootBefore);
  EXPECT_EQ(box.firstFragment()->style().color().absoluteColor(), gfx::Color(0, 0, 1));
}

TEST(LayoutInvalidation, LayoutChangeAndRemovalInvalidateCaches) {
  Fixture f(u"<!doctype html><html><body><div id=a></div><div id=b></div></body></html>");
  f.restyle("a", [](ComputedStyleBuilder& b) { b.setHeight(Length::fixed(10)); });
  f.restyle("b", [](ComputedStyleBuilder& b) { b.setHeight(Length::fixed(10)); });
  f.build();
  LayoutBox& a = f.box("a");
  std::shared_ptr<const style::ComputedStyle> old = a.styleRef();
  ComputedStyleBuilder b(*old);
  b.setHeight(Length::fixed(25));
  std::shared_ptr<const style::ComputedStyle> taller = b.build();
  a.setStyle(taller, old->diff(*taller));
  EXPECT_TRUE(a.needsLayout());
  f.view->layout();
  EXPECT_EQ(f.box("b").offsetInContainerFragment(0).top, LayoutUnit(25));
  // Destruction invariant: detaching a box clears every ancestor's cached result.
  f.view->treeBuilder().detachSubtree(f.el("a"));
  EXPECT_EQ(f.el("a").layoutObject(), nullptr);
  EXPECT_EQ(f.view->rootFragment(), nullptr);
  f.view->layout();
  EXPECT_EQ(f.box("b").offsetInContainerFragment(0).top, LayoutUnit(0));
}

TEST(LayoutInline, TextFragmentsAndRefs) {
  Fixture f(u"<!doctype html><html><body><div id=d>Hello   world</div><div id=e><span id=s>ab<br>cd</span></div>"
            u"</body></html>");
  f.build();
  dom::Node* text = f.el("d").firstChild();
  ASSERT_TRUE(text && text->layoutObject());
  const auto& lt = static_cast<const LayoutText&>(*text->layoutObject());
  ASSERT_EQ(lt.fragmentRefs().size(), size_t(1));
  PhysicalRect rect;
  const PhysicalFragment* frag = resolveInlineFragmentRef(lt.fragmentRefs()[0], &rect);
  ASSERT_TRUE(frag && frag->isText());
  const auto& tf = static_cast<const PhysicalTextFragment&>(*frag);
  EXPECT_EQ(String(tf.text()), String("Hello world"));  // CSS Text 3 §4.1.1 collapsing
  EXPECT_EQ(tf.itemsData()->offsetMapping->domOffsetFor(lt, tf.endOffset(), false), 13u);
  // The span is split by the forced break into one inline box fragment per line.
  RefPtr<dom::DOMRectList> rects = getClientRects(f.el("s"));
  EXPECT_EQ(rects->length(), 2u);
  if (rects->length() == 2) {
    EXPECT_TRUE(rects->item(1)->y() > rects->item(0)->y());
  }
}

TEST(LayoutJson, SchemaRoundTrips) {
  Fixture f(u"<!doctype html><html><head><title>T</title></head><body><div id=main class='card wide'>Hello world"
            u"</div><span id=s>ab<br>cd</span><div id=sc></div><iframe id=fr></iframe></body></html>");
  {
    ExceptionState es;
    RefPtr<dom::Element> svg =
        f.doc->createElementNS(AtomicString("http://www.w3.org/2000/svg"), AtomicString("svg"), es);
    f.doc->body()->appendChild(svg, es);
    f.engine->recalcStyle();
    (void)f.engine->takeRecalcChanges();
  }
  f.restyle("sc", [](ComputedStyleBuilder& b) {
    b.setHeight(Length::fixed(10));
    b.setOverflowX(style::EOverflow::Hidden);
    b.setOverflowY(style::EOverflow::Hidden);
  });
  {
    ComputedStyleBuilder b = ComputedStyleBuilder::inheriting(*f.el("main").computedStyle());
    b.setDisplay(style::EDisplay::Inline);
    css::CSSValueVector items{css::CSSStringValue::create(String("x"))};
    auto list = css::CSSValueList::create(css::CSSValueList::Separator::Space, std::move(items));
    b.setContent(style::StyleValueRef(std::move(list)));
    f.el("main").setPseudoElementStyle(dom::PseudoKey(dom::PseudoId::Before), b.build());
  }
  f.build();
  LayoutJsonPageInfo info;
  info.url = String("about:blank");
  info.viewportWidth = 800;
  info.viewportHeight = 600;
  LayoutJsonOptions options;
  options.includeFonts = true;
  options.includeShadow = true;
  options.dumpChildFrame = [](const dom::Element&) {
    JsonValue frame = JsonValue::object();
    frame.set("document", JsonValue::object());
    frame.set("nodes", JsonValue::array());
    frame.set("frames", JsonValue::array());
    return frame;
  };
  JsonValue json = dumpLayoutJson(*f.doc, *f.view, info, options);
  std::string text = serializeLayoutJson(json);
  std::string error;
  std::optional<JsonValue> parsed = JsonValue::parse(text, &error);
  ASSERT_TRUE(parsed.has_value()) << error;
  const JsonValue& root = *parsed;
  for (const char* key : {"format", "version", "generator", "url", "viewport", "document", "styleProperties", "nodes",
                          "frames"})
    EXPECT_TRUE(root.has(key)) << key;
  EXPECT_EQ(root["format"].asString(), std::string("cpp_html-layout"));
  EXPECT_EQ(root["version"].asInt(), 1);
  for (const char* key : {"width", "height", "deviceScaleFactor"}) EXPECT_TRUE(root["viewport"].has(key)) << key;
  for (const char* key : {"scrollWidth", "scrollHeight", "scrollX", "scrollY", "compatMode", "title"})
    EXPECT_TRUE(root["document"].has(key)) << key;
  EXPECT_EQ(root["styleProperties"].size(), size_t(36));
  std::set<std::string> nodeKeys, textKeys, pseudoKeys;
  const JsonValue& nodes = root["nodes"];
  for (size_t i = 0; i < nodes.size(); ++i) {
    for (const auto& [k, v] : nodes[i].asObject()) nodeKeys.insert(k);
    EXPECT_EQ(nodes[i]["index"].asInt(), static_cast<int>(i));
    if (nodes[i].has("text"))
      for (const auto& [k, v] : nodes[i]["text"][0].asObject()) textKeys.insert(k);
    if (nodes[i].has("pseudo"))
      for (const auto& [k, v] : nodes[i]["pseudo"][0].asObject()) pseudoKeys.insert(k);
  }
  for (const char* key : {"index", "parent", "path", "tag", "ns", "id", "class", "box", "rects", "scroll", "style",
                          "text", "pseudo"})
    EXPECT_TRUE(nodeKeys.count(key)) << key;
  for (const char* key : {"child", "length", "fragments"}) EXPECT_TRUE(textKeys.count(key)) << key;
  for (const char* key : {"type", "box", "text"}) EXPECT_TRUE(pseudoKeys.count(key)) << key;
  EXPECT_EQ(nodes[0]["path"].asString(), std::string("/html[1]"));
  EXPECT_EQ(nodes[0]["parent"].asInt(), -1);
  EXPECT_TRUE(root["frames"][0].has("ownerIndex"));
  // One node per line.
  size_t lines = std::count(text.begin(), text.end(), '\n');
  EXPECT_TRUE(lines >= nodes.size() + 1);
}
