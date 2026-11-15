// browser-core tests (docs/design/browser.md §2-§6): document loading and the load event, the lifecycle and forced
// updates, the steps of "update the rendering" in order, timers and rAF on virtual time, the virtual-time pauser with a
// slow XHR, the settle rule, the headless outputs, script tests and probes, Location, the Chrome probes, and the teardown
// order leaving zero live wrappers.
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/file.h"
#include "codec/png.h"
#include "browser/animation_frame.h"
#include "browser/engine.h"
#include "browser/frame.h"
#include "browser/headless.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigation/location.h"
#include "browser/page.h"
#include "browser/media_query_list.h"
#include "browser/navigator.h"
#include "browser/rendering.h"
#include "browser/screen.h"
#include "browser/view_transition_hooks.h"
#include "browser/visual_viewport.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/events/more_events.h"
#include "dom/timers.h"
#include "framework/test.h"
#include "gfx/bitmap.h"
#include "html/frame_owner.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/display_list.h"
#include "paint/hit_test/hit_test.h"
#include "webapi/crypto/crypto.h"

#if CPP_HTML_HAVE_BINDINGS
#include "bindings/bindings.h"
#endif

using namespace web;
using namespace web::browser;

namespace {

// The generated interfaces, for the tests that run real page script (the earlier wave-0 tests use the bootstrap globals
// and work either way). Once installed they stay.
void useBindings() {
#if CPP_HTML_HAVE_BINDINGS
  initializeEngine();
  web::bindings::initialize();
#endif
}

std::string tempFile(const std::string& name, const std::string& contents) {
  std::filesystem::path dir = std::filesystem::temp_directory_path() / "cpp_html_browser_test";
  std::filesystem::create_directories(dir);
  std::string path = (dir / name).string();
  writeTextFile(path, contents);
  return path;
}

bool jsAvailable(Page& page) {
  js::Realm* realm = page.mainFrame().realm();
  return realm && realm->isAlive();
}

// Runs the page's loop until `done` or nothing is left to do (virtual time jumps over timers).
void runUntil(Page& page, const std::function<bool()>& done, int maxSteps = 100000) {
  EventLoop& loop = page.eventLoop();
  for (int i = 0; i < maxSteps && !done(); ++i) {
    if (loop.runOneTask()) continue;
    if (!loop.hasPendingWork() && page.isNetworkIdle()) return;
    loop.waitForWork(0.05);
  }
}

}  // namespace

TEST(Page, InitialDocumentAndLoadHTML) {
  Page page(PageSettings(), nullptr);
  ASSERT_TRUE(page.mainFrame().document());
  EXPECT_TRUE(page.mainFrame().document()->url().scheme() == "about");
  EXPECT_TRUE(page.mainFrame().loader().isInitialEmptyDocument());
  page.loadHTML("<!doctype html><title>T</title><p id=x>hello</p>", url::URL::parse(std::string_view("about:blank")));
  dom::Document* doc = page.mainFrame().document();
  ASSERT_TRUE(doc);
  EXPECT_TRUE(doc->body());
  EXPECT_TRUE(doc->getElementById(AtomicString("x")));
  EXPECT_FALSE(page.mainFrame().loader().isInitialEmptyDocument());
  runUntil(page, [&] { return page.isLoadComplete(); });
  EXPECT_TRUE(page.isLoadComplete());
  EXPECT_TRUE(doc->readyState() == dom::DocumentReadyState::Complete);
  EXPECT_EQ(doc->title(), String("T"));
}

TEST(Page, LoadEventOrder) {
  Page page(PageSettings(), nullptr);
  std::vector<std::string> order;
  page.loadHTML("<!doctype html><p>x", url::URL::parse(std::string_view("about:blank")));
  dom::Document* doc = page.mainFrame().document();
  Window& window = page.mainFrame().window();
  auto record = [&](const char* name) {
    return makeRef<dom::NativeEventListener>([&order, name](dom::Event&) { order.push_back(name); });
  };
  window.addEventListener(AtomicString("load"), record("load"));
  window.addEventListener(AtomicString("pageshow"), record("pageshow"));
  doc->addEventListener(AtomicString("readystatechange"), record("readystatechange"));
  runUntil(page, [&] { return page.isLoadComplete(); });
  ASSERT_EQ(order.size(), 3u);
  EXPECT_EQ(order[0], std::string("readystatechange"));  // complete
  EXPECT_EQ(order[1], std::string("load"));
  EXPECT_EQ(order[2], std::string("pageshow"));
}

TEST(Window, TimersAndAnimationFramesOnVirtualTime) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body>", url::URL::parse(std::string_view("about:blank")));
  Window& window = page.mainFrame().window();
  std::vector<std::string> order;
  double start = page.eventLoop().now();
  window.setTimeout(dom::NativeTimerHandler::create([&] { order.push_back("timeout-3000"); }), 3000, {});
  window.setTimeout(dom::NativeTimerHandler::create([&] { order.push_back("timeout-0"); }), 0, {});
  double rafTime = -1;
  window.requestAnimationFrame(NativeFrameRequestCallback::create([&](double t) {
    order.push_back("raf");
    rafTime = t;
  }));
  unsigned cancelled = window.requestAnimationFrame(NativeFrameRequestCallback::create([&](double) { order.push_back("cancelled"); }));
  window.cancelAnimationFrame(cancelled);
  runUntil(page, [&] { return order.size() >= 3; });
  ASSERT_EQ(order.size(), 3u);
  EXPECT_EQ(order[0], std::string("timeout-0"));
  EXPECT_EQ(order[1], std::string("raf"));  // the first frame boundary (<= 16.7 ms) comes before 3 s
  EXPECT_EQ(order[2], std::string("timeout-3000"));
  EXPECT_GE(rafTime, 0.0);
  // Virtual time jumped: 3 s of loop time passed without waiting.
  EXPECT_GE(page.eventLoop().now() - start, 3.0);
  EXPECT_GE(page.renderingScheduler().frameCount(), 1u);
}

// Finished CSS animations (with and without fill) stop asking for rendering updates once they finish: Wikipedia's page
// rendered 47 frames a second forever after its animations ended (each frame restyled them, which asked for the next one).
// Animations of elements that display:none takes out of rendering do not run (CSS Animations 1 §3).
TEST(Window, FinishedAnimationsRequestNoFrames) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><style>@keyframes f{from{opacity:0}to{opacity:1}}#a{animation:f 50ms}#b{animation:f 80ms forwards}"
                "#c{animation:f 30ms 2}.inf{animation:f 1s infinite}</style><div id=a>a</div><div id=b>b</div><div id=c>c</div>"
                "<div style=display:none><div class=inf>hidden inside</div></div><div class=inf style=display:none>hidden</div>",
                url::URL::parse(std::string_view("about:blank")));
  Window& window = page.mainFrame().window();
  bool done = false;
  window.setTimeout(dom::NativeTimerHandler::create([&] { done = true; }), 1000, {});
  runUntil(page, [&] { return done; });
  ASSERT_TRUE(done);
  const uint64_t frames = page.renderingScheduler().frameCount();
  EXPECT_GE(frames, 3u);   // the animations ran
  EXPECT_FALSE(page.renderingScheduler().isFrameScheduled());
  done = false;
  window.setTimeout(dom::NativeTimerHandler::create([&] { done = true; }), 2000, {});
  runUntil(page, [&] { return done; });
  EXPECT_EQ(page.renderingScheduler().frameCount(), frames);
}

TEST(Window, LocationGettersAndFileOrigin) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<p>x", url::URL::parse(std::string_view("file:///tmp/a%20b/page.html?q=1#frag")));
  Location& location = page.mainFrame().window().location();
  EXPECT_EQ(location.protocol(), String("file:"));
  EXPECT_EQ(location.pathname(), String("/tmp/a%20b/page.html"));
  EXPECT_EQ(location.search(), String("?q=1"));
  EXPECT_EQ(location.hash(), String("#frag"));
  EXPECT_EQ(location.origin(), String("file://"));             // Chrome: location.origin of file: URLs
  EXPECT_EQ(page.mainFrame().window().origin(), String("file://"));  // self.origin too, in Chrome (same-origin checks stay opaque)
}

TEST(Frame, LifecycleRunsStyleAndLayout) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><style>div{width:100px;height:50px}</style><div id=d></div>",
                url::URL::parse(std::string_view("about:blank")));
  Frame& frame = page.mainFrame();
  frame.updateLifecycle(LifecycleTarget::Layout);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::LayoutClean);
  dom::Element* d = frame.document()->getElementById(AtomicString("d"));
  ASSERT_TRUE(d);
  EXPECT_TRUE(d->computedStyle() != nullptr);
  EXPECT_TRUE(d->layoutObject() != nullptr);
  frame.updateLifecycle(LifecycleTarget::Paint);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PaintClean);
  EXPECT_TRUE(frame.displayList());
}

