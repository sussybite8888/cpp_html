// Animation (Web Animations 1 §4.4 and Web Animations 2 §4.4 for progress-based timelines): playback control,
// pending play and pause tasks, the ready and finished promises, the finished state, events, replacement state and
// commitStyles.
#include "style/animation/animation.h"

#include <cmath>
#include <limits>

#include "base/event_loop.h"
#include "css/om/css_style_declaration.h"
#include "dom/document.h"
#include "dom/node_traversal.h"
#include "dom/promise_hooks.h"
#include "style/animation/animation_engine.h"
#include "style/animation/element_animations.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"

namespace web::style {

namespace {
constexpr double kInf = std::numeric_limits<double>::infinity();
}

AnimationPlaybackEvent::AnimationPlaybackEvent(const AtomicString& type, const Init& init)
    : dom::Event(type, init), currentTime_(init.currentTime), timelineTime_(init.timelineTime) {}

RefPtr<AnimationPlaybackEvent> AnimationPlaybackEvent::create(const String& type, const Init& init) {
  RefPtr<AnimationPlaybackEvent> e = makeRef<AnimationPlaybackEvent>(AtomicString(type), init);
  e->setTrusted(false);
  return e;
}

Animation::Animation(RefPtr<KeyframeEffect> effect, RefPtr<AnimationTimeline> timeline) : timeline_(std::move(timeline)) {
  if (timeline_ && timeline_->engine()) document_ = &timeline_->engine()->document();
  else if (effect && effect->target()) document_ = &effect->target()->document();
  if (AnimationEngine* e = engine()) sequence_ = e->nextSequence();
  if (effect) {
    if (Animation* previous = effect->animation()) {
      ExceptionState ignored;
      previous->setEffect(nullptr);
    }
    effect_ = RefPtr<AnimationEffect>(effect.get());
    effect->setAnimation(this);
  }
}

Animation::~Animation() {
  destroying_ = true;   // no RefPtr to this from here on (the engine must not start servicing it again)
  if (AnimationEffect* e = effect_.get(); e && e->animation() == this) e->setAnimation(nullptr);
  if (AnimationEngine* e = engine()) e->animationDestroyed(*this);
}

// The ready / finished promises resolve with the animation itself. The value names it without a counted reference:
// a counted one would make animation -> promise -> animation a cycle nothing breaks. The promise is only reachable
// through this animation until script asks for it, and the JS bridge converts the value as soon as both exist.
WrappableRef Animation::selfValue() {
  WrappableRef r;
  r.object = this;
  return r;
}

void Animation::removedLastRef() {
  if (!scriptHooks().inGC()) {
    delete this;
    return;
  }
  EventLoop* loop = EventLoop::current();
  if (!loop) return;   // no loop: kept (only reached at process exit)
  ref();
  loop->postTask(TaskSource::DOMManipulation, [this] { deref(); });
}

RefPtr<Animation> Animation::create(dom::Document& document, AnimationEffect* effect, AnimationTimeline* timeline) {
  RefPtr<KeyframeEffect> kf = effect && effect->isKeyframeEffect() ? RefPtr<KeyframeEffect>(static_cast<KeyframeEffect*>(effect)) : nullptr;
  RefPtr<Animation> a = makeRef<Animation>(kf, RefPtr<AnimationTimeline>(timeline));
  if (!a->document_) a->document_ = &document;
  if (!a->sequence_) {
    if (AnimationEngine* e = AnimationEngine::from(document)) a->sequence_ = e->nextSequence();
  }
  return a;
}

KeyframeEffect* Animation::keyframeEffect() const {
  AnimationEffect* e = effect_.get();
  return e && e->isKeyframeEffect() ? static_cast<KeyframeEffect*>(e) : nullptr;
}

dom::Element* Animation::effectTarget() const {
  KeyframeEffect* k = keyframeEffect();
  return k ? k->target() : nullptr;
}

AnimationEngine* Animation::engine() const {
  if (timeline_ && timeline_->engine()) return timeline_->engine();
  return document_ ? AnimationEngine::from(*document_) : nullptr;
}

std::optional<double> Animation::timelineTime() const {
  return timeline_ ? timeline_->currentTime() : std::nullopt;
}

double Animation::effectEndTime() const {
  AnimationEffect* e = effect_.get();
  return e ? calculateTiming(e->normalizedTiming(), std::nullopt, false).endTime : 0;
}

void Animation::markTargetDirty() {
  if (dom::Element* t = effectTarget()) {
    if (AnimationEngine* e = engine()) e->requestRestyle(*t);
    else t->setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  }
  if (destroying_) return;
  if (AnimationEngine* e = engine()) e->animationStateChanged(*this);
}

// §4.4.4 "the current time".
std::optional<double> Animation::currentTime() const {
  if (holdTime_) return holdTime_;
  std::optional<double> t = timelineTime();
  if (!t || !startTime_) return std::nullopt;
  return (*t - *startTime_) * playbackRate_;
}

std::optional<double> Animation::unconstrainedCurrentTime() const {
  std::optional<double> t = timelineTime();
  if (!t || !startTime_) return holdTime_;
  return (*t - *startTime_) * playbackRate_;
}

// §4.4.5 "silently set the current time".
void Animation::silentlySetCurrentTime(std::optional<double> seek, ExceptionState& es) {
  if (!seek) {
    if (currentTime()) es.throwTypeError(String("Failed to set the 'currentTime' property on 'Animation': currentTime may not be changed from resolved to unresolved"));
    return;
  }
  std::optional<double> tt = timelineTime();
  if (holdTime_ || !startTime_ || !tt || playbackRate_ == 0) holdTime_ = seek;
  else startTime_ = *tt - *seek / playbackRate_;
  if (!tt) startTime_.reset();
  previousCurrentTime_.reset();
}

// §4.4.5 "set the current time".
void Animation::setCurrentTime(std::optional<double> seek, ExceptionState& es) {
  silentlySetCurrentTime(seek, es);
  if (es.hadException()) return;
  if (pendingTask_ == PendingTask::Pause) {
    holdTime_ = seek;
    applyPendingPlaybackRate();
    startTime_.reset();
    pendingTask_ = PendingTask::None;
    if (ready_) ready_->resolve(selfValue());
  }
  updateFinishedState(true, false);
  markTargetDirty();
}

// §4.4.6 "set the start time".
void Animation::setStartTime(std::optional<double> newStart, ExceptionState&) {
  std::optional<double> tt = timelineTime();
  if (!tt && newStart) holdTime_.reset();
  std::optional<double> previous = currentTime();
  applyPendingPlaybackRate();
  startTime_ = newStart;
  if (newStart) {
    if (playbackRate_ != 0) holdTime_.reset();
  } else {
    holdTime_ = previous;
  }
  if (pendingTask_ != PendingTask::None) {
    pendingTask_ = PendingTask::None;
    if (ready_) ready_->resolve(selfValue());
  }
  updateFinishedState(true, false);
  markTargetDirty();
}

void Animation::applyPendingPlaybackRate() {
  if (pendingPlaybackRate_) playbackRate_ = *pendingPlaybackRate_;
  pendingPlaybackRate_.reset();
}

// §4.4.16 play states.
Animation::PlayState Animation::playState() const {
  std::optional<double> ct = currentTime();
  if (!ct && !startTime_ && pendingTask_ == PendingTask::None) return PlayState::Idle;
  if (pendingTask_ == PendingTask::Pause || (!startTime_ && pendingTask_ != PendingTask::Play)) return PlayState::Paused;
  const double rate = effectivePlaybackRate();
  if (ct && ((rate > 0 && *ct >= effectEndTime()) || (rate < 0 && *ct <= 0))) return PlayState::Finished;
  return PlayState::Running;
}

RefPtr<Promise> Animation::ready() {
  if (!ready_) ready_ = Promise::resolved(selfValue());
  return ready_;
}

RefPtr<Promise> Animation::finished() {
  if (!finished_) {
    finished_ = Promise::create();
    if (playState() == PlayState::Finished) {
      finished_->resolve(selfValue());
      finishedPromiseResolved_ = true;
    }
  }
  return finished_;
}

void Animation::schedulePendingTask(PendingTask t) {
  pendingTask_ = t;
  if (AnimationEngine* e = engine()) {
    e->animationStateChanged(*this);
    e->scheduleFrame();
  }
}

// §4.4.8 "play an animation".
void Animation::playInternal(bool autoRewind, ExceptionState& es) {
  const bool abortedPause = pendingTask_ == PendingTask::Pause;
  bool hasPendingReadyPromise = false;
  std::optional<double> seek;
  const double rate = effectivePlaybackRate();
  const std::optional<double> ct = currentTime();
  const double end = effectEndTime();
  const bool progressBased = timeline_ && timeline_->isProgressBased();
  if (autoRewind) {
    if (rate >= 0 && (!ct || *ct < 0 || *ct >= end)) {
      seek = 0;
    } else if (rate < 0 && (!ct || *ct <= 0 || *ct > end)) {
      if (end == kInf) {
        es.throwDOMException(DOMExceptionCode::InvalidStateError,
                             String("Cannot play reversed Animation with infinite target effect end."));
        return;
      }
      seek = end;
    }
  }
  if (!seek && !startTime_ && !holdTime_) seek = 0;
  if (seek) {
    // Web Animations 2: a progress-based timeline aligns the start time instead of holding (auto-aligned start).
    if (progressBased) {
      startTime_.reset();
      holdTime_ = seek;
    } else {
      holdTime_ = seek;
    }
  }
  if (holdTime_) startTime_.reset();
  if (pendingTask_ != PendingTask::None) {
    pendingTask_ = PendingTask::None;
    hasPendingReadyPromise = true;
  }
  if (!holdTime_ && !seek && !abortedPause && !pendingPlaybackRate_) return;
  if (!hasPendingReadyPromise || !ready_) {
    if (ready_ && ready_->isPending()) {
      // the existing pending promise stays
    } else {
      ready_ = Promise::create();
    }
  }
  schedulePendingTask(PendingTask::Play);
  updateFinishedState(false, false);
  markTargetDirty();
}

void Animation::play(ExceptionState& es) { playInternal(true, es); }

// §4.4.10 "pause an animation".
void Animation::pauseInternal(ExceptionState& es) {
  if (pendingTask_ == PendingTask::Pause) return;
  if (playState() == PlayState::Paused) return;
  std::optional<double> seek;
  if (!currentTime()) {
    if (playbackRate_ >= 0) {
      seek = 0;
    } else {
      if (effectEndTime() == kInf) {
        es.throwDOMException(DOMExceptionCode::InvalidStateError,
                             String("Cannot pause, Animation has infinite target effect end."));
        return;
      }
      seek = effectEndTime();
    }
  }
  if (seek) holdTime_ = seek;
  bool hasPendingReadyPromise = false;
  if (pendingTask_ == PendingTask::Play) {
    pendingTask_ = PendingTask::None;
    hasPendingReadyPromise = true;
  }
  if (!hasPendingReadyPromise && (!ready_ || !ready_->isPending())) ready_ = Promise::create();
  schedulePendingTask(PendingTask::Pause);
  updateFinishedState(false, false);
  markTargetDirty();
}

void Animation::pause(ExceptionState& es) { pauseInternal(es); }

// The pending play / pause task runs once the animation is ready (§4.4.8 step 11, §4.4.10 step 10): the next rendering
// update, with the timeline time as the ready time.
void Animation::commitPendingTask() {
  if (pendingTask_ == PendingTask::None) return;
  std::optional<double> readyTime = timelineTime();
  if (!readyTime) return;   // not ready until the timeline is active
  RefPtr<Animation> keep(this);
  if (pendingTask_ == PendingTask::Play && timeline_ && timeline_->isProgressBased() && holdTime_) {
    // Web Animations 2 §4.4.? auto-aligned start time: the start of the attachment range (its end when reversed).
    applyPendingPlaybackRate();
    const TimelineRange r = resolvedRange();
    const double hold = *holdTime_;
    startTime_ = playbackRate_ >= 0 ? r.start - (playbackRate_ ? hold / playbackRate_ : 0) : r.end;
    if (playbackRate_ != 0) holdTime_.reset();
  } else if (pendingTask_ == PendingTask::Play) {
    if (holdTime_) {
      applyPendingPlaybackRate();
      startTime_ = playbackRate_ == 0 ? *readyTime : *readyTime - *holdTime_ / playbackRate_;
      if (playbackRate_ != 0) holdTime_.reset();
    } else if (startTime_ && pendingPlaybackRate_) {
      const double match = (*readyTime - *startTime_) * playbackRate_;
      applyPendingPlaybackRate();
      if (playbackRate_ == 0) {
        holdTime_ = match;
        startTime_ = *readyTime;
      } else {
        startTime_ = *readyTime - match / playbackRate_;
      }
    }
  } else {
    if (startTime_ && !holdTime_) holdTime_ = (*readyTime - *startTime_) * playbackRate_;
    applyPendingPlaybackRate();
    startTime_.reset();
  }
  pendingTask_ = PendingTask::None;
  if (ready_) ready_->resolve(selfValue());
  updateFinishedState(false, false);
  timingUpdated();
}

// §4.4.13 "finish an animation".
void Animation::finish(ExceptionState& es) {
  const double rate = effectivePlaybackRate();
  const double end = effectEndTime();
  if (rate == 0 || (rate > 0 && end == kInf)) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         rate == 0 ? String("Cannot finish Animation with a playbackRate of 0.")
                                   : String("Cannot finish Animation with an infinite target effect end."));
    return;
  }
  applyPendingPlaybackRate();
  const double limit = playbackRate_ > 0 ? end : 0;
  silentlySetCurrentTime(limit, es);
  if (!startTime_ && timelineTime()) startTime_ = *timelineTime() - limit / playbackRate_;
  if (pendingTask_ == PendingTask::Pause && startTime_) {
    holdTime_.reset();
    pendingTask_ = PendingTask::None;
    if (ready_) ready_->resolve(selfValue());
  }
  if (pendingTask_ == PendingTask::Play && startTime_) {
    pendingTask_ = PendingTask::None;
    if (ready_) ready_->resolve(selfValue());
  }
  updateFinishedState(true, true);
  markTargetDirty();
}

