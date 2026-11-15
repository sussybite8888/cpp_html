// html_view's two threads (docs/design/compositor.md §1). ThreadedWindow runs on the UI thread, the process main thread (SDL's
// window, event pump and renderer must stay there on macOS), with the Presenter and the Compositor: it routes wheels (the
// compositor scrolls the root itself unless a main-thread reason applies), applies the engine's commits and draws at vsync. An
// engine thread with the engine's 64 MB stack (ARCHITECTURE.md §2.4) owns the InteractiveWindow: the page, paint, raster and
// every cpp_canvas call. They share nothing but two queues: SDL events, compositor scrolls and calls go to the engine;
// commits and window requests (title, cursor, clipboard, IME rectangle, mouse capture) come back.
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <pthread.h>

#include "browser/compositor/compositor.h"
#include "browser/interactive/interactive_window.h"
#include "browser/interactive/presenter.h"

namespace web::browser {

class EngineProxy;

class ThreadedWindow final : public CompositorLink {
 public:
  // Starts the engine thread, which creates the InteractiveWindow (and its Page) there.
  ThreadedWindow(const InteractiveOptions&, std::unique_ptr<Presenter>);
  ~ThreadedWindow() override;   // quits the engine and joins it
  ThreadedWindow(const ThreadedWindow&) = delete;
  ThreadedWindow& operator=(const ThreadedWindow&) = delete;

  // Runs `f` with the engine's window on the engine thread, between its tasks, and waits for it.
  void runOnEngine(const std::function<void(InteractiveWindow&)>& f);
  int run();   // the UI loop until the window quits; the process exit code
  // The UI loop until `done` (checked every turn, on this thread) or `seconds` pass; false on a timeout or quit.
  bool runLoop(const std::function<bool()>& done, double seconds);
  Presenter& presenter() { return *presenter_; }
  compositor::Compositor& compositor() { return *compositor_; }
  bool quitRequested() const { return quit_; }

  // What the engine reported at the end of its last loop turn (read without waiting for it).
  struct EngineStatus {
    bool loadComplete = false, loadFailed = false, networkIdle = true, frameRequested = false, readyTasks = false;
    uint64_t frames = 0, commits = 0, failurePages = 0;
    gfx::Point scroll;
    float deviceScaleFactor = 1;
    gfx::IntSize viewport;
  };
  EngineStatus engineStatus();
  // Quiet: the engine has nothing to do and the compositor shows its last commit, settled.
  bool idle();
  // The compositor has applied and drawn every commit sent so far.
  bool drawn();
  // Compositor frames (this thread, FrameTimes::compositorFrame) and engine frames (the engine thread), one at a time.
  void setFrameObserver(std::function<void(const InteractiveWindow::FrameTimes&)>);

  // CompositorLink (engine thread): a commit for the UI thread.
  void commit(compositor::Commit&&) override;

 private:
  friend class EngineProxy;
  void engineMain(InteractiveOptions);
  void handle(const SDL_Event&);
  void forward(const SDL_Event&);
  void takeMessages();
  void draw();

  std::unique_ptr<Presenter> presenter_;
  std::unique_ptr<compositor::Compositor> compositor_;
  std::optional<pthread_t> thread_;
  std::pair<gfx::IntSize, gfx::IntSize> sizes_;   // window and output size when the engine starts
  EngineProxy* proxy_ = nullptr;   // the engine's presenter, alive while the engine thread runs
  std::mutex mutex_;
  std::condition_variable started_;
  std::deque<compositor::Commit> commits_;            // engine -> UI
  std::vector<std::function<void(Presenter&)>> requests_;   // engine -> UI: window requests
  EngineStatus status_;
  std::function<void(const InteractiveWindow::FrameTimes&)> observer_;
  std::mutex observerMutex_;
  sdlinput::WheelMapper wheel_;
  int buttons_ = 0;
  uint32_t shownWheel_ = 0;   // the newest wheel event the compositor scrolled by (bench latency)
  std::atomic<bool> quit_{false}, engineDone_{false};
  double nextVsync_ = 0, applyMs_ = 0;
};

}  // namespace web::browser
