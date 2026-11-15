// ThreadedWindow (see threaded_window.h, docs/design/compositor.md §1-§2).
#include "browser/interactive/threaded_window.h"

#include <pthread.h>
#if defined(__APPLE__)
#include <pthread/qos.h>
#endif

#include <algorithm>
#include <limits>

#include "base/event_loop.h"
#include "base/time.h"
#include "browser/frame.h"
#include "browser/rendering.h"
#include "dom/document.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"

namespace web::browser {

namespace {

constexpr double kVsync = 1.0 / 60.0;
constexpr size_t kEngineStack = 64u * 1024u * 1024u;   // ARCHITECTURE.md §2.4 (js::Runtime allows 32 MB of JS stack)

struct Inbound {
  enum class Kind : uint8_t { Event, Scrolled, Call } kind = Kind::Event;
  SDL_Event event{};
  compositor::ScrollSync sync;
  bool wheel = false;   // Scrolled: `event` is the wheel the compositor scrolled by
  std::function<void(InteractiveWindow&)> call;
  uint64_t seq = 0;
};

}  // namespace

// The engine thread's Presenter: sizes and the clipboard as the UI thread last saw them, window requests queued for the UI
// thread, and the engine's input waited for on the page's event loop (a UI message wakes it with postCrossThread).
class EngineProxy final : public Presenter {
 public:
  EngineProxy(ThreadedWindow& host, InteractiveWindow& window, gfx::IntSize windowSize, gfx::IntSize output)
      : host_(host), window_(window), size_(windowSize), output_(output) {}

  gfx::IntSize windowSize() const override { std::lock_guard<std::mutex> l(mutex_); return size_; }
  gfx::IntSize outputSize() const override { std::lock_guard<std::mutex> l(mutex_); return output_; }
  uint32_t createTexture(gfx::IntSize) override { return 0; }   // the compositor is the UI thread's
  void destroyTexture(uint32_t) override {}
  void updateTexture(uint32_t, const gfx::IntRect&, const uint8_t*, int) override {}
  void beginFrame() override {}
  void drawTexture(uint32_t, const gfx::IntRect&, gfx::IntPoint, const gfx::IntRect&, bool) override {}
  void fillRect(const gfx::IntRect&, gfx::Color) override {}
  void present() override {}
  void wake() override {}
  void setTitle(const std::string& t) override { request([t](Presenter& p) { p.setTitle(t); }); }
  void setCursor(const sdlinput::CursorChoice& c) override { request([c](Presenter& p) { p.setCursor(c); }); }
  std::string clipboardText() override { std::lock_guard<std::mutex> l(mutex_); return clipboard_; }
  void setClipboardText(const std::string& t) override {
    {
      std::lock_guard<std::mutex> l(mutex_);
      clipboard_ = t;
    }
    request([t](Presenter& p) { p.setClipboardText(t); });
  }
  void setTextInputRect(const gfx::IntRect& r) override { request([r](Presenter& p) { p.setTextInputRect(r); }); }
  void captureMouse(bool on) override { request([on](Presenter& p) { p.captureMouse(on); }); }
  uint16_t modifierState() override { std::lock_guard<std::mutex> l(mutex_); return mods_; }

  // The engine loop's only wait: the UI thread's messages first (compositor scrolls and calls run here), then up to `timeout` on
  // the event loop, which a message, a timer or a network completion ends.
  bool waitEvent(SDL_Event* out, double timeout) override {
    bool waited = false;
    for (;;) {
      Inbound m;
      {
        std::unique_lock<std::mutex> l(mutex_);
        if (!inbox_.empty()) {
          m = std::move(inbox_.front());
          inbox_.pop_front();
        }
      }
      if (m.seq) {
        handled_ = m.seq;
        if (m.kind == Inbound::Kind::Event) {
          *out = m.event;
          return true;
        }
        if (m.kind == Inbound::Kind::Scrolled) window_.compositorScrolled(m.sync, m.wheel ? &m.event.wheel : nullptr);
        else if (m.call) m.call(window_);
        continue;
      }
      publish();
      if (waited || timeout <= 0) return false;
      window_.page().eventLoop().waitForWork(timeout);
      waited = true;
    }
  }

