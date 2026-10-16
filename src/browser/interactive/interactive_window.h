// InteractiveWindow (docs/design/browser.md §8, ARCHITECTURE.md §13 "Interactive window"): apps/html_view's own SDL2
// presenter (SDL_WINDOW_ALLOW_HIGHDPI, canvas at the renderer output size, DSF = output / window size, full
// key/IME/clipboard/cursor mapping, damage-rect repaint with partial texture uploads, resize without content loss).
// Owner after wave 0: browser-interactive, which adds the SDL implementation (it links SDL2 through cpp_canvas).
// Wave 0: the class drives a Page in interactive mode without a window; run() reports "not implemented".
#pragma once

#include <memory>
#include <string>

#include "browser/page.h"

namespace web::browser {

struct InteractiveOptions : PageSettings {
  std::string title = "cpp_html";
  bool smoke = false;  // html_view --smoke: open, render one frame offscreen and quit
};

class InteractiveWindow final : public PageClient {
 public:
  explicit InteractiveWindow(const InteractiveOptions&);
  ~InteractiveWindow() override;
  bool open(const std::string& urlOrPath, std::string* error);
  int run();  // the event loop; returns the process exit code
  Page& page() { return *page_; }

  // PageClient
  void scheduleFrame() override { frameRequested_ = true; }
  void setCursor(const String& cursor) override { cursor_ = cursor; }
  void titleChanged(const String& title) override { title_ = title; }

 private:
  InteractiveOptions options_;
  std::unique_ptr<Page> page_;
  bool frameRequested_ = false;
  String cursor_, title_;
};

}  // namespace web::browser