// §4.4.14 "reset an animation's pending tasks".
void Animation::resetPendingTasks() {
  if (pendingTask_ == PendingTask::None) return;
  pendingTask_ = PendingTask::None;
  applyPendingPlaybackRate();
  if (ready_) {
    ready_->rejectWithDOMException(DOMExceptionCode::AbortError, String("The user aborted a request."));
    dom::markPromiseHandled(*ready_);
  }
  ready_ = Promise::resolved(selfValue());
}

// §4.4.14 "cancel an animation".
void Animation::cancelInternal(bool queueCancelEvent) {
  RefPtr<Animation> keep(this);
  dom::Element* target = effectTarget();
  if (playState() != PlayState::Idle) {
    resetPendingTasks();
    if (finished_ && finished_->isPending()) {
      finished_->rejectWithDOMException(DOMExceptionCode::AbortError, String("The user aborted a request."));
      dom::markPromiseHandled(*finished_);
    }
    finished_ = Promise::create();
    finishedPromiseResolved_ = false;
    if (queueCancelEvent) {
      std::optional<double> tt = timelineTime();
      queuePlaybackEvent(AtomicString("cancel"), std::nullopt, timeline_ ? timeline_->originRelativeTime(tt) : std::nullopt);
    }
  }
  startTime_.reset();
  holdTime_.reset();
  if (target) {
    if (AnimationEngine* e = engine()) e->requestRestyle(*target);
  }
  if (AnimationEngine* e = engine()) e->animationStateChanged(*this);
}