  // UI thread.
  void post(Inbound m) {
    {
      std::lock_guard<std::mutex> l(mutex_);
      m.seq = ++sent_;
      inbox_.push_back(std::move(m));
    }
    window_.page().eventLoop().postCrossThread([w = &window_] { w->noteWakeTask(); });
  }
  void setSizes(gfx::IntSize window, gfx::IntSize output) { std::lock_guard<std::mutex> l(mutex_); size_ = window, output_ = output; }
  void setInputState(uint16_t mods, const std::string* clipboard) {
    std::lock_guard<std::mutex> l(mutex_);
    mods_ = mods;
    if (clipboard) clipboard_ = *clipboard;
  }
  uint64_t sent() const { std::lock_guard<std::mutex> l(mutex_); return sent_; }

  // Engine thread: what the UI thread may know without waiting (ThreadedWindow::engineStatus).
  void publish() {
    ThreadedWindow::EngineStatus s;
    Page& page = window_.page();
    s.loadComplete = page.isLoadComplete();
    s.loadFailed = page.loadFailed();
    s.networkIdle = page.isNetworkIdle();
    s.frameRequested = window_.frameRequested();
    s.readyTasks = page.eventLoop().hasReadyTasks();
    s.frames = window_.stats().frames;
    s.failurePages = window_.stats().failurePages;
    if (page.mainFrame().hasLayoutView()) s.scroll = page.mainFrame().layoutView().viewportScroller().scrollOffset();
    s.deviceScaleFactor = window_.deviceScaleFactor();
    s.viewport = window_.viewportSize();
    std::lock_guard<std::mutex> l(host_.mutex_);
    s.commits = host_.status_.commits;
    host_.status_ = s;
    handledPublished_ = handled_;
  }
  uint64_t handled() const { return handledPublished_; }

 private:
  void request(std::function<void(Presenter&)> f) {
    {
      std::lock_guard<std::mutex> l(host_.mutex_);
      host_.requests_.push_back(std::move(f));
    }
    host_.presenter_->wake();
  }

