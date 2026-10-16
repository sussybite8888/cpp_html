// InteractiveWindow. Wave-0 stub (w0-webapi-browser); owner: browser-interactive.
#include "browser/interactive/interactive_window.h"

#include <cstdio>

#include "browser/headless.h"

namespace web::browser {

InteractiveWindow::InteractiveWindow(const InteractiveOptions& options) : options_(options) {
  options_.headless = false;
  options_.virtualTime = false;
  page_ = std::make_unique<Page>(options_, this);
}

InteractiveWindow::~InteractiveWindow() { page_.reset(); }

bool InteractiveWindow::open(const std::string& urlOrPath, std::string* error) {
  std::optional<url::URL> u = HeadlessRenderer::resolveURLOrPath(urlOrPath);
  if (!u) {
    if (error) *error = "invalid URL or path: " + urlOrPath;
    return false;
  }
  page_->load(*u);
  return true;
}

int InteractiveWindow::run() {
  std::fprintf(stderr, "html_view: the interactive window is not implemented yet (browser-interactive)\n");
  return 2;
}

}  // namespace web::browser