void Animation::cancel() {
  cancelInternal(true);
  timingUpdated();
}

// §4.4.15 "update an animation's finished state".
void Animation::updateFinishedState(bool didSeek, bool synchronously) {
  std::optional<double> unconstrained = didSeek ? currentTime() : unconstrainedCurrentTime();
  std::optional<double> tt = timelineTime();
  if (unconstrained && startTime_ && pendingTask_ == PendingTask::None) {
    const double end = effectEndTime();
    if (playbackRate_ > 0 && *unconstrained >= end) {
      holdTime_ = didSeek ? *unconstrained : std::max(previousCurrentTime_.value_or(end), end);
    } else if (playbackRate_ < 0 && *unconstrained <= 0) {
      holdTime_ = didSeek ? *unconstrained : std::min(previousCurrentTime_.value_or(0), 0.0);
    } else if (playbackRate_ != 0 && tt) {
      if (didSeek && holdTime_) startTime_ = *tt - *holdTime_ / playbackRate_;
      holdTime_.reset();
    }
  }
  previousCurrentTime_ = currentTime();
  const bool finishedNow = playState() == PlayState::Finished;
  if (finishedNow && !finishedPromiseResolved_) {
    if (synchronously) {
      finishNotificationQueued_ = false;
      ++finishNotificationToken_;
      finishNotificationSteps();
    } else if (!finishNotificationQueued_) {
      finishNotificationQueued_ = true;
      const uint32_t token = ++finishNotificationToken_;
      RefPtr<Animation> keep(this);
      EventLoop* loop = document_ ? &document_->eventLoop() : EventLoop::current();
      auto task = [keep, token]() {
        if (keep->finishNotificationToken_ != token) return;
        keep->finishNotificationQueued_ = false;
        keep->finishNotificationSteps();
      };
      if (loop) loop->queueMicrotask(task);
      else task();
    }
  }
  if (!finishedNow && finishedPromiseResolved_) {
    finished_ = Promise::create();
    finishedPromiseResolved_ = false;
  }
}