TEST(FrameLoader, FileDocumentsAndMissingFiles) {
  std::string file = tempFile("doc.html", "<!doctype html><p id=p>from a file</p>");
  Page page(PageSettings(), nullptr);
  page.load(url::URL::fromFilePath(file));
  runUntil(page, [&] { return page.isLoadComplete(); });
  dom::Document* doc = page.mainFrame().document();
  ASSERT_TRUE(doc);
  EXPECT_TRUE(doc->url().isFileURL());
  EXPECT_EQ(doc->storageKey(), std::string("file://"));
  dom::Element* p = doc->getElementById(AtomicString("p"));
  ASSERT_TRUE(p);
  EXPECT_EQ(p->textContent(), String("from a file"));

  Page missing(PageSettings(), nullptr);
  missing.load(url::URL::fromFilePath("/nonexistent/cpp_html/missing.html"));
  runUntil(missing, [&] { return missing.isLoadComplete(); });
  EXPECT_TRUE(missing.loadFailed());
}

TEST(HeadlessRenderer, LoadSettleBitmapAndLayoutJson) {
  std::string page = tempFile("hello.html", "<!doctype html><title>Hello</title><h1>Hello</h1><p>world</p>");
  HeadlessOptions options;
  HeadlessRenderer renderer(options);
  std::string error;
  ASSERT_TRUE(renderer.load(page, &error)) << error;
  EXPECT_TRUE(renderer.waitUntilSettled());
  EXPECT_FALSE(renderer.timedOut());
  RefPtr<gfx::Bitmap> bitmap = renderer.renderBitmap();
  ASSERT_TRUE(bitmap);
  EXPECT_EQ(bitmap->width(), 1280);
  EXPECT_EQ(bitmap->height(), 720);
  JsonValue json = renderer.layoutJson();
  ASSERT_TRUE(json.isObject());
  EXPECT_EQ(json["format"].asString(), std::string("cpp_html-layout"));
  EXPECT_TRUE(json["nodes"].isArray());
  EXPECT_GE(json["nodes"].size(), 4u);  // html, head, title, body, h1, p
  std::string png = tempFile("hello.png", "");
  EXPECT_TRUE(renderer.writePNG(png));
  EXPECT_GT(readFile(png).value_or(Bytes()).size(), 8u);
  std::string bad;
  HeadlessRenderer other(options);
  EXPECT_FALSE(other.load("/nonexistent/cpp_html/nothing.html", &bad));
  EXPECT_FALSE(bad.empty());
}

TEST(HeadlessRenderer, ScriptTestsPassFailAndEmpty) {
  HeadlessOptions options;
  {
    HeadlessRenderer probeJs(options);
    probeJs.load("about:blank", nullptr);
    if (!jsAvailable(probeJs.page())) return;  // JavaScript compiled out: nothing to run
  }
  std::string pass = tempFile("pass.js",
                              "test(function () { assert_equals(1 + 1, 2); }, 'sync');\n"
                              "promise_test(function () { return new Promise(function (r) { setTimeout(r, 5000); }); },"
                              " 'virtual timer');\n");
  std::string fail = tempFile("fail.js", "test(function () { assert_true(false, 'nope'); }, 'bad');\n");
  std::string empty = tempFile("empty.js", "var x = 1;\n");
  std::string output;
  {
    HeadlessRenderer r(options);
    EXPECT_TRUE(r.runScriptTest(pass, output)) << output;
    EXPECT_TRUE(output.find("PASS sync") != std::string::npos) << output;
    EXPECT_TRUE(output.find("PASS virtual timer") != std::string::npos) << output;
  }
  {
    HeadlessRenderer r(options);
    EXPECT_FALSE(r.runScriptTest(fail, output));
    EXPECT_TRUE(output.find("FAIL bad: nope: expected true got false") != std::string::npos) << output;
  }
  {
    HeadlessRenderer r(options);
    EXPECT_FALSE(r.runScriptTest(empty, output));
    EXPECT_TRUE(output.find("PASS") == std::string::npos) << output;
  }
}

TEST(HeadlessRenderer, ProbeReturnsJson) {
  HeadlessOptions options;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load("about:blank", nullptr));
  if (!jsAvailable(r.page())) return;
  std::string probe = tempFile("probe.js",
                               "await new Promise(function (r) { setTimeout(r, 100); });\n"
                               "return {answer: 42, list: [1, 'two'], nothing: null};\n");
  std::string error;
  std::optional<JsonValue> result = r.runProbe(probe, &error);
  ASSERT_TRUE(result) << error;
  EXPECT_EQ((*result)["answer"].asInt(), 42);
  EXPECT_EQ((*result)["list"][1].asString(), std::string("two"));
  std::string broken = tempFile("broken.js", "throw new Error('boom');\n");
  EXPECT_FALSE(r.runProbe(broken, &error));
  EXPECT_TRUE(error.find("boom") != std::string::npos) << error;
}

// ARCHITECTURE.md §14.3: a probe whose promise never settles is a timeout (html_render exits 3), not an error.
TEST(HeadlessRenderer, UnsettledProbeTimesOut) {
  HeadlessOptions options;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load("about:blank", nullptr));
  if (!jsAvailable(r.page())) return;
  ASSERT_TRUE(r.waitUntilSettled());
  EXPECT_FALSE(r.timedOut());
  std::string probe = tempFile("never.js", "await new Promise(function () {});\nreturn 1;\n");
  std::string error;
  EXPECT_FALSE(r.runProbe(probe, &error));
  EXPECT_TRUE(r.timedOut()) << error;
}

// Oversize outputs are refused rather than allocated (16384 device pixels per side).
TEST(HeadlessRenderer, OversizeBitmapIsRefused) {
  HeadlessOptions options;
  options.viewportWidth = 1000;
  options.viewportHeight = 100;
  options.deviceScaleFactor = 20;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load("about:blank", nullptr));
  r.waitUntilSettled();
  EXPECT_FALSE(r.renderBitmap());
}

// --deterministic's seeded crypto source is process-global; the Page that installed it restores the default.
TEST(Page, DeterministicCryptoSourceIsRestored) {
  auto seededUUID = [] {
    webapi::Crypto::setRandomSource(webapi::Crypto::deterministicSource(0x5EED));
    String uuid = makeRef<webapi::Crypto>()->randomUUID();
    webapi::Crypto::setRandomSource(nullptr);
    return uuid;
  };
  String seeded = seededUUID();
  {
    PageSettings settings;
    settings.deterministic = true;
    Page page(settings, nullptr);
    EXPECT_EQ(makeRef<webapi::Crypto>()->randomUUID(), seeded);
  }
  EXPECT_NE(makeRef<webapi::Crypto>()->randomUUID(), seeded);
}

// ARCHITECTURE.md §6.9: a page with pending timers and closures over JS objects tears down to zero live wrappers
// and zero JS values (Runtime::shutdown CHECKs the QuickJS object count in Release too).
TEST(Page, TeardownLeavesNoLiveWrappers) {
  auto page = std::make_unique<Page>(PageSettings(), nullptr);
  page->loadHTML(
      "<!doctype html><script>\n"
      "var cycle = {}; cycle.self = cycle; cycle.fn = function () { return cycle; };\n"
      "setTimeout(function () { cycle.later = function () { return cycle.fn(); }; }, 10);\n"
      "setTimeout(function () { var never = cycle; }, 1e7);\n"
      "setInterval(function () { cycle.n = (cycle.n || 0) + 1; }, 20);\n"
      "Promise.resolve().then(function () { cycle.p = new Promise(function () {}); });\n"
      "</script>",
      url::URL::parse(std::string_view("about:blank")));
  runUntil(*page, [&] { return page->isLoadComplete(); });
  // Let the 10 ms timer and a few interval rounds run.
  EventLoop& loop = page->eventLoop();
  double until = loop.now() + 0.1;
  runUntil(*page, [&] { return loop.now() >= until; }, 10000);
  js::Runtime* runtime = page->jsRuntime();
  if (jsAvailable(*page)) {
    // The script really ran: its objects, closures and pending timers exist at teardown.
    js::ClassicScriptResult r = js::evaluateClassicScript(*page->mainFrame().realm(),
                                                          u"typeof cycle.later + ':' + (cycle.n > 0)",
                                                          url::URL::parse(std::string_view("about:blank")), 1);
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(r.value.asString().value_or(String()), String("function:true"));
  }
  page->teardown();
  if (runtime) {
    EXPECT_TRUE(runtime->isShutdown());
    EXPECT_EQ(runtime->liveWrapperCount(), 0u);
    EXPECT_EQ(runtime->liveSlotCount(), 0u);
  }
  page.reset();
}

