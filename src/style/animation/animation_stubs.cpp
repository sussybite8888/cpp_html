// Wave-0 bodies for animation/ (docs/design/style.md §10): no CSS animations or transitions are created and nothing
// is sampled; Web Animations objects keep their timing state. Owned by style-animations, which replaces this file.
#include "style/animation/animation_engine.h"

namespace web::style {

// Web Animations 1 §4.8.2-§4.8.3: active duration, end time and the phase of the local time.
ComputedTiming KeyframeEffect::computedTiming() const {
  ComputedTiming t;
  t.activeDuration = timing_.duration.value_or(0) * timing_.iterations;
  t.endTime = std::max(0.0, timing_.delay + t.activeDuration + timing_.endDelay);
  t.localTime = localTime;
  if (localTime) {
    t.phase = *localTime < timing_.delay ? ComputedTiming::Phase::Before
              : *localTime < timing_.delay + t.activeDuration ? ComputedTiming::Phase::Active
                                                              : ComputedTiming::Phase::After;
  }
  return t;
}

// Web Animations 1 §4.4.4 "play an animation", started immediately (no pending play task in wave 0).
void Animation::play(ExceptionState&) {
  paused_ = false;
  if (startTime_) return;
  std::optional<double> now = timeline_ ? timeline_->currentTime() : std::nullopt;
  startTime_ = now.value_or(0) - holdTime_.value_or(0) / (playbackRate_ ? playbackRate_ : 1);
  holdTime_.reset();
}

void Animation::pause(ExceptionState&) {
  holdTime_ = currentTime().value_or(0);
  startTime_.reset();
  paused_ = true;
}

void Animation::cancel() {
  startTime_.reset();
  holdTime_.reset();
  paused_ = false;
}

std::optional<double> Animation::currentTime() const {
  if (holdTime_ || !startTime_ || !timeline_ || !timeline_->currentTime()) return holdTime_;
  return (*timeline_->currentTime() - *startTime_) * playbackRate_;
}

void Animation::setCurrentTime(std::optional<double> t, ExceptionState& es) {
  if (!t) return es.throwTypeError(String("currentTime cannot be set to null."));
  if (paused_ || !startTime_ || !timeline_ || !timeline_->currentTime()) holdTime_ = t;
  else startTime_ = *timeline_->currentTime() - *t / playbackRate_;
}

String Animation::playState() const {
  if (!holdTime_ && !startTime_) return String("idle");
  return String(paused_ ? "paused" : "running");
}

RefPtr<Promise> Animation::ready() {
  if (!ready_) ready_ = Promise::resolved({});
  return ready_;
}

RefPtr<Promise> Animation::finished() {
  if (!finished_) finished_ = Promise::create();
  return finished_;
}

DocumentTimeline& AnimationEngine::documentTimeline() {
  if (!timeline_) timeline_ = makeRef<DocumentTimeline>();
  return *timeline_;
}

void AnimationEngine::updateAnimations(double timeMs) { documentTimeline().setCurrentTime(timeMs * timeScale_); }
void AnimationEngine::updateCSSAnimations(dom::Element&, dom::Element::PseudoId, const ComputedStyle*,
                                          const ComputedStyle&) {}
void AnimationEngine::updateCSSTransitions(dom::Element&, dom::Element::PseudoId, const ComputedStyle&,
                                           const ComputedStyle&) {}
const ActiveInterpolations* AnimationEngine::interpolationsFor(dom::Element&, dom::Element::PseudoId,
                                                               CascadeOrigin) const {
  return nullptr;
}
bool AnimationEngine::hasRunningAnimations() const { return false; }
std::optional<double> AnimationEngine::nextServiceTime() const { return std::nullopt; }
bool AnimationEngine::snapshotScrollTimelines() { return false; }
std::vector<RefPtr<Animation>> AnimationEngine::getAnimations(dom::Document&) { return animations_; }
std::vector<RefPtr<Animation>> AnimationEngine::getAnimations(dom::Element&, bool) { return {}; }

// Every property animates discretely until style-animations adds the per-type interpolation.
std::optional<RefPtr<const css::CSSValue>> interpolate(css::PropertyId, const css::CSSValue&, const css::CSSValue&,
                                                       double, StyleResolverState&) {
  return std::nullopt;
}

}  // namespace web::style
