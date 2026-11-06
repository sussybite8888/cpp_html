// RenderingScheduler (docs/design/browser.md §5): owns rendering opportunities. Headless mode posts a frame task
// every 16.667 ms of (virtual) loop time while rendering is needed (pending rAF callbacks, dirty lifecycle, running
// animations); interactive mode asks the PageClient for a vsync callback, which calls runFrame().
// Page::updateRendering performs ARCHITECTURE.md §8.4. Owner after wave 0: browser-core.
#pragma once

#include <cstdint>

#include "base/event_loop.h"

namespace web::browser {

class Page;

class RenderingScheduler {
 public:
  static constexpr double kFrameIntervalSeconds = 1.0 / 60.0;  // 16.667 ms (ARCHITECTURE.md §15 "rAF at 60 Hz")

  explicit RenderingScheduler(Page& page);
  ~RenderingScheduler();
  RenderingScheduler(const RenderingScheduler&) = delete;
  RenderingScheduler& operator=(const RenderingScheduler&) = delete;

  // A rendering opportunity is wanted: the next frame boundary after the last frame.
  void scheduleFrame();
  // Runs "update the rendering" now, at the current loop time, and reschedules while rendering is still needed.
  void runFrame();
  bool isFrameScheduled() const { return scheduled_; }
  double lastFrameTimeSeconds() const { return lastFrame_; }
  uint64_t frameCount() const { return frames_; }
  // Drops the scheduled frame (teardown).
  void cancel();
  // The first cadence tick strictly after the current loop time.
  double nextFrameBoundary() const;

 private:
  Page& page_;
  TaskGroup group_;
  TimerId timer_ = 0;
  bool scheduled_ = false, inFrame_ = false;
  double epoch_ = 0;
  double lastFrame_ = -1e9;
  uint64_t frames_ = 0;
};

}  // namespace web::browser