TEST(Page, RenderingStopsWhenNothingIsDirty) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body>", url::URL::parse(std::string_view("about:blank")));
  runUntil(page, [&] { return page.isLoadComplete(); });
  // With nothing dirty and no rAF callbacks, frames stop being scheduled (the loop goes quiescent).
  page.mainFrame().updateLifecycle(LifecycleTarget::PrePaint);
  runUntil(page, [] { return false; }, 1000);
  EXPECT_FALSE(page.isRenderingNeeded());
}

// --- browser-core: lifecycle ------------------------------------------------------------------------------------

namespace {

url::URL blankURL() { return url::URL::parse(std::string_view("about:blank")); }

std::string evalString(Page& page, const std::string& source) {
  js::ClassicScriptResult r = js::evaluateClassicScript(*page.mainFrame().realm(), String::fromUtf8(source), blankURL(), 1);
  if (!r.ok) return "<threw>";
  return r.value.asString().value_or(String()).toUtf8();
}

void settle(Page& page) {
  runUntil(page, [&] { return page.isLoadComplete(); });
  runUntil(page, [] { return false; }, 100000);
}

class RecordingClient final : public PageClient {
 public:
  void scheduleFrame() override { ++frameRequests; }
  void titleChanged(const String& title) override { titles.push_back(title.toUtf8()); }
  void openNewWindow(const url::URL& u) override { opened.push_back(u.serialize()); }
  void didRenderFrame(const paint::DisplayList* list) override {
    ++rendered;
    lastListWasPainted = list != nullptr;
  }
  int frameRequests = 0, rendered = 0;
  bool lastListWasPainted = false;
  std::vector<std::string> titles, opened;
};

}  // namespace

TEST(Frame, LifecycleAdvancesOnlyToTheTargetAndStaysClean) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><style>div{width:10px}</style><div id=d></div>", blankURL());
  Frame& frame = page.mainFrame();
  frame.updateLifecycle(LifecycleTarget::Style);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::StyleClean);
  frame.updateLifecycle(LifecycleTarget::LayoutTree);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::LayoutTreeClean);
  frame.updateLifecycle(LifecycleTarget::Layout);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::LayoutClean);
  frame.updateLifecycle(LifecycleTarget::PrePaint);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PrePaintClean);
  frame.updateLifecycle(LifecycleTarget::Paint);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PaintClean);
  RefPtr<const paint::DisplayList> list = frame.displayList();
  // A forced update of an earlier stage on a clean frame changes nothing and repaints nothing.
  frame.updateLifecycle(LifecycleTarget::Style);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PaintClean);
  frame.updateLifecycle(LifecycleTarget::Layout);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PaintClean);
  frame.updateLifecycle(LifecycleTarget::Paint);
  EXPECT_TRUE(frame.displayList().get() == list.get());
  // An invalidation goes back to the start, and the next paint is new.
  frame.document()->getElementById(AtomicString("d"))->setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("width:20px"));
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::VisualUpdatePending);
  frame.updateLifecycle(LifecycleTarget::Paint);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PaintClean);
  EXPECT_TRUE(frame.displayList().get() != list.get());
  // invalidatePaint keeps layout and the property trees ("only paint is stale") and repaints.
  list = frame.displayList();
  frame.invalidatePaint();
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PrePaintClean);
  frame.updateLifecycle(LifecycleTarget::Paint);
  EXPECT_TRUE(frame.displayList().get() != list.get());
}

// A scroll needs no new property trees: pre-paint and hit tests take the offsets in place, sticky boxes included.
TEST(Frame, ScrollOffsetsReachThePropertyTreesInPlace) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body style='margin:0'><div id=s style='position:sticky;top:0;height:20px'></div>"
                "<div id=a style='height:600px'></div><div id=b style='height:600px'></div><div style='height:2000px'></div>",
                blankURL());
  Frame& frame = page.mainFrame();
  frame.updateLifecycle(LifecycleTarget::Paint);
  dom::Document& doc = *frame.document();
  EXPECT_EQ(paint::elementFromPoint(doc, 10, 300), doc.getElementById(AtomicString("a")));
  frame.layoutView().viewportScroller().setScrollOffset(gfx::Point(0, 700), layout::ScrollType::Programmatic);
  // Nothing invalidated the lifecycle: the hit test brings the frame's trees to the new offset itself.
  EXPECT_EQ(paint::elementFromPoint(doc, 10, 300), doc.getElementById(AtomicString("b")));
  EXPECT_EQ(paint::elementFromPoint(doc, 10, 10), doc.getElementById(AtomicString("s")));   // stuck at the top
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PrePaintClean);   // the painted list is stale, the trees are not
  frame.updateLifecycle(LifecycleTarget::Paint);
  EXPECT_TRUE(frame.lifecycleState() == DocumentLifecycle::PaintClean);
}

// The layout tree stage alone sees DOM-only changes (layout-tree's request): an appended element gets its box.
TEST(Frame, LayoutTreeStageSeesDOMOnlyChanges) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body>", blankURL());
  Frame& frame = page.mainFrame();
  frame.updateLifecycle(LifecycleTarget::Paint);
  dom::Document* doc = frame.document();
  ExceptionState es;
  RefPtr<dom::Element> e = doc->createElement(AtomicString("div"), es);
  doc->body()->appendChild(*e, es);
  frame.updateLifecycle(LifecycleTarget::LayoutTree);
  EXPECT_TRUE(e->layoutObject() != nullptr);
}

TEST(Frame, ForcedLayoutFromScriptIsVisibleAtOnce) {
  useBindings();
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><div id=d style='width:10px;height:10px'></div>", blankURL());
  if (!jsAvailable(page)) return;
  EXPECT_EQ(evalString(page, "var d = document.getElementById('d'); d.style.width = '33px'; getComputedStyle(d).width"),
            std::string("33px"));
  EXPECT_EQ(evalString(page, "d.style.width = '44px'; getComputedStyle(d).width"), std::string("44px"));
}

// --- browser-core: the steps of update the rendering -----------------------------------------------------------------

// ARCHITECTURE.md §8.4: pagereveal, resize, media queries, rAF, then layout (a rAF's mutation is visible to the observers
// after it), with the view transition hooks around; per step across the frame tree.
TEST(Page, UpdateTheRenderingStepOrder) {
  std::vector<std::string> order;
  ViewTransitionHooks hooks;
  hooks.performPendingOperations = [&](dom::Document&) { order.push_back("vt-operations"); };
  hooks.captureState = [&](dom::Document&) { order.push_back("vt-capture"); };
  setViewTransitionHooks(hooks);
  {
    Page page(PageSettings(), nullptr);
    page.loadHTML("<!doctype html><div id=d></div>", blankURL());
    runUntil(page, [&] { return page.isLoadComplete(); });
    Window& window = page.mainFrame().window();
    auto record = [&](const char* name) {
      return makeRef<dom::NativeEventListener>([&order, name](dom::Event&) { order.push_back(name); });
    };
    // Nothing has rendered yet: the first frame reveals.
    window.addEventListener(AtomicString("pagereveal"), makeRef<dom::NativeEventListener>([&](dom::Event& e) {
      order.push_back("pagereveal");
      EXPECT_EQ(std::string(e.interfaceName()), std::string("PageRevealEvent"));
    }));
    window.addEventListener(AtomicString("resize"), record("resize"));
    window.visualViewport().addEventListener(AtomicString("resize"), record("vv-resize"));
    RefPtr<MediaQueryList> mql = window.matchMedia("(min-width: 1000px)");
    EXPECT_TRUE(mql->matches());
    RefPtr<MediaQueryList> unchanged = window.matchMedia("screen");
    mql->addEventListener(AtomicString("change"), makeRef<dom::NativeEventListener>([&](dom::Event& e) {
      order.push_back("mql-change");
      auto& event = static_cast<MediaQueryListEvent&>(e);
      EXPECT_FALSE(event.matches());
      EXPECT_EQ(event.media(), String("(min-width: 1000px)"));
    }));
    unchanged->addEventListener(AtomicString("change"), record("mql-unchanged"));
    window.requestAnimationFrame(NativeFrameRequestCallback::create([&](double) {
      order.push_back("raf");
      // A later frame gets the callbacks added now; the layout of step 10 sees this frame's changes.
      page.mainFrame().document()->getElementById(AtomicString("d"))->setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString("width:5px"));
    }));
    page.setViewportSize(800, 600);
    page.renderingScheduler().runFrame();
    std::vector<std::string> expected = {"pagereveal", "resize", "vv-resize", "mql-change", "raf", "vt-operations", "vt-capture"};
    ASSERT_EQ(order.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) EXPECT_EQ(order[i], expected[i]);
    EXPECT_EQ(page.mainFrame().document()->getElementById(AtomicString("d"))->layoutObject() != nullptr, true);
    EXPECT_TRUE(page.mainFrame().lifecycleState() == DocumentLifecycle::PrePaintClean);
    EXPECT_FALSE(mql->matches());
    // A second frame: the document is revealed already, nothing is resized.
    order.clear();
    page.renderingScheduler().runFrame();
    ASSERT_EQ(order.size(), 2u);
    EXPECT_EQ(order[0], std::string("vt-operations"));
    EXPECT_EQ(page.mainFrame().animationFrameCount(), 2u);
  }
  setViewTransitionHooks(ViewTransitionHooks());
}