// §4.4.15 "finish notification steps".
void Animation::finishNotificationSteps() {
  if (playState() != PlayState::Finished) return;
  finished();   // creates the promise if script has not asked for it yet
  finished_->resolve(selfValue());
  finishedPromiseResolved_ = true;
  std::optional<double> tt = timelineTime();
  // The scheduled event time is the moment the effect end was reached (§4.4.18): later events of one update keep
  // their order.
  std::optional<double> scheduled;
  if (tt && startTime_ && playbackRate_ != 0) {
    const double target = playbackRate_ > 0 ? effectEndTime() : 0;
    scheduled = *startTime_ + target / playbackRate_;
  }
  queuePlaybackEvent(AtomicString("finish"), currentTime(), timeline_ ? timeline_->originRelativeTime(scheduled) : std::nullopt);
}

void Animation::queuePlaybackEvent(const AtomicString& type, std::optional<double> current,
                                   std::optional<double> scheduledTime) {
  AnimationPlaybackEvent::Init init;
  init.currentTime = current;
  init.timelineTime = timelineTime();
  RefPtr<AnimationPlaybackEvent> event = makeRef<AnimationPlaybackEvent>(type, init);
  ++pendingEvents_;
  if (AnimationEngine* e = engine()) {
    e->queueEvent(*this, event, scheduledTime, this);
    return;
  }
  // No document for timing: a task dispatches it (§4.4.18 "otherwise, queue a task").
  RefPtr<Animation> keep(this);
  auto task = [keep, event]() {
    if (keep->pendingEvents_) --keep->pendingEvents_;
    keep->dispatchEvent(*event);
  };
  if (document_) document_->eventLoop().postTask(TaskSource::DOMManipulation, task, &document_->taskGroup());
  else if (EventLoop* loop = EventLoop::current()) loop->postTask(TaskSource::DOMManipulation, task);
}

