// html_view --bench: frame timings of the interactive window on an offscreen surface (no display). It drives html_view's two
// threads (ThreadedWindow: the compositor here, the engine on its own thread) through the UI loop with SDL events queued on the
// OffscreenPresenter, and reports per scenario the frames, their wall time (p50 / p95 / max) split by phase, and the process
// CPU time (all threads):
//   load    open the page, until the load event, an idle network and no pending frame (time to the first frame too)
//   idle    2 s with nothing happening: an idle page renders no frame and uses next to no CPU
//   hover   20 mouse moves over the links in the viewport
//   scroll  40 wheel steps of 100 CSS px down, then 40 up (trackpad pixel deltas, applied at once); with --bench-paced the
//           steps arrive at 60 Hz in real time, as a trackpad sends them, whether or not the window keeps up
//   jump    the End key: an animated scroll to the bottom of the page
//   warm    12 small wheel steps over tiles the compositor already holds: the engine must paint and rasterize nothing
//   resize  the window shrinks once
// After the scrolls, the jump, the hovers and the resize it checks that the damage-tracked surface equals a full repaint
// (InteractiveWindow::fullRepaintDifference). See docs/design/browser.md §8. Scroll scenarios also report the wheel-to-present
// latency (from the time a wheel event arrives to the present of the first frame that reflects it), the share of 60 Hz vsync
// intervals of a paced scroll that presented a frame, and the share of the viewport shown without content (checkerboard).
// "generated:busy" is the generated page with a script that busy-loops 300 ms every 500 ms (scrolling while the page is busy).
#pragma once

#include <string>

namespace web::browser {

class ThreadedWindow;

struct BenchOptions {
  std::string url;         // a URL or path; "generated:long" writes a long text page with links and loads that
  std::string jsonPath;    // also write the results as JSON here
  std::string scenarios = "load,idle,hover,scroll,jump,warm,resize";  // a comma-separated subset (load always runs)
  int repeat = 1;          // run the hover, scroll and jump scenarios this many times (profiling)
  bool expectIdle = false; // fail when the idle scenario renders a frame
  bool verbose = false;    // print every frame
  bool paced = false;      // scroll steps arrive at 60 Hz in real time
  bool warmup = false;     // one scroll pass, not recorded, before the measured ones (tiles warm)
};

// Returns the process exit code: 0 when the page loaded and every repaint check passed, 1 otherwise.
int runBench(ThreadedWindow& window, const BenchOptions& options);

}  // namespace web::browser
