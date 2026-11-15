// InteractiveWindow (docs/design/browser.md §8, ARCHITECTURE.md §13 "Interactive window"): apps/html_view's browser
// window, the engine side of it (docs/design/compositor.md). A Page in interactive mode is painted for the window's drawable
// (SDL_WINDOW_ALLOW_HIGHDPI, DSF = drawable / window), below an address strip drawn by AddressStrip. Each rendering update
// hands its display list to didRenderFrame: a frame painted in layers goes to the LayerTreeHost, which invalidates and
// rasterizes tiles; any other is diffed against the previous one (damage.h), its scroll moved and only its damaged
// rectangles rasterized. Either way the result is a Commit for the compositor, which draws it: here on the same thread, or
// on the UI thread when a CompositorLink is set (threaded_window.h). SDL events map to the Platform*Event structs of the
// EventHandler (sdl_input.h): all keys from scancodes, text input and IME composition, buttons and wheel, enter/leave and
// window focus, cursors, clipboard, drag-and-drop of files, and resize by relayout. Browser shortcuts (Cmd+L, Cmd+R,
// Cmd+[ / ], Alt+Left / Right, Cmd+Q) and the editing shortcuts (Cmd+C / X / V / Z) are handled here.
//
// The window talks to the OS only through Presenter (presenter.h), so everything but SDL itself runs under tests.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/ref_counted.h"
#include "browser/compositor/compositor.h"
#include "browser/compositor/layer_tree_host.h"
#include "browser/interactive/address_strip.h"
#include "browser/interactive/damage.h"
#include "browser/interactive/presenter.h"
#include "browser/page.h"
#include "canvas.h"
#include "gfx/bitmap.h"
#include "gfx/canvas_ext.h"

namespace web::browser {

struct InteractiveOptions : PageSettings {
  std::string title = "cpp_html";
  bool smoke = false;                // html_view --smoke: scripted, offscreen
  int windowWidth = 1280, windowHeight = 800;  // points, strip included
  std::string executablePath;        // spawned for target=_blank and window.open (empty: they open in this window)
  int logLevel = 1;                  // console messages at or above this level are printed (0 info, 1 warn, 2 error)
  bool dummyVideoDriver = false;     // SDL's dummy video driver with the software renderer
  std::function<bool()> appearanceProbe;  // true when the OS is dark; asked when the window gains focus (empty: the scheme is fixed)
};

// Where the window's commits go when the compositor is on another thread (threaded_window.h).
class CompositorLink {
 public:
  virtual ~CompositorLink() = default;
  virtual void commit(compositor::Commit&&) = 0;
};

class InteractiveWindow final : public PageClient {
 public:
  explicit InteractiveWindow(const InteractiveOptions&);
  ~InteractiveWindow() override;
  InteractiveWindow(const InteractiveWindow&) = delete;
  InteractiveWindow& operator=(const InteractiveWindow&) = delete;

  // Opens the OS window (SDL) / attaches a presenter and builds the surfaces. Must precede open().
  bool createWindow(std::string* error);
  void attachPresenter(std::unique_ptr<Presenter>);
  // Starts loading `urlOrPath` (a relative path is resolved against the cwd); empty or "about:blank" opens a blank page with
  // the address field focused. Does not wait for the load.
  bool open(const std::string& urlOrPath, std::string* error);
  int run();  // the event loop; returns the process exit code
  // run()'s loop until `done` returns true (checked every turn) or `seconds` pass; false on a timeout, quit or teardown.
  // html_view --bench drives the offscreen window through it, with events queued on the OffscreenPresenter.
  bool runLoop(const std::function<bool()>& done, double seconds);
  Page& page() { return *page_; }