// §4.4.17 "set the playback rate".
void Animation::setPlaybackRate(double rate) {
  pendingPlaybackRate_.reset();
  std::optional<double> previous = currentTime();
  playbackRate_ = rate;
  if (previous) {
    ExceptionState ignored;
    setCurrentTime(previous, ignored);
  }
  markTargetDirty();
}

// §4.4.17 "seamlessly update the playback rate".
void Animation::updatePlaybackRate(double rate) {
  const PlayState previous = playState();
  pendingPlaybackRate_ = rate;
  if (pendingTask_ != PendingTask::None) return;
  ExceptionState es;
  if (previous == PlayState::Idle || previous == PlayState::Paused || !currentTime()) {
    applyPendingPlaybackRate();
  } else if (previous == PlayState::Finished) {
    std::optional<double> tt = timelineTime();
    std::optional<double> unconstrained = tt && startTime_ ? std::optional<double>((*tt - *startTime_) * playbackRate_) : std::nullopt;
    if (rate == 0) startTime_ = tt;
    else if (unconstrained && tt) startTime_ = *tt - *unconstrained / rate;
    applyPendingPlaybackRate();
    updateFinishedState(false, false);
  } else {
    playInternal(false, es);
  }
  markTargetDirty();
}

// §4.4.18 "reverse an animation".
void Animation::reverse(ExceptionState& es) {
  if (!timeline_ || !timeline_->isActive()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError,
                         String("Cannot reverse an animation with no active timeline"));
    return;
  }
  const std::optional<double> original = pendingPlaybackRate_;
  pendingPlaybackRate_ = -effectivePlaybackRate();
  playInternal(true, es);
  if (es.hadException()) pendingPlaybackRate_ = original;
}

