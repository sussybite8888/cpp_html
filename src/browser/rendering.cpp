// Rendering opportunities (HTML §8.1.7.3 "rendering opportunity"). Owner after wave 0: browser-core.
#include "browser/rendering.h"

#include <algorithm>
#include <cmath>

#include "browser/page.h"

namespace web::browser {

// Frames fall on a fixed 60 Hz cadence counted from the page's creation (the display's vsync in headless mode), so a
// rendering opportunity is always in the future when it is asked for: a setTimeout(0) posted in the same task runs before
// the first rAF, as in Chrome.
RenderingScheduler::RenderingScheduler(Page& page) : page_(page), epoch_(page.eventLoop().now()), lastFrame_(epoch_) {}
RenderingScheduler::~RenderingScheduler() { cancel(); }

double RenderingScheduler::nextFrameBoundary() const {
  double now = page_.eventLoop().now();
  double ticks = std::floor((now - epoch_) / kFrameIntervalSeconds + 1e-6);  // a timer landed on a tick is on it
  return epoch_ + (ticks + 1) * kFrameIntervalSeconds;
}

void RenderingScheduler::scheduleFrame() {
  if (scheduled_ || page_.isTornDown()) return;
  scheduled_ = true;
  if (!page_.settings().headless && page_.client()) {
    page_.client()->scheduleFrame();  // the client calls runFrame() at vsync
    return;
  }
  EventLoop& loop = page_.eventLoop();
  double delay = std::max(0.0, nextFrameBoundary() - loop.now());
  timer_ = loop.postDelayedTask(
      TaskSource::Rendering, delay,
      [this] {
        timer_ = 0;
        runFrame();
      },
      &group_);
}

void RenderingScheduler::runFrame() {
  if (inFrame_ || page_.isTornDown()) return;
  if (timer_) {
    page_.eventLoop().cancelTimer(timer_);
    timer_ = 0;
  }
  scheduled_ = false;
  inFrame_ = true;
  lastFrame_ = page_.eventLoop().now();
  ++frames_;
  page_.updateRendering(lastFrame_ * 1000.0);
  inFrame_ = false;
  if (page_.isRenderingNeeded()) scheduleFrame();
}

void RenderingScheduler::cancel() {
  group_.cancelAll();
  timer_ = 0;
  scheduled_ = false;
}

}  // namespace web::browser
