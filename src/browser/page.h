// Page: one browser tab (docs/design/browser.md §2, ARCHITECTURE.md §13). Owns the EventLoop, the ResourceFetcher,
// the js::Runtime (null with scripting disabled), the ScriptHost, the StorageNamespace, the FocusController, the
// ScrollManager, the RenderingScheduler, the settings and the main Frame.
//
// Teardown (ARCHITECTURE.md §6.9, browser.md §2), in Page::teardown() / ~Page: (1) fetcher().cancelAll();
// (2) bottom-up over the frame tree: ScriptHost::documentDetached(doc), then Frame::detach(); (3) eventLoop().clear();
// (4) jsRuntime()->shutdown() (CHECKs zero live wrappers and QuickJS objects); (5) destroy the frames, then the loop.
// Owner after wave 0: browser-core.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/string.h"
#include "css/conditional/media_query.h"
#include "url/url.h"

namespace web::loader {
class ResourceFetcher;
}
namespace web::js {
class Runtime;
class ScriptHostImpl;
}  // namespace web::js
namespace web::webapi {
class StorageNamespace;
}

namespace web::browser {

class Frame;
class FocusController;
class RenderingScheduler;
class ScrollManager;

struct PageSettings {
  int viewportWidth = 1280, viewportHeight = 720;
  float deviceScaleFactor = 1;
  bool scriptingEnabled = true;
  double scriptTimeLimitSeconds = 10;
  css::MediaEnvironment::ColorScheme colorScheme = css::MediaEnvironment::ColorScheme::Light;
  bool reducedMotion = false;
  bool virtualTime = true;
  bool freezeAnimations = false;
  bool headless = true;     // zero-thickness hidden scrollbars, page has system focus
  bool deterministic = false;  // seeded Math.random and crypto (html_render --deterministic)
  std::string userAgent;    // empty = Chrome macOS string (ARCHITECTURE.md §15)
  double settleMs = 500;
  double timeoutSeconds = 10;
};

// Implemented by HeadlessRenderer, InteractiveWindow and the web glue.
class PageClient {
 public:
  virtual ~PageClient() = default;
  virtual void scheduleFrame() {}  // a rendering opportunity is wanted (interactive: request vsync)
  virtual void setCursor(const String& cssCursor) {}
  virtual void titleChanged(const String&) {}
  virtual void consoleMessage(int level, const String& text) {}
};

enum class LifecycleTarget : uint8_t { Style, LayoutTree, Layout, PrePaint, Paint };

class Page {
 public:
  Page(const PageSettings&, PageClient* client);
  ~Page();
  Page(const Page&) = delete;
  Page& operator=(const Page&) = delete;

  webapi::StorageNamespace& storage();  // localStorage/sessionStorage areas, per storage key
  EventLoop& eventLoop() { return *loop_; }
  loader::ResourceFetcher& fetcher() { return *fetcher_; }
  js::Runtime* jsRuntime() { return runtime_.get(); }  // null when JS is disabled
  js::ScriptHostImpl& scriptHost() { return *scriptHost_; }
  Frame& mainFrame() { return *mainFrame_; }
  FocusController& focusController() { return *focus_; }
  ScrollManager& scrollManager() { return *scroll_; }
  RenderingScheduler& renderingScheduler() { return *scheduler_; }
  const PageSettings& settings() const { return settings_; }
  PageClient* client() const { return client_; }

  void load(const url::URL&);  // top-level navigation
  void loadHTML(const String& html, const url::URL& baseURL);
  void setViewportSize(int w, int h);
  void setDeviceScaleFactor(float);
  // ARCHITECTURE.md §8.4 "update the rendering" for every fully active document, at `frameTimeMs` (loop time).
  void updateRendering(double frameTimeMs);
  bool isRenderingNeeded() const;
  bool isLoadComplete() const;  // top document load event fired (or the load failed)
  bool loadFailed() const;
  bool isNetworkIdle() const;
  size_t pendingDecodes() const { return 0; }  // image decodes in flight (loader-core's ImageResource adds them)
  uint64_t topLevelBrowsingContextId() const { return id_; }
  // Loop time in ms (performance.now() origin of the page = the loop epoch).
  double nowMs() const;

  // Keeps a detached frame (a removed iframe's navigable) until a later task destroys it: destruction frees JS
  // objects, which DOM mutation algorithms (and EventLoop::clear) must never do (ARCHITECTURE.md §6.3).
  void retireFrame(std::unique_ptr<Frame> frame);
  // Runs the teardown sequence (idempotent); ~Page calls it. Afterwards the page must not be used.
  void teardown();
  bool isTornDown() const { return tornDown_; }

 private:
  PageSettings settings_;
  PageClient* client_;
  uint64_t id_;
  std::unique_ptr<EventLoop> loop_;
  std::unique_ptr<loader::ResourceFetcher> fetcher_;
  std::unique_ptr<js::Runtime> runtime_;
  std::unique_ptr<js::ScriptHostImpl> scriptHost_;
  std::unique_ptr<webapi::StorageNamespace> storage_;
  std::unique_ptr<FocusController> focus_;
  std::unique_ptr<ScrollManager> scroll_;
  std::unique_ptr<RenderingScheduler> scheduler_;
  std::unique_ptr<Frame> mainFrame_;
  std::vector<std::unique_ptr<Frame>> retiredFrames_;
  TaskGroup tasks_;  // page-level tasks (retired frame destruction)
  bool tornDown_ = false;
};

}  // namespace web::browser
