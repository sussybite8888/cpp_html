#include "browser/scroll/scroll_animation.h"

#include <algorithm>
#include <cmath>

namespace web::browser {

namespace {

double bezierCoordinate(double c1, double c2, double t) {
  const double a = 1 - 3 * c2 + 3 * c1, b = 3 * c2 - 6 * c1, c = 3 * c1;
  return ((a * t + b) * t + c) * t;
}
double bezierDerivative(double c1, double c2, double t) {
  const double a = 1 - 3 * c2 + 3 * c1, b = 3 * c2 - 6 * c1, c = 3 * c1;
  return (3 * a * t + 2 * b) * t + c;
}
// The curve parameter whose x coordinate is `x`: Newton iterations, then bisection (the derivative can vanish).
double solveParameter(double x1, double x2, double x) {
  double t = x;
  for (int i = 0; i < 8; ++i) {
    const double err = bezierCoordinate(x1, x2, t) - x;
    if (std::fabs(err) < 1e-7) return t;
    const double d = bezierDerivative(x1, x2, t);
    if (std::fabs(d) < 1e-6) break;
    t -= err / d;
  }
  double lo = 0, hi = 1;
  t = x;
  for (int i = 0; i < 40; ++i) {
    const double v = bezierCoordinate(x1, x2, t);
    if (std::fabs(v - x) < 1e-7) break;
    (v < x ? lo : hi) = t;
    t = (lo + hi) / 2;
  }
  return t;
}

}  // namespace

BezierCurve scrollCurveFor(DurationBehavior behavior) {
  // Programmatic smooth scrolling: fitted to Chrome 155's scrollY per frame (error under 0.2% of the distance). Keys and wheel
  // notches: CSS ease-in-out (Chrome's EASE_IN_OUT preset).
  if (behavior == DurationBehavior::DeltaBased) return {0.4, 0, 0, 1};
  return {0.42, 0, 0.58, 1};
}

double scrollSegmentDurationMs(double distancePx, DurationBehavior behavior) {
  const double distance = std::isfinite(distancePx) ? std::fabs(distancePx) : 0.0;
  double frames = kConstantDurationFrames;
  switch (behavior) {
    case DurationBehavior::Constant: break;
    case DurationBehavior::DeltaBased: frames = std::min(std::sqrt(distance), kDeltaBasedMaxDurationFrames); break;
    case DurationBehavior::InverseDelta: {
      const double slope = (kInverseDeltaMinFrames - kInverseDeltaMaxFrames) / (kInverseDeltaRampEndPx - kInverseDeltaRampStartPx);
      const double offset = kInverseDeltaMaxFrames - kInverseDeltaRampStartPx * slope;
      frames = std::clamp(offset + distance * slope, kInverseDeltaMinFrames, kInverseDeltaMaxFrames);
      break;
    }
  }
  return frames * kScrollFrameMs;
}

double cubicBezierValue(double x1, double y1, double x2, double y2, double x) {
  if (!(x > 0)) return 0;
  if (x >= 1) return 1;
  return bezierCoordinate(y1, y2, solveParameter(x1, x2, x));
}

double cubicBezierSlope(double x1, double y1, double x2, double y2, double x) {
  x = std::clamp(x, 0.0, 1.0);
  const double t = solveParameter(x1, x2, x);
  const double dx = bezierDerivative(x1, x2, t);
  if (std::fabs(dx) < 1e-9) return 0;
  return bezierDerivative(y1, y2, t) / dx;
}

ScrollOffsetAnimation::ScrollOffsetAnimation(gfx::Point from, gfx::Point to, double startMs, DurationBehavior behavior)
    : from_(from), to_(to), startMs_(startMs), curve_(scrollCurveFor(behavior)), behavior_(behavior) {
  durationMs_ = scrollSegmentDurationMs(std::hypot(to.x - from.x, to.y - from.y), behavior);
}

double ScrollOffsetAnimation::progressAt(double nowMs) const {
  if (durationMs_ <= 0) return 1;
  const double x = (nowMs - startMs_) / durationMs_;
  return cubicBezierValue(curve_.x1, curve_.y1, curve_.x2, curve_.y2, x);
}

gfx::Point ScrollOffsetAnimation::valueAt(double nowMs) const {
  if (finishedAt(nowMs)) return to_;
  const double p = progressAt(nowMs);
  return {static_cast<float>(from_.x + (to_.x - from_.x) * p), static_cast<float>(from_.y + (to_.y - from_.y) * p)};
}

// cc::ScrollOffsetAnimationCurve::UpdateTarget: the speed (px per ms along the old direction) at `nowMs` becomes the
// initial slope of the new segment when the new target lies the same way; the new duration comes from the new distance.
void ScrollOffsetAnimation::retarget(double nowMs, gfx::Point newTarget) {
  const gfx::Point current = valueAt(nowMs);
  double speed = 0;  // px per ms toward the old target
  const double oldLength = std::hypot(to_.x - from_.x, to_.y - from_.y);
  if (!finishedAt(nowMs) && nowMs > startMs_ && durationMs_ > 0 && oldLength > 0) {
    const double x = (nowMs - startMs_) / durationMs_;
    speed = cubicBezierSlope(curve_.x1, curve_.y1, curve_.x2, curve_.y2, x) * oldLength / durationMs_;
  }
  const double dx = newTarget.x - current.x, dy = newTarget.y - current.y;
  const double newLength = std::hypot(dx, dy);
  // Velocity continuity only when the new motion is along the old one.
  double along = 0;
  if (oldLength > 0 && newLength > 0) along = ((to_.x - from_.x) * dx + (to_.y - from_.y) * dy) / (oldLength * newLength);
  from_ = current;
  to_ = newTarget;
  startMs_ = nowMs;
  durationMs_ = scrollSegmentDurationMs(newLength, behavior_);
  curve_ = scrollCurveFor(behavior_);
  if (along > 0.5 && newLength > 0 && speed > 0) {
    // Initial slope of the progress curve = speed * duration / distance; for the Bezier it is y1 / x1.
    curve_.y1 = std::clamp(speed * durationMs_ / newLength * curve_.x1, 0.0, 1.0);
  }
}

}  // namespace web::browser