TEST(Page, RenderBlockedAndSuppressedDocumentsSkipTheirFrame) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  dom::Document* doc = page.mainFrame().document();
  int rafs = 0;
  page.mainFrame().window().requestAnimationFrame(NativeFrameRequestCallback::create([&](double) { ++rafs; }));
  doc->addRenderBlockingResource();
  page.renderingScheduler().runFrame();
  EXPECT_EQ(rafs, 0);
  EXPECT_TRUE(page.isRenderingNeeded());
  doc->removeRenderBlockingResource();
  ViewTransitionHooks hooks;
  bool suppress = true;
  hooks.isRenderingSuppressed = [&](const dom::Document&) { return suppress; };
  setViewTransitionHooks(hooks);
  page.renderingScheduler().runFrame();
  EXPECT_EQ(rafs, 0);
  suppress = false;
  page.renderingScheduler().runFrame();
  EXPECT_EQ(rafs, 1);
  setViewTransitionHooks(ViewTransitionHooks());
}

TEST(Page, ScriptRemovingAFrameDuringAFrameIsSafe) {
  useBindings();
  Page page(PageSettings(), nullptr);
  if (!page.jsRuntime()) return;
  page.loadHTML("<!doctype html><iframe id=f srcdoc='<p>x'></iframe><iframe id=g srcdoc='<p>y'></iframe>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  if (!jsAvailable(page)) return;
  EXPECT_EQ(evalString(page,
                       "var f = document.getElementById('f'), g = document.getElementById('g'), hit = [];\n"
                       "requestAnimationFrame(function () { hit.push('top'); f.remove(); });\n"
                       "var gw = g.contentWindow; gw.requestAnimationFrame(function () { hit.push('g'); g.remove(); });\n"
                       "f.contentWindow.requestAnimationFrame(function () { hit.push('removed before its turn'); });\n"
                       "String(hit.length)"),
            std::string("0"));
  page.renderingScheduler().runFrame();
  EXPECT_EQ(evalString(page, "hit.join()"), std::string("top,g"));
  settle(page);
}

// HTML §8.1.7.3: frames run on a fixed cadence while something wants one; a rAF loop keeps them coming, virtual time
// moves in 16.667 ms steps and stops with the loop.
TEST(RenderingScheduler, CadenceUnderVirtualTime) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  Window& window = page.mainFrame().window();
  std::vector<double> times;
  std::function<void(double)> loop = [&](double t) {
    times.push_back(t);
    if (times.size() < 6) window.requestAnimationFrame(NativeFrameRequestCallback::create(loop));
  };
  window.requestAnimationFrame(NativeFrameRequestCallback::create(loop));
  runUntil(page, [&] { return times.size() >= 6; });
  ASSERT_EQ(times.size(), 6u);
  for (size_t i = 1; i < times.size(); ++i) EXPECT_NEAR(times[i] - times[i - 1], 1000.0 / 60, 0.01);
  settle(page);
  EXPECT_FALSE(page.renderingScheduler().isFrameScheduled());
}

// Interactive mode: the client is asked for vsync, calls runFrame and receives the main frame's display list.
TEST(RenderingScheduler, InteractiveModeUsesTheVsyncHook) {
  RecordingClient client;
  PageSettings settings;
  settings.headless = false;
  settings.virtualTime = false;
  Page page(settings, &client);
  page.loadHTML("<!doctype html><title>T</title><p>x", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); }, 1000);
  EXPECT_GE(client.frameRequests, 1);
  EXPECT_EQ(page.renderingScheduler().frameCount(), 0u);  // no timer stands in for vsync
  page.renderingScheduler().runFrame();
  EXPECT_EQ(client.rendered, 1);
  EXPECT_TRUE(client.lastListWasPainted);
  EXPECT_TRUE(page.mainFrame().lifecycleState() == DocumentLifecycle::PaintClean);
  ASSERT_GE(client.titles.size(), 1u);
  EXPECT_EQ(client.titles.back(), std::string("T"));
}

// --- browser-core: time -----------------------------------------------------------------------------------------------

TEST(Window, TimerAndFrameOrderWithVirtualTime) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  Window& window = page.mainFrame().window();
  std::vector<std::string> order;
  auto timer = [&](const char* name, int ms) {
    window.setTimeout(dom::NativeTimerHandler::create([&order, name] { order.push_back(name); }), ms, {});
  };
  timer("t40", 40);
  timer("t0", 0);
  timer("t10", 10);
  window.requestAnimationFrame(NativeFrameRequestCallback::create([&](double) { order.push_back("raf"); }));
  page.eventLoop().queueMicrotask([&] { order.push_back("micro"); });
  page.eventLoop().performMicrotaskCheckpoint();
  runUntil(page, [&] { return order.size() >= 5; });
  std::vector<std::string> expected = {"micro", "t0", "t10", "raf", "t40"};
  ASSERT_EQ(order.size(), expected.size());
  for (size_t i = 0; i < expected.size(); ++i) EXPECT_EQ(order[i], expected[i]);
}

#ifdef CPP_HTML_ENABLE_CURL
namespace {
// tools/http_test_server.py as a child process; its stdin pipe keeps it alive.
struct ServerProcess {
  pid_t pid = -1;
  int stdinFd = -1;
  int port = 0;
  ServerProcess() {
    signal(SIGPIPE, SIG_IGN);
    int in[2], out[2];
    if (pipe(in) || pipe(out)) return;
    std::string script = std::string(CPP_HTML_SOURCE_DIR) + "/tools/http_test_server.py";
    const char* py = std::getenv("CPP_HTML_PYTHON");
    std::vector<std::string> args = {py ? py : "python3", "-I", script, "--port", "0"};
    pid = fork();
    if (pid == 0) {
      dup2(in[0], 0);
      dup2(out[1], 1);
      for (int fd : {in[0], in[1], out[0], out[1]}) close(fd);
      std::vector<char*> argv;
      for (auto& a : args) argv.push_back(a.data());
      argv.push_back(nullptr);
      execvp(argv[0], argv.data());
      _exit(127);
    }
    close(in[0]);
    close(out[1]);
    stdinFd = in[1];
    std::string line;
    for (int waited = 0; waited < 15000 && line.find('\n') == std::string::npos; waited += 100) {
      pollfd p{out[0], POLLIN, 0};
      if (poll(&p, 1, 100) > 0) {
        char buf[64];
        ssize_t n = read(out[0], buf, sizeof buf);
        if (n <= 0) break;
        line.append(buf, static_cast<size_t>(n));
      }
    }
    close(out[0]);
    if (line.rfind("PORT ", 0) == 0) port = std::atoi(line.c_str() + 5);
  }
  ~ServerProcess() {
    if (stdinFd >= 0) close(stdinFd);
    if (pid > 0) {
      kill(pid, SIGTERM);
      waitpid(pid, nullptr, 0);
    }
  }
};
}  // namespace

// ARCHITECTURE.md §8.3, Chrome's pauseIfNetworkFetchesPending: virtual time does not advance while a fetch is in flight,
// so a 50 ms XHR finishes before a 3 s timer started before it, and the timer still sees 3 s of virtual time pass.
TEST(Page, VirtualTimeWaitsForTheNetworkLikeChrome) {
  useBindings();
  ServerProcess server;
  ASSERT_TRUE(server.port > 0) << "python3 tools/http_test_server.py did not start";
  HeadlessOptions options;
  HeadlessRenderer r(options);
  std::string base = "http://127.0.0.1:" + std::to_string(server.port);
  std::string error;
  ASSERT_TRUE(r.load(base + "/fx/page.html", &error)) << error;
  if (!jsAvailable(r.page())) return;
  std::string dir = std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/browser-core/";
  std::optional<JsonValue> result = r.runProbe(dir + "xhr_order.js", &error);
  ASSERT_TRUE(result) << error;
  std::optional<std::string> reference = readTextFile(dir + "xhr_order.chrome.json");
  ASSERT_TRUE(reference);
  std::optional<JsonValue> chrome = JsonValue::parse(*reference);
  ASSERT_TRUE(chrome);
  EXPECT_EQ(result->serialize(0), chrome->serialize(0));
  EXPECT_EQ((*chrome)["log"][0].asString(), std::string("xhr"));
  EXPECT_EQ((*chrome)["log"][2].asString(), std::string("timer"));
}
#endif  // CPP_HTML_ENABLE_CURL

