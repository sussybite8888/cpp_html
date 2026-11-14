// html-elements-embedded: img/picture/source selection and loading, iframe/frame/embed/object, media, canvas, map/area.
#include <cmath>
#include <map>

#include "base/base64.h"
#include "codec/png.h"
#include "dom/collections.h"
#include "dom/document.h"
#include "dom/event.h"
#include "framework/test.h"
#include "html/canvas/html_canvas_element.h"
#include "html/elements/embedded/html_embedded_object.h"
#include "html/elements/embedded/html_frame_elements.h"
#include "html/elements/embedded/html_image_element.h"
#include "html/elements/embedded/html_map_area.h"
#include "html/elements/embedded/html_media_element.h"
#include "html/elements/embedded/html_picture_source.h"
#include "html/elements/embedded/image_source_set.h"
#include "html/frame_owner.h"
#include "html/parser/html_parser.h"
#include "html/serializer.h"
#include "loader/resource_loader.h"

using namespace web;
using namespace web::html;

namespace {

class WindowTarget final : public dom::EventTarget {
  DEFINE_WRAPPERTYPEINFO();
};

class Host final : public dom::DocumentHost {
 public:
  Host() : fetcher_(loop_), window(makeRef<WindowTarget>()) {}
  EventLoop& eventLoop() override { return loop_; }
  loader::ResourceFetcher& fetcher() override { return fetcher_; }
  dom::EventTarget* windowEventTarget() override { return window.get(); }
  gfx::IntSize viewportSize() const override { return {viewportWidth, 600}; }
  float deviceScaleFactor() const override { return dpr; }
  bool isTopLevel() const override { return true; }
  bool hasFocus() const override { return true; }
  void scheduleRenderingUpdate() override { ++renderingUpdates; }
  void updateStyleAndLayout() override {}
  void navigate(const url::URL& url, const String& target, bool) override { navigations.push_back(url.serialize() + "|" + target.toUtf8()); }
  String userAgent() const override { return "test"; }
  // Runs tasks and microtask checkpoints until nothing is pending (the loop only drains microtasks after a task).
  void runAll() {
    for (int i = 0; i < 400; ++i) {
      loop_.performMicrotaskCheckpoint();
      loop_.runReadyTasks();
      loop_.performMicrotaskCheckpoint();
      if (fetcher_.isIdle() && !loop_.hasPendingWork()) return;
      if (!fetcher_.isIdle()) loop_.waitForWork(0.02);
    }
  }
  int viewportWidth = 800;
  float dpr = 1;
  int renderingUpdates = 0;
  std::vector<std::string> navigations;
  EventLoop loop_;

 private:
  loader::ResourceFetcher fetcher_;

 public:
  RefPtr<WindowTarget> window;
};

class FakeFrames final : public FrameOwnerHost {
 public:
  void frameOwnerInserted(HTMLFrameOwnerElement& owner) override { log.push_back("insert"); }
  void frameOwnerRemoved(HTMLFrameOwnerElement& owner) override { log.push_back("remove"); }
  void navigateFrameOwner(HTMLFrameOwnerElement& owner, const FrameNavigation& navigation) override {
    navigations.push_back(navigation);
    log.push_back(navigation.isSrcdoc ? "srcdoc:" + navigation.srcdoc.toUtf8() : "navigate:" + navigation.url.serialize());
  }
  dom::Document* contentDocument(const HTMLFrameOwnerElement&) override { return nullptr; }
  dom::EventTarget* contentWindow(const HTMLFrameOwnerElement&) override { return nullptr; }
  unsigned frameDepth(const HTMLFrameOwnerElement&) override { return depth; }
  bool ancestorHasURL(const HTMLFrameOwnerElement&, const url::URL& url) override { return url.serialize() == ancestorURL; }
  std::vector<std::string> log;
  std::vector<FrameNavigation> navigations;
  unsigned depth = 0;
  std::string ancestorURL;
};

class QuietScriptHost final : public dom::ScriptHost {
 public:
  bool scriptingEnabled() const override { return true; }
  bool runClassicScript(dom::Document&, const String&, const url::URL&, int, bool) override { return true; }
  void fetchModuleGraph(dom::Document&, const dom::ModuleSource&, const dom::ModuleFetchOptions&, std::function<void(RefPtr<dom::ModuleScript>)> ready) override { ready(nullptr); }
  void evaluateModuleScript(dom::Document&, dom::ModuleScript&) override {}
  void registerImportMap(dom::Document&, const String&, const url::URL&) override {}
  RefPtr<dom::EventListener> createAttributeEventHandler(dom::Element&, const AtomicString&, const String&, const url::URL&, int) override { return nullptr; }
  std::optional<String> runJavascriptUrl(dom::Document&, const String&) override { return std::nullopt; }
  void documentDetached(dom::Document&) override {}
  void performMicrotaskCheckpoint() override {}
  void reportException(dom::Document&, const String&, const url::URL&, int, int) override {}
};

struct Fixture {
  Fixture() {
    registerHTMLElements();
    dom::Document::Init init;
    init.url = url::URL::parse(std::string_view("http://example.test/dir/page.html"));
    init.host = &host;
    doc = dom::Document::create(init);
    setFrameOwnerHost(*doc, &frames);
    RefPtr<dom::Element> html = doc->createElement(AtomicString("html"), es);
    doc->appendChild(html, es);
    body = doc->createElement(AtomicString("body"), es);
    html->appendChild(body, es);
  }
  ~Fixture() { setFrameOwnerHost(*doc, nullptr); }
  template <class T>
  RefPtr<T> make(const char* tag) {
    return RefPtr<T>(static_cast<T*>(doc->createElement(AtomicString(tag), es).get()));
  }
  RefPtr<dom::Element> parseInto(const char16_t* markup) {
    ExceptionState e;
    body->setTextContent("", e);
    setInnerHTML(*body, markup, e);
    return body;
  }
  // Records the events dispatched at `target` in order.
  void record(dom::EventTarget& target, const char* type, const std::string& label) {
    target.addEventListener(AtomicString(type), makeRef<dom::NativeEventListener>([this, label](dom::Event&) { events.push_back(label); }));
  }
  Host host;
  FakeFrames frames;
  RefPtr<dom::Document> doc;
  RefPtr<dom::Element> body;
  ExceptionState es;
  std::vector<std::string> events;
};

std::string pngDataURL(int w, int h, uint8_t r = 255, uint8_t g = 0, uint8_t b = 0) {
  RefPtr<gfx::Bitmap> bmp = gfx::Bitmap::create(w, h);
  bmp->fill(gfx::Color::fromRGBA8(r, g, b, 255));
  Bytes png = codec::encodePng(*bmp);
  return "data:image/png;base64," + base64Encode(ByteSpan(png.data(), png.size()));
}

AtomicString attr(const std::string& s) { return AtomicString::fromUtf8(s); }
dom::QualifiedName qn(const char* name) { return dom::QualifiedName::attribute(AtomicString(name)); }

std::vector<std::string> srcsetUrls(const char16_t* srcset) {
  std::vector<std::string> out;
  for (const ImageCandidate& c : parseSrcsetAttribute(srcset)) out.push_back(c.url.toUtf8());
  return out;
}

}  // namespace

// --- srcset / sizes parsing (HTML §4.8.4.3.? "Parsing a srcset attribute", "Parsing a sizes attribute") --------------------

TEST(EmbeddedSrcset, ParsesDescriptorsAndSeparators) {
  auto c = parseSrcsetAttribute(u"a.png 1x, b.png 2x,c.png 1.5x");
  ASSERT_EQ(c.size(), 3u);
  EXPECT_EQ(c[0].url, String("a.png"));
  EXPECT_EQ(*c[0].density, 1.0);
  EXPECT_EQ(*c[1].density, 2.0);
  EXPECT_EQ(*c[2].density, 1.5);
  c = parseSrcsetAttribute(u"  small.jpg 480w ,\n\t large.jpg   1024w  ");
  ASSERT_EQ(c.size(), 2u);
  EXPECT_EQ(*c[0].width, 480u);
  EXPECT_EQ(*c[1].width, 1024u);
  EXPECT_FALSE(c[0].density.has_value());
}

