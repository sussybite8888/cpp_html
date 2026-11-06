// HeadlessRenderer (docs/design/browser.md §6, ARCHITECTURE.md §8.5 and §14). Owner after wave 0: browser-core.
#include "browser/headless.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "base/event_loop.h"
#include "base/file.h"
#include "base/time.h"
#include "browser/frame.h"
#include "browser/navigation/frame_loader.h"
#include "browser/rendering.h"
#include "canvas.h"
#include "codec/png.h"
#include "dom/document.h"
#include "gfx/bitmap.h"
#include "gfx/canvas_ext.h"
#include "html/serializer.h"
#include "js/realm.h"
#include "js/script/script_host.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/display_list.h"
#include "paint/raster.h"

namespace web::browser {

namespace {
constexpr double kMaxBitmapSide = 16384;
constexpr double kMaxBitmapPixels = 268435456;  // 2^28, Chrome's canvas area cap
}  // namespace

HeadlessRenderer::HeadlessRenderer(const HeadlessOptions& options) : options_(options) {
  options_.headless = true;
  page_ = std::make_unique<Page>(options_, this);
  deadline_ = monotonicNow() + options_.timeoutSeconds;
}

HeadlessRenderer::~HeadlessRenderer() { page_.reset(); }

void HeadlessRenderer::consoleMessage(int, const String& text) { std::fprintf(stderr, "%s\n", text.toUtf8().c_str()); }

std::optional<url::URL> HeadlessRenderer::resolveURLOrPath(const std::string& input) {
  // A scheme of two or more characters (so "C:" style paths never count), as chrome_ref.mjs's toUrl.
  size_t colon = input.find(':');
  bool hasScheme = colon != std::string::npos && colon >= 2 &&
                   std::all_of(input.begin(), input.begin() + static_cast<long>(colon), [](char c) {
                     return std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.';
                   }) &&
                   std::isalpha(static_cast<unsigned char>(input[0]));
  url::URL u = hasScheme ? url::URL::parse(std::string_view(input)) : url::URL::fromFilePath(absolutePath(input));
  if (!u.isValid()) return std::nullopt;
  return u;
}

// The settle driver: run one task (or one idle task) at a time; when nothing is runnable, either the loop is
// quiescent (no timers, nothing in flight) or wait for work (virtual time jumps to the next timer).
bool HeadlessRenderer::runUntil(const std::function<bool()>& done) {
  EventLoop& loop = page_->eventLoop();
  while (!done()) {
    if (monotonicNow() > deadline_) {
      timedOut_ = true;
      return false;
    }
    if (loop.runOneTask()) continue;
    if (!loop.hasPendingWork() && page_->isNetworkIdle()) return done();
    loop.waitForWork(0.05);
  }
  return true;
}

bool HeadlessRenderer::load(const std::string& urlOrPath, std::string* error) {
  std::optional<url::URL> u = resolveURLOrPath(urlOrPath);
  if (!u) {
    if (error) *error = "invalid URL or path: " + urlOrPath;
    return false;
  }
  if (u->isFileURL()) {
    std::optional<std::string> path = u->toFilePath();
    if (!path || !fileExists(*path)) {
      if (error) *error = "cannot load " + u->serialize() + ": no such file";
      return false;
    }
  }
  deadline_ = monotonicNow() + options_.timeoutSeconds;
  settled_ = false;
  page_->load(*u);
  runUntil([&] { return page_->isLoadComplete(); });
  loaded_ = true;
  if (page_->loadFailed()) {
    if (error) *error = page_->mainFrame().loader().lastError();
    return false;
  }
  return true;
}

// ARCHITECTURE.md §8.5: (1) the load event; (2) the fetcher idle for settleMs of loop time (timers due inside the
// window fire); (3) two more rendering opportunities.
bool HeadlessRenderer::waitUntilSettled() {
  if (!loaded_) {
    std::string ignored;
    load("about:blank", &ignored);
  }
  EventLoop& loop = page_->eventLoop();
  if (!runUntil([&] { return page_->isLoadComplete(); })) return false;
  double windowSeconds = options_.settleMs / 1000.0;
  double windowStart = loop.now();
  while (true) {
    if (monotonicNow() > deadline_) {
      timedOut_ = true;
      return false;
    }
    if (loop.runOneTask()) {
      if (!page_->isNetworkIdle()) windowStart = loop.now();
      continue;
    }
    if (!page_->isNetworkIdle()) {
      windowStart = loop.now();
      loop.waitForWork(0.05);
      continue;
    }
    double elapsed = loop.now() - windowStart;
    // A nanosecond of slack: advancing by a `remaining` below one ulp of the clock leaves it unchanged, which
    // would spin here until the deadline (and exit 3) whenever the window end rounds just short.
    if (elapsed >= windowSeconds - 1e-9) break;
    double remaining = windowSeconds - elapsed;
    if (loop.virtualTimeEnabled()) {
      std::optional<double> next = loop.nextTimerDeadline();
      if (next && *next <= loop.now() + remaining)
        loop.waitForWork(remaining);  // jumps to the timer
      else
        loop.advanceVirtualTime(remaining);
    } else {
      loop.waitForWork(remaining);
    }
  }
  RenderingScheduler& scheduler = page_->renderingScheduler();
  for (int i = 0; i < 2; ++i) {
    if (loop.virtualTimeEnabled()) {
      double target = scheduler.lastFrameTimeSeconds() + RenderingScheduler::kFrameIntervalSeconds;
      if (target > loop.now()) loop.advanceVirtualTime(target - loop.now());
    }
    scheduler.runFrame();
    for (int n = 0; n < 100000 && loop.hasReadyTasks() && monotonicNow() <= deadline_; ++n) loop.runOneTask();
  }
  settled_ = true;
  return true;
}

RefPtr<gfx::Bitmap> HeadlessRenderer::renderBitmap() {
  Frame& frame = page_->mainFrame();
  if (!frame.hasLayoutView()) return nullptr;
  // Full-page mode (Chrome's captureBeyondViewport with a clip of max(viewport, cssContentSize), chrome_ref.mjs) changes
  // nothing the page can see: no relayout, so vh, the ICB and fixed boxes keep the configured viewport. The capture covers
  // the document from its origin, so a scrolled page paints shifted back by its scroll offset and a fixed box lands at
  // viewport position + scroll (tests/probes/browser-core/full_page_*.chrome.png).
  int cssWidth = page_->settings().viewportWidth;
  int cssHeight = page_->settings().viewportHeight;
  gfx::Point scroll;
  if (options_.fullPage) {
    frame.updateStyleAndLayout();
    cssWidth = std::max(cssWidth, frame.layoutView().documentRect().width.ceil());
    cssHeight = std::max(cssHeight, frame.layoutView().documentRect().height.ceil());
    scroll = frame.layoutView().viewportScroller().scrollOffset();
    frame.setCaptureRect(gfx::Rect(-scroll.x, -scroll.y, static_cast<float>(cssWidth), static_cast<float>(cssHeight)));
  }
  frame.invalidatePaint();
  frame.updateLifecycle(LifecycleTarget::Paint);
  frame.setCaptureRect(gfx::Rect());
  float dsf = page_->settings().deviceScaleFactor;
  double deviceWidth = std::max(1.0, std::round(cssWidth * static_cast<double>(dsf)));
  double deviceHeight = std::max(1.0, std::round(cssHeight * static_cast<double>(dsf)));
  // Refuse outputs beyond Chrome's limits (16384 device pixels per side, 2^28 pixels in all) instead of letting
  // an untrusted --width/--dpr or a huge --full-page document exhaust memory; writePNG then fails (exit 1).
  if (deviceWidth > kMaxBitmapSide || deviceHeight > kMaxBitmapSide || deviceWidth * deviceHeight > kMaxBitmapPixels)
    return nullptr;
  int width = static_cast<int>(deviceWidth);
  int height = static_cast<int>(deviceHeight);
  ::Canvas canvas = ::Canvas::createVirtual(width, height);
  gfx::ExtCanvas ext(canvas);
  if (RefPtr<const paint::DisplayList> list = frame.displayList()) {
    paint::RasterOptions raster;
    raster.deviceScaleFactor = dsf;
    ext.clear(raster.baseBackground);  // under the shift, which would leave the base background's own rectangle short
    raster.baseBackground = gfx::Color::transparent();
    ext.save();
    ext.concatTransform(gfx::AffineTransform::translation(scroll.x * dsf, scroll.y * dsf));
    paint::rasterize(*list, ext, raster);
    ext.restore();
  } else {
    ext.clear(gfx::Color::white());
  }
  return ext.readPixels(gfx::IntRect(0, 0, width, height));
}

bool HeadlessRenderer::writePNG(const std::string& path) {
  RefPtr<gfx::Bitmap> bitmap = renderBitmap();
  if (!bitmap) return false;
  Bytes png = codec::encodePng(*bitmap);
  return writeFile(path, png);
}

namespace {

// §14.1: rectangles are [x, y, w, h] under "box", "rects" and generated text; text fragments are [x, y, w, h, start, end].
void shiftRects(JsonValue& value, double dx, double dy) {
  if (!value.isArray()) return;
  JsonValue::Array& array = value.asArray();
  if (array.size() >= 4 && array[0].isNumber()) {
    array[0] = JsonValue(array[0].asNumber() + dx);
    array[1] = JsonValue(array[1].asNumber() + dy);
    return;
  }
  for (JsonValue& entry : array) shiftRects(entry, dx, dy);
}

void shiftNode(JsonValue& value, double dx, double dy) {
  if (!value.isObject()) return;
  for (auto& [key, entry] : value.asObject()) {
    if (key == "box" || key == "rects" || key == "fragments") {
      shiftRects(entry, dx, dy);
    } else if ((key == "text" || key == "pseudo") && entry.isArray()) {
      // Text entries and pseudo boxes (objects), or a pseudo's generated-text rectangles.
      for (JsonValue& item : entry.asArray()) {
        if (item.isObject()) shiftNode(item, dx, dy);
        else shiftRects(item, dx, dy);
      }
    }
  }
}

void shiftFrameDump(JsonValue& dump, double dx, double dy) {
  if (!dump.isObject()) return;
  for (auto& [key, entry] : dump.asObject()) {
    if ((key != "nodes" && key != "frames") || !entry.isArray()) continue;
    for (JsonValue& item : entry.asArray()) {
      if (key == "nodes") shiftNode(item, dx, dy);
      else shiftFrameDump(item, dx, dy);
    }
  }
}

// chrome_ref.mjs canonicalUrl: a page under a git worktree is reported at its path in the primary checkout, so a dump made
// in a worktree equals the reference made on main.
String canonicalURL(const url::URL& u) {
  String plain = u.toString();
  if (!u.isFileURL()) return plain;
  std::optional<std::string> path = u.toFilePath();
  if (!path) return plain;
  for (std::string dir = pathDirectory(*path); !dir.empty() && dir != "/"; dir = pathDirectory(dir)) {
    std::optional<std::string> gitFile = fileExists(joinPath(dir, ".git")) ? readTextFile(joinPath(dir, ".git")) : std::nullopt;
    if (!gitFile) continue;  // no .git here, or the primary checkout's .git directory (unreadable as a file)
    // "gitdir: <primary>/.git/worktrees/<name>"
    const std::string prefix = "gitdir: ";
    size_t marker = gitFile->find("/.git/worktrees/");
    if (gitFile->rfind(prefix, 0) != 0 || marker == std::string::npos) return plain;
    std::string primary = gitFile->substr(prefix.size(), marker - prefix.size());
    return String::fromUtf8(url::URL::fromFilePath(primary + path->substr(dir.size())).serialize());
  }
  return plain;
}

}  // namespace

JsonValue HeadlessRenderer::dumpFrame(Frame& frame) {
  if (!frame.document() || !frame.hasLayoutView()) return JsonValue();
  frame.updateStyleAndLayout();
  layout::LayoutJsonPageInfo info;
  info.url = canonicalURL(frame.document()->url());
  gfx::IntSize size = frame.frameViewportSize();
  info.viewportWidth = size.width;
  info.viewportHeight = size.height;
  info.deviceScaleFactor = page_->settings().deviceScaleFactor;
  info.generator = "html_render 0.1";
  layout::LayoutJsonOptions options = options_.layoutJson;
  // Child frames (ARCHITECTURE.md §14.2 "Frames"): their dumps are moved into top-document coordinates, one level per
  // nesting (a dump's own frames are already in its coordinates).
  options.dumpChildFrame = [this, &frame](const dom::Element& owner) -> JsonValue {
    for (const auto& child : frame.children()) {
      if (child->owner() != &owner) continue;
      // DOMSnapshot has no contentDocument for a frame owner without a box (display: none), so neither does the dump.
      if (!owner.layoutObject()) return JsonValue();
      JsonValue dump = dumpFrame(*child);
      gfx::Point origin = child->ownerContentOrigin();
      if (dump.isObject()) shiftFrameDump(dump, origin.x, origin.y);
      return dump;
    }
    return JsonValue();
  };
  return layout::dumpLayoutJson(*frame.document(), frame.layoutView(), info, options);
}

JsonValue HeadlessRenderer::layoutJson() { return dumpFrame(page_->mainFrame()); }

std::string HeadlessRenderer::dumpDOM() {
  dom::Document* doc = page_->mainFrame().document();
  return doc ? html::serializeFragment(*doc).toUtf8() : std::string();
}

std::optional<String> HeadlessRenderer::evaluate(const String& source, const std::string& name) {
  js::Realm* realm = page_->mainFrame().realm();
  if (!realm || !realm->isAlive()) return std::nullopt;
  js::ClassicScriptResult result = js::evaluateClassicScript(*realm, source, url::URL::parse(std::string_view(name)), 1);
  if (!result.ok) return std::nullopt;
  std::optional<String> s = result.value.asString();
  return s ? *s : String();
}

// --probe (ARCHITECTURE.md §14.3): the body runs as an async function, like chrome_ref.mjs's Runtime.evaluate of
// `(async function () {BODY})()` with awaitPromise and returnByValue.
std::optional<JsonValue> HeadlessRenderer::runProbe(const std::string& jsPath, std::string* error) {
  std::optional<std::string> body = readTextFile(jsPath);
  if (!body) {
    if (error) *error = "cannot read " + jsPath;
    return std::nullopt;
  }
  if (!settled_) waitUntilSettled();
  deadline_ = monotonicNow() + options_.timeoutSeconds + 30;
  StringBuilder sb;
  sb.append(StringView(u"globalThis.__cppHtmlProbe = {state: 'pending'};\n(async function () {\n"));
  sb.append(String::fromUtf8(*body));
  sb.append(StringView(
      u"\n})().then(function (v) {\n"
      u"  try { globalThis.__cppHtmlProbe = {state: 'done', json: JSON.stringify(v === undefined ? null : v)}; }\n"
      u"  catch (e) { globalThis.__cppHtmlProbe = {state: 'error', message: String(e)}; }\n"
      u"}, function (e) {\n"
      u"  globalThis.__cppHtmlProbe = {state: 'error', message: String(e) + (e && e.stack ? '\\n' + e.stack : '')};\n"
      u"});\nundefined;\n"));
  std::string probeURL = url::URL::fromFilePath(absolutePath(jsPath)).serialize();
  double evaluateStart = monotonicNow();
  if (!evaluate(sb.releaseString(), probeURL)) {
    // A synchronous body that ran into the per-task script time limit (ARCHITECTURE.md §6.8) was interrupted:
    // that is a timeout (exit 3), not a script error.
    if (options_.scriptingEnabled && monotonicNow() - evaluateStart >= options_.scriptTimeLimitSeconds) {
      timedOut_ = true;
      if (error) *error = "probe timed out (script time limit)";
      return std::nullopt;
    }
    if (error) *error = "probe failed: the script did not compile or threw (JavaScript disabled?)";
    return std::nullopt;
  }
  auto state = [&] { return evaluate(u"globalThis.__cppHtmlProbe.state", "about:blank").value_or(String("error")); };
  runUntil([&] { return state() != "pending"; });
  std::optional<String> resultJson = evaluate(u"JSON.stringify(globalThis.__cppHtmlProbe)", "about:blank");
  std::optional<JsonValue> result = resultJson ? JsonValue::parse(resultJson->toUtf8()) : std::nullopt;
  if (!result || !result->isObject()) {
    if (error) *error = "probe failed: no result";
    return std::nullopt;
  }
  const std::string& st = (*result)["state"].asString();
  if (st == "pending") {
    timedOut_ = true;
    if (error) *error = "probe timed out";
    return std::nullopt;
  }
  if (st != "done") {
    if (error) *error = "probe failed: " + (*result)["message"].asString(std::string("error"));
    return std::nullopt;
  }
  std::optional<JsonValue> value = JsonValue::parse((*result)["json"].asString());
  if (!value) {
    if (error) *error = "probe failed: the result is not JSON-serialisable";
    return std::nullopt;
  }
  return value;
}

}  // namespace web::browser