// The pauser itself, without a network: a virtual timer does not fire while something is in flight.
TEST(Page, VirtualTimePauserInstalledHeadless) {
  HeadlessOptions options;
  options.settleMs = 100;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load("about:blank", nullptr));
  double before = r.page().eventLoop().now();
  EXPECT_TRUE(r.waitUntilSettled());
  EXPECT_GE(r.page().eventLoop().now() - before, 0.1);
  EXPECT_LE(r.page().eventLoop().now() - before, 0.2);
}

// --- browser-core: settle, full page, frames ---------------------------------------------------------------------------

// ARCHITECTURE.md §8.5: timers due in the 500 ms window fire; later ones do not; two more frames run afterwards.
TEST(HeadlessRenderer, SettleRuleTimersAndFrames) {
  useBindings();
  std::string path = tempFile("settle.html",
                              "<!doctype html><script>\n"
                              "window.events = [];\n"
                              "setTimeout(function () { events.push('t400'); }, 400);\n"
                              "setTimeout(function () { events.push('t600'); }, 600);\n"
                              "</script>");
  HeadlessOptions options;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load(path, nullptr));
  if (!jsAvailable(r.page())) return;
  uint64_t framesBefore = r.page().renderingScheduler().frameCount();
  EXPECT_TRUE(r.waitUntilSettled());
  EXPECT_EQ(*r.evaluate(u"events.join()", "about:blank"), String("t400"));
  EXPECT_GE(r.page().renderingScheduler().frameCount(), framesBefore + 2);
}

TEST(HeadlessRenderer, FullPageBitmapCoversTheDocument) {
  std::string path = tempFile("tall.html", "<!doctype html><body style='margin:0'><div style='width:1600px;height:1500px;background:#00f'></div>");
  HeadlessOptions options;
  options.fullPage = true;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load(path, nullptr));
  r.waitUntilSettled();
  RefPtr<gfx::Bitmap> bitmap = r.renderBitmap();
  ASSERT_TRUE(bitmap);
  EXPECT_EQ(bitmap->width(), 1600);
  EXPECT_EQ(bitmap->height(), 1500);
  HeadlessOptions viewport;
  HeadlessRenderer v(viewport);
  ASSERT_TRUE(v.load(path, nullptr));
  v.waitUntilSettled();
  RefPtr<gfx::Bitmap> small = v.renderBitmap();
  ASSERT_TRUE(small);
  EXPECT_EQ(small->width(), 1280);
  EXPECT_EQ(small->height(), 720);
}

namespace {
// tests/pages/positioned/pos-sticky-01.html: Chrome reports scrollY 200 and keeps the bar at the top of the viewport.
const char kStickyScrollPage[] =
    "<!doctype html><style>.s{position:sticky;top:0;background:#9bd;height:30px}body{margin:0}"
    ".c{height:1000px;background:#eee}</style><body><div class=s>sticky</div><div class=c></div>"
    "<script>scrollTo(0,200)</script>";
}  // namespace

// window.scrollTo really scrolls a page with a sticky box. The sticky pages' images need the sticky offset below, not an
// unscrolled page that happens to look the same (document.scrollY is part of the layout metric).
TEST(HeadlessRenderer, ScrollToScrollsAPageWithAStickyBox) {
  useBindings();
  std::string path = tempFile("sticky_scroll.html", kStickyScrollPage);
  HeadlessOptions options;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load(path, nullptr));
  if (!jsAvailable(r.page())) return;
  EXPECT_TRUE(r.waitUntilSettled());
  EXPECT_EQ(*r.evaluate(u"String(scrollY)", "about:blank"), String("200"));
  JsonValue json = r.layoutJson();
  EXPECT_EQ(json["document"]["scrollY"].asInt(), 200);
  EXPECT_EQ(json["document"]["scrollHeight"].asInt(), 1030);
}

// CSS Position 3 §3.4, end to end through html_render's pipeline: layout-positioned fills StickyData and computeOffset,
// paint-core applies the offset. Until both land the bar scrolls out of view (pos-sticky-01, -04 and -08 fail their images).
TEST(HeadlessRenderer, StickyBoxStaysInViewAfterScrollTo) {
  useBindings();
  std::string path = tempFile("sticky_scroll.html", kStickyScrollPage);
  HeadlessOptions options;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load(path, nullptr));
  if (!jsAvailable(r.page())) return;
  EXPECT_TRUE(r.waitUntilSettled());
  JsonValue json = r.layoutJson();
  bool foundBar = false;
  for (size_t i = 0; i < json["nodes"].size(); ++i) {
    const JsonValue& node = json["nodes"][i];
    if (node["tag"].asString() != "div" || !node["box"].isArray()) continue;
    if (node["box"][size_t(3)].asInt() != 30) continue;
    foundBar = true;
    EXPECT_EQ(node["box"][size_t(1)].asInt(), 200);  // the dump is in document coordinates, as in the Chrome reference
  }
  EXPECT_TRUE(foundBar);
  RefPtr<gfx::Bitmap> bitmap = r.renderBitmap();
  ASSERT_TRUE(bitmap);
  gfx::Color bar = bitmap->pixel(640, 15);
  EXPECT_EQ(int(bar.r8()), 0x99);
  EXPECT_EQ(int(bar.g8()), 0xbb);
  EXPECT_EQ(int(bar.b8()), 0xdd);
}

TEST(HeadlessRenderer, DevicePixelRatioScalesTheBitmap) {
  HeadlessOptions options;
  options.viewportWidth = 300;
  options.viewportHeight = 200;
  options.deviceScaleFactor = 2;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load("about:blank", nullptr));
  r.waitUntilSettled();
  RefPtr<gfx::Bitmap> bitmap = r.renderBitmap();
  ASSERT_TRUE(bitmap);
  EXPECT_EQ(bitmap->width(), 600);
  EXPECT_EQ(bitmap->height(), 400);
}

// ARCHITECTURE.md §14.2 "Frames": a child frame's dump is in top-document coordinates.
TEST(HeadlessRenderer, ChildFrameDumpInTopDocumentCoordinates) {
  std::string path = tempFile("frames.html",
                              "<!doctype html><body style='margin:0'><iframe style='position:absolute;left:30px;top:40px;width:200px;"
                              "height:100px;border:2px solid;padding:3px' srcdoc='<!doctype html><body style=&quot;margin:0&quot;>"
                              "<div style=&quot;width:50px;height:60px&quot;>a</div>'></iframe>");
  HeadlessOptions options;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load(path, nullptr));
  r.waitUntilSettled();
  JsonValue json = r.layoutJson();
  ASSERT_TRUE(json["frames"].isArray());
  ASSERT_EQ(json["frames"].size(), 1u);
  const JsonValue& child = json["frames"][0];
  EXPECT_EQ(child["viewport"]["width"].asInt(), 200);
  EXPECT_EQ(child["viewport"]["height"].asInt(), 100);
  bool found = false;
  for (const JsonValue& node : child["nodes"].asArray()) {
    if (node["tag"].asString() != "div" && node["name"].asString() != "DIV" && node["name"].asString() != "div") continue;
    found = true;
    EXPECT_NEAR(node["box"][0].asNumber(), 35, 0.01);  // 30 + border 2 + padding 3
    EXPECT_NEAR(node["box"][1].asNumber(), 45, 0.01);
    EXPECT_NEAR(node["box"][2].asNumber(), 50, 0.01);
  }
  EXPECT_TRUE(found) << child.serialize(0).substr(0, 400);
}

// paint.md §3.3 step 5: a same-origin <iframe> paints the display list of the frame it hosts (Frame::runPaint hands it through
// PaintOptions::childFrameList); before, every iframe was blank. The device scale factor reaches the paint options too.
TEST(HeadlessRenderer, AnIframePaintsItsContent) {
  std::string path = tempFile("iframe_paint.html",
                              "<!doctype html><body style='margin:0;background:#fff'><iframe style='position:absolute;left:30px;top:40px;"
                              "width:100px;height:60px;border:0' srcdoc='<!doctype html><body style=&quot;margin:0&quot;>"
                              "<div style=&quot;width:50px;height:30px;background:#f00&quot;></div>'></iframe>");
  for (int scale : {1, 2}) {
    HeadlessOptions options;
    options.deviceScaleFactor = static_cast<float>(scale);
    HeadlessRenderer r(options);
    ASSERT_TRUE(r.load(path, nullptr));
    r.waitUntilSettled();
    RefPtr<gfx::Bitmap> bitmap = r.renderBitmap();
    ASSERT_TRUE(bitmap);
    auto at = [&](int x, int y) { return bitmap->pixel(x * scale, y * scale); };
    EXPECT_TRUE(at(40, 50).r8() > 240 && at(40, 50).g8() < 20 && at(40, 50).b8() < 20) << "inside the child's red box, scale " << scale;
    EXPECT_TRUE(at(100, 50).g8() > 240) << "past the child's box the frame is white";
    EXPECT_TRUE(at(10, 10).g8() > 240 && at(10, 10).r8() > 240) << "outside the iframe";
  }
}