void Animation::persist() {
  replaceState_ = ReplaceState::Persisted;
}

void Animation::setReplaceStateRemoved() {
  replaceState_ = ReplaceState::Removed;
  markTargetDirty();
  queuePlaybackEvent(AtomicString("remove"), currentTime(),
                     timeline_ ? timeline_->originRelativeTime(timelineTime()) : std::nullopt);
}

// §4.4.1 "set the timeline of an animation".
void Animation::setTimeline(AnimationTimeline* timeline) {
  if (timeline == timeline_.get()) return;
  const PlayState previousState = playState();
  std::optional<double> previousCurrent = currentTime();
  const bool wasProgress = timeline_ && timeline_->isProgressBased();
  timeline_ = timeline;
  if (timeline && timeline->engine()) document_ = &timeline->engine()->document();
  if (!sequence_) {
    if (AnimationEngine* e = engine()) sequence_ = e->nextSequence();
  }
  const bool isProgress = timeline && timeline->isProgressBased();
  if (isProgress || wasProgress) {
    // Web Animations 2: switching between time spaces keeps the progress; the start time re-aligns.
    if (previousState == PlayState::Running || previousState == PlayState::Finished) {
      startTime_.reset();
      holdTime_.reset();
      pendingTask_ = PendingTask::Play;
    } else if (previousState == PlayState::Paused && previousCurrent) {
      holdTime_ = 0;
    }
  } else if (startTime_) {
    holdTime_.reset();
  }
  (void)previousCurrent;
  if (pendingTask_ != PendingTask::None && (!ready_ || !ready_->isPending())) ready_ = Promise::create();
  updateFinishedState(false, false);
  markTargetDirty();
}

// §4.4.2 "set the associated effect of an animation".
void Animation::setEffect(AnimationEffect* effect) {
  if (effect == effect_.get()) return;
  markTargetDirty();
  if (effect && effect->animation() && effect->animation() != this) {
    RefPtr<Animation> other(effect->animation());
    other->setEffect(nullptr);
  }
  if (AnimationEffect* old = effect_.get(); old && old->animation() == this) old->setAnimation(nullptr);
  effect_ = RefPtr<AnimationEffect>(effect);
  if (effect) effect->setAnimation(this);
  updateFinishedState(false, false);
  markTargetDirty();
}

