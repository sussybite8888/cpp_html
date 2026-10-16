// Wave-0 browser tests (docs/design/browser.md §2-§6): document loading and the load event, the lifecycle, timers
// and rAF on virtual time, the settle rule, the headless outputs, script tests and probes, Location, and the
// teardown order leaving zero live wrappers.
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/file.h"
#include "browser/animation_frame.h"
#include "browser/frame.h"
#include "browser/headless.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigation/location.h"
#include "browser/page.h"
#include "browser/rendering.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/timers.h"
#include "framework/test.h"
#include "gfx/bitmap.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "paint/display_list.h"
#include "webapi/crypto/crypto.h"

using namespace web;
using namespace web::browser;

namespace {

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

TEST(Window, LocationGettersAndFileOrigin) {
  Page page(PageSettings(), nullptr);
  page.loadHTML("<p>x", url::URL::parse(std::string_view("file:///tmp/a%20b/page.html?q=1#frag")));
  Location& location = page.mainFrame().window().location();
  EXPECT_EQ(location.protocol(), String("file:"));
  EXPECT_EQ(location.pathname(), String("/tmp/a%20b/page.html"));
  EXPECT_EQ(location.search(), String("?q=1"));
  EXPECT_EQ(location.hash(), String("#frag"));
  EXPECT_EQ(location.origin(), String("file://"));             // Chrome: location.origin of file: URLs
  EXPECT_EQ(page.mainFrame().window().origin(), String("null"));  // self.origin stays opaque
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