// CSS Overflow 3 §3.3: <body>'s overflow went to the viewport, so body is neither a scroll container nor a clip. A page with
// html,body{height:100%} body{overflow-x:hidden} scrolls as the viewport and paints the content past body's box after it.
TEST(HeadlessRenderer, BodyOverflowGoesToTheViewportAndDoesNotClipTheBody) {
  std::string path = tempFile("body_overflow.html",
                              "<!doctype html><style>html{height:100%}body{margin:0;height:100px;overflow-x:hidden}"
                              "#t{height:2000px;background:#f00}</style><body><div id=t></div>");
  HeadlessOptions options;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load(path, nullptr));
  r.waitUntilSettled();
  dom::Document* doc = r.page().mainFrame().document();
  ASSERT_TRUE(doc && doc->body() && doc->body()->layoutObject());
  const auto& body = static_cast<const layout::LayoutBox&>(*doc->body()->layoutObject());
  EXPECT_FALSE(body.isScrollContainer());
  EXPECT_TRUE(body.scrollableArea() == nullptr);
  RefPtr<gfx::Bitmap> bitmap = r.renderBitmap();
  ASSERT_TRUE(bitmap);
  // The content past body's 100px box is painted (clipped to body it would be the canvas white).
  EXPECT_TRUE(bitmap->pixel(10, 300).r8() > 240 && bitmap->pixel(10, 300).g8() < 20);
}

// Blink allows one level of self-reference (HTMLFrameElementBase::IsURLAllowed): a page embedding its own URL loads once, and the
// copy cannot embed it again.
TEST(HeadlessRenderer, ASelfReferencingIframeLoadsOnce) {
  useBindings();
  std::string path = tempFile("self_ref.html", "<!doctype html><body><iframe src='self_ref.html#x'></iframe>");
  HeadlessOptions options;
  HeadlessRenderer r(options);
  ASSERT_TRUE(r.load(path, nullptr));
  r.waitUntilSettled();
  // The child is there with the page, and its own iframe was refused: that frame stays on its initial about:blank document.
  ASSERT_EQ(r.page().mainFrame().children().size(), 1u);
  Frame& child = *r.page().mainFrame().children()[0];
  ASSERT_TRUE(child.document() != nullptr);
  EXPECT_TRUE(child.document()->url().serialize(true).find("self_ref.html") != std::string::npos);
  ASSERT_EQ(child.children().size(), 1u);
  ASSERT_TRUE(child.children()[0]->document() != nullptr);
  EXPECT_EQ(child.children()[0]->document()->url().serialize(), std::string("about:blank"));
}

// HTML §7.2.2.3: window[i] answers with the window's own child navigables, whichever realm reads it (`parent.frames[1]` from a child).
TEST(Page, IndexedFramesResolveAgainstTheOwningWindow) {
  useBindings();
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><iframe id=a srcdoc=\"<script>parent.seen = [parent.frames[1] === parent.document.getElementById('b').contentWindow, "
                "parent.length, window.length].join()</script>\"></iframe><iframe id=b srcdoc='<p>b'></iframe>",
                blankURL());
  settle(page);
  if (!jsAvailable(page)) return;
  EXPECT_EQ(evalString(page, "window.seen"), "true,2,0");
  EXPECT_EQ(evalString(page, "String(frames[0] === document.getElementById('a').contentWindow && frames[1].length === 0)"), "true");
}

// A navigation replaces the main frame's Window, realm and document; the old ones go away once the task that committed it
// has finished, and nothing from the old page survives (no growth over many navigations).
TEST(Page, MainFrameNavigationsReleaseTheOldPage) {
  useBindings();
  Page page(PageSettings(), nullptr);
  if (!page.jsRuntime()) return;
  std::string body =
      "<!doctype html><div id=d></div><script>\n"
      "var big = []; for (var i = 0; i < 100; i++) big.push(document.createElement('div'));\n"
      "document.getElementById('d').onclick = function () { return big; };\n"
      "addEventListener('load', function () { return big; });\n"
      "setTimeout(function () { return big; }, 1e6);\n"
      "</script>";
  size_t wrappersAfterFirst = 0;
  for (int i = 0; i < 12; ++i) {
    page.loadHTML(String::fromUtf8(body), blankURL());
    runUntil(page, [&] { return page.isLoadComplete(); });
    page.eventLoop().runReadyTasks();
    page.jsRuntime()->runGC();
    if (i == 1) wrappersAfterFirst = page.jsRuntime()->liveWrapperCount();
  }
  EXPECT_LE(page.jsRuntime()->liveWrapperCount(), wrappersAfterFirst + 5);
}

// A stale window keeps answering after its frame went: properties read, calls start nothing, nothing crashes.
TEST(Window, DetachedWindowIsInert) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body>", blankURL());
  RefPtr<Window> old(&page.mainFrame().window());
  page.loadHTML("<!doctype html><body>", blankURL());
  EXPECT_TRUE(old->closed());
  EXPECT_EQ(old->innerWidth(), 0);
  EXPECT_EQ(old->length(), 0u);
  EXPECT_TRUE(old->top() == nullptr);
  EXPECT_TRUE(old->parent() == nullptr);
  EXPECT_EQ(old->setTimeout(dom::NativeTimerHandler::create([] {}), 0, {}), 0);
  EXPECT_EQ(old->requestAnimationFrame(NativeFrameRequestCallback::create([](double) {})), 0u);
  EXPECT_TRUE(old->getSelection() == nullptr);
  EXPECT_EQ(old->name(), String::emptyString());
  ExceptionState es;
  EXPECT_TRUE(old->open("about:blank", "_self", "", es) == nullptr);
  EXPECT_FALSE(es.hadException());
  old->scrollTo(1.0, 2.0);
  old->stop();
  old->notifyUserActivation();
}

// ARCHITECTURE.md §6.3: the objects script reaches through Window are realm roots, so expandos and listeners survive a
// GC with no script reference left; a MediaQueryList with a listener stays alive and still fires (CSSOM View §4.2).
TEST(Window, RootsSurviveGarbageCollection) {
  useBindings();
  Page page(PageSettings(), nullptr);
  if (!page.jsRuntime()) return;
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  if (!jsAvailable(page)) return;
  evalString(page,
             "window.__names = ['navigator', 'screen', 'visualViewport', 'performance', 'crypto', 'customElements',\n"
             "                  'scheduler', 'locationbar', 'external'];\n"
             "__names.forEach(function (n) { window[n].mark = n; });\n"
             "window.__changes = 0; window.__resizes = 0;\n"
             "matchMedia('(min-width: 1000px)').addEventListener('change', function () { __changes++; });\n"
             "visualViewport.addEventListener('resize', function () { __resizes++; });\n"
             "void 0");
  page.jsRuntime()->runGC();
  EXPECT_EQ(evalString(page, "__names.filter(function (n) { return window[n].mark !== n; }).join()"), std::string());
  page.setViewportSize(800, 600);
  page.renderingScheduler().runFrame();
  page.jsRuntime()->runGC();
  page.setViewportSize(1200, 600);
  page.renderingScheduler().runFrame();
  EXPECT_EQ(evalString(page, "__changes + ':' + __resizes"), std::string("2:2"));
}

// HTML §8.10.1: the timestamp of a frame is on performance.now()'s clock.
TEST(Window, FrameTimestampsAreOnThePerformanceClock) {
  useBindings();
  Page page(PageSettings(), nullptr);
  if (!page.jsRuntime()) return;
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  if (!jsAvailable(page)) return;
  evalString(page, "window.__d = ''; requestAnimationFrame(function (t) { __d = String(performance.now() - t); }); void 0");
  runUntil(page, [&] { return !evalString(page, "__d").empty(); });
  EXPECT_NEAR(std::atof(evalString(page, "__d").c_str()), 0.0, 0.001);
}

// A device scale change re-evaluates media queries without a `resize`; a size change fires both.
TEST(Page, DeviceScaleFactorChangeIsNotAResize) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  Window& window = page.mainFrame().window();
  int resizes = 0, changes = 0;
  window.addEventListener(AtomicString("resize"), makeRef<dom::NativeEventListener>([&](dom::Event&) { ++resizes; }));
  RefPtr<MediaQueryList> mql = window.matchMedia("(min-resolution: 2dppx)");
  mql->addEventListener(AtomicString("change"), makeRef<dom::NativeEventListener>([&](dom::Event&) { ++changes; }));
  page.setDeviceScaleFactor(2);
  page.renderingScheduler().runFrame();
  EXPECT_EQ(resizes, 0);
  EXPECT_EQ(changes, 1);
  EXPECT_NEAR(window.devicePixelRatio(), 2.0, 1e-9);
  page.setViewportSize(500, 400);
  page.renderingScheduler().runFrame();
  EXPECT_EQ(resizes, 1);
  EXPECT_EQ(window.innerWidth(), 500);
  EXPECT_EQ(window.visualViewport().width(), 500.0);
  page.setViewportSize(500, 400);
  page.renderingScheduler().runFrame();
  EXPECT_EQ(resizes, 1);
}