  ThreadedWindow& host_;
  InteractiveWindow& window_;
  mutable std::mutex mutex_;
  gfx::IntSize size_, output_;
  std::string clipboard_;
  uint16_t mods_ = 0;
  std::deque<Inbound> inbox_;
  uint64_t sent_ = 0, handled_ = 0;
  std::atomic<uint64_t> handledPublished_{0};
};

ThreadedWindow::ThreadedWindow(const InteractiveOptions& options, std::unique_ptr<Presenter> presenter)
    : presenter_(std::move(presenter)), compositor_(std::make_unique<compositor::Compositor>(*presenter_)) {
  struct Start {
    ThreadedWindow* self;
    InteractiveOptions options;
  };
  // The engine's stack is set by pthread (std::thread cannot): 64 MB, as the main thread of html_render has.
  pthread_attr_t attr;
  pthread_attr_init(&attr);
  pthread_attr_setstacksize(&attr, kEngineStack);
  auto* start = new Start{this, options};
  sizes_ = {presenter_->windowSize(), presenter_->outputSize()};
  pthread_t thread;
#if defined(__APPLE__)
  // Chrome runs its compositor thread at display priority: the UI thread draws at every vsync even while the engine and
  // cpp_canvas's raster bands (which spread over every core) are busy. GitHub's paced scroll missed one interval in ten.
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  pthread_attr_set_qos_class_np(&attr, QOS_CLASS_USER_INITIATED, 0);
#endif
  const int failed = pthread_create(&thread, &attr, [](void* p) -> void* {
    std::unique_ptr<Start> s(static_cast<Start*>(p));
    s->self->engineMain(s->options);
    return nullptr;
  }, start);
  pthread_attr_destroy(&attr);
  if (failed) {
    delete start;
    quit_ = engineDone_ = true;
    return;
  }
  thread_ = thread;
  {
    std::unique_lock<std::mutex> l(mutex_);
    started_.wait(l, [this] { return proxy_ != nullptr || engineDone_; });
  }
  // While the OS runs its own loop for a window-edge drag, the new size goes to the engine and the last frame is drawn again.
  presenter_->onLiveResize = [this] {
    SDL_Event e{};
    e.type = SDL_WINDOWEVENT;
    e.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
    handle(e);
    takeMessages();
    compositor_->redrawAll();
    draw();
  };
}

ThreadedWindow::~ThreadedWindow() {
  if (!engineDone_) {
    std::lock_guard<std::mutex> l(mutex_);
    if (proxy_) {
      Inbound m;
      m.kind = Inbound::Kind::Call;
      m.call = [](InteractiveWindow& w) { w.quit(); };
      proxy_->post(std::move(m));
    }
  }
  if (thread_) pthread_join(*thread_, nullptr);
  compositor_.reset();
}

void ThreadedWindow::engineMain(InteractiveOptions options) {
  {
    InteractiveWindow window(options);
    window.setCompositorLink(this);
    auto proxy = std::make_unique<EngineProxy>(*this, window, sizes_.first, sizes_.second);
    EngineProxy* raw = proxy.get();
    window.attachPresenter(std::move(proxy));   // builds the surfaces and commits the first frame
    window.setFrameObserver([this](const InteractiveWindow::FrameTimes& t) {
      std::lock_guard<std::mutex> l(observerMutex_);
      if (observer_) observer_(t);
    });
    raw->publish();
    {
      std::lock_guard<std::mutex> l(mutex_);
      proxy_ = raw;
    }
    started_.notify_all();
    window.runLoop(nullptr, std::numeric_limits<double>::infinity());
    std::lock_guard<std::mutex> l(mutex_);
    proxy_ = nullptr;
  }   // the Page is torn down here, on its own thread
  engineDone_ = true;
  quit_ = true;
  started_.notify_all();
  presenter_->wake();
}

void ThreadedWindow::commit(compositor::Commit&& c) {
  {
    std::lock_guard<std::mutex> l(mutex_);
    if (c.frame) ++status_.commits;
    commits_.push_back(std::move(c));
  }
  presenter_->wake();
}

void ThreadedWindow::runOnEngine(const std::function<void(InteractiveWindow&)>& f) {
  std::mutex doneMutex;
  std::condition_variable doneCv;
  bool done = false;
  {
    std::lock_guard<std::mutex> l(mutex_);
    if (!proxy_) return;
    Inbound m;
    m.kind = Inbound::Kind::Call;
    m.call = [&](InteractiveWindow& w) {
      f(w);
      std::lock_guard<std::mutex> dl(doneMutex);
      done = true;
      doneCv.notify_all();
    };
    proxy_->post(std::move(m));
  }
  std::unique_lock<std::mutex> dl(doneMutex);
  doneCv.wait(dl, [&] { return done || engineDone_.load(); });
}

ThreadedWindow::EngineStatus ThreadedWindow::engineStatus() {
  std::lock_guard<std::mutex> l(mutex_);
  return status_;
}

bool ThreadedWindow::idle() {
  std::lock_guard<std::mutex> l(mutex_);
  if (!proxy_ || !commits_.empty() || !requests_.empty() || proxy_->handled() != proxy_->sent()) return false;
  return !status_.frameRequested && !status_.readyTasks && !compositor_->needsDraw() && compositor_->isSettled();
}

bool ThreadedWindow::drawn() {
  std::lock_guard<std::mutex> l(mutex_);
  return commits_.empty() && requests_.empty() && !compositor_->needsDraw();
}

void ThreadedWindow::setFrameObserver(std::function<void(const InteractiveWindow::FrameTimes&)> observer) {
  std::lock_guard<std::mutex> l(observerMutex_);
  observer_ = std::move(observer);
}

void ThreadedWindow::forward(const SDL_Event& e) {
  std::lock_guard<std::mutex> l(mutex_);
  if (!proxy_) return;
  // The page reads the clipboard when it pastes and the modifiers with every event: they travel with the input.
  const bool input = e.type == SDL_KEYDOWN || e.type == SDL_MOUSEBUTTONDOWN;
  const std::string clipboard = input ? presenter_->clipboardText() : std::string();
  proxy_->setInputState(presenter_->modifierState(), input ? &clipboard : nullptr);
  Inbound m;
  m.event = e;
  proxy_->post(std::move(m));
}

// UI thread: a wheel over the page goes to the compositor first (cc's InputHandler); the rest goes to the engine.
void ThreadedWindow::handle(const SDL_Event& e) {
  switch (e.type) {
    case SDL_MOUSEWHEEL: {
      const compositor::Commit& c = compositor_->lastCommit();
      const float dsf = c.deviceScaleFactor > 0 ? c.deviceScaleFactor : 1;
      const float strip = static_cast<float>(c.stripPixels) / dsf;
      if (static_cast<float>(e.wheel.mouseY) < strip) return forward(e);
      const PlatformWheelEvent w = wheel_.map(e.wheel, gfx::Point(static_cast<float>(e.wheel.mouseX), static_cast<float>(e.wheel.mouseY) - strip), buttons_,
                                              sdlinput::modifiersFrom(presenter_->modifierState()), monotonicNow());
      if (!compositor_->scrollByWheel(w, monotonicNow())) return forward(e);
      // Scrolled here: the engine gets the offset change and the wheel to dispatch (passive, not cancelable).
      shownWheel_ = std::max(shownWheel_, e.wheel.timestamp);
      std::lock_guard<std::mutex> l(mutex_);
      if (!proxy_) return;
      Inbound m;
      m.kind = Inbound::Kind::Scrolled;
      m.event = e;
      m.wheel = true;
      if (std::optional<compositor::ScrollSync> sync = compositor_->takeScrollSync()) m.sync = *sync;
      proxy_->post(std::move(m));
      return;
    }
    case SDL_MOUSEMOTION: buttons_ = sdlinput::buttonsFrom(e.motion.state); break;
    case SDL_MOUSEBUTTONDOWN: buttons_ |= sdlinput::buttonBit(e.button.button); break;
    case SDL_MOUSEBUTTONUP: buttons_ &= ~sdlinput::buttonBit(e.button.button); break;
    case SDL_WINDOWEVENT:
      if (e.window.event == SDL_WINDOWEVENT_EXPOSED) return compositor_->redrawAll();
      if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event == SDL_WINDOWEVENT_RESIZED ||
          e.window.event == SDL_WINDOWEVENT_DISPLAY_CHANGED) {
        std::lock_guard<std::mutex> l(mutex_);
        if (proxy_) proxy_->setSizes(presenter_->windowSize(), presenter_->outputSize());
      }
      break;
    case SDL_QUIT: quit_ = true; break;
    default: break;
  }
  forward(e);
}

