// Unit tests for the wave-0 style module: CascadePriority encoding (docs/design/style.md §4), the stub StyleEngine,
// the generated ComputedStyle and the computed-value serializations.
#include "dom/document.h"
#include "dom/element.h"
#include "framework/test.h"
#include "html/elements/html_element.h"
#include "html/parser/html_parser.h"
#include "style/cascade.h"
#include "style/computed/computed_style_declaration.h"
#include "style/computed_style.h"
#include "style/style_engine.h"

using namespace web;
using namespace web::style;

namespace {

CascadePriority author(bool important, uint16_t layer = CascadePriority::kUnlayered, bool isInline = false,
                       uint16_t context = 0xFFFF, uint32_t position = 0) {
  return CascadePriority::make(CascadeOrigin::Author, important, context, isInline, false, false, layer,
                               CascadePriority::kUnscoped, position);
}

struct EngineFixture {
  RefPtr<dom::Document> doc;
  std::unique_ptr<StyleEngine> engine;
  explicit EngineFixture(const char16_t* markup) {
    html::registerHTMLElements();
    doc = html::parseHTMLString(markup, url::URL::parse(std::string_view("about:blank")));
    engine = std::make_unique<StyleEngine>(*doc);
    doc->setRenderingHost(engine.get());
    doc->setSelectorEngine(engine.get());
    engine->recalcStyle();
  }
  ~EngineFixture() {
    doc->setRenderingHost(nullptr);
    doc->setSelectorEngine(nullptr);
  }
  const ComputedStyle& style(const char* id) const {
    dom::Element* e = doc->getElementById(AtomicString(id));
    EXPECT_TRUE(e && e->computedStyle()) << id;
    return e && e->computedStyle() ? *e->computedStyle() : *ComputedStyle::initialStyle();
  }
};

}  // namespace

TEST(CascadePriority, LayeredImportantBeatsUnlayeredImportantWhichBeatsInlineNormal) {
  CascadePriority layeredImportant = author(true, 0);
  CascadePriority unlayeredImportant = author(true);
  CascadePriority inlineNormal = author(false, CascadePriority::kUnlayered, true);
  EXPECT_TRUE(unlayeredImportant < layeredImportant);
  EXPECT_TRUE(inlineNormal < unlayeredImportant);
  EXPECT_TRUE(layeredImportant.isImportant());
  EXPECT_FALSE(inlineNormal.isImportant());
  EXPECT_TRUE(layeredImportant.origin() == CascadeOrigin::Author);
}

TEST(CascadePriority, InlineNormalBeatsMoreSpecificRules) {
  // Specificity is folded into position: the more specific rules have higher positions, yet still lose.
  CascadePriority inlineNormal = author(false, CascadePriority::kUnlayered, true, 0xFFFF, 0);
  CascadePriority unlayeredRule = author(false, CascadePriority::kUnlayered, false, 0xFFFF, 1000);
  CascadePriority layeredRule = author(false, 0, false, 0xFFFF, 1000);
  EXPECT_TRUE(unlayeredRule < inlineNormal);
  EXPECT_TRUE(layeredRule < inlineNormal);
  EXPECT_TRUE(layeredRule < unlayeredRule);  // normal: unlayered wins over layered
}

TEST(CascadePriority, InnerShadowContextWinsForImportantAndLosesForNormal) {
  const uint16_t outer = CascadePriority::treeContextOrderForDepth(0);
  const uint16_t inner = CascadePriority::treeContextOrderForDepth(1);
  EXPECT_TRUE(author(true, CascadePriority::kUnlayered, false, outer) <
              author(true, CascadePriority::kUnlayered, false, inner));
  EXPECT_TRUE(author(false, CascadePriority::kUnlayered, false, inner) <
              author(false, CascadePriority::kUnlayered, false, outer));
}

TEST(CascadePriority, OriginsAndPosition) {
  auto make = [](CascadeOrigin o, bool important, uint32_t pos = 0) {
    return CascadePriority::make(o, important, 0xFFFF, false, false, false, CascadePriority::kUnlayered,
                                 CascadePriority::kUnscoped, pos);
  };
  EXPECT_TRUE(make(CascadeOrigin::UserAgent, false) < make(CascadeOrigin::Author, false));
  EXPECT_TRUE(make(CascadeOrigin::Author, true) < make(CascadeOrigin::UserAgent, true));
  EXPECT_TRUE(make(CascadeOrigin::Animation, false) < make(CascadeOrigin::Author, true));
  EXPECT_TRUE(make(CascadeOrigin::UserAgent, true) < make(CascadeOrigin::Transition, false));
  EXPECT_TRUE(make(CascadeOrigin::Author, false, 1) < make(CascadeOrigin::Author, false, 2));
  EXPECT_TRUE(make(CascadeOrigin::UserAgent, true).origin() == CascadeOrigin::UserAgent);
}