  // --- driving the window without the OS loop (smoke test, unit tests) --------------------------------------------------
  void handleEvent(const SDL_Event&);      // what the loop does for one event
  void step();                             // engine tasks, a frame when due, the strip, present
  bool pumpUntil(const std::function<bool()>& done, double timeoutSeconds);
  void quit() { quit_ = true; }
  bool quitRequested() const { return quit_; }
  // Flushes the pending frame now (a rendering update, paint, damage raster, upload and present).
  void renderNow();
  // Threaded (html_view, the bench): commits go to the UI thread's compositor, which also routes wheels; the UI thread sends the
  // scrolls it did and the wheels it scrolled by (compositorScrolled). Null: the compositor is this window's own.
  void setCompositorLink(CompositorLink* link) { link_ = link; }
  void compositorScrolled(const compositor::ScrollSync&, const SDL_MouseWheelEvent*);
  // Raster-ahead (compositor.md §4): one more tile of the interest rect when there is one to do; false when none.
  bool rasterAhead();
  void rasterSoon();
  void noteWakeTask() { ++wakeTasks_; }   // a task posted only to wake the loop for the UI thread's messages
  // html_view --bench: no rendering update and no raster-ahead while held, so what the UI thread shows stays the last commit
  // while it is compared with a full repaint (an animating page would commit again in between).
  // The bench's exactness check: no tasks and no rendering updates while held, so the last paint stays what is shown.
  void holdFrames(bool held) { held_ = held; }
  // The last paint is the document as it is (no task changed it since).
  bool paintCurrent() const;
  // Records frames for the compositor (layers, tiles) when it can take them; off, every frame is the flat damage path.
  void setCompositing(bool on);
  compositor::Compositor* compositor() { return compositor_.get(); }   // null when threaded

  // --- inspection -------------------------------------------------------------------------------------------------------
  // Paints the last display list from scratch and counts the pixels where that differs from what the incremental updates left on
  // the surface (always 0 unless the damage tracking misses something); `where` receives their bounds (device px).
  uint64_t fullRepaintDifference(gfx::IntRect* where = nullptr);
  // The same against the page area of a frame presented elsewhere (the UI thread's presenter, device px).
  uint64_t fullRepaintDifference(const RefPtr<gfx::Bitmap>& presentedPage, gfx::IntRect* where);
  // Paints the page once more without the viewport cull rect and counts the pixels where its raster differs from that of a
  // culled paint made just before (always 0 unless culling drops something that reaches the viewport, such as a filter's
  // output). Leaves the culled list painted; `where` as above.
  uint64_t cullDifference(gfx::IntRect* where = nullptr);
  AddressStrip& strip() { return strip_; }
  Presenter* presenter() { return presenter_.get(); }
  float deviceScaleFactor() const { return dsf_; }
  gfx::IntSize viewportSize() const { return viewport_; }  // CSS px
  RefPtr<gfx::Bitmap> composite();                          // the window's pixels: strip over page, device px
  const std::string& windowTitle() const { return windowTitle_; }
  const std::vector<std::string>& newWindowRequests() const { return newWindows_; }
  struct Stats {
    int64_t lastDamageArea = 0;
    uint64_t frames = 0, partialRasters = 0, fullRasters = 0, scrollBlits = 0, rasterPixels = 0, uploadedPixels = 0, presents = 0;
    uint64_t failurePages = 0;  // error pages shown for navigations that failed
    uint64_t aheadTiles = 0;    // tiles rasterized ahead in idle time
    uint64_t scrollOnlyPaints = 0;   // full paints in rendering updates with nothing but scrolls to take (want: none)
  };
  const Stats& stats() const { return stats_; }
  // Wall time (ms) of one rendered frame and of the work that led to it since the previous one, for html_view --bench.
  struct FrameTimes {
    double input = 0;      // SDL event handling (hit tests, DOM events, scroll offsets)
    double tasks = 0;      // engine tasks: scripts, timers, parsing, network and image completions
    RenderingTimes page;   // the rendering update; page.client is damage + raster + upload below
    double damage = 0, raster = 0, upload = 0;
    double strip = 0, present = 0;
    double render = 0;     // renderNow from start to end
    double total() const { return input + tasks + render; }
    uint64_t rasterPixels = 0, uploadedPixels = 0;
    size_t items = 0;      // items of the display list (child frame lists included)
    bool scrollBlit = false, fullRaster = false;
    // html_view --bench latency: the SDL timestamp of the newest wheel event this frame reflects, and when it was presented
    // (monotonicNow seconds; 0 when nothing was presented). Viewport device px shown without content (checkerboard).
    uint32_t wheelId = 0;
    double presentedAt = 0;
    int64_t checkerboard = 0;
    // Compositing: drawn by the compositor alone (no rendering update), tiles rasterized, full paints, why the frame was flat.
    bool compositorFrame = false, layered = false;
    bool scrollOnly = false;          // nothing but scrolls since the previous update, and no page change in it (compositor.md §5)
    uint64_t tiles = 0, paints = 0;   // page tiles rasterized (the scrollbar's thumb aside), full paints
    std::string flatReason;
  };
  void setFrameObserver(std::function<void(const FrameTimes&)> observer) { frameObserver_ = std::move(observer); }
  bool frameRequested() const { return frameRequested_ || patchDeadline_ > 0; }   // or the patches wait for the scroll to pause
  const std::string& cursorKeyword() const { return cursorKeyword_; }

