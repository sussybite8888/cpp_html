// The SMIL document timeline of one SVG root (SMIL Animation §3.6, SVG 2 §"Animation"): pause/unpause, the current
// time exposed by SVGSVGElement.getCurrentTime/setCurrentTime, and the tick driven by the update-the-rendering
// animation step. Owner after wave 0: svg-smil (begin/end lists, interval resolution and attribute animation).
#pragma once

namespace web::svg {

class SMILTimeline {
 public:
  bool paused() const { return paused_; }
  void pause() { paused_ = true; }
  void unpause() { paused_ = false; }
  // Seconds since the root's timeline began.
  double currentTime() const { return currentTime_; }
  // SVGSVGElement.setCurrentTime: seeks (NaN and negative values clamp to 0, as Chrome does).
  void setCurrentTime(double seconds);
  // Advances by `deltaSeconds` of document time; a paused timeline does not move (SVGSVGElement.pauseAnimations).
  void tick(double deltaSeconds);

 private:
  bool paused_ = false;
  double currentTime_ = 0;
};

}  // namespace web::svg
