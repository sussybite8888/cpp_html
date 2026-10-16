#include "svg/animation/smil_timeline.h"

#include <cmath>

namespace web::svg {

void SMILTimeline::setCurrentTime(double seconds) { currentTime_ = std::isfinite(seconds) && seconds > 0 ? seconds : 0; }

void SMILTimeline::tick(double deltaSeconds) {
  if (!paused_ && std::isfinite(deltaSeconds) && deltaSeconds > 0) currentTime_ += deltaSeconds;
}

}  // namespace web::svg
