// Rendering opportunities (HTML §8.1.7.3 "rendering opportunity"). Owner after wave 0: browser-core.
#include "browser/rendering.h"

#include <algorithm>

#include "browser/page.h"

namespace web::browser {

// Frames fall on a fixed 60 Hz cadence starting when the page is created, so the first rendering opportunity is
// one interval away (a setTimeout(0) posted while loading runs before the first rAF, as in Chrome).
RenderingScheduler::RenderingScheduler(Page& page) : page_(page), lastFrame_(page.eventLoop().now()) {}
RenderingScheduler::~RenderingScheduler() { cancel(); }

void RenderingScheduler::scheduleFrame() {
  if (scheduled_ || page_.isTornDown()) return;
  scheduled_ = true;
  if (!page_.settings().headless && page_.client()) {
    page_.client()->scheduleFrame();  // the client calls runFrame() at vsync
    return;
  }
  EventLoop& loop = page_.eventLoop();
  double delay = std::max(0.0, lastFrame_ + kFrameIntervalSeconds - loop.now());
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
