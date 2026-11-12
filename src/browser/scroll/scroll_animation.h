// Smooth-scroll animation curves (CSSOM View §12.2 asks for "a user-agent defined smooth scroll"; this is Chrome's:
// cc::ScrollOffsetAnimationCurve). A segment is a cubic Bezier from the offset the scroller had when the animation began to
// its target; the curve and the duration depend on what asked for the scroll (see DurationBehavior). The numbers were
// measured in Chrome 155 (tests/probes/browser-scrolling/smooth.js and input.js): a programmatic smooth scroll follows
// cubic-bezier(0.4, 0, 0, 1) for sqrt(distance) frames of 1/60 s, at most 90; keys follow ease-in-out for 9 frames whatever
// the distance. A scroll sent to a scroller that is already animating retargets the segment and keeps the velocity
// (UpdateTarget). Times are milliseconds of loop time; the animation is a pure function of them, so it is deterministic on
// virtual time.
#pragma once

#include "gfx/geometry.h"

namespace web::browser {

// cc::ScrollOffsetAnimationCurve::DurationBehavior. Programmatic scrolls (scrollTo, scrollIntoView, fragment navigation) are
// DeltaBased; keyboard scrolls are Constant; animated wheel notches are InverseDelta (short distances take longer).
enum class DurationBehavior : uint8_t { Constant, DeltaBased, InverseDelta };

// cc/animation/scroll_offset_animation_curve.cc: durations are counted in 60 Hz frames.
inline constexpr double kScrollFrameMs = 1000.0 / 60.0;
inline constexpr double kConstantDurationFrames = 9.0;
inline constexpr double kDeltaBasedMaxDurationFrames = 90.0;  // 1.5 s, measured: 10000px and 30000px both take 1.5 s
inline constexpr double kInverseDeltaRampStartPx = 120.0;
inline constexpr double kInverseDeltaRampEndPx = 480.0;
inline constexpr double kInverseDeltaMinFrames = 6.0;
inline constexpr double kInverseDeltaMaxFrames = 12.0;

// Duration in ms of a segment that covers `distancePx` (the length of the offset delta).
double scrollSegmentDurationMs(double distancePx, DurationBehavior);

// The control points of the timing function a behaviour uses.
struct BezierCurve {
  double x1, y1, x2, y2;
};
BezierCurve scrollCurveFor(DurationBehavior);

// y(x) of the CSS cubic-bezier(x1, y1, x2, y2) timing function, solved with Newton's method and bisection as
// cc::CubicBezier does. `x` outside [0, 1] is clamped.
double cubicBezierValue(double x1, double y1, double x2, double y2, double x);
// dy/dx of the same curve at `x` (for the velocity of a retargeted segment).
double cubicBezierSlope(double x1, double y1, double x2, double y2, double x);

class ScrollOffsetAnimation {
 public:
  // Starts at `from` (the offset at `nowMs`), ends at `to`. The segment's clock starts at `startMs`.
  ScrollOffsetAnimation(gfx::Point from, gfx::Point to, double startMs, DurationBehavior);

  gfx::Point target() const { return to_; }
  gfx::Point start() const { return from_; }
  double durationMs() const { return durationMs_; }
  double startMs() const { return startMs_; }
  DurationBehavior behavior() const { return behavior_; }
  // The offset at `nowMs`; the target once the segment has finished (and before it started, the start).
  gfx::Point valueAt(double nowMs) const;
  bool finishedAt(double nowMs) const { return nowMs >= startMs_ + durationMs_; }
  // Moves the segment's clock start (the first frame after the animation was requested is its time zero).
  void restartClock(double nowMs) { startMs_ = nowMs; }
  // cc UpdateTarget: a new segment from the current value to `newTarget`; when the new direction continues the old
  // velocity the curve starts at that speed instead of from rest.
  void retarget(double nowMs, gfx::Point newTarget);

 private:
  double progressAt(double nowMs) const;
  gfx::Point from_, to_;
  double startMs_ = 0, durationMs_ = 0;
  BezierCurve curve_;  // y1 is 0 from rest and larger when the segment continues earlier motion
  DurationBehavior behavior_;
};

}  // namespace web::browser
