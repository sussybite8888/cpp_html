// Wave-0 html contracts (ARCHITECTURE.md §3.10): canvas context factory
// registry, ScriptRunner driven by the parser, MathML registration, wrapper
// type keys, XML parser stub.
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "dom/character_data.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event.h"
#include "framework/test.h"
#include "html/canvas/canvas_context.h"
#include "html/elements/html_element.h"
#include "html/elements/scripting/script_runner.h"
#include "html/mathml/mathml_element.h"
#include "html/parser/html_parser.h"
#include "html/xml/xml_parser.h"
#include "loader/resource_loader.h"

using namespace web;
using namespace web::html;

namespace {

class FakeContext final : public CanvasRenderingContext {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit FakeContext(bool opaque) : opaque_(opaque) {}
  String contextType() const override { return "fake"; }
  RefPtr<const gfx::Bitmap> bitmap() const override { return nullptr; }
  void resize(int width, int height) override {
    width_ = width;
    didDraw();
  }
  bool isOpaque() const override { return opaque_; }
  int width_ = 0;

 private:
  bool opaque_;
};

class TestDocumentHost final : public dom::DocumentHost {
 public:
  TestDocumentHost() : fetcher_(loop_) {}
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return nullptr; }
  gfx::IntSize viewportSize() const override { return {800, 600}; }
  float deviceScaleFactor() const override { return 1; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override {}
  void updateStyleAndLayout() override {}
  void navigate(const url::URL&, const String&, bool) override {}
  String userAgent() const override { return "test"; }

 private:
  EventLoop loop_;
  loader::ResourceFetcher fetcher_;
};

class RecordingScriptHost final : public dom::ScriptHost {
 public:
  struct Run {
    std::string source;
    int startLine;
    bool currentScriptWasSet;
  };
  std::vector<Run> runs;
  std::vector<std::string> importMaps;

  bool scriptingEnabled() const override { return true; }
  bool runClassicScript(dom::Document& doc, const String& source, const url::URL&, int startLine, bool) override {
    runs.push_back({source.toUtf8(), startLine, doc.currentScript() != nullptr});
    return true;
  }
  void fetchModuleGraph(dom::Document&, const dom::ModuleSource&, const dom::ModuleFetchOptions&,
                        std::function<void(RefPtr<dom::ModuleScript>)> ready) override {
    if (ready) ready(nullptr);
  }
  void evaluateModuleScript(dom::Document&, dom::ModuleScript&) override {}
  void registerImportMap(dom::Document&, const String& json, const url::URL&) override { importMaps.push_back(json.toUtf8()); }
  RefPtr<dom::EventListener> createAttributeEventHandler(dom::Element&, const AtomicString&, const String&, const url::URL&, int) override {
    return nullptr;
  }
  std::optional<String> runJavascriptUrl(dom::Document&, const String&) override { return std::nullopt; }
  void documentDetached(dom::Document&) override {}
  void performMicrotaskCheckpoint() override {}
  void reportException(dom::Document&, const String&, const url::URL&, int, int) override {}
};

}  // namespace

TEST(HtmlContracts, CanvasContextFactoryRegistry) {
  EXPECT_TRUE(canvasContextFactory("fake") == nullptr);
  int created = 0;
  registerCanvasContextFactory("fake", [&](HTMLCanvasElement&, const CanvasContextAttributes& attrs) -> RefPtr<CanvasRenderingContext> {
    ++created;
    return makeRef<FakeContext>(!attrs.alpha);
  });
  const CanvasContextFactory* factory = canvasContextFactory("fake");
  ASSERT_TRUE(factory != nullptr);
  EXPECT_TRUE(canvasContextFactory("Fake") == nullptr);  // case-sensitive (HTML §4.12.5.1)
  // The factory does not touch the canvas, so any reference works here.
  CanvasContextAttributes attrs;
  attrs.alpha = false;
  RefPtr<CanvasRenderingContext> ctx = (*factory)(*reinterpret_cast<HTMLCanvasElement*>(&created), attrs);
  ASSERT_TRUE(ctx);
  EXPECT_EQ(created, 1);
  EXPECT_TRUE(ctx->isOpaque());
  EXPECT_EQ(ctx->contextType(), String("fake"));
  EXPECT_EQ(ctx->contentVersion(), 0u);
  ctx->resize(10, 10);
  EXPECT_EQ(ctx->contentVersion(), 1u);
  EXPECT_STREQ(ctx->wrapperTypeKey()->cppName, "(anonymous namespace)::FakeContext");
  registerCanvasContextFactory("fake", nullptr);
  EXPECT_TRUE(canvasContextFactory("fake") == nullptr);
}

