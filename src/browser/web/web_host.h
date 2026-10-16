// WebHost: the engine glue of apps/html_web (docs/design/browser.md §8): one Page in interactive mode (real time),
// driven by the browser's requestAnimationFrame through emscripten_set_main_loop, painting into the host page's
// <canvas id=canvas> through cpp_canvas's browser backend. No libcurl: only data:, blob:, about: and HTML passed
// through cpp_html_load_html. Fonts are preloaded under /fonts. Owner after wave 0: browser-interactive.
// Wave 0: loadHTML and tick() (run ready tasks, render a frame when needed, rasterize into the target canvas) are
// real and platform-neutral; DOM input forwarding is browser-interactive's.
#pragma once

#include <memory>

#include "browser/page.h"

class Canvas;  // cpp_canvas

namespace web::browser {

class WebHost final : public PageClient {
 public:
  WebHost(int width, int height, float deviceScaleFactor);
  ~WebHost() override;
  void loadHTML(const String& html);
  // One animation frame of the host: runs ready tasks for at most `budgetMs`, then paints into `target` when a
  // frame was requested or the viewport changed.
  void tick(double budgetMs, ::Canvas& target);
  Page& page() { return *page_; }
  void scheduleFrame() override { frameRequested_ = true; }

 private:
  std::unique_ptr<Page> page_;
  bool frameRequested_ = true;
};

}  // namespace web::browser
