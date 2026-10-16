// WebHost (apps/html_web glue). Owner after wave 0: browser-interactive.
#include "browser/web/web_host.h"

#include "base/time.h"
#include "browser/frame.h"
#include "browser/rendering.h"
#include "canvas.h"
#include "gfx/canvas_ext.h"
#include "paint/display_list.h"
#include "paint/raster.h"

namespace web::browser {

WebHost::WebHost(int width, int height, float deviceScaleFactor) {
  PageSettings settings;
  settings.viewportWidth = width;
  settings.viewportHeight = height;
  settings.deviceScaleFactor = deviceScaleFactor;
  settings.headless = false;
  settings.virtualTime = false;
  page_ = std::make_unique<Page>(settings, this);
}

WebHost::~WebHost() { page_.reset(); }

void WebHost::loadHTML(const String& html) {
  page_->loadHTML(html, url::URL::parse(std::string_view("about:blank")));
  frameRequested_ = true;
}

void WebHost::tick(double budgetMs, ::Canvas& target) {
  EventLoop& loop = page_->eventLoop();
  double end = monotonicNow() + budgetMs / 1000.0;
  while (monotonicNow() < end && loop.hasReadyTasks()) loop.runOneTask();
  if (!frameRequested_) return;
  frameRequested_ = false;
  page_->renderingScheduler().runFrame();  // update the rendering, painting (interactive mode)
  gfx::ExtCanvas ext(target);
  if (RefPtr<const paint::DisplayList> list = page_->mainFrame().displayList()) {
    paint::RasterOptions options;
    options.deviceScaleFactor = page_->settings().deviceScaleFactor;
    paint::rasterize(*list, ext, options);
  }
}

}  // namespace web::browser