TEST(EmbeddedSrcset, UrlsWithCommasAndTrailingCommas) {
  EXPECT_EQ(srcsetUrls(u"a,b.png 1x"), (std::vector<std::string>{"a,b.png"}));
  EXPECT_EQ(srcsetUrls(u"a.png,b.png"), (std::vector<std::string>{"a.png,b.png"}));
  EXPECT_EQ(srcsetUrls(u"a.png, b.png"), (std::vector<std::string>{"a.png", "b.png"}));
  EXPECT_EQ(srcsetUrls(u"a.png,, b.png,"), (std::vector<std::string>{"a.png", "b.png"}));
  EXPECT_EQ(srcsetUrls(u"data:image/png;base64,AAAA 1x"), (std::vector<std::string>{"data:image/png;base64,AAAA"}));
  EXPECT_EQ(srcsetUrls(u",,, ,"), (std::vector<std::string>{}));
  EXPECT_EQ(srcsetUrls(u""), (std::vector<std::string>{}));
}

TEST(EmbeddedSrcset, InvalidCandidatesAreDropped) {
  EXPECT_EQ(srcsetUrls(u"a.png 0w, b.png -1x, c.png 2x 3x, d.png 1x 2w, e.png 5h, f.png 3w 2h, g.png bogus"),
            (std::vector<std::string>{"f.png"}));
  EXPECT_EQ(srcsetUrls(u"a.png 1x, b.png 100w"), (std::vector<std::string>{"a.png", "b.png"}));
  // A descriptor in parentheses may contain whitespace and commas: it is one (invalid) descriptor.
  EXPECT_EQ(srcsetUrls(u"a.png (1x, 2x), b.png 2x"), (std::vector<std::string>{"b.png"}));
  // Exponent forms of x descriptors are valid floating-point numbers; "1." and "x" alone are not.
  auto c = parseSrcsetAttribute(u"a.png 1e1x, b.png .5x, c.png 1.x, d.png x");
  ASSERT_EQ(c.size(), 2u);
  EXPECT_EQ(*c[0].density, 10.0);
  EXPECT_EQ(*c[1].density, 0.5);
}

TEST(EmbeddedSizes, ParsesLengthsConditionsAndCalc) {
  css::MediaEnvironment env;
  env.viewportWidth = 800;
  env.viewportHeight = 600;
  EXPECT_EQ(parseSizesAttribute(u"", env), 800.0);                       // 100vw
  EXPECT_EQ(parseSizesAttribute(u"50vw", env), 400.0);
  EXPECT_EQ(parseSizesAttribute(u"(min-width: 900px) 300px, 120px", env), 120.0);
  EXPECT_EQ(parseSizesAttribute(u"(min-width: 700px) 300px, 120px", env), 300.0);
  EXPECT_EQ(parseSizesAttribute(u"calc(100vw - 2em), 10px", env), 768.0);
  EXPECT_EQ(parseSizesAttribute(u"min(500px, 50vw)", env), 400.0);
  EXPECT_EQ(parseSizesAttribute(u"clamp(100px, 10vw, 200px)", env), 100.0);
  EXPECT_EQ(parseSizesAttribute(u"not (min-width: 700px) 10px, (max-width: 799px) 20px, 30px", env), 30.0);
  EXPECT_EQ(parseSizesAttribute(u"(min-width: 100px) and (max-width: 900px) 1in", env), 96.0);
  // Invalid entries are skipped: negative lengths, percentages, bare numbers, unknown units.
  EXPECT_EQ(parseSizesAttribute(u"-5px, 50%, 12, 3foo, 33px", env), 33.0);
  EXPECT_EQ(parseSizesAttribute(u"0", env), 0.0);
  EXPECT_EQ(parseSizesAttribute(u"calc(100vw -2px), 5px", env), 5.0);  // calc needs whitespace around '-'
}

TEST(EmbeddedSrcset, SelectsCandidatesLikeBlink) {
  auto pick = [](const char16_t* srcset, const char* src, double size, double dpr) {
    auto s = selectImageSource(parseSrcsetAttribute(srcset), src ? String(src) : String(), size, dpr);
    return s ? s->url.toUtf8() : std::string("<none>");
  };
  EXPECT_EQ(pick(u"a 1x, b 2x, c 3x", nullptr, 800, 1), "a");
  EXPECT_EQ(pick(u"a 1x, b 2x, c 3x", nullptr, 800, 2), "b");
  EXPECT_EQ(pick(u"a 1x, b 2x, c 3x", nullptr, 800, 1.5), "b");
  EXPECT_EQ(pick(u"a 1x, b 2x, c 3x", nullptr, 800, 5), "c");
  EXPECT_EQ(pick(u"a 2x", "fallback", 800, 1), "fallback");        // src is the implicit 1x candidate
  EXPECT_EQ(pick(u"a 1x", "fallback", 800, 1), "a");               // an explicit 1x wins over src
  EXPECT_EQ(pick(u"a 400w, b 800w", "fallback", 400, 1), "a");     // width descriptors: density = w / size, src ignored
  EXPECT_EQ(pick(u"a 400w, b 800w", "fallback", 400, 2), "b");
  EXPECT_EQ(pick(u"a, b", nullptr, 800, 1), "a");                  // duplicates of density 1: the first
  EXPECT_EQ(pick(u"", "only", 800, 1), "only");
  // Chrome prefers data: URLs and then takes the highest density, whatever the device pixel ratio.
  EXPECT_EQ(pick(u"data:,a 1x, data:,b 2x", nullptr, 800, 1), "data:,b");
  EXPECT_EQ(pick(u"data:,a 3x, data:,b 1x, data:,c 2x", nullptr, 800, 1), "data:,a");
  EXPECT_EQ(pick(u"f.png 3x, data:,b 1x, data:,c 2x", nullptr, 800, 1), "data:,c");
  EXPECT_EQ(pick(u"f.png 2x", "data:,s", 800, 1), "data:,s");
  EXPECT_EQ(pick(u"data:,a 1x, data:,b 3x", "f.png", 800, 1), "data:,b");
  EXPECT_EQ(pick(u"x:a 1x, x:b 2x", nullptr, 800, 1), "x:a");
  EXPECT_EQ(pick(u"", nullptr, 800, 1), "<none>");
  EXPECT_TRUE(supportedImageType("image/png; charset=x"));
  EXPECT_FALSE(supportedImageType("image/avif"));
  EXPECT_FALSE(supportedImageType("video/mp4"));
}

TEST(EmbeddedSrcset, ParsersSurviveCorruption) {
  // Truncation and byte-swap sweep over a srcset and sizes string: must neither crash nor hang.
  const std::u16string srcset = u"a.png 1x, (b),c.png 2x 3w, d.png 1e400x,e.png 99999999999999999999w, é.png 1.5x ,";
  const std::u16string sizes = u"(min-width: 600px) calc(100vw - (2 * (3px + 4em))), not (max-width: 3px) min(1px,2px,3px), 40vw";
  css::MediaEnvironment env;
  for (size_t n = 0; n <= srcset.size(); ++n) parseSrcsetAttribute(StringView(srcset).substr(0, n));
  for (size_t n = 0; n <= sizes.size(); ++n) parseSizesAttribute(StringView(sizes).substr(0, n), env);
  for (size_t i = 0; i < sizes.size(); ++i)
    for (char16_t c : {u'(', u')', u',', u' ', u'-', u'%', u'e'}) {
      std::u16string s = sizes;
      s[i] = c;
      parseSizesAttribute(s, env);
    }
  std::u16string deep(2000, u'(');
  parseSizesAttribute(u"calc" + deep, env);
  parseSizesAttribute(deep + u"1px", env);
  EXPECT_EQ(parseSrcsetAttribute(std::u16string(5000, u',')).size(), 0u);
}

