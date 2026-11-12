// html_view --smoke: a scripted check of the whole window, run on an offscreen presenter (no display needed). It loads
// pages, follows a link by a synthesized click, goes back and forward, types into a field, uses the address strip, scrolls,
// opens a new window, resizes and loads a missing file, checking after each step that the damage-tracked surface equals a
// full repaint. See docs/design/browser.md §8.
#pragma once

#include <string>

namespace web::browser {

class InteractiveWindow;

struct SmokeOptions {
  std::string url;      // non-empty: only render this page (one frame, offscreen) and check it is not blank
  std::string pngPath;  // write the composite (strip and page) of the last frame here
  bool verbose = false;
};

// Returns the process exit code: 0 when every check passed (skipped ones do not count), 1 otherwise.
int runSmoke(InteractiveWindow& window, const SmokeOptions& options);

}  // namespace web::browser