TEST(HtmlContracts, ParserRunsInlineClassicScriptsThroughScriptRunner) {
  TestDocumentHost host;
  RecordingScriptHost scripts;
  dom::Document::Init init;
  init.url = url::URL::parse(std::string_view("https://example.com/"));
  init.host = &host;
  RefPtr<dom::Document> doc = dom::Document::create(init);
  doc->setScriptHost(&scripts);
  ASSERT_TRUE(doc->scriptingEnabled());
  {
    HTMLDocumentParser parser(*doc, HTMLDocumentParser::Options{});
    parser.append(
        u"<!DOCTYPE html><html><head>\n"
        u"<script>one()</script>\n"
        u"<script type=module>notRun()</script>\n"
        u"<script type=text/plain>notRun()</script>\n"
        u"<script type=importmap>{\"imports\":{}}</script>\n"
        u"</head><body>\n"
        u"<script language=javascript>two()</script>\n"
        u"<script nomodule>notRun()</script>\n"
        u"</body></html>");
    parser.finish();
  }
  ASSERT_EQ(scripts.runs.size(), 2u);
  EXPECT_EQ(scripts.runs[0].source, std::string("one()"));
  EXPECT_EQ(scripts.runs[0].startLine, 2);
  EXPECT_TRUE(scripts.runs[0].currentScriptWasSet);
  EXPECT_EQ(scripts.runs[1].source, std::string("two()"));
  EXPECT_EQ(scripts.runs[1].startLine, 7);
  ASSERT_EQ(scripts.importMaps.size(), 1u);
  EXPECT_EQ(scripts.importMaps[0], std::string("{\"imports\":{}}"));
  EXPECT_TRUE(doc->currentScript() == nullptr);
  ScriptRunner& runner = ScriptRunner::of(*doc);
  EXPECT_TRUE(&runner == &ScriptRunner::of(*doc));
  EXPECT_TRUE(runner.pendingParsingBlockingScript() == nullptr);
  EXPECT_FALSE(runner.hasPendingAsapScripts());
  // A script element prepared a second time does nothing ("already started").
  dom::Element* first = doc->getElementsByTagName(AtomicString("script"))->item(0);
  ASSERT_TRUE(first != nullptr);
  EXPECT_TRUE(runner.prepareScriptElement(*first, false, TextPosition{}) == ScriptRunner::PrepareResult::None);
  EXPECT_EQ(scripts.runs.size(), 2u);
  doc->setScriptHost(nullptr);
}

TEST(HtmlContracts, ElementsAndWrapperKeys) {
  RefPtr<dom::Document> doc = parseHTMLString(u"<div></div><x-unknown></x-unknown><math><mi>x</mi></math>",
                                              url::URL::parse(std::string_view("about:blank")));
  ASSERT_TRUE(doc->body() != nullptr);
  dom::Element* div = doc->body()->firstElementChild();
  ASSERT_TRUE(div != nullptr);
  EXPECT_TRUE(div->isHTMLElement());
  EXPECT_TRUE(div->wrapperTypeKey() != nullptr);
  // The wave-0 tree builder has no foreign content yet (html-parser), so
  // create the MathML element through the namespace factory directly.
  ExceptionState es;
  RefPtr<dom::Element> math = doc->createElementNS(AtomicString("http://www.w3.org/1998/Math/MathML"), AtomicString("mi"), es);
  ASSERT_TRUE(math);
  EXPECT_TRUE(math->isMathMLElement());
  EXPECT_STREQ(math->wrapperTypeKey()->cppName, "html::MathMLElement");
  EXPECT_STREQ(HTMLUnknownElement::kWrapperTypeKey.cppName, "html::HTMLUnknownElement");
}

TEST(HtmlContracts, XMLParserParsesADocument) {  // was XMLParserStubReportsAnError until xml-parser replaced the stub
  dom::Document::Init init;
  init.type = dom::DocumentType_::XML;
  init.contentType = "application/xml";
  RefPtr<dom::Document> doc = dom::Document::create(init);
  XMLParseError error;
  EXPECT_TRUE(parseXMLDocument(*doc, u"<root/>", &error));
  EXPECT_TRUE(error.message.isEmpty());
  EXPECT_TRUE(doc->documentElement() != nullptr);
}