// --- <img> ------------------------------------------------------------------------------------------------------

TEST(EmbeddedImage, DataUrlLoadsInTheMicrotaskAndFiresLoadAsATask) {
  Fixture f;
  auto img = f.make<HTMLImageElement>("img");
  EXPECT_TRUE(img->complete());  // no src: complete
  f.record(*img, "load", "load");
  f.record(*img, "error", "error");
  img->setAttribute(qn("src"), attr(pngDataURL(4, 2)));
  f.body->appendChild(img, f.es);
  // Chrome completes a fresh data: URL in the update microtask, not in the setter (tests/probes/html-elements-embedded).
  EXPECT_FALSE(img->complete());
  EXPECT_EQ(img->naturalWidth(), 0u);
  EXPECT_EQ(img->currentSrc(), String(""));
  f.host.loop_.performMicrotaskCheckpoint();
  EXPECT_TRUE(img->complete());
  EXPECT_EQ(img->naturalWidth(), 4u);
  EXPECT_EQ(img->naturalHeight(), 2u);
  EXPECT_TRUE(img->currentSrc().startsWith(u"data:image/png"));
  EXPECT_TRUE(f.events.empty());  // `load` is a queued task
  f.host.runAll();
  EXPECT_EQ(f.events, (std::vector<std::string>{"load"}));
  EXPECT_TRUE(img->image() != nullptr);
  EXPECT_EQ(img->intrinsicSize().width.value_or(0), 4.0f);
  // The decoded image is now in the list of available images: the same source resolves in the setter.
  auto again = f.make<HTMLImageElement>("img");
  again->setAttribute(qn("src"), attr(pngDataURL(4, 2)));
  EXPECT_TRUE(again->complete());
  EXPECT_EQ(again->naturalWidth(), 4u);
}

TEST(EmbeddedImage, NetworklessFileLoadsAndBrokenImagesFireError) {
  Fixture f;
  auto good = f.make<HTMLImageElement>("img");
  auto bad = f.make<HTMLImageElement>("img");
  f.record(*good, "load", "good.load");
  f.record(*bad, "error", "bad.error");
  f.record(*bad, "load", "bad.load");
  good->setAttribute(qn("src"), attr(std::string("file://") + CPP_HTML_SOURCE_DIR + "/tests/data/images/webp/ll_1x1.webp"));
  bad->setAttribute(qn("src"), attr(std::string("file://") + CPP_HTML_SOURCE_DIR + "/tests/data/images/does-not-exist.png"));
  f.body->appendChild(good, f.es);
  f.body->appendChild(bad, f.es);
  EXPECT_FALSE(good->complete());
  EXPECT_FALSE(bad->complete());
  EXPECT_EQ(good->naturalWidth(), 0u);
  f.host.runAll();
  EXPECT_TRUE(good->complete());
  EXPECT_EQ(good->naturalWidth(), 1u);
  EXPECT_TRUE(bad->complete());  // broken is complete
  EXPECT_EQ(bad->naturalWidth(), 0u);
  EXPECT_TRUE(bad->isBroken());
  EXPECT_EQ(bad->currentSrc().view().substr(0, 7), u"file://");
  ASSERT_EQ(f.events.size(), 2u);
  EXPECT_EQ(std::count(f.events.begin(), f.events.end(), std::string("good.load")), 1);
  EXPECT_EQ(std::count(f.events.begin(), f.events.end(), std::string("bad.error")), 1);
}

TEST(EmbeddedImage, EmptyAndInvalidSources) {
  Fixture f;
  auto img = f.make<HTMLImageElement>("img");
  f.record(*img, "error", "error");
  f.body->appendChild(img, f.es);
  img->setAttribute(qn("src"), attr(""));
  EXPECT_TRUE(img->complete());  // src="" is complete
  f.host.runAll();
  EXPECT_EQ(f.events, (std::vector<std::string>{"error"}));  // the empty src queues the error event
  EXPECT_EQ(img->currentSrc(), String(""));
  f.events.clear();
  img->setAttribute(qn("src"), attr("http://[bad"));
  f.host.runAll();
  EXPECT_EQ(f.events, (std::vector<std::string>{"error"}));
  EXPECT_TRUE(img->complete());
  EXPECT_EQ(img->currentSrc(), String("http://[bad"));
  f.events.clear();
  img->removeAttribute(qn("src"));
  f.host.runAll();
  EXPECT_TRUE(f.events.empty());  // no src, no srcset: no event
}

TEST(EmbeddedImage, LastSrcWinsWithinATurn) {
  Fixture f;
  auto img = f.make<HTMLImageElement>("img");
  f.record(*img, "load", "load");
  f.body->appendChild(img, f.es);
  std::string a = pngDataURL(2, 2), b = pngDataURL(5, 3, 0, 255, 0);
  img->setAttribute(qn("src"), attr(a));
  img->setAttribute(qn("src"), attr(b));
  f.host.runAll();
  // The first update is superseded before its microtask runs: one load, for the last source (probe c23/c24).
  EXPECT_EQ(img->naturalWidth(), 5u);
  EXPECT_EQ(f.events.size(), 1u);
}

TEST(EmbeddedImage, SrcsetPicksByDeviceScaleFactor) {
  Fixture f;
  f.host.dpr = 2;
  auto img = f.make<HTMLImageElement>("img");
  std::string one = pngDataURL(10, 10), two = pngDataURL(20, 20);
  img->setAttribute(qn("srcset"), attr(one + " 1x, " + two + " 2x"));
  f.body->appendChild(img, f.es);
  f.host.runAll();
  // The 2x candidate, 20 device pixels = 10 CSS pixels.
  EXPECT_EQ(img->naturalWidth(), 10u);
  EXPECT_EQ(img->currentSrc().toUtf8(), two);
  EXPECT_EQ(img->currentPixelDensity(), 2.0f);
}

TEST(EmbeddedImage, SizesAndWidthDescriptors) {
  Fixture f;
  f.host.viewportWidth = 600;
  auto img = f.make<HTMLImageElement>("img");
  std::string small = pngDataURL(8, 8), large = pngDataURL(16, 16);
  img->setAttribute(qn("sizes"), attr("(min-width: 500px) 16px, 8px"));
  img->setAttribute(qn("srcset"), attr(small + " 8w, " + large + " 16w"));
  f.body->appendChild(img, f.es);
  f.host.runAll();
  EXPECT_EQ(img->currentSrc().toUtf8(), large);  // sizes = 16px: 8w is 0.5x and 16w is 1x; the 1x candidate wins at DPR 1
  EXPECT_EQ(img->naturalWidth(), 16u);
}

TEST(EmbeddedPicture, SelectsSourceByMediaTypeAndSrcset) {
  Fixture f;
  std::string red = pngDataURL(3, 3), green = pngDataURL(7, 7, 0, 255, 0);
  f.body->setTextContent("", f.es);
  auto picture = f.make<HTMLPictureElement>("picture");
  auto s1 = f.make<HTMLSourceElement>("source");
  s1->setAttribute(qn("media"), attr("(min-width: 5000px)"));
  s1->setAttribute(qn("srcset"), attr(green));
  auto s2 = f.make<HTMLSourceElement>("source");
  s2->setAttribute(qn("type"), attr("image/avif"));
  s2->setAttribute(qn("srcset"), attr(green));
  auto s3 = f.make<HTMLSourceElement>("source");
  s3->setAttribute(qn("srcset"), attr(green));
  auto img = f.make<HTMLImageElement>("img");
  img->setAttribute(qn("src"), attr(red));
  picture->appendChild(s1, f.es);
  picture->appendChild(s2, f.es);
  picture->appendChild(img, f.es);
  f.body->appendChild(picture, f.es);
  f.host.runAll();
  EXPECT_EQ(img->naturalWidth(), 3u);  // media does not match, avif unsupported: the img's own src
  // Adding a matching source before the img re-selects (relevant mutation).
  picture->insertBefore(s3, img.get(), f.es);
  f.host.runAll();
  EXPECT_EQ(img->naturalWidth(), 7u);
  // A source after the img is ignored.
  s3->remove();
  f.host.runAll();
  EXPECT_EQ(img->naturalWidth(), 3u);
  picture->appendChild(s3, f.es);
  f.host.runAll();
  EXPECT_EQ(img->naturalWidth(), 3u);
  // Changing a source attribute re-selects.
  s3->remove();
  picture->insertBefore(s3, img.get(), f.es);
  s3->setAttribute(qn("srcset"), attr(red));
  f.host.runAll();
  EXPECT_EQ(img->naturalWidth(), 3u);
}

