// The SDL2 presenter (a HiDPI window, a renderer and a streaming texture of the drawable's size) and the offscreen one. See
// presenter.h. docs/design/browser.md §8: SDL_WINDOW_ALLOW_HIGHDPI, partial texture uploads, SDL_CreateSystemCursor, the
// SDL clipboard, text input rectangle for the IME.
#include <algorithm>
#include <chrono>
#include <deque>
#include <cstdlib>
#include <cstring>
#include <map>
#include <thread>

#include "base/time.h"
#include "browser/interactive/presenter.h"

namespace web::browser {

namespace {

class SdlPresenter final : public Presenter {
 public:
  ~SdlPresenter() override {
    SDL_DelEventWatch(&SdlPresenter::watch, this);
    for (auto& [id, cursor] : cursors_) SDL_FreeCursor(cursor);
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    SDL_Quit();
  }

  bool init(const SdlPresenterOptions& options, std::string* error) {
    if (options.dummyDriver) SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");  // the click that focuses the window also reaches the page, as in Chrome
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
      if (error) *error = std::string("SDL_Init: ") + SDL_GetError();
      return false;
    }
    window_ = SDL_CreateWindow(options.title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, options.width, options.height,
                               SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window_) {
      if (error) *error = std::string("SDL_CreateWindow: ") + SDL_GetError();
      return false;
    }
    SDL_SetWindowMinimumSize(window_, 320, 200);
    if (!options.dummyDriver) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer_) {
      if (error) *error = std::string("SDL_CreateRenderer: ") + SDL_GetError();
      return false;
    }
    SDL_StartTextInput();
    SDL_EventState(SDL_DROPFILE, SDL_ENABLE);
    SDL_AddEventWatch(&SdlPresenter::watch, this);
    return true;
  }

  gfx::IntSize windowSize() const override {
    int w = 0, h = 0;
    SDL_GetWindowSize(window_, &w, &h);
    return {w, h};
  }
  gfx::IntSize outputSize() const override {
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(renderer_, &w, &h);
    return {w, h};
  }
  void resizeSurface(gfx::IntSize pixels) override {
    if (texture_) SDL_DestroyTexture(texture_);
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, std::max(1, pixels.width), std::max(1, pixels.height));
    size_ = pixels;
    if (!texture_) return;
    void* data = nullptr;
    int pitch = 0;
    if (SDL_LockTexture(texture_, nullptr, &data, &pitch) == 0) {  // white until the first uploads arrive
      std::memset(data, 0xff, static_cast<size_t>(pitch) * static_cast<size_t>(size_.height));
      SDL_UnlockTexture(texture_);
    }
  }
  void upload(const gfx::IntRect& r, const uint8_t* rgba, int pitch) override {
    if (!texture_ || r.isEmpty() || r.x < 0 || r.y < 0 || r.right() > size_.width || r.bottom() > size_.height) return;
    SDL_Rect rect{r.x, r.y, r.width, r.height};
    SDL_UpdateTexture(texture_, &rect, rgba, pitch);
  }
  void present() override {
    if (!texture_) return;
    gfx::IntSize out = outputSize();
    SDL_Rect src{0, 0, std::min(out.width, size_.width), std::min(out.height, size_.height)};
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, texture_, &src, nullptr);
    SDL_RenderPresent(renderer_);
  }
  void setTitle(const std::string& title) override { SDL_SetWindowTitle(window_, title.c_str()); }
  void setCursor(const sdlinput::CursorChoice& choice) override {
    if (choice.hidden) {
      SDL_ShowCursor(SDL_DISABLE);
      return;
    }
    SDL_ShowCursor(SDL_ENABLE);
    SDL_Cursor*& cursor = cursors_[static_cast<int>(choice.cursor)];
    if (!cursor) cursor = SDL_CreateSystemCursor(choice.cursor);
    if (cursor) SDL_SetCursor(cursor);
  }
  std::string clipboardText() override {
    char* text = SDL_GetClipboardText();
    std::string out = text ? text : "";
    SDL_free(text);
    return out;
  }
  void setClipboardText(const std::string& text) override { SDL_SetClipboardText(text.c_str()); }
  void setTextInputRect(const gfx::IntRect& points) override {
    SDL_Rect r{points.x, points.y, points.width, points.height};
    SDL_SetTextInputRect(&r);
  }
  void captureMouse(bool capture) override { SDL_CaptureMouse(capture ? SDL_TRUE : SDL_FALSE); }
  uint16_t modifierState() override { return static_cast<uint16_t>(SDL_GetModState()); }
  bool waitEvent(SDL_Event* out, double timeoutSeconds) override {
    if (timeoutSeconds <= 0) return SDL_PollEvent(out) == 1;
    return SDL_WaitEventTimeout(out, std::max(1, static_cast<int>(timeoutSeconds * 1000 + 0.999))) == 1;
  }

 private:
  static int watch(void* self, SDL_Event* e) {
    // The OS runs its own loop while the window edge is dragged: relayout and present from inside it.
    auto* p = static_cast<SdlPresenter*>(self);
    if (e->type == SDL_WINDOWEVENT && e->window.event == SDL_WINDOWEVENT_SIZE_CHANGED && p->onLiveResize) p->onLiveResize();
    return 0;
  }
  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* texture_ = nullptr;
  gfx::IntSize size_;
  std::map<int, SDL_Cursor*> cursors_;
};