// Web Animations 2 §4.4.? overallProgress: the overall progress of the effect, null without an active effect.
std::optional<double> Animation::overallProgress() const {
  AnimationEffect* e = effect_.get();
  std::optional<double> ct = currentTime();
  if (!e || !ct) return std::nullopt;
  const double end = effectEndTime();
  if (end == 0) return *ct < 0 ? 0.0 : 1.0;
  if (std::isinf(end)) return std::nullopt;
  return std::clamp(*ct / end, 0.0, 1.0);
}

void Animation::setRange(const RangeOffset& start, const RangeOffset& end) {
  if (rangeStart_ == start && rangeEnd_ == end) return;
  rangeStart_ = start;
  rangeEnd_ = end;
  markTargetDirty();
}

TimelineRange Animation::resolvedRange() const {
  if (timeline_ && timeline_->isScrollTimeline()) {
    if (std::optional<TimelineRange> r = static_cast<const ScrollTimeline&>(*timeline_).resolveRange(rangeStart_, rangeEnd_))
      return *r;
  }
  return TimelineRange{};
}

void Animation::timelineTicked() {
  updateFinishedState(false, false);
  timingUpdated();
}

bool Animation::isRelevant() const {
  if (replaceState_ == ReplaceState::Removed) return false;
  AnimationEffect* e = effect_.get();
  return e && (e->isCurrent() || e->isInEffect());
}

bool Animation::needsTicks() const {
  if (pendingTask_ != PendingTask::None) return true;
  if (!timeline_ || !timeline_->isActive() || timeline_->isScrollTimeline()) return false;
  if (playState() != PlayState::Running || playbackRate_ == 0) return false;
  return true;
}

// Blink parity: an animation keeps its wrapper while events are pending or a finish listener can still fire.
bool Animation::hasPendingActivity() const {
  if (pendingEvents_ > 0 || finishNotificationQueued_) return true;
  if (replaceState_ == ReplaceState::Removed) return false;
  const PlayState s = playState();
  if (s == PlayState::Running || pending()) {
    return hasEventListeners(AtomicString("finish")) || const_cast<Animation*>(this)->attributeEventHandler(AtomicString("finish")) ||
           (finished_ && finished_->isPending()) || (ready_ && ready_->isPending());
  }
  return false;
}

void Animation::traceJS(JSTracer& tracer) const {
  dom::EventTarget::traceJS(tracer);
  tracer.trace(effect_);
  handlers_.trace(tracer);
}

// Web Animations 1 §4.4.? commitStyles(): writes the animated values of this animation (and those below it in the
// effect stack) into the target's inline style.
void Animation::commitStyles(ExceptionState& es) {
  KeyframeEffect* effect = keyframeEffect();
  dom::Element* target = effect ? effect->target() : nullptr;
  if (!target) return;
  if (effect->pseudo() != dom::PseudoId::None) {
    es.throwDOMException(DOMExceptionCode::NoModificationAllowedError,
                         String("Animation target is not styleable"));
    return;
  }
  AnimationEngine* engine = this->engine();
  StyleEngine* se = engine ? &engine->engine() : nullptr;
  if (!se || !target->isConnected()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, String("Target element is not rendered."));
    return;
  }
  std::shared_ptr<const ComputedStyle> style = se->ensureComputedStyle(*target);
  if (!style || style->isDisplayNone()) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, String("Target element is not rendered."));
    return;
  }
  ElementAnimations* data = ElementAnimations::get(*target);
  if (!data) return;
  dom::Element* parent = dom::FlatTreeTraversal::parentElement(*target);
  const ComputedStyle* parentStyle = parent ? parent->computedStyle().get() : nullptr;
  StyleResolverState state(*se, *target, dom::PseudoKey(), parentStyle, parentStyle);
  css::CSSStyleDeclaration& decl = css::InlineStyle::ensure(*target).declaration(*target);
  for (const PropertyKey& p : effect->properties()) {
    RefPtr<const css::CSSValue> v = engine->sampleStack(*data, p, state, false, this);
    if (!v) continue;
    ExceptionState ignored;
    decl.setProperty(p.name(), v->cssText(), String::emptyString(), ignored);
  }
}

}  // namespace web::style