// HTML §4.8.4.3 "dimension attribute source" / §15.4.3: the selected <source>'s width and height are the img's hints.
TEST(EmbeddedPicture, SelectedSourceSuppliesDimensionHints) {
  struct Collector : dom::PresentationalHintCollector {
    void add(const char* property, const String& value) override { declarations[property] = value.toUtf8(); }
    std::map<std::string, std::string> declarations;
  };
  Fixture f;
  std::string red = pngDataURL(3, 3);
  f.body->setTextContent("", f.es);
  auto picture = f.make<HTMLPictureElement>("picture");
  auto source = f.make<HTMLSourceElement>("source");
  source->setAttribute(qn("srcset"), attr(red));
  source->setAttribute(qn("width"), attr("84"));
  source->setAttribute(qn("height"), attr("29"));
  auto img = f.make<HTMLImageElement>("img");
  img->setAttribute(qn("src"), attr(red));
  img->setAttribute(qn("width"), attr("25"));
  img->setAttribute(qn("height"), attr("25"));
  picture->appendChild(source, f.es);
  picture->appendChild(img, f.es);
  f.body->appendChild(picture, f.es);
  f.host.runAll();
  auto hints = [&] {
    Collector c;
    img->collectPresentationalHints(c);
    return c.declarations;
  };
  auto h = hints();
  EXPECT_EQ(h["width"], "84px");
  EXPECT_EQ(h["height"], "29px");
  EXPECT_EQ(h["aspect-ratio"], "auto 84 / 29");
  // Only one dimension on the source: the img's own attributes are ignored altogether (Chrome: 84 x auto).
  source->removeAttribute(qn("height"));
  h = hints();
  EXPECT_EQ(h["width"], "84px");
  EXPECT_EQ(h.count("height"), 0u);
  EXPECT_EQ(h.count("aspect-ratio"), 0u);
  source->removeAttribute(qn("width"));
  source->setAttribute(qn("height"), attr("30"));
  h = hints();
  EXPECT_EQ(h.count("width"), 0u);
  EXPECT_EQ(h["height"], "30px");
  // Neither: the img's attributes.
  source->removeAttribute(qn("height"));
  h = hints();
  EXPECT_EQ(h["width"], "25px");
  EXPECT_EQ(h["aspect-ratio"], "auto 25 / 25");
  // Attribute change on a source that matches.
  source->setAttribute(qn("width"), attr("60"));
  source->setAttribute(qn("height"), attr("20"));
  EXPECT_EQ(hints()["width"], "60px");
  // A source that does not match (media) or is not selectable (no srcset) does not supply dimensions.
  source->setAttribute(qn("media"), attr("(min-width: 50000px)"));
  EXPECT_EQ(hints()["width"], "25px");
  source->removeAttribute(qn("media"));
  EXPECT_EQ(hints()["width"], "60px");
  source->removeAttribute(qn("srcset"));
  EXPECT_EQ(hints()["width"], "25px");
  // A source after the img is ignored.
  source->setAttribute(qn("srcset"), attr(red));
  source->remove();
  EXPECT_EQ(hints()["width"], "25px");
  picture->appendChild(source, f.es);
  EXPECT_EQ(hints()["width"], "25px");
}

TEST(EmbeddedImage, ParserCreatedImagesLoadOnInsertion) {
  Fixture f;
  std::string url = pngDataURL(6, 5);
  f.parseInto((std::u16string(u"<img id=a src=\"") + std::u16string(url.begin(), url.end()) + u"\" srcset=\"" + std::u16string(url.begin(), url.end()) + u" 1x\">").c_str());
  auto* img = static_cast<HTMLImageElement*>(f.doc->getElementById(AtomicString("a")));
  ASSERT_TRUE(img != nullptr);
  f.host.runAll();
  EXPECT_EQ(img->naturalWidth(), 6u);
  // cloneNode copies the attributes and loads the clone once.
  RefPtr<dom::Node> clone = img->cloneNode(true);
  auto* copy = static_cast<HTMLImageElement*>(clone.get());
  EXPECT_EQ(copy->naturalWidth(), 6u);
}

TEST(EmbeddedImage, DocumentsWithoutAFrameDoNotLoad) {
  registerHTMLElements();
  RefPtr<dom::Document> inert = dom::Document::createHTML();
  ExceptionState es;
  RefPtr<dom::Element> e = inert->createElement(AtomicString("img"), es);
  auto* img = static_cast<HTMLImageElement*>(e.get());
  img->setAttribute(qn("src"), attr(pngDataURL(2, 2)));
  EXPECT_FALSE(img->complete());
  EXPECT_EQ(img->naturalWidth(), 0u);
}

TEST(EmbeddedImage, LazyImagesWaitForTheWindowLoadEvent) {
  Fixture f;
  QuietScriptHost scripts;
  f.doc->setScriptHost(&scripts);
  auto img = f.make<HTMLImageElement>("img");
  f.record(*img, "load", "load");
  img->setAttribute(qn("loading"), attr("lazy"));
  img->setAttribute(qn("src"), attr(std::string("file://") + CPP_HTML_SOURCE_DIR + "/tests/data/images/webp/ll_1x1.webp"));
  f.body->appendChild(img, f.es);
  f.host.runAll();
  EXPECT_FALSE(img->complete());  // deferred: nothing was fetched
  EXPECT_EQ(img->naturalWidth(), 0u);
  EXPECT_EQ(f.doc->loadEventDelayCount(), 0);  // a deferred image does not delay the load event
  EXPECT_TRUE(img->hasPendingActivity());
  f.host.window->dispatchSimpleEvent(AtomicString("load"));
  f.host.runAll();
  EXPECT_TRUE(img->complete());
  EXPECT_EQ(img->naturalWidth(), 1u);
  EXPECT_EQ(f.events, (std::vector<std::string>{"load"}));
  // Switching loading to eager starts a deferred fetch at once.
  auto second = f.make<HTMLImageElement>("img");
  second->setAttribute(qn("loading"), attr("lazy"));
  second->setAttribute(qn("src"), attr(std::string("file://") + CPP_HTML_SOURCE_DIR + "/tests/data/images/webp/ll_1x1.webp"));
  f.doc->setLoadEventFinished(false);
  f.body->appendChild(second, f.es);
  f.host.runAll();
  second->setAttribute(qn("loading"), attr("eager"));
  f.host.runAll();
  EXPECT_TRUE(second->complete());
  f.doc->setScriptHost(nullptr);
}

TEST(EmbeddedImage, LazyAttributeReflectionWithoutScripting) {
  Fixture f;
  auto img = f.make<HTMLImageElement>("img");
  img->setAttribute(qn("loading"), attr("lazy"));
  EXPECT_EQ(img->loading(), String("lazy"));
  f.record(*img, "load", "load");
  // Lazy loading needs scripting; the fixture has no script host, so it loads eagerly like Chrome without JS.
  img->setAttribute(qn("src"), attr(pngDataURL(2, 2)));
  f.body->appendChild(img, f.es);
  f.host.runAll();
  EXPECT_EQ(img->naturalWidth(), 2u);
  EXPECT_EQ(img->decoding(), String("auto"));
  img->setAttribute(qn("decoding"), attr("ASYNC"));
  EXPECT_EQ(img->decoding(), String("async"));
  img->setAttribute(qn("loading"), attr("bogus"));
  EXPECT_EQ(img->loading(), String("auto"));
  EXPECT_EQ(img->fetchPriority(), String("auto"));
  EXPECT_EQ(img->crossOrigin(), String());
  img->setAttribute(qn("crossorigin"), attr("whatever"));
  EXPECT_EQ(img->crossOrigin(), String("anonymous"));
}