  // PageClient
  void scheduleFrame() override { frameRequested_ = true; }
  void setCursor(const String& cursor) override;
  void titleChanged(const String& title) override { pageTitle_ = title; chromeDirty_ = true; }
  void consoleMessage(int level, const String& text) override;
  void openNewWindow(const url::URL&) override;
  void didRenderFrame(const paint::DisplayList*) override;

 private:
  // surfaces
  void buildSurface();
  gfx::Rect viewportCullRect() const;
  uint64_t rasterDifference(const paint::DisplayList& list, const RefPtr<gfx::Bitmap>& against, gfx::IntRect* where);
  RefPtr<gfx::Bitmap> rasterWhole(const paint::DisplayList& list);
  void relayout();
  void paintPage(RefPtr<const paint::DisplayList>);
  void paintStrip();
  void uploadPage(const gfx::IntRect& deviceRect);
  void uploadStrip();
  void uploadAll();
  // compositing
  void updateInterestRect();
  void applyScrollSyncs();
  void commitFrame();
  void drawCompositor(bool alone);
  bool routeWheel(const PlatformWheelEvent&, uint32_t wheelId);
  RefPtr<gfx::Bitmap> presentedPage();
  compositor::ScrollHitRegions scrollHitRegions();
  void moveSurfacePixels(const ScrollBlit&);
  // events
  void dispatchEvent(const SDL_Event&);
  void handleMouseMotion(const SDL_MouseMotionEvent&);
  void handleMouseButton(const SDL_MouseButtonEvent&);
  void handleWheel(const SDL_MouseWheelEvent&);
  void flushWheel();
  void handleKey(const SDL_KeyboardEvent&);
  void handleText(const SDL_TextInputEvent&);
  void handleEditing(const SDL_TextEditingEvent&);
  void handleWindow(const SDL_WindowEvent&);
  void flushComposition();
  void flushPendingKey();
  void dispatchKey(const PlatformKeyEvent&, uint16_t sdlMods);
  bool browserShortcut(const PlatformKeyEvent&, uint16_t mod);
  void editingShortcut(const PlatformKeyEvent&, uint16_t mod);
  void sendMouse(PlatformMouseEvent::Type, gfx::Point css, int button, int clickCount);
  void leavePage();
  // browser
  void navigateTo(const std::string& urlOrPath);
  void focusAddressBar();
  void releaseAddressBar(bool focusPage);
  void applyStripKey(const AddressStrip::KeyResult&);
  void stripPartActivated(StripPart);
  bool focusIsEditable();
  void refreshChrome();
  void showFailure();
  void updateCursor();
  void updateTextInputRect();
  void syncClipboardFromSystem();
  void syncClipboardToSystem();
  void spawnWindow(const std::string& url);
  void requestFrame();
  double nowSeconds() const;
  gfx::Point toPage(int x, int y) const { return gfx::Point(static_cast<float>(x), static_cast<float>(y) - AddressStrip::kHeight); }

