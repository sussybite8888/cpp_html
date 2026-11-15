// The SDL2 presenter (a HiDPI window, a renderer and a streaming texture of the drawable's size) and the offscreen one. See
// presenter.h. docs/design/browser.md §8: SDL_WINDOW_ALLOW_HIGHDPI, partial texture uploads, SDL_CreateSystemCursor, the
// SDL clipboard, text input rectangle for the IME.
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "base/time.h"
#include "browser/interactive/presenter.h"

namespace web::browser {

namespace {

class SdlPresenter final : public Presenter {
 public:
  ~SdlPresenter() override {
    SDL_DelEventWatch(&SdlPresenter::watch, this);
    for (auto& [id, cursor] : cursors_) SDL_FreeCursor(cursor);
    for (auto& [id, texture] : textures_) SDL_DestroyTexture(texture);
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
    wakeEvent_ = SDL_RegisterEvents(1);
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
  uint32_t createTexture(gfx::IntSize size) override {
    SDL_Texture* t = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, std::max(1, size.width), std::max(1, size.height));
    if (!t) return 0;
    textures_[++lastTexture_] = t;
    return lastTexture_;
  }
  void destroyTexture(uint32_t id) override {
    auto it = textures_.find(id);
    if (it == textures_.end()) return;
    SDL_DestroyTexture(it->second);
    textures_.erase(it);
  }
  void updateTexture(uint32_t id, const gfx::IntRect& r, const uint8_t* rgba, int pitch) override {
    auto it = textures_.find(id);
    if (it == textures_.end() || r.isEmpty()) return;
    SDL_Rect rect{r.x, r.y, r.width, r.height};
    SDL_UpdateTexture(it->second, &rect, rgba, pitch);
  }
  void beginFrame() override {
    SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
    SDL_RenderClear(renderer_);
  }
  // The renderer's output is the drawable (device px), so copies are 1:1 (SDL_RenderCopy at DSF 2 on a Retina display).
  void drawTexture(uint32_t id, const gfx::IntRect& source, gfx::IntPoint at, const gfx::IntRect& clip, bool blend) override {
    auto it = textures_.find(id);
    if (it == textures_.end() || source.isEmpty()) return;
    SDL_Rect c{clip.x, clip.y, clip.width, clip.height}, src{source.x, source.y, source.width, source.height}, dst{at.x, at.y, source.width, source.height};
    SDL_RenderSetClipRect(renderer_, &c);
    SDL_SetTextureBlendMode(it->second, blend ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
    SDL_RenderCopy(renderer_, it->second, &src, &dst);
    SDL_RenderSetClipRect(renderer_, nullptr);
  }
  void fillRect(const gfx::IntRect& r, gfx::Color color) override {
    SDL_SetRenderDrawColor(renderer_, color.r8(), color.g8(), color.b8(), 255);
    SDL_Rect rect{r.x, r.y, r.width, r.height};
    SDL_RenderFillRect(renderer_, &rect);
  }
  void present() override { SDL_RenderPresent(renderer_); }
  void wake() override {
    SDL_Event e{};
    e.type = wakeEvent_;
    SDL_PushEvent(&e);   // thread-safe: wakes SDL_WaitEventTimeout on the UI thread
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
    for (;;) {
      const bool got = timeoutSeconds <= 0 ? SDL_PollEvent(out) == 1
                                           : SDL_WaitEventTimeout(out, std::max(1, static_cast<int>(timeoutSeconds * 1000 + 0.999))) == 1;
      if (!got) return false;
      if (out->type != wakeEvent_) return true;
      timeoutSeconds = 0;   // a wake-up: return to the caller's loop with whatever else is queued
      if (SDL_PollEvent(out) != 1) return false;
      if (out->type != wakeEvent_) return true;
    }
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
  std::unordered_map<uint32_t, SDL_Texture*> textures_;
  uint32_t lastTexture_ = 0, wakeEvent_ = SDL_USEREVENT;
  std::map<int, SDL_Cursor*> cursors_;
};

class Offscreen final : public OffscreenPresenter {
 public:
  Offscreen(gfx::IntSize size, float scale) : window_(size), scale_(scale) {}
  gfx::IntSize windowSize() const override { return window_; }
  gfx::IntSize outputSize() const override {
    return {static_cast<int>(window_.width * scale_ + 0.5f), static_cast<int>(window_.height * scale_ + 0.5f)};
  }
  uint32_t createTexture(gfx::IntSize size) override {
    Texture& t = textures_[++lastTexture_];
    t.size = gfx::IntSize(std::max(1, size.width), std::max(1, size.height));
    t.rgba.assign(static_cast<size_t>(t.size.width) * t.size.height * 4, 0);
    return lastTexture_;
  }
  void destroyTexture(uint32_t id) override { textures_.erase(id); }
  void updateTexture(uint32_t id, const gfx::IntRect& r, const uint8_t* rgba, int pitch) override {
    auto it = textures_.find(id);
    if (it == textures_.end() || r.isEmpty() || r.x < 0 || r.y < 0 || r.right() > it->second.size.width || r.bottom() > it->second.size.height) return;
    for (int y = 0; y < r.height; ++y)
      std::memcpy(&it->second.rgba[(static_cast<size_t>(r.y + y) * it->second.size.width + r.x) * 4], rgba + static_cast<size_t>(y) * pitch,
                  static_cast<size_t>(r.width) * 4);
    ++uploads_;
  }
  bool keepsFrame() const override { return true; }
  void beginFrame() override {
    const gfx::IntSize out = outputSize();
    if (out == frameSize_) return;
    std::lock_guard<std::mutex> lock(mutex_);
    frame_.assign(static_cast<size_t>(out.width) * out.height * 4, 255);
    frameSize_ = out;
  }
  // SDL_BLENDMODE_BLEND on straight alpha: dst = src * a + dst * (1 - a), rounded as an 8-bit pipeline does.
  void drawTexture(uint32_t id, const gfx::IntRect& source, gfx::IntPoint at, const gfx::IntRect& clip, bool blend) override {
    auto it = textures_.find(id);
    if (it == textures_.end()) return;
    const Texture& t = it->second;
    const gfx::IntRect dst = gfx::IntRect(at.x, at.y, source.width, source.height).intersection(clip).intersection(gfx::IntRect(gfx::IntPoint(), frameSize_));
    for (int y = dst.y; y < dst.bottom(); ++y) {
      const int sy = source.y + y - at.y, sx = source.x + dst.x - at.x;
      if (sy < 0 || sy >= t.size.height || sx < 0 || sx + dst.width > t.size.width) continue;
      const uint8_t* s = &t.rgba[(static_cast<size_t>(sy) * t.size.width + sx) * 4];
      uint8_t* d = &frame_[(static_cast<size_t>(y) * frameSize_.width + dst.x) * 4];
      if (!blend) {
        std::memcpy(d, s, static_cast<size_t>(dst.width) * 4);
        continue;
      }
      for (int x = 0; x < dst.width; ++x, s += 4, d += 4) {
        const unsigned a = s[3];
        if (a == 255) std::memcpy(d, s, 4);
        else if (a)
          for (int c = 0; c < 3; ++c) d[c] = static_cast<uint8_t>((s[c] * a + d[c] * (255 - a) + 127) / 255);
      }
    }
  }
  void fillRect(const gfx::IntRect& r, gfx::Color color) override {
    const uint8_t rgba[4] = {color.r8(), color.g8(), color.b8(), 255};
    const gfx::IntRect dst = r.intersection(gfx::IntRect(gfx::IntPoint(), frameSize_));
    for (int y = dst.y; y < dst.bottom(); ++y)
      for (int x = dst.x; x < dst.right(); ++x) std::memcpy(&frame_[(static_cast<size_t>(y) * frameSize_.width + x) * 4], rgba, 4);
  }
  void present() override { ++presents_; }
  void wake() override {
    std::lock_guard<std::mutex> lock(mutex_);
    woken_ = true;
    wakeup_.notify_all();
  }
  void setTitle(const std::string& t) override { title_ = t; }
  void setCursor(const sdlinput::CursorChoice& c) override { cursor_ = c; }
  std::string clipboardText() override { return clipboard_; }
  void setClipboardText(const std::string& t) override { clipboard_ = t; }
  void setTextInputRect(const gfx::IntRect&) override {}
  void captureMouse(bool) override {}
  uint16_t modifierState() override { return mods_; }
  // Sleeps as SDL_WaitEventTimeout does, until the next event is due, the timeout passes or another thread wakes it.
  bool waitEvent(SDL_Event* out, double timeoutSeconds) override {
    std::unique_lock<std::mutex> lock(mutex_);
    const double now = monotonicNow();
    double wait = std::min(std::max(timeoutSeconds, 0.0), 1.0);
    if (!events_.empty()) wait = std::min(wait, std::max(0.0, events_.front().second - now));
    if (wait > 0 && !woken_) wakeup_.wait_for(lock, std::chrono::duration<double>(wait), [this] { return woken_; });
    woken_ = false;
    if (events_.empty() || events_.front().second > monotonicNow()) return false;
    *out = events_.front().first;
    events_.pop_front();
    return true;
  }
  void pushEvent(const SDL_Event& e) override { pushEventAt(e, 0.0); }
  void pushEventAt(const SDL_Event& e, double dueTime) override {
    std::lock_guard<std::mutex> lock(mutex_);
    events_.emplace_back(e, dueTime);
    woken_ = true;
    wakeup_.notify_all();
  }
  size_t pendingEvents() const override {
    std::lock_guard<std::mutex> lock(mutex_);
    return events_.size();
  }
  const std::string& title() const override { return title_; }
  const sdlinput::CursorChoice& cursor() const override { return cursor_; }
  int presentCount() const override { return presents_; }
  void resizeWindow(gfx::IntSize points) override { window_ = points; }
  void setModifierState(uint16_t mods) override { mods_ = mods; }
  const std::vector<uint8_t>& pixels() const override { return frame_; }   // read on the drawing thread
  int uploadCount() const override { return uploads_; }

 private:
  struct Texture {
    gfx::IntSize size;
    std::vector<uint8_t> rgba;
  };
  gfx::IntSize window_, frameSize_;
  float scale_;
  std::unordered_map<uint32_t, Texture> textures_;
  uint32_t lastTexture_ = 0;
  std::vector<uint8_t> frame_;
  mutable std::mutex mutex_;
  std::condition_variable wakeup_;
  bool woken_ = false;
  std::string title_, clipboard_;
  sdlinput::CursorChoice cursor_;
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