// HTML §6.4.3 user activation and the two CloseWatcher hooks.
TEST(Window, UserActivationStates) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><iframe srcdoc='x'></iframe>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  Window& top = page.mainFrame().window();
  ASSERT_EQ(top.length(), 1u);
  Window& child = *top.frames(0);
  EXPECT_FALSE(top.hasStickyActivation());
  EXPECT_FALSE(top.hasHistoryActionActivation());
  child.notifyUserActivation();
  EXPECT_TRUE(top.hasStickyActivation());
  EXPECT_TRUE(top.hasTransientActivation());
  EXPECT_TRUE(child.hasHistoryActionActivation());
  child.consumeHistoryActionActivation();
  EXPECT_FALSE(top.hasHistoryActionActivation());
  EXPECT_FALSE(child.hasHistoryActionActivation());
  EXPECT_TRUE(top.hasTransientActivation());
  page.eventLoop().advanceVirtualTime(6);
  EXPECT_FALSE(top.hasTransientActivation());
  EXPECT_TRUE(top.hasStickyActivation());
}

TEST(Window, OpenAndNavigateChooseExistingFrames) {
  RecordingClient client;
  Page page(PageSettings(), &client);
  page.loadHTML("<!doctype html><iframe name=kid srcdoc='x'></iframe>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  Frame& main = page.mainFrame();
  ASSERT_EQ(main.children().size(), 1u);
  Frame& child = *main.children()[0];
  EXPECT_EQ(child.browsingContextName(), String("kid"));
  EXPECT_TRUE(main.findFrameForTarget("kid") == &child);
  EXPECT_TRUE(child.findFrameForTarget("_parent") == &main);
  EXPECT_TRUE(child.findFrameForTarget("_TOP") == &main);
  EXPECT_TRUE(child.findFrameForTarget("") == &child);
  EXPECT_TRUE(main.findFrameForTarget("_parent") == &main);
  EXPECT_TRUE(main.findFrameForTarget("_blank") == nullptr);
  EXPECT_TRUE(main.findFrameForTarget("nobody") == nullptr);
  // A new window is the client's to open.
  ExceptionState es;
  EXPECT_TRUE(main.window().open("http://a.example/x", "_blank", "", es) == nullptr);
  ASSERT_EQ(client.opened.size(), 1u);
  EXPECT_EQ(client.opened[0], std::string("http://a.example/x"));
  main.navigate(url::URL::parse(std::string_view("http://b.example/")), "_blank", false);
  EXPECT_EQ(client.opened.size(), 2u);
}

TEST(Frame, SameOriginOfFrames) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<!doctype html><iframe srcdoc='x'></iframe>", url::URL::parse(std::string_view("https://a.example/")));
  runUntil(page, [&] { return page.isLoadComplete(); });
  Frame& main = page.mainFrame();
  ASSERT_EQ(main.children().size(), 1u);
  EXPECT_TRUE(main.isSameOrigin(*main.children()[0]));
  EXPECT_TRUE(main.children()[0]->isSameOrigin(main));
  Page opaque(PageSettings(), nullptr);
  opaque.loadHTML("<!doctype html><iframe srcdoc='x'></iframe>", blankURL());
  runUntil(opaque, [&] { return opaque.isLoadComplete(); });
  ASSERT_EQ(opaque.mainFrame().children().size(), 1u);
  EXPECT_TRUE(opaque.mainFrame().isSameOrigin(*opaque.mainFrame().children()[0]));  // inherited, though both read "null"
}

TEST(Navigator, IdentityAndUserAgentOverride) {
  PageSettings settings;
  settings.userAgent = "custom/1.0";
  Page page(settings, nullptr);
  Window& window = page.mainFrame().window();
  EXPECT_EQ(window.navigator().userAgent(), String("custom/1.0"));
  EXPECT_EQ(window.navigator().appVersion(), String("custom/1.0"));
  EXPECT_EQ(window.screen().width(), 1280);
  EXPECT_EQ(window.navigator().plugins().length(), 5u);
  EXPECT_TRUE(window.navigator().plugins().namedItem("WebKit built-in PDF") == window.navigator().plugins().item(4));
  EXPECT_EQ(window.navigator().mimeTypes().namedItem("text/pdf")->enabledPlugin()->name(), String("PDF Viewer"));
  ExceptionState bad;
  window.navigator().registerProtocolHandler("nope", "https://a/%s", bad);
  EXPECT_TRUE(bad.hadException());
  ExceptionState noPlaceholder;
  window.navigator().registerProtocolHandler("web+x", "https://a/", noPlaceholder);
  EXPECT_TRUE(noPlaceholder.hadException());
  ExceptionState ok;
  window.navigator().registerProtocolHandler("web+x", "https://a/%s", ok);
  EXPECT_FALSE(ok.hadException());
}

// --- the Chrome probes -------------------------------------------------------------------------------------------------

namespace {
// `ours` agrees with `chrome` everywhere, except at the listed dotted paths.
void compareProbe(const JsonValue& chrome, const JsonValue& ours, const std::string& path,
                  const std::vector<std::string>& allowed, std::vector<std::string>& out) {
  if (std::find(allowed.begin(), allowed.end(), path) != allowed.end()) return;
  if (chrome.isObject() && ours.isObject()) {
    for (const auto& [key, value] : chrome.asObject()) compareProbe(value, ours[key], path + "." + key, allowed, out);
    return;
  }
  if (chrome.serialize(0) != ours.serialize(0)) out.push_back(path + ": chrome " + chrome.serialize(0) + ", ours " + ours.serialize(0));
}

void runChromeProbe(const char* name, const char* page, const std::vector<std::string>& allowed) {
  useBindings();
  std::string dir = std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/browser-core/";
  std::string script = dir + name + ".js";
  std::optional<std::string> reference = readTextFile(dir + name + ".chrome.json");
  ASSERT_TRUE(reference);
  std::optional<JsonValue> chrome = JsonValue::parse(*reference);
  ASSERT_TRUE(chrome);
  HeadlessOptions options;
  HeadlessRenderer r(options);
  std::string error;
  ASSERT_TRUE(r.load(page ? dir + page : "about:blank", &error)) << error;
  if (!jsAvailable(r.page())) return;
  std::optional<JsonValue> ours = r.runProbe(script, &error);
  ASSERT_TRUE(ours) << error;
  std::vector<std::string> differences;
  compareProbe(*chrome, *ours, "", allowed, differences);
  std::string joined;
  for (const std::string& d : differences) joined += d + "\n";
  EXPECT_TRUE(differences.empty()) << joined;
}
}  // namespace

// Differences on purpose: webdriver (§15); history/location/navigation (browser-navigation, and the Navigation API is
// not exposed, §19). Open gaps, all with proto-followups: TaskController and friends (dom::AbortController is final);
// [SecureContext] members on a top-level about:blank (dom assumes about: documents are secure); Screen's parent and
// Chrome's shape (webref's IDL has no EventTarget parent, the generator takes parents from the IDL).
TEST(ChromeProbes, WindowValues) {
  runChromeProbe("window_values", nullptr,
                 {".navigator.webdriver", ".navigator.registerProtocolHandler", ".navigator.unregisterProtocolHandler", ".descriptors.location",
                  ".windowTypes.history", ".windowTypes.location", ".windowTypes.navigation", ".windowTypes.TaskController",
                  ".windowTypes.TaskSignal", ".windowTypes.TaskPriorityChangeEvent", ".uaData", ".screen.isExtended", ".screen.onchange",
                  ".screenEventTarget"});
}

TEST(ChromeProbes, UserAgentData) { runChromeProbe("ua_data", "ua_data.html", {".screenOnchange"}); }

// When a child frame gets `resize` (also the first sizing from the 0x0 of an unlaid-out owner), what matchMedia sees in a
// child frame and MessageEvent.origin on a file: page.
TEST(ChromeProbes, FrameEvents) { runChromeProbe("frame_events", "frame_events.html", {}); }

