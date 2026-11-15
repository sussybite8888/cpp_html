// Page: one browser tab (docs/design/browser.md §2, ARCHITECTURE.md §13). Owns the EventLoop, the ResourceFetcher,
// the js::Runtime (null with scripting disabled), the ScriptHost, the StorageNamespace, the FocusController, the
// ScrollManager, the RenderingScheduler, the settings and the main Frame.
//
// Teardown (ARCHITECTURE.md §6.9, browser.md §2), in Page::teardown() / ~Page: (1) fetcher().cancelAll();
// (2) bottom-up over the frame tree: ScriptHost::documentDetached(doc), then Frame::detach(); (3) eventLoop().clear();
// (4) jsRuntime()->shutdown() (CHECKs zero live wrappers and QuickJS objects); (5) destroy the frames, then the loop.
// Owner after wave 0: browser-core.
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "base/event_loop.h"
#include "base/ref_counted.h"
#include "base/string.h"
#include "browser/animation_frame.h"
#include "css/conditional/media_query.h"
#include "url/url.h"

namespace web::loader {
class ResourceFetcher;
}
namespace web::js {
class Realm;
class Runtime;
class ScriptHostImpl;
}  // namespace web::js
namespace web::webapi {
class StorageNamespace;
}
namespace web::dom {
class Document;
}
namespace web::paint {
class DisplayList;
}

namespace web::browser {

class Frame;
class FocusController;
class RenderingScheduler;
class ScrollManager;
class Window;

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
  // A navigation or window.open() asked for a new top-level window (target=_blank, an unknown name). Headless
  // ignores it (ARCHITECTURE.md §13); the interactive client may open the URL.
  virtual void openNewWindow(const url::URL&) {}
  // A frame finished "update the rendering" with this display list for the main frame (null while rendering is
  // suppressed). Headless rasterizes on demand instead; the interactive client rasterizes damage and presents.
  virtual void didRenderFrame(const paint::DisplayList*) {}
};

enum class LifecycleTarget : uint8_t { Style, LayoutTree, Layout, PrePaint, Paint };

// Wall time (ms) of the parts of the last updateRendering, for html_view --bench.
struct RenderingTimes {
  double script = 0;               // steps 2-9 and 11-16: events, animations, rAF callbacks, observers
  double style = 0, layout = 0;    // step 10
  double prePaint = 0, paint = 0;  // step 17 (interactive): property trees, then the display list
  double client = 0;               // PageClient::didRenderFrame
};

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
  IdlePeriod& idlePeriod() { return idlePeriod_; }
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
  const RenderingTimes& lastRenderingTimes() const { return renderingTimes_; }
  // The interactive client knows that nothing but compositor scrolls happened since the last rendering update (no task ran,
  // no other input): the next one repaints only what the frames themselves know is stale (docs/design/compositor.md §5).
  void skipNextPaintInvalidation() { skipPaintInvalidation_ = true; }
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
  // The same for the Window and realm of a document a navigation replaced (Frame::retireWindow), in any frame.
  // `mainFrame`: nothing in the new page can refer to what the old page's other frames kept, so those go too.
  void retireWindow(RefPtr<Window> window, std::unique_ptr<js::Realm> realm, bool mainFrame);
  void scheduleRetiredRelease();
  // §8.4 step 3: "flush autofocus candidates", installed by the focus code (browser-input-focus).
  void setAutofocusFlusher(std::function<void(dom::Document&)> flusher) { autofocusFlusher_ = std::move(flusher); }
  void didFireMainFrameLoad();  // ARCHITECTURE.md §6.8: JS_RunGC once the loop is next idle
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
  std::vector<std::pair<RefPtr<Window>, std::unique_ptr<js::Realm>>> retiredWindows_;
  std::vector<std::pair<RefPtr<Window>, std::unique_ptr<js::Realm>>> staleChildWindows_;  // removed frames a script may still hold
  bool releaseScheduled_ = false;
  std::function<void(dom::Document&)> autofocusFlusher_;
  TaskGroup tasks_;  // page-level tasks (retired frame destruction)
  IdlePeriod idlePeriod_;
  bool tornDown_ = false;
  RenderingTimes renderingTimes_;
  bool skipPaintInvalidation_ = false;
};

}  // namespace web::browser
