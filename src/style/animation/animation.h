// Timelines, KeyframeEffect, Animation, CSSAnimation and CSSTransition (Web Animations 1 §4.3-§4.4, §5;
// Scroll-driven Animations 1 §2-§3; CSS Animations 2 §3; CSS Transitions 2 §3). Declared by w0-style; owned by
// style-animations. Scroll and view timelines read layout data through ScrollTimelineSource.
#pragma once

#include <optional>
#include <vector>

#include "base/exception_state.h"
#include "base/promise.h"
#include "dom/element.h"
#include "dom/event_target.h"
#include "style/animation/scroll_timeline_source.h"
#include "style/animation/timing.h"

namespace web::style {

class AnimationTimeline : public RefCounted<AnimationTimeline>, public ScriptWrappable {
 public:
  virtual std::optional<double> currentTime() const = 0;  // ms (document timeline) or percentage (scroll)
};

// document.timeline (Web Animations 1 §4.3.1), scaled by the --freeze-animations time scale.
class DocumentTimeline final : public AnimationTimeline {
  DEFINE_WRAPPERTYPEINFO();

 public:
  std::optional<double> currentTime() const override { return currentTime_; }
  void setCurrentTime(std::optional<double> t) { currentTime_ = t; }

 private:
  std::optional<double> currentTime_;
};

// scroll() / scroll-timeline (§2); `snapshot` is the progress taken at the start of the frame.
class ScrollTimeline : public AnimationTimeline {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ScrollTimeline(dom::Element* source, Axis axis) : source(source), axis(axis) {}
  std::optional<double> currentTime() const override { return snapshot; }
  dom::Element* source;
  Axis axis;
  std::optional<double> snapshot;
};

// view() / view-timeline (§3).
class ViewTimeline final : public ScrollTimeline {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ViewTimeline(dom::Element* subject, Axis axis) : ScrollTimeline(nullptr, axis), subject(subject) {}
  dom::Element* subject;
};

class KeyframeEffect final : public RefCounted<KeyframeEffect>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  KeyframeEffect(dom::Element* target, dom::Element::PseudoId pseudo, std::vector<Keyframe> k, EffectTiming t)
      : target_(target), pseudo_(pseudo), keyframes_(std::move(k)), timing_(std::move(t)) {}
  dom::Element* target() const { return target_.get(); }
  dom::Element::PseudoId pseudo() const { return pseudo_; }
  std::vector<Keyframe> keyframes() const { return keyframes_; }
  void setKeyframes(std::vector<Keyframe> k, ExceptionState&) { keyframes_ = std::move(k); }
  EffectTiming timing() const { return timing_; }
  ComputedTiming computedTiming() const;  // Web Animations 1 §4.8 (local time from the owning animation)
  std::optional<double> localTime;

 private:
  RefPtr<dom::Element> target_;
  dom::Element::PseudoId pseudo_;
  std::vector<Keyframe> keyframes_;
  EffectTiming timing_;
};

class Animation : public dom::EventTarget {  // Web Animations §4.4
  DEFINE_WRAPPERTYPEINFO();

 public:
  Animation(RefPtr<KeyframeEffect> effect, RefPtr<AnimationTimeline> timeline)
      : effect_(std::move(effect)), timeline_(std::move(timeline)) {}
  void play(ExceptionState&);
  void pause(ExceptionState&);
  void finish(ExceptionState&) {}
  void cancel();
  void reverse(ExceptionState& es) { playbackRate_ = -playbackRate_, play(es); }
  void updatePlaybackRate(double rate) { playbackRate_ = rate; }
  void persist() { persisted_ = true; }
  void commitStyles(ExceptionState&) {}
  std::optional<double> currentTime() const;
  void setCurrentTime(std::optional<double>, ExceptionState&);
  std::optional<double> startTime() const { return startTime_; }
  double playbackRate() const { return playbackRate_; }
  String playState() const;    // "idle" | "running" | "paused" | "finished"
  String replaceState() const { return String(persisted_ ? "persisted" : "active"); }
  bool pending() const { return false; }
  RefPtr<Promise> ready();
  RefPtr<Promise> finished();
  KeyframeEffect* effect() const { return effect_.get(); }
  AnimationTimeline* timeline() const { return timeline_.get(); }
  bool hasPendingActivity() const override { return false; }

 protected:
  RefPtr<KeyframeEffect> effect_;
  RefPtr<AnimationTimeline> timeline_;
  std::optional<double> startTime_, holdTime_;
  double playbackRate_ = 1;
  bool paused_ = false, persisted_ = false;
  RefPtr<Promise> ready_, finished_;
};

// Driven by the animation-* properties (CSS Animations 2 §3).
class CSSAnimation final : public Animation {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSAnimation(RefPtr<KeyframeEffect> e, RefPtr<AnimationTimeline> t, const AtomicString& name, dom::Element& owner)
      : Animation(std::move(e), std::move(t)), animationName(name), owningElement(&owner) {}
  AtomicString animationName;
  dom::Element* owningElement;
};

// Created on before/after-change style differences (CSS Transitions 2 §3).
class CSSTransition final : public Animation {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSTransition(RefPtr<KeyframeEffect> e, RefPtr<AnimationTimeline> t, css::PropertyId p, dom::Element& owner)
      : Animation(std::move(e), std::move(t)), transitionProperty(p), owningElement(&owner) {}
  css::PropertyId transitionProperty;
  dom::Element* owningElement;
};

}  // namespace web::style