TEST(EmbeddedImage, DecodePromiseSettlesWithTheImage) {
  Fixture f;
  auto ok = f.make<HTMLImageElement>("img");
  ok->setAttribute(qn("src"), attr(pngDataURL(2, 2)));
  f.body->appendChild(ok, f.es);
  RefPtr<Promise> p = ok->decode();
  f.host.runAll();
  f.host.loop_.performMicrotaskCheckpoint();
  EXPECT_EQ(p->state(), Promise::State::Fulfilled);
  auto missing = f.make<HTMLImageElement>("img");
  missing->setAttribute(qn("src"), attr("data:image/png;base64,AAAA"));
  f.body->appendChild(missing, f.es);
  RefPtr<Promise> q = missing->decode();
  f.host.runAll();
  f.host.loop_.performMicrotaskCheckpoint();
  EXPECT_EQ(q->state(), Promise::State::Rejected);
  EXPECT_EQ(q->rejection().code, DOMExceptionCode::EncodingError);
  auto noSrc = f.make<HTMLImageElement>("img");
  RefPtr<Promise> r = noSrc->decode();
  f.host.runAll();
  f.host.loop_.performMicrotaskCheckpoint();
  EXPECT_EQ(r->state(), Promise::State::Rejected);
}

TEST(EmbeddedImage, ImageFactoryAndReflection) {
  Fixture f;
  ExceptionState es;
  RefPtr<HTMLImageElement> img = HTMLImageElement::createImage(*f.doc, 30, 40, es);
  ASSERT_TRUE(img != nullptr);
  EXPECT_EQ(img->getAttribute(qn("width")), "30");
  EXPECT_EQ(img->width(), 30u);
  EXPECT_EQ(img->height(), 40u);
  EXPECT_TRUE(img->isConnected() == false);
  RefPtr<HTMLImageElement> plain = HTMLImageElement::createImage(*f.doc, std::nullopt, std::nullopt, es);
  EXPECT_FALSE(plain->hasAttribute(qn("width")));
  plain->setSrc("relative.png");
  EXPECT_EQ(plain->src(), String("http://example.test/dir/relative.png"));
  plain->setWidth(4000000000u);
  EXPECT_EQ(plain->getAttribute(qn("width")), "0");
  EXPECT_TRUE(plain->isImageElement());
  EXPECT_TRUE(plain->draggable());
}

TEST(EmbeddedImage, PresentationalHints) {
  Fixture f;
  auto img = f.make<HTMLImageElement>("img");
  img->setAttribute(qn("width"), attr("40"));
  img->setAttribute(qn("height"), attr("20%"));
  img->setAttribute(qn("hspace"), attr("3"));
  img->setAttribute(qn("border"), attr("2"));
  img->setAttribute(qn("align"), attr("right"));
  struct Collector : dom::PresentationalHintCollector {
    void add(const char* property, const String& value) override { declarations[property] = value.toUtf8(); }
    std::map<std::string, std::string> declarations;
  } c;
  img->collectPresentationalHints(c);
  EXPECT_EQ(c.declarations["width"], "40px");
  EXPECT_EQ(c.declarations["height"], "20%");
  EXPECT_EQ(c.declarations["margin-left"], "3px");
  EXPECT_EQ(c.declarations["border-style"], "solid");
  EXPECT_EQ(c.declarations["float"], "right");
  EXPECT_EQ(c.declarations.count("aspect-ratio"), 0u);  // a percentage height gives no ratio
  img->setAttribute(qn("height"), attr("20"));
  Collector d;
  img->collectPresentationalHints(d);
  EXPECT_EQ(d.declarations["aspect-ratio"], "auto 40 / 20");
}

// --- iframe / frame -------------------------------------------------------------------------------------------------------

TEST(EmbeddedFrames, InitialAboutBlankFiresLoadWithoutNavigating) {
  Fixture f;
  auto iframe = f.make<HTMLIFrameElement>("iframe");
  f.record(*iframe, "load", "load");
  f.body->appendChild(iframe, f.es);
  EXPECT_EQ(f.frames.log, (std::vector<std::string>{"insert"}));
  EXPECT_EQ(f.events, (std::vector<std::string>{"load"}));
}

TEST(EmbeddedFrames, SrcAndSrcdocNavigations) {
  Fixture f;
  auto iframe = f.make<HTMLIFrameElement>("iframe");
  iframe->setAttribute(qn("src"), attr("child.html#x"));
  f.body->appendChild(iframe, f.es);
  ASSERT_EQ(f.frames.log.size(), 2u);
  EXPECT_EQ(f.frames.log[1], "navigate:http://example.test/dir/child.html#x");
  EXPECT_TRUE(f.frames.navigations[0].replace);  // the initial navigation replaces the initial about:blank
  iframe->setAttribute(qn("src"), attr("other.html"));
  EXPECT_EQ(f.frames.log.back(), "navigate:http://example.test/dir/other.html");
  EXPECT_FALSE(f.frames.navigations.back().replace);
  iframe->setSrcdoc("<p>hi</p>");
  EXPECT_EQ(f.frames.log.back(), "srcdoc:<p>hi</p>");
  EXPECT_TRUE(f.frames.navigations.back().isSrcdoc);
  EXPECT_EQ(f.frames.navigations.back().url.serialize(), "about:srcdoc");
  size_t count = f.frames.log.size();
  iframe->setAttribute(qn("src"), attr("ignored.html"));  // srcdoc takes precedence
  EXPECT_EQ(f.frames.log.size(), count);
  iframe->removeAttribute(qn("srcdoc"));
  EXPECT_EQ(f.frames.log.back(), "navigate:http://example.test/dir/ignored.html");
  iframe->remove();
  EXPECT_EQ(f.frames.log.back(), "remove");
}

TEST(EmbeddedFrames, GuardsAndLaziness) {
  Fixture f;
  f.frames.depth = 10;
  auto deep = f.make<HTMLIFrameElement>("iframe");
  deep->setAttribute(qn("src"), attr("child.html"));
  f.body->appendChild(deep, f.es);
  EXPECT_EQ(f.frames.navigations.size(), 0u);  // Blink's maximum frame depth
  f.frames.depth = 0;
  f.frames.ancestorURL = "http://example.test/dir/page.html";
  auto loop = f.make<HTMLIFrameElement>("iframe");
  loop->setAttribute(qn("src"), attr("page.html#frag"));
  f.body->appendChild(loop, f.es);
  EXPECT_EQ(f.frames.navigations.size(), 0u);  // a navigation to an ancestor's URL is refused
  EXPECT_EQ(f.frames.navigations.size(), 0u);
}

TEST(EmbeddedFrames, SandboxAndReflection) {
  EXPECT_EQ(parseSandboxingDirective(""), static_cast<uint32_t>(kSandboxAll));
  uint32_t flags = parseSandboxingDirective("ALLOW-SCRIPTS allow-same-origin bogus");
  EXPECT_EQ(flags & kSandboxScripts, 0u);
  EXPECT_EQ(flags & kSandboxOrigin, 0u);
  EXPECT_NE(flags & kSandboxForms, 0u);
  EXPECT_EQ(parseSandboxingDirective("allow-top-navigation") & kSandboxTopLevelNavigationWithUserActivation, 0u);
  Fixture f;
  auto iframe = f.make<HTMLIFrameElement>("iframe");
  EXPECT_EQ(iframe->sandboxingFlags(), 0u);
  iframe->setAttribute(qn("sandbox"), attr(""));
  EXPECT_EQ(iframe->sandboxingFlags(), static_cast<uint32_t>(kSandboxAll));
  EXPECT_EQ(iframe->loading(), String("auto"));  // Chrome's missing/invalid value default
  iframe->setAttribute(qn("loading"), attr("lazy"));
  EXPECT_EQ(iframe->loading(), String("lazy"));
  iframe->setSrc("a.html");
  EXPECT_EQ(iframe->src(), String("http://example.test/dir/a.html"));
  EXPECT_TRUE(iframe->contentDocument() == nullptr);
  EXPECT_TRUE(iframe->getSVGDocument() == nullptr);
  auto frame = f.make<HTMLFrameElement>("frame");
  frame->setAttribute(qn("src"), attr("f.html"));
  f.body->appendChild(frame, f.es);
  EXPECT_EQ(f.frames.log.back(), "navigate:http://example.test/dir/f.html");
}