  InteractiveOptions options_;
  std::unique_ptr<Presenter> presenter_;
  std::unique_ptr<Page> page_;
  AddressStrip strip_;
  DisplayListDamage damage_;
  RefPtr<const paint::DisplayList> lastList_;
  // compositing (docs/design/compositor.md)
  compositor::LayerTreeHost host_;
  std::unique_ptr<compositor::Compositor> compositor_;   // single-thread: the compositor draws here
  CompositorLink* link_ = nullptr;                        // threaded: commits go to the UI thread
  compositor::Commit pending_;                            // what the next commit carries besides the page
  std::vector<compositor::ScrollSync> syncs_;             // compositor scrolls to apply at the next rendering update
  uint64_t appliedSync_ = 0, commits_ = 0;
  gfx::Point compositorOffset_;                           // where the compositor is (tiles are prioritized around it)
  bool compositing_ = true, layeredShown_ = false, onlyScrolled_ = false;
  std::vector<RefPtr<const paint::DisplayList>> hostLists_;   // the segments the host has (an unchanged paint skips update)
  compositor::ScrollHitRegions regions_;
  uint64_t regionsPaint_ = UINT64_MAX;   // the frame's paint count the regions were computed at
  size_t wakeTasks_ = 0;                  // tasks that only woke the loop for the UI thread's messages
  bool held_ = false;
  // surfaces (device px)
  std::unique_ptr<::Canvas> pageCanvas_, stripCanvas_;
  std::unique_ptr<gfx::ExtCanvas> pageExt_, stripExt_;
  gfx::IntSize window_{1, 1}, viewport_{1, 1};  // points; CSS px
  gfx::IntSize pagePixels_{1, 1};
  int stripPixels_ = 0;
  float dsf_ = 1;
  // loop state
  bool quit_ = false, frameRequested_ = false, stripDirty_ = true, chromeDirty_ = true, presentNeeded_ = false, relayoutNeeded_ = false;
  bool inLiveResize_ = false;
  double nextFrameTime_ = 0;
  double patchDeadline_ = 0;
  bool scrollOnlyFrame_ = false;   // the rendering update in progress follows nothing but scrolls...
  uint64_t changesBeforeFrame_ = 0;   // ...and the page's changes before it (Frame::pageChanges)   // a frame then makes the patches a scroll left for later (LayerTreeHost::patchesPartial)
  // chrome
  StripState stripState_;
  bool stripStateKnown_ = false;
  String pageTitle_, shownURL_;
  std::string windowTitle_;
  bool failureShown_ = false;
  bool windowFocused_ = true;
  bool darkStrip_ = false;
  int stripBlinkPhase_ = -1;
  // input
  enum class PressTarget : uint8_t { None, Strip, Page } pressTarget_ = PressTarget::None;
  int buttons_ = 0;
  bool mouseInPage_ = false;
  gfx::Point lastMouse_;  // window points
  uint16_t mods_ = 0;
  PlatformKeyEvent lastKey_;
  bool haveLastKey_ = false;
  PlatformKeyEvent pendingKey_;  // an Option+character keydown waiting for its text
  uint16_t pendingKeyMods_ = 0;
  bool havePendingKey_ = false;
  bool composing_ = false, compositionEndPending_ = false;
  sdlinput::WheelMapper wheel_;
  std::optional<PlatformWheelEvent> pendingWheel_;  // wheel events of this turn, summed (handleWheel)
  uint32_t pendingWheelId_ = 0, appliedWheelId_ = 0;  // SDL timestamps of the newest wheel event summed / handled
  std::string cursorKeyword_ = "auto";
  bool cursorDirty_ = true;
  sdlinput::CursorChoice shownCursor_;
  bool cursorShown_ = false;
  gfx::IntRect textInputRect_;
  String systemClipboard_, editorClipboard_;
  std::vector<std::string> newWindows_;
  Stats stats_;
  std::string pendingURL_;
  FrameTimes frameTimes_;  // the frame being prepared
  std::vector<uint8_t> scrollPixels_;  // moveSurfacePixels' copy of the moved rows
  std::function<void(const FrameTimes&)> frameObserver_;
};

}  // namespace web::browser
