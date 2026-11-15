// Presenter: the part of the interactive window that touches the operating system (docs/design/browser.md §8). The SDL2
// implementation owns the window, the renderer and the streaming texture; the offscreen one keeps the same contract in
// memory, so `html_view --smoke` and the unit tests run the whole window logic without a display.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "browser/interactive/sdl_input.h"
#include "gfx/geometry.h"

namespace web::browser {

class Presenter {
 public:
  virtual ~Presenter() = default;
  virtual gfx::IntSize windowSize() const = 0;  // points
  virtual gfx::IntSize outputSize() const = 0;  // device pixels (the drawable of a HiDPI window)
  // The surface the uploads fill was recreated at this size (every pixel is undefined until uploaded).
  virtual void resizeSurface(gfx::IntSize pixels) = 0;
  // Straight-alpha RGBA rows of `pixels` (device px, window space).
  virtual void upload(const gfx::IntRect& pixels, const uint8_t* rgba, int pitch) = 0;
  virtual void present() = 0;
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
  virtual const std::vector<uint8_t>& pixels() const = 0;  // the surface, RGBA
  virtual gfx::IntRect lastUpload() const = 0;
  virtual int uploadCount() const = 0;
  // Queues an event for waitEvent, which otherwise sleeps out its timeout as SDL_WaitEventTimeout does (html_view --bench).
  virtual void pushEvent(const SDL_Event&) = 0;
  // Queues an event that arrives at `dueTime` (monotonicNow seconds), as real input arrives while the loop is busy: waitEvent
  // returns it no earlier, in order of arrival (html_view --bench's paced scrolling).
  virtual void pushEventAt(const SDL_Event&, double dueTime) = 0;
  virtual size_t pendingEvents() const = 0;
};

}  // namespace web::browser