// --- embed / object ------------------------------------------------------------------------------------------------------------

TEST(EmbeddedObject, ImagesFramesAndFallback) {
  Fixture f;
  auto image = f.make<HTMLObjectElement>("object");
  f.record(*image, "load", "image.load");
  image->setAttribute(qn("data"), attr(pngDataURL(9, 4)));
  f.body->appendChild(image, f.es);
  f.host.runAll();
  EXPECT_EQ(image->contentType(), EmbeddedContent::Image);
  EXPECT_EQ(image->intrinsicSize().width.value_or(0), 9.0f);
  EXPECT_FALSE(image->useFallbackContent());
  EXPECT_EQ(f.events, (std::vector<std::string>{"image.load"}));

  auto doc = f.make<HTMLObjectElement>("object");
  doc->setAttribute(qn("data"), attr("data:text/html,<p>nested"));
  f.body->appendChild(doc, f.es);
  f.host.runAll();
  EXPECT_EQ(doc->contentType(), EmbeddedContent::Frame);
  EXPECT_EQ(f.frames.log.back().substr(0, 9), "navigate:");
  doc->contentFrameLoaded();
  EXPECT_EQ(f.events.back(), "image.load");  // no listener on `doc`: events are per element

  auto unsupported = f.make<HTMLObjectElement>("object");
  f.record(*unsupported, "error", "unsupported.error");
  unsupported->setAttribute(qn("data"), attr("data:application/octet-stream,xyz"));
  f.body->appendChild(unsupported, f.es);
  f.host.runAll();
  EXPECT_EQ(unsupported->contentType(), EmbeddedContent::None);
  EXPECT_TRUE(unsupported->useFallbackContent());
  EXPECT_EQ(f.events.back(), "unsupported.error");

  auto noData = f.make<HTMLObjectElement>("object");
  f.body->appendChild(noData, f.es);
  EXPECT_TRUE(noData->useFallbackContent());
  EXPECT_TRUE(noData->willValidate() == false);
  EXPECT_TRUE(noData->checkValidity());
  noData->setData("x.png");
  EXPECT_EQ(noData->data(), String("http://example.test/dir/x.png"));

  auto embed = f.make<HTMLEmbedElement>("embed");
  embed->setAttribute(qn("src"), attr(pngDataURL(2, 2)));
  f.body->appendChild(embed, f.es);
  f.host.runAll();
  EXPECT_EQ(embed->contentType(), EmbeddedContent::Image);
  auto badType = f.make<HTMLEmbedElement>("embed");
  badType->setAttribute(qn("type"), attr("application/x-shockwave-flash"));
  badType->setAttribute(qn("src"), attr("movie.swf"));
  f.body->appendChild(badType, f.es);
  f.host.runAll();
  EXPECT_EQ(badType->contentType(), EmbeddedContent::None);
}

TEST(EmbeddedObject, NestedDocumentsHonourFrameGuards) {
  Fixture f;
  const size_t before = f.frames.navigations.size();
  // At the maximum frame depth an object/embed document is refused: fallback plus error, no navigation.
  f.frames.depth = 10;
  auto deep = f.make<HTMLObjectElement>("object");
  f.record(*deep, "error", "deep.error");
  deep->setAttribute(qn("data"), attr("data:text/html,<p>nested"));
  f.body->appendChild(deep, f.es);
  f.host.runAll();
  EXPECT_EQ(f.frames.navigations.size(), before);
  EXPECT_EQ(deep->contentType(), EmbeddedContent::None);
  EXPECT_TRUE(deep->useFallbackContent());
  EXPECT_EQ(f.events.back(), "deep.error");
  auto deepEmbed = f.make<HTMLEmbedElement>("embed");
  deepEmbed->setAttribute(qn("type"), attr("text/html"));
  deepEmbed->setAttribute(qn("src"), attr("data:text/html,<p>nested"));
  f.body->appendChild(deepEmbed, f.es);
  f.host.runAll();
  EXPECT_EQ(f.frames.navigations.size(), before);
  EXPECT_EQ(deepEmbed->contentType(), EmbeddedContent::None);
  // An ancestor already showing the URL (the page embedding itself) is refused too.
  f.frames.depth = 0;
  auto url = url::URL::parse(std::string_view("data:text/html,<p>nested"));
  f.frames.ancestorURL = url.serialize();
  auto loop = f.make<HTMLObjectElement>("object");
  f.record(*loop, "error", "loop.error");
  loop->setAttribute(qn("data"), attr("data:text/html,<p>nested"));
  f.body->appendChild(loop, f.es);
  f.host.runAll();
  EXPECT_EQ(f.frames.navigations.size(), before);
  EXPECT_EQ(loop->contentType(), EmbeddedContent::None);
  EXPECT_EQ(f.events.back(), "loop.error");
  // A srcdoc iframe also stops at the maximum depth.
  f.frames.depth = 10;
  auto srcdoc = f.make<HTMLIFrameElement>("iframe");
  srcdoc->setAttribute(qn("srcdoc"), attr("<p>x</p>"));
  f.body->appendChild(srcdoc, f.es);
  EXPECT_EQ(f.frames.navigations.size(), before);
}

// --- media ------------------------------------------------------------------------------------------------------------------------

TEST(EmbeddedMedia, DefaultsAndUnsupportedSource) {
  Fixture f;
  auto video = f.make<HTMLVideoElement>("video");
  EXPECT_EQ(video->networkState(), 0);
  EXPECT_EQ(video->readyState(), 0);
  EXPECT_TRUE(video->paused());
  EXPECT_TRUE(std::isnan(video->duration()));
  EXPECT_EQ(video->volume(), 1.0);
  EXPECT_EQ(video->preload(), String("metadata"));
  EXPECT_EQ(video->canPlayType("video/mp4"), CanPlayTypeResult::Empty);
  EXPECT_EQ(video->buffered()->length(), 0u);
  ExceptionState es;
  video->setVolume(1.5, es);
  EXPECT_TRUE(es.hadException());
  EXPECT_EQ(es.code(), DOMExceptionCode::IndexSizeError);
  video->setCurrentTime(3);
  EXPECT_EQ(video->currentTime(), 3.0);

  f.record(*video, "loadstart", "loadstart");
  f.record(*video, "error", "error");
  video->setAttribute(qn("src"), attr("movie.mp4"));
  f.body->appendChild(video, f.es);
  EXPECT_EQ(video->networkState(), 2);  // NETWORK_LOADING while the selection algorithm is queued
  f.host.runAll();
  EXPECT_EQ(f.events, (std::vector<std::string>{"loadstart", "error"}));
  ASSERT_TRUE(video->error() != nullptr);
  EXPECT_EQ(video->error()->code(), 4);
  EXPECT_EQ(video->networkState(), 3);
  EXPECT_EQ(video->currentSrc(), String("http://example.test/dir/movie.mp4"));
  RefPtr<Promise> p = video->play();
  f.host.runAll();
  f.host.loop_.performMicrotaskCheckpoint();
  EXPECT_EQ(p->state(), Promise::State::Rejected);
  EXPECT_EQ(p->rejection().code, DOMExceptionCode::NotSupportedError);
}