namespace {
void compareFullPage(const char* name) {
  useBindings();
  std::string dir = std::string(CPP_HTML_SOURCE_DIR) + "/tests/probes/browser-core/";
  std::optional<Bytes> png = readFile(dir + name + ".chrome.png");
  ASSERT_TRUE(png);
  RefPtr<gfx::Bitmap> chrome = codec::decodePng(*png);
  ASSERT_TRUE(chrome);
  HeadlessOptions options;
  options.viewportWidth = 400;
  options.viewportHeight = 300;
  options.fullPage = true;
  HeadlessRenderer r(options);
  std::string error;
  ASSERT_TRUE(r.load(dir + name + ".html", &error)) << error;
  ASSERT_TRUE(r.waitUntilSettled());
  RefPtr<gfx::Bitmap> ours = r.renderBitmap();
  ASSERT_TRUE(ours);
  ASSERT_EQ(ours->width(), chrome->width());
  ASSERT_EQ(ours->height(), chrome->height());
  int different = 0;
  for (int y = 0; y < ours->height(); ++y)
    for (int x = 0; x < ours->width(); ++x) {
      const uint8_t* a = static_cast<const gfx::Bitmap&>(*ours).data() + (y * ours->width() + x) * 4;
      const uint8_t* b = static_cast<const gfx::Bitmap&>(*chrome).data() + (y * chrome->width() + x) * 4;
      for (int c = 0; c < 3; ++c)
        if (std::abs(a[c] - b[c]) > 2) {
          ++different;
          break;
        }
    }
  EXPECT_EQ(different, 0) << name;
  // Nothing the page can see changed.
  EXPECT_EQ(r.page().mainFrame().frameViewportSize().height, 300);
}
}  // namespace

// Chrome's captureBeyondViewport: vh and the ICB keep the configured viewport, a fixed box stays where the viewport is.
TEST(Headless, FullPageKeepsTheLayoutViewport) { compareFullPage("full_page_vh"); }
#if CPP_HTML_ENABLE_JS  // The page scrolls itself from a load handler.
TEST(Headless, FullPageOfAScrolledPageStartsAtTheDocumentOrigin) { compareFullPage("full_page_scrolled"); }
#endif
TEST(Headless, FullPageIncludesDocumentWidth) { compareFullPage("full_page_wide"); }

// A frame's `resize` listener removes the frame in the first layout (the Window goes while the step is running).
TEST(Page, ResizeListenerCanRemoveItsFrame) {
  useBindings();
  HeadlessOptions options;
  HeadlessRenderer r(options);
  std::string path = tempFile("resize_removes.html",
                              "<!doctype html><iframe id=f style='width:100px' srcdoc=\"<script>onresize=function(){parent.ran=1;frameElement.remove()}"
                              "</script>\"></iframe>");
  std::string error;
  ASSERT_TRUE(r.load(path, &error)) << error;
  ASSERT_TRUE(r.waitUntilSettled());
  if (!jsAvailable(r.page())) return;
  EXPECT_EQ(evalString(r.page(), "String(window.ran) + ':' + String(document.getElementById('f'))"), "1:null");
}

// The settle rule ends and timers and frames fire whatever a page's idle callbacks do (ARCHITECTURE.md §8.5).
TEST(Page, RecursiveIdleCallbackSettles) {
  useBindings();
  HeadlessOptions options;
  HeadlessRenderer r(options);
  std::string path = tempFile("idle_loop.html",
                              "<!doctype html><script>var t = 0, f = 0, n = 0;\n"
                              "(function loop() { ++n; requestIdleCallback(loop); })();\n"
                              "setTimeout(function () { t = 1; }, 100);\n"
                              "requestAnimationFrame(function () { f = 1; });\n"
                              "</script>");
  std::string error;
  ASSERT_TRUE(r.load(path, &error)) << error;
  ASSERT_TRUE(r.waitUntilSettled());
  EXPECT_FALSE(r.timedOut());
  if (!jsAvailable(r.page())) return;
  EXPECT_EQ(evalString(r.page(), "t + ':' + f"), "1:1");
  // Each idle period takes 50 ms of the 500 ms settle window (rendering may cut some short); nothing spun.
  EXPECT_LT(std::atoi(evalString(r.page(), "String(n)").c_str()), 100);
}

// Removed frames leave nothing behind (ARCHITECTURE.md §6.9): each costs a realm, about a megabyte.
TEST(Page, RemovedFramesReleaseTheirWindows) {
  useBindings();
  Page page(PageSettings(), nullptr);
  if (!page.jsRuntime()) return;
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  size_t wrappersAtStart = 0;
  for (int i = 0; i < 12; ++i) {
    evalString(page, "var f = document.createElement('iframe'); document.body.append(f); f.remove(); f = null; void 0");
    page.eventLoop().runReadyTasks();
    page.jsRuntime()->runGC();
    if (i == 1) wrappersAtStart = page.jsRuntime()->liveWrapperCount();
  }
  EXPECT_LE(page.jsRuntime()->liveWrapperCount(), wrappersAtStart + 5);
}

// The QuickJS heap and the context list stay flat over many navigations of the main frame and many removed iframes: the context a
// realm kept alive for the Runtime used to stay until shutdown (about 1.1 MB each).
TEST(Page, NavigationsAndRemovedFramesDoNotGrowTheHeap) {
  useBindings();
  Page page(PageSettings(), nullptr);
  if (!page.jsRuntime()) return;
  size_t memoryAtStart = 0, contextsAtStart = 0;
  for (int i = 0; i < 12; ++i) {
    page.loadHTML("<!doctype html><body><p>page</p>", blankURL());
    runUntil(page, [&] { return page.isLoadComplete(); });
    evalString(page, "var f = document.createElement('iframe'); document.body.append(f); f.remove(); f = null; void 0");
    page.eventLoop().runReadyTasks();
    page.eventLoop().runReadyTasks();
    page.jsRuntime()->runGC();
    if (i == 2) {
      memoryAtStart = page.jsRuntime()->memoryUsedBytes();
      contextsAtStart = page.jsRuntime()->contextCount();
    }
  }
  EXPECT_LE(page.jsRuntime()->contextCount(), contextsAtStart + 1);
  EXPECT_LE(page.jsRuntime()->memoryUsedBytes(), memoryAtStart + 200 * 1024);
}

// A child that hands its own window, a closure, a function of its global and its location to the parent (it reached `parent`) keeps
// them usable when the frame navigates or is removed: only windows no other realm can hold are released.
TEST(Page, AChildThatStoredItsObjectsOnTheParentKeepsThemAfterNavigationAndRemoval) {
  useBindings();
  Page page(PageSettings(), nullptr);
  if (!page.jsRuntime()) return;
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  if (!jsAvailable(page)) return;
  for (const char* end : {"f.srcdoc = '<p>next</p>'", "f.remove()"}) {
    evalString(page, "var f = document.createElement('iframe'); f.srcdoc = '<title>kid</title><script>parent.saved = window; "
                     "parent.fn = function () { return document.title; }; parent.timer = setTimeout; parent.loc = location; "
                     "parent.doc = document;<\\/script>'; document.body.append(f); void 0");
    runUntil(page, [&] { return page.isLoadComplete(); });
    page.eventLoop().runUntilIdle(0.1);
    evalString(page, end);
    page.eventLoop().runUntilIdle(0.1);
    page.eventLoop().runReadyTasks();
    page.jsRuntime()->runGC();
    EXPECT_EQ(evalString(page, "var out = []; try { out.push(typeof saved.document, fn(), typeof timer, String(loc.href).length > 0, doc.title); "
                               "out.push(typeof timer.call(saved, function () {}, 0)); } catch (e) { out.push('threw ' + e); } out.join(',')"),
              "object,kid,function,true,kid,number")
        << end;
    evalString(page, "if (f.parentNode) f.remove(); f = null; void 0");
    page.eventLoop().runReadyTasks();
    page.jsRuntime()->runGC();
  }
}

// A parent that kept a removed iframe's global, document and function finds a detached window: nothing crashes.
TEST(Page, AParentHoldingARemovedFramesWindowSeesADetachedWindow) {
  useBindings();
  Page page(PageSettings(), nullptr);
  if (!page.jsRuntime()) return;
  page.loadHTML("<!doctype html><body>", blankURL());
  runUntil(page, [&] { return page.isLoadComplete(); });
  if (!jsAvailable(page)) return;   // a build without JS has a runtime stand-in and no script
  evalString(page, "var f = document.createElement('iframe'); f.srcdoc = '<p id=q>x</p><script>var inner = 5; function fn() { return inner; }<\\/script>'; "
                   "document.body.append(f); void 0");
  runUntil(page, [&] { return page.isLoadComplete(); });
  page.eventLoop().runUntilIdle(0.1);
  evalString(page, "var w = f.contentWindow, d = f.contentDocument, q = d && d.getElementById('q'), fn = w.fn; f.remove(); void 0");
  page.eventLoop().runReadyTasks();
  page.eventLoop().runReadyTasks();
  page.jsRuntime()->runGC();
  EXPECT_EQ(evalString(page, "String(w.inner)"), "5");
  evalString(page, "try { w.setTimeout(function () {}, 0); w.eval('1'); w.addEventListener('x', function () {}); w.postMessage('m', '*'); "
                   "w.getComputedStyle(q); w.document; w.location.href; w.parent; fn(); q.parentNode; q.textContent; q.remove(); d.body; "
                   "w.frames[0]; w.length; w.closed } catch (e) {} void 0");
  page.eventLoop().runUntilIdle(0.1);
  page.jsRuntime()->runGC();
}