void ThreadedWindow::takeMessages() {
  std::deque<compositor::Commit> commits;
  std::vector<std::function<void(Presenter&)>> requests;
  {
    std::lock_guard<std::mutex> l(mutex_);
    commits.swap(commits_);
    requests.swap(requests_);
  }
  for (compositor::Commit& c : commits) {
    const double start = monotonicNow();
    compositor_->apply(std::move(c));
    applyMs_ += (monotonicNow() - start) * 1000.0;
  }
  for (auto& r : requests) r(*presenter_);
}

void ThreadedWindow::draw() {
  const double start = monotonicNow();
  const compositor::Compositor::FrameStats drawn = compositor_->draw(start);
  // A display's vsync is a fixed clock: the next tick follows the last one, not the draw (which wakes a little late; timed
  // from the draw, the frames drifted to 16.7 ms plus that and missed about one interval in twelve of a 60 Hz scroll).
  nextVsync_ = nextVsync_ + kVsync > start ? nextVsync_ + kVsync : start + kVsync;
  // A wheel-notch animation runs here: its steps go to the engine as they are drawn.
  if (std::optional<compositor::ScrollSync> sync = compositor_->takeScrollSync()) {
    std::lock_guard<std::mutex> l(mutex_);
    if (proxy_) {
      Inbound m;
      m.kind = Inbound::Kind::Scrolled;
      m.sync = *sync;
      proxy_->post(std::move(m));
    }
  }
  InteractiveWindow::FrameTimes t;
  t.compositorFrame = true;
  t.upload = applyMs_;
  t.present = drawn.drawMs;
  t.render = (monotonicNow() - start) * 1000.0;
  t.presentedAt = monotonicNow();
  t.wheelId = std::max(shownWheel_, compositor_->lastCommit().wheelId);
  t.checkerboard = drawn.checkerboard;
  t.layered = compositor_->isLayered();
  t.flatReason = compositor_->isLayered() ? std::string() : compositor_->flatReason();
  applyMs_ = 0;
  std::lock_guard<std::mutex> l(observerMutex_);
  if (observer_) observer_(t);
}

bool ThreadedWindow::runLoop(const std::function<bool()>& done, double seconds) {
  const double deadline = monotonicNow() + seconds;
  while (!quit_) {
    takeMessages();
    if (compositor_->needsDraw() && monotonicNow() >= nextVsync_) draw();
    if (done && done()) return true;
    const double now = monotonicNow();
    if (now >= deadline) return false;
    // Sleep until the next vsync while there is something to draw, else until input or the engine wakes this thread.
    double timeout = std::min(0.25, deadline - now);
    if (compositor_->needsDraw()) timeout = std::min(timeout, std::max(0.0, nextVsync_ - now));
    {
      std::lock_guard<std::mutex> l(mutex_);
      if (!commits_.empty() || !requests_.empty()) timeout = 0;
    }
    SDL_Event ev;
    if (presenter_->waitEvent(&ev, timeout)) {
      handle(ev);
      while (presenter_->waitEvent(&ev, 0)) handle(ev);
    }
  }
  takeMessages();
  return false;
}

int ThreadedWindow::run() {
  runLoop(nullptr, std::numeric_limits<double>::infinity());
  return 0;
}

}  // namespace web::browser