class Offscreen final : public OffscreenPresenter {
 public:
  Offscreen(gfx::IntSize size, float scale) : window_(size), scale_(scale) {}
  gfx::IntSize windowSize() const override { return window_; }
  gfx::IntSize outputSize() const override {
    return {static_cast<int>(window_.width * scale_ + 0.5f), static_cast<int>(window_.height * scale_ + 0.5f)};
  }
  void resizeSurface(gfx::IntSize pixels) override {
    surface_ = pixels;
    pixels_.assign(static_cast<size_t>(std::max(0, pixels.width)) * static_cast<size_t>(std::max(0, pixels.height)) * 4, 0);
  }
  void upload(const gfx::IntRect& r, const uint8_t* rgba, int pitch) override {
    if (r.isEmpty() || r.x < 0 || r.y < 0 || r.right() > surface_.width || r.bottom() > surface_.height) return;
    for (int y = 0; y < r.height; ++y)
      std::memcpy(&pixels_[(static_cast<size_t>(r.y + y) * surface_.width + r.x) * 4], rgba + static_cast<size_t>(y) * pitch, static_cast<size_t>(r.width) * 4);
    last_ = r;
    ++uploads_;
  }
  void present() override { ++presents_; }
  void setTitle(const std::string& t) override { title_ = t; }
  void setCursor(const sdlinput::CursorChoice& c) override { cursor_ = c; }
  std::string clipboardText() override { return clipboard_; }
  void setClipboardText(const std::string& t) override { clipboard_ = t; }
  void setTextInputRect(const gfx::IntRect&) override {}
  void captureMouse(bool) override {}
  uint16_t modifierState() override { return mods_; }
  bool waitEvent(SDL_Event* out, double timeoutSeconds) override {
    const double now = monotonicNow();
    double wait = std::min(std::max(timeoutSeconds, 0.0), 1.0);
    if (!events_.empty()) wait = std::min(wait, std::max(0.0, events_.front().second - now));
    if (wait > 0) std::this_thread::sleep_for(std::chrono::duration<double>(wait));
    if (events_.empty() || events_.front().second > monotonicNow()) return false;
    *out = events_.front().first;
    events_.pop_front();
    return true;
  }
  void pushEvent(const SDL_Event& e) override { events_.emplace_back(e, 0.0); }
  void pushEventAt(const SDL_Event& e, double dueTime) override { events_.emplace_back(e, dueTime); }
  size_t pendingEvents() const override { return events_.size(); }
  const std::string& title() const override { return title_; }
  const sdlinput::CursorChoice& cursor() const override { return cursor_; }
  int presentCount() const override { return presents_; }
  void resizeWindow(gfx::IntSize points) override { window_ = points; }
  void setModifierState(uint16_t mods) override { mods_ = mods; }
  const std::vector<uint8_t>& pixels() const override { return pixels_; }
  gfx::IntRect lastUpload() const override { return last_; }
  int uploadCount() const override { return uploads_; }

 private:
  gfx::IntSize window_, surface_;
  float scale_;
  std::vector<uint8_t> pixels_;
  std::string title_, clipboard_;
  sdlinput::CursorChoice cursor_;
  gfx::IntRect last_;
  int presents_ = 0, uploads_ = 0;
  uint16_t mods_ = 0;
  std::deque<std::pair<SDL_Event, double>> events_;  // with the time each arrives
};

}  // namespace

std::unique_ptr<Presenter> createSdlPresenter(const SdlPresenterOptions& options, std::string* error) {
  auto presenter = std::make_unique<SdlPresenter>();
  if (!presenter->init(options, error)) return nullptr;
  return presenter;
}

std::unique_ptr<OffscreenPresenter> createOffscreenPresenter(gfx::IntSize size, float scale) {
  return std::make_unique<Offscreen>(size, scale);
}

}  // namespace web::browser