TEST(EmbeddedMedia, SourceChildrenGetErrorEvents) {
  Fixture f;
  auto audio = f.make<HTMLAudioElement>("audio");
  auto s1 = f.make<HTMLSourceElement>("source");
  auto s2 = f.make<HTMLSourceElement>("source");
  s1->setAttribute(qn("src"), attr("a.ogg"));
  s2->setAttribute(qn("src"), attr("b.mp3"));
  s2->setAttribute(qn("type"), attr("audio/mpeg"));
  f.record(*s1, "error", "s1.error");
  f.record(*s2, "error", "s2.error");
  f.record(*audio, "error", "audio.error");
  audio->appendChild(s1, f.es);
  audio->appendChild(s2, f.es);
  f.body->appendChild(audio, f.es);
  f.host.runAll();
  EXPECT_EQ(f.events, (std::vector<std::string>{"s1.error", "s2.error"}));
  EXPECT_TRUE(audio->error() == nullptr);
  EXPECT_EQ(audio->networkState(), 3);
  RefPtr<Promise> p = audio->play();
  f.host.runAll();
  f.host.loop_.performMicrotaskCheckpoint();
  EXPECT_EQ(p->state(), Promise::State::Rejected);
  // A source inserted while waiting gets its own error event.
  auto s3 = f.make<HTMLSourceElement>("source");
  s3->setAttribute(qn("src"), attr("c.wav"));
  f.record(*s3, "error", "s3.error");
  audio->appendChild(s3, f.es);
  f.host.runAll();
  EXPECT_EQ(f.events.back(), "s3.error");
}

TEST(EmbeddedMedia, PlayWithoutSourcesRejectsAtOnceAndFactories) {
  Fixture f;
  auto video = f.make<HTMLVideoElement>("video");
  RefPtr<Promise> p = video->play();
  f.host.loop_.performMicrotaskCheckpoint();
  EXPECT_EQ(p->state(), Promise::State::Rejected);
  EXPECT_EQ(p->rejection().message, String("The element has no supported sources."));
  ExceptionState es;
  RefPtr<HTMLAudioElement> audio = HTMLAudioElement::createAudio(*f.doc, "tune.mp3", es);
  EXPECT_EQ(audio->getAttribute(qn("preload")), "auto");
  EXPECT_EQ(audio->getAttribute(qn("src")), "tune.mp3");
  EXPECT_EQ(audio->src(), String("http://example.test/dir/tune.mp3"));
  video->setAttribute(qn("poster"), attr("poster.png"));
  EXPECT_EQ(video->poster(), String("http://example.test/dir/poster.png"));
}

TEST(EmbeddedMedia, TextTracks) {
  Fixture f;
  auto video = f.make<HTMLVideoElement>("video");
  auto track = f.make<HTMLTrackElement>("track");
  track->setAttribute(qn("kind"), attr("captions"));
  track->setAttribute(qn("label"), attr("English"));
  video->appendChild(track, f.es);
  f.body->appendChild(video, f.es);
  EXPECT_EQ(track->kind(), String("captions"));
  track->setAttribute(qn("kind"), attr("junk"));
  EXPECT_EQ(track->kind(), String("metadata"));
  EXPECT_EQ(track->readyState(), 0);
  TextTrackList* list = video->textTracks();
  ASSERT_EQ(list->length(), 1u);
  EXPECT_EQ(list->item(0)->label(), String("English"));
  EXPECT_EQ(list->item(0), track->track().get());
  RefPtr<TextTrack> added = video->addTextTrack(TextTrackKind::Chapters, "Ch", "en");
  EXPECT_EQ(list->length(), 2u);
  EXPECT_EQ(added->mode(), TextTrackMode::Hidden);
  EXPECT_TRUE(added->cues() != nullptr);  // a non-disabled track has an (always empty) cue list
  EXPECT_EQ(added->cues()->length(), 0u);
  EXPECT_TRUE(track->track()->cues() == nullptr);  // disabled: null
  track->remove();
  EXPECT_EQ(list->length(), 1u);
  EXPECT_EQ(video->audioTracks()->length(), 0u);
  EXPECT_EQ(video->videoTracks()->selectedIndex(), -1);
}

// --- canvas ----------------------------------------------------------------------------------------------------------------------------

namespace {
class SolidContext final : public CanvasRenderingContext {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit SolidContext(bool opaque) : opaque_(opaque), bitmap_(gfx::Bitmap::create(1, 1)) { bitmap_->fill(gfx::Color::fromRGBA8(10, 20, 30, 255)); }
  String contextType() const override { return "solid"; }
  RefPtr<const gfx::Bitmap> bitmap() const override { return bitmap_; }
  void resize(int w, int h) override {
    bitmap_ = gfx::Bitmap::create(w, h);
    bitmap_->fill(gfx::Color::fromRGBA8(10, 20, 30, 255));
    ++resizes;
  }
  bool isOpaque() const override { return opaque_; }
  int resizes = 0;

 private:
  bool opaque_;
  RefPtr<gfx::Bitmap> bitmap_;
};
}  // namespace

TEST(EmbeddedCanvas, SizeAttributesAndContextFactory) {
  Fixture f;
  auto canvas = f.make<HTMLCanvasElement>("canvas");
  EXPECT_EQ(canvas->width(), 300u);
  EXPECT_EQ(canvas->height(), 150u);
  canvas->setAttribute(qn("width"), attr("40abc"));
  EXPECT_EQ(canvas->width(), 40u);
  canvas->setAttribute(qn("width"), attr("-3"));
  EXPECT_EQ(canvas->width(), 300u);
  canvas->setAttribute(qn("height"), attr("99999999999"));
  EXPECT_EQ(canvas->height(), 150u);
  ExceptionState es;
  canvas->setWidth(20, es);
  canvas->setHeight(10, es);
  EXPECT_EQ(canvas->getAttribute(qn("width")), "20");
  EXPECT_TRUE(canvas->getContext("solid", es) == nullptr);  // unknown type
  registerCanvasContextFactory("solid", [](HTMLCanvasElement&, const CanvasContextAttributes& a) -> RefPtr<CanvasRenderingContext> {
    return makeRef<SolidContext>(!a.alpha);
  });
  RefPtr<CanvasRenderingContext> ctx = canvas->getContext("solid", es);
  ASSERT_TRUE(ctx != nullptr);
  EXPECT_EQ(canvas->getContext("solid", es).get(), ctx.get());  // same object
  EXPECT_TRUE(canvas->getContext("2d", es) == nullptr);          // another type after the first context
  EXPECT_EQ(static_cast<SolidContext*>(ctx.get())->resizes, 1);
  canvas->setWidth(20, es);  // setting the same value still resets the bitmap
  EXPECT_EQ(static_cast<SolidContext*>(ctx.get())->resizes, 2);
  EXPECT_EQ(ctx->bitmap()->width(), 20);
  registerCanvasContextFactory("solid", nullptr);
}

TEST(EmbeddedCanvas, ToDataURLEncodesAndRespectsOriginClean) {
  Fixture f;
  auto canvas = f.make<HTMLCanvasElement>("canvas");
  ExceptionState es;
  canvas->setWidth(3, es);
  canvas->setHeight(2, es);
  String blank = canvas->toDataURL(es);
  ASSERT_TRUE(blank.startsWith(u"data:image/png;base64,"));
  auto decoded = base64Decode(blank.substring(22).toUtf8());
  ASSERT_TRUE(decoded.has_value());
  RefPtr<gfx::Bitmap> bmp = codec::decodePng(ByteSpan(decoded->data(), decoded->size()));
  ASSERT_TRUE(bmp != nullptr);
  EXPECT_EQ(bmp->width(), 3);
  EXPECT_EQ(bmp->pixel(0, 0).a8(), 0);  // a canvas without a context is transparent black
  EXPECT_TRUE(canvas->toDataURL("image/jpeg", es).startsWith(u"data:image/jpeg;base64,"));
  EXPECT_TRUE(canvas->toDataURL("image/bogus", es).startsWith(u"data:image/png;base64,"));
  EXPECT_TRUE(canvas->toDataURLWithQuality("image/jpeg", 0.5, es).startsWith(u"data:image/jpeg"));
  canvas->setWidth(0, es);
  EXPECT_EQ(canvas->toDataURL(es), String("data:,"));
  canvas->setWidth(3, es);
  canvas->setOriginClean(false);
  ExceptionState tainted;
  canvas->toDataURL(tainted);
  EXPECT_TRUE(tainted.hadException());
  EXPECT_EQ(tainted.kind(), ExceptionState::Kind::SecurityError);
}

