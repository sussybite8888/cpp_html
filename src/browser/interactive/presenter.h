// Presenter: the part of the interactive window that touches the operating system (docs/design/browser.md §8). The SDL2
// implementation owns the window, the renderer and the textures the compositor draws with (docs/design/compositor.md: tiles,
// patches, the page and the strip, copied with SDL_RenderCopy at the display's scale); the offscreen one keeps the same
// contract in memory, so `html_view --smoke`, --bench and the unit tests run the whole window logic without a display. In
// html_view the presenter belongs to the UI thread (SDL's window and renderer stay on the process main thread on macOS).
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "browser/interactive/sdl_input.h"
#include "gfx/color.h"
#include "gfx/geometry.h"

namespace web::browser {

class Presenter {
 public:
  virtual ~Presenter() = default;
  virtual gfx::IntSize windowSize() const = 0;  // points
  virtual gfx::IntSize outputSize() const = 0;  // device pixels (the drawable of a HiDPI window)
  // Textures (device px, straight-alpha RGBA): created undefined, filled by updates, drawn by frames.
  virtual uint32_t createTexture(gfx::IntSize) = 0;
  virtual void destroyTexture(uint32_t) = 0;
  virtual void updateTexture(uint32_t, const gfx::IntRect& pixels, const uint8_t* rgba, int pitch) = 0;
  // A frame: the window is cleared, textures are copied 1:1 (source rect of the texture to `at`, window device px) clipped to
  // `clip`, alpha-blended or replacing, rectangles filled; present() shows it.
  virtual void beginFrame() = 0;
  // The window keeps the last frame's pixels, so a frame may redraw only what changed (cc's partial swap); SDL's back buffer
  // is undefined after a present, so every frame is drawn whole there.
  virtual bool keepsFrame() const { return false; }
  virtual void drawTexture(uint32_t, const gfx::IntRect& source, gfx::IntPoint at, const gfx::IntRect& clip, bool blend) = 0;
  virtual void fillRect(const gfx::IntRect&, gfx::Color) = 0;
  virtual void present() = 0;
  // Wakes waitEvent from another thread (the engine committed a frame).
  virtual void wake() = 0;
  virtual void setTitle(const std::string&) = 0;
  virtual void setCursor(const sdlinput::CursorChoice&) = 0;
  virtual std::string clipboardText() = 0;
  virtual void setClipboardText(const std::string&) = 0;
  virtual void setTextInputRect(const gfx::IntRect& points) = 0;  // where the IME shows its candidates
  virtual void captureMouse(bool) = 0;                            // events keep coming while a button is held outside
  virtual uint16_t modifierState() = 0;                           // SDL_Keymod now
  // The next input event, waiting up to `timeoutSeconds`; false when none came.
  virtual bool waitEvent(SDL_Event* out, double timeoutSeconds) = 0;
  // Called while the user drags the window edge (the OS runs its own loop then): relayout and present from inside it.
  std::function<void()> onLiveResize;
};

struct SdlPresenterOptions {
  std::string title = "cpp_html";
  int width = 1280, height = 800;  // points
  bool dummyDriver = false;        // SDL_VIDEODRIVER=dummy with the software renderer (tests of the real path without a display)
};
// Opens the window; null with `error` set when SDL, the window or the renderer cannot be created.
std::unique_ptr<Presenter> createSdlPresenter(const SdlPresenterOptions&, std::string* error);
// Keeps everything in memory: a window of `size` points at `scale`, an in-process clipboard.
class OffscreenPresenter;
std::unique_ptr<OffscreenPresenter> createOffscreenPresenter(gfx::IntSize size, float scale);

// Test access to the offscreen presenter.
class OffscreenPresenter : public Presenter {
 public:
  virtual const std::string& title() const = 0;
  virtual const sdlinput::CursorChoice& cursor() const = 0;
  virtual int presentCount() const = 0;
  virtual void resizeWindow(gfx::IntSize points) = 0;
  virtual void setModifierState(uint16_t mods) = 0;
  virtual const std::vector<uint8_t>& pixels() const = 0;  // the last presented frame, RGBA, output size
  virtual int uploadCount() const = 0;                       // texture updates
  // Queues an event for waitEvent, which otherwise sleeps out its timeout as SDL_WaitEventTimeout does (html_view --bench).
  virtual void pushEvent(const SDL_Event&) = 0;
  // Queues an event that arrives at `dueTime` (monotonicNow seconds), as real input arrives while the loop is busy: waitEvent
  // returns it no earlier, in order of arrival (html_view --bench's paced scrolling).
  virtual void pushEventAt(const SDL_Event&, double dueTime) = 0;
  virtual size_t pendingEvents() const = 0;
};

}  // namespace web::browser
