// WebHost: the engine side of apps/html_web (docs/design/browser.md section 8). One Page in interactive mode, driven by
// the browser's requestAnimationFrame (tick), painted into the host page's <canvas> through cpp_canvas's browser backend
// and fed the host page's DOM input through the same browser::EventHandler path html_view uses.
//
// Painting is html_view's flat damage path (browser/interactive/damage.h): each rendering update's display list is diffed
// with the previous one, a scroll moves the pixels already on the canvas (a copy through a scratch canvas) and only the
// damaged device rectangles are rasterized again. The compositor of html_view (layers, tiles, the UI thread) is not used:
// its presenters are SDL's.
//
// Platform-neutral: the JavaScript side (exports, the toolbar, the cursor, the clipboard, the socket bridge) is
// apps/html_web/main.cpp, which hears from the host through WebHostClient.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/ref_counted.h"
#include "browser/input/event_handler.h"
#include "browser/interactive/damage.h"
#include "browser/page.h"

class Canvas;  // cpp_canvas

namespace web::gfx {
class ExtCanvas;
}

namespace web::browser {

// What html_web shows around the canvas.
struct WebChrome {
  std::string url, title;
  bool canGoBack = false, canGoForward = false, loading = false;
  bool operator==(const WebChrome&) const = default;
};

class WebHostClient {
 public:
  virtual ~WebHostClient() = default;
  virtual void chromeChanged(const WebChrome&) {}
  virtual void cursorChanged(const std::string& cssCursor) {}
  virtual void clipboardWritten(const std::string& text) {}  // the page copied or cut (Editor's clipboard changed)
  virtual void consoleMessage(int level, const std::string& text) {}
};

class WebHost final : public PageClient {
 public:
  // `settings` gives the first viewport (CSS px) and device scale factor; `canvasId` is the <canvas> element's id.
  WebHost(const PageSettings& settings, WebHostClient* client, std::string canvasId = "canvas");
  ~WebHost() override;
  WebHost(const WebHost&) = delete;
  WebHost& operator=(const WebHost&) = delete;

  // The canvas shows `cssWidth` x `cssHeight` CSS px at `dsf` device px each: relayout and a full repaint.
  void resize(int cssWidth, int cssHeight, float dsf);
  // What the user typed in the address bar: a URL, or host[:port][/path] (https://, http:// for loopback hosts).
  void navigate(const std::string& address);
  void loadHTML(const String& html);
  void goBack();
  void goForward();
  void reload();
  void stop();

  // Input, positions in the canvas's CSS px, modifiers as browser::Modifier bits, buttons as MouseEvent.buttons.
  void mouse(PlatformMouseEvent::Type, float x, float y, int button, int buttons, int clickCount, uint32_t modifiers);
  void wheel(float x, float y, double deltaX, double deltaY, bool precise, int buttons, uint32_t modifiers);
  // A DOM keydown (down) or keyup: KeyboardEvent's key, code, repeat and location. True when the page consumed it.
  bool key(bool down, const std::string& key, const std::string& code, bool repeat, uint32_t modifiers, unsigned location,
           bool composing);
  void text(const std::string& text);  // text that came without a key (an input method's commit, dictation, a picker)
  void composition(PlatformCompositionEvent::Type, const std::string& data);
  void paste(const std::string& text);  // the host page's paste event
  void setFocused(bool focused);        // the canvas (its input element) gained or lost focus
  void setActive(bool active);          // the browser window or tab became active or inactive

  // One animation frame: the wheel coalesced since the last one, engine tasks for at most `taskBudgetMs`, a rendering
  // update when one is due (painting the damage), the chrome and the cursor. True when a frame was rendered.
  bool tick(double taskBudgetMs);
  // Runs `script` in the main frame's realm and returns its value as a string (tests).
  std::optional<std::string> evaluate(const std::string& script);

  struct FrameRecord {
    double at = 0;                     // monotonicNow() seconds
    double tasks = 0, update = 0, damage = 0, raster = 0, blit = 0, total = 0;  // ms
    int64_t rasterPixels = 0;
    bool scrollBlit = false, full = false;
  };
  struct Stats {
    uint64_t frames = 0, fullRasters = 0, partialRasters = 0, scrollBlits = 0, rasterPixels = 0, failurePages = 0;
    double lastRenderMs = 0;
  };
  const Stats& stats() const { return stats_; }
  // The frames rendered since the last call (at most 600), oldest first.
  std::vector<FrameRecord> takeFrameRecords();
  // url, title, load state, scroll offset, viewport and counters as one JSON object (html_web's cpp_html_state).
  std::string stateJson();

  Page& page() { return *page_; }
  ::Canvas* surface() { return surface_.get(); }
  gfx::IntSize viewportSize() const { return viewport_; }
  float deviceScaleFactor() const { return dsf_; }

  // PageClient
  void scheduleFrame() override { frameRequested_ = true; }
  void setCursor(const String& cursor) override;
  void titleChanged(const String&) override { chromeDirty_ = true; }
  void consoleMessage(int level, const String& text) override;
  void openNewWindow(const url::URL&) override;
  void didRenderFrame(const paint::DisplayList*) override;

 private:
  void buildSurface();
  void renderNow();
  void paintPage(const RefPtr<const paint::DisplayList>&);
  void moveSurfacePixels(const ScrollBlit&);
  void flushWheel();
  void refreshChrome();
  void showFailure();
  void updateCursor();
  void syncClipboard();
  void editingShortcut(const PlatformKeyEvent&);

  WebHostClient* client_;
  std::string canvasId_;
  std::unique_ptr<Page> page_;
  std::unique_ptr<::Canvas> surface_, scratch_;
  std::unique_ptr<gfx::ExtCanvas> ext_;
  DisplayListDamage damage_;
  gfx::IntSize viewport_{1, 1}, pixels_{1, 1};
  float dsf_ = 1;
  bool frameRequested_ = true, surfaceStale_ = true;
  // input
  std::optional<PlatformWheelEvent> pendingWheel_;
  gfx::Point lastMouse_;
  bool mouseInside_ = false, focused_ = false;
  // chrome
  WebChrome chrome_;
  bool chromeKnown_ = false, chromeDirty_ = true, failureShown_ = false;
  std::string pendingURL_;
  std::string cursorKeyword_ = "auto", shownCursor_;
  bool cursorDirty_ = true;
  String editorClipboard_;
  // timing
  Stats stats_;
  FrameRecord frame_;
  std::vector<FrameRecord> records_;
};

}  // namespace web::browser