TEST(ComputedStyle, InitialValuesAndCopyOnWrite) {
  const ComputedStyle& initial = *ComputedStyle::initialStyle();
  EXPECT_TRUE(initial.display() == EDisplay::Inline);
  EXPECT_TRUE(initial.width().isAuto());
  EXPECT_TRUE(initial.maxWidth().isNone());
  EXPECT_EQ(initial.opacity(), 1.0f);
  EXPECT_EQ(initial.borderTopWidth(), 3.0f);
  ComputedStyleBuilder builder(initial);
  builder.setWidth(Length::fixed(10));
  auto built = builder.build();
  EXPECT_TRUE(built->width() == Length::fixed(10));
  EXPECT_TRUE(initial.width().isAuto());
  EXPECT_TRUE(built->inheritedDataShared(initial));
  StyleDifference d = built->diff(initial);
  EXPECT_TRUE(d.layout);
  EXPECT_FALSE(d.reattach);
}

TEST(StyleEngine, ResolvesInlineStyle) {
  EngineFixture f(u"<!DOCTYPE html><div id=d style=\"display:block; width: 10px\"></div><span id=s></span>");
  const ComputedStyle& div = f.style("d");
  EXPECT_TRUE(div.display() == EDisplay::Block);
  EXPECT_TRUE(div.width() == Length::fixed(10));
  EXPECT_TRUE(f.style("s").display() == EDisplay::Inline);
}

TEST(StyleEngine, UserAgentAndAuthorSheets) {
  EngineFixture f(u"<!DOCTYPE html><style>#p { color: #008000; margin-left: 4px } p { margin-left: 1px }"
                  u"</style><p id=p>x</p><ul><li id=li>y</li></ul>");
  dom::Element* head = f.doc->documentElement()->firstElementChild();
  ASSERT_TRUE(head && head->computedStyle());
  EXPECT_TRUE(head->computedStyle()->isDisplayNone());  // html.css: head { display: none }
  const ComputedStyle& p = f.style("p");
  EXPECT_TRUE(p.display() == EDisplay::Block);
  EXPECT_TRUE(p.marginLeft() == Length::fixed(4));  // id beats type selector
  EXPECT_TRUE(p.color().resolve(gfx::Color::black()) == gfx::Color::fromRGBA8(0, 128, 0));
  EXPECT_TRUE(f.style("li").display() == EDisplay::ListItem);
  EXPECT_TRUE(f.doc->body()->computedStyle()->marginTop() == Length::fixed(8));  // body { margin: 8px }
}

TEST(StyleEngine, InheritanceAndGetComputedStyle) {
  EngineFixture f(u"<!DOCTYPE html><div id=a style=\"font-size: 20px; visibility: hidden; z-index: 3\">"
                  u"<span id=b style=\"width: 2em\"></span></div>");
  const ComputedStyle& b = f.style("b");
  EXPECT_EQ(b.fontDescription().computedSize, 20.0f);
  EXPECT_TRUE(b.visibility() == EVisibility::Hidden);  // inherited
  EXPECT_FALSE(b.zIndex().has_value());                // not inherited
  EXPECT_TRUE(b.width() == Length::fixed(40));         // em of the element's own font
  RefPtr<css::CSSStyleDeclaration> decl = getComputedStyle(*f.doc->getElementById(AtomicString("a")), String());
  EXPECT_EQ(decl->getPropertyValue(String("z-index")), String("3"));
  EXPECT_EQ(decl->getPropertyValue(String("display")), String("block"));
  EXPECT_EQ(decl->getPropertyValue(String("font-size")), String("20px"));
}

TEST(StyleEngine, OpacityAndColorFunctions) {
  // The wave-0 css value step keeps `<opacity-value>` and multi-token color functions unparsed.
  TEST_SKIP_UNTIL("css-values");
  EngineFixture f(u"<!DOCTYPE html><div id=a style=\"opacity: 0.5; color: rgb(0, 128, 0)\"><span id=b></span></div>");
  EXPECT_EQ(f.style("b").opacity(), 1.0f);  // not inherited
  EXPECT_TRUE(f.style("a").color().resolve(gfx::Color::black()) == gfx::Color::fromRGBA8(0, 128, 0));
  RefPtr<css::CSSStyleDeclaration> decl = getComputedStyle(*f.doc->getElementById(AtomicString("a")), String());
  EXPECT_EQ(decl->getPropertyValue(String("opacity")), String("0.5"));
}

TEST(StyleEngine, QuerySelectorUsesTheNaiveChecker) {
  EngineFixture f(u"<!DOCTYPE html><div class=x><p id=one class=y></p><p id=two></p></div>");
  ExceptionState es;
  std::vector<dom::Element*> out;
  auto compiled = f.engine->compile(String(".x > p:last-child, #one.y"), *f.doc, es);
  ASSERT_TRUE(compiled);
  f.engine->queryAll(*compiled, *f.doc, out, false);
  ASSERT_EQ(out.size(), 2u);
  EXPECT_EQ(out[0]->idAttribute(), AtomicString("one"));
  EXPECT_EQ(out[1]->idAttribute(), AtomicString("two"));
  f.engine->compile(String("p:::"), *f.doc, es);
  EXPECT_TRUE(es.hadException());
}