TEST(EmbeddedCanvas, ToBlobAndOffscreenHooks) {
  Fixture f;
  struct Callback final : BlobCallback {
    void call(WrappableRef blob) override {
      ++calls;
      sawBlob = blob.object != nullptr;
    }
    int calls = 0;
    bool sawBlob = false;
  };
  auto canvas = f.make<HTMLCanvasElement>("canvas");
  ExceptionState es;
  auto cb = makeRef<Callback>();
  canvas->toBlob(cb, es);
  f.host.runAll();
  EXPECT_EQ(cb->calls, 1);
  EXPECT_FALSE(cb->sawBlob);  // no Blob factory installed: null
  canvas->transferControlToOffscreen(es);
  EXPECT_TRUE(es.hadException());  // no OffscreenCanvas factory
  EXPECT_EQ(es.code(), DOMExceptionCode::NotSupportedError);
}

// --- map / area ------------------------------------------------------------------------------------------------------------------------

TEST(EmbeddedMap, CoordinateParsing) {
  auto c = parseAreaCoordinates(u" 1.5, 2;3 ,x4% 5abc ,,");
  ASSERT_EQ(c.size(), 5u);
  EXPECT_EQ(c[0].value, 1.5);
  EXPECT_EQ(c[2].value, 3.0);
  EXPECT_TRUE(c[3].isPercent);
  EXPECT_EQ(c[3].value, 4.0);
  EXPECT_EQ(c[4].value, 5.0);
  EXPECT_EQ(parseAreaCoordinates(std::u16string(100000, u'1')).size(), 1u);
  EXPECT_LE(parseAreaCoordinates(std::u16string(100000, u',') + u"1,1,1").size(), 4096u);
}

TEST(EmbeddedMap, HitRegionsAndMapLookup) {
  Fixture f;
  f.parseInto(u"<img id=i usemap='#M'><map name=M id=m>"
              u"<area id=r shape=rect coords='10,10,50,40'>"
              u"<area id=c shape=circle coords='100,100,20'>"
              u"<area id=p shape=poly coords='200,0,300,0,250,80,7'>"
              u"<area id=pc shape=rect coords='50%,50%,100%,100%'>"
              u"<area id=d shape=default href='/fallback'>"
              u"</map>");
  auto* map = HTMLMapElement::findByUseMap(*f.doc, "#M");
  ASSERT_TRUE(map != nullptr);
  EXPECT_EQ(map->areas()->length(), 5u);
  EXPECT_TRUE(HTMLMapElement::findByUseMap(*f.doc, "M") == nullptr);
  EXPECT_TRUE(HTMLMapElement::findByUseMap(*f.doc, "#") == nullptr);
  EXPECT_TRUE(HTMLMapElement::findByUseMap(*f.doc, "#m") == nullptr);  // case-sensitive in no-quirks mode: name only
  auto idAt = [&](double x, double y) {
    HTMLAreaElement* a = map->areaAtPoint(x, y, 400, 200);
    return a ? a->id().toUtf8() : std::string("none");
  };
  EXPECT_EQ(idAt(10, 10), "r");      // the left/top edges are inside
  EXPECT_EQ(idAt(50, 20), "d");      // the right edge is outside the rectangle: only the default area is left
  EXPECT_EQ(idAt(100, 120), "c");    // on the circle's boundary
  EXPECT_EQ(idAt(100, 121), "d");
  EXPECT_EQ(idAt(250, 20), "p");     // inside the triangle
  EXPECT_EQ(idAt(250, 90), "d");
  EXPECT_EQ(idAt(250, 150), "pc");   // 50% of 400x200 is (200,100)..(400,200)
  auto* rect = static_cast<HTMLAreaElement*>(f.doc->getElementById(AtomicString("r")));
  rect->setAttribute(qn("coords"), attr("40,30,5,3"));  // reversed corners are normalised
  EXPECT_TRUE(rect->containsPoint(10, 10, 0, 0));
  rect->setAttribute(qn("coords"), attr("1,2,3"));       // too few numbers: no region
  EXPECT_FALSE(rect->containsPoint(2, 2, 0, 0));
  EXPECT_EQ(rect->shape(), HTMLAreaElement::Shape::Rect);
  rect->setAttribute(qn("shape"), attr("CIRC"));
  EXPECT_EQ(rect->shape(), HTMLAreaElement::Shape::Circle);
}

TEST(EmbeddedMap, AreaHyperlinkAttributes) {
  Fixture f;
  auto area = f.make<HTMLAreaElement>("area");
  EXPECT_EQ(area->href(), String(""));
  EXPECT_EQ(area->protocol(), String(":"));
  area->setHref("https://u:p@host.test:8443/a/b?q=1#frag");
  EXPECT_EQ(area->origin(), String("https://host.test:8443"));
  EXPECT_EQ(area->host(), String("host.test:8443"));
  EXPECT_EQ(area->pathname(), String("/a/b"));
  EXPECT_EQ(area->search(), String("?q=1"));
  EXPECT_EQ(area->hash(), String("#frag"));
  EXPECT_EQ(area->username(), String("u"));
  area->setPathname("/z");
  area->setHash("");
  EXPECT_EQ(area->href(), String("https://u:p@host.test:8443/z?q=1"));
  area->setHref("/relative");
  EXPECT_EQ(area->href(), String("http://example.test/relative"));
  EXPECT_TRUE(area->isLink());
  f.body->appendChild(area, f.es);
  area->setAttribute(qn("target"), attr("_blank"));
  dom::Event click(AtomicString("click"));
  area->activationBehavior(click);
  ASSERT_EQ(f.host.navigations.size(), 1u);
  EXPECT_EQ(f.host.navigations[0], "http://example.test/relative|_blank");
}

// --- hostile input -----------------------------------------------------------------------------------------------------------

TEST(EmbeddedRobustness, HostileMarkupDoesNotCrashOrHang) {
  Fixture f;
  std::u16string markup = u"<picture>";
  for (int i = 0; i < 3000; ++i) markup += u"<source srcset='x.png 1x' media='(min-width:1px)'>";
  markup += u"<img src='data:,a'></picture><map name=m>";
  for (int i = 0; i < 2000; ++i) markup += u"<area shape=poly coords='1,2,3,4,5,6,7,8,9,10,11,12,13,14'>";
  markup += u"</map><video src='a.mp4'><source src='b'><track kind=captions></video><audio><source></audio>"
            u"<canvas width=99999999999 height=-4></canvas><object data='x'><embed src='y'></object>"
            u"<iframe src='javascript:1' srcdoc='<b>' sandbox='x y z'></iframe><frame src=''><img srcset='((((((' sizes='calc(('>";
  f.parseInto(markup.c_str());
  f.host.runAll();
  auto* map = HTMLMapElement::findByUseMap(*f.doc, "#m");
  ASSERT_TRUE(map != nullptr);
  EXPECT_EQ(map->areas()->length(), 2000u);
  EXPECT_TRUE(map->areaAtPoint(5, 5, 100, 100) == nullptr);
  // Corruption sweep: every prefix of a small document with the embedded elements parses and settles.
  const std::u16string small = u"<picture><source srcset='a 1x'><img src='data:image/png;base64,AAAA' srcset='b 2x' sizes='5px'></picture>"
                               u"<video poster='p'><track src='t'><source src='s' type='video/x'></video><object type='image/png' data='d'></object>";
  for (size_t n = 0; n <= small.size(); n += 3) {
    f.parseInto(small.substr(0, n).c_str());
    f.host.runAll();
  }
  EXPECT_TRUE(imageMapFor(*f.doc->createElement(AtomicString("img"), f.es)) == nullptr);
}
