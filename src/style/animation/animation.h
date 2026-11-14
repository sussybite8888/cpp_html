// Timelines, AnimationEffect/KeyframeEffect, Animation, CSSAnimation and CSSTransition (Web Animations 1 §4.3-§4.4,
// §5-§6; Web Animations 2 §4.4 progress-based timelines; Scroll-driven Animations 1 §2-§3; CSS Animations 2 §3; CSS
// Transitions 2 §3). Declared by w0-style; owned by style-animations. Scroll and view timelines read layout data
// through ScrollTimelineSource.
#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "base/exception_state.h"
#include "base/promise.h"
#include "css/values/css_value.h"
#include "dom/element.h"
#include "dom/event.h"
#include "dom/event_target.h"
#include "html/event_handlers.h"
#include "style/animation/scroll_timeline_source.h"
#include "style/animation/timing.h"
#include "style/types/animations.h"

namespace web::dom {
class Document;
}  // namespace web::dom

namespace web::style {

class Animation;
class AnimationEngine;
class ComputedStyle;

// A longhand (or a custom property, id Variable) an effect animates.
struct PropertyKey {
  css::PropertyId id = css::PropertyId::Invalid;
  AtomicString custom;
  bool operator==(const PropertyKey&) const = default;
  String name() const;   // CSS name ("margin-left", "--x")
};

class AnimationTimeline : public RefCounted<AnimationTimeline>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ~AnimationTimeline() override;
  virtual std::optional<double> currentTime() const = 0;  // ms (document timeline) or percentage (scroll)
  // Web Animations 2 §4.3: the duration of a progress-based timeline (100%); null for monotonic timelines.
  virtual std::optional<double> duration() const { return std::nullopt; }
  bool isProgressBased() const { return duration().has_value(); }
  bool isActive() const { return currentTime().has_value(); }
  virtual bool isDocumentTimeline() const { return false; }
  virtual bool isScrollTimeline() const { return false; }
  // Web Animations 1 §4.3.1 "convert a timeline time to an origin-relative time" (event scheduling).
  virtual std::optional<double> originRelativeTime(std::optional<double> t) const { return t; }
  AnimationEngine* engine() const { return engine_; }
  void attach(AnimationEngine*);   // registers with the engine (which detaches every timeline when it dies)

 protected:
  friend class AnimationEngine;
  AnimationEngine* engine_ = nullptr;
};

// document.timeline (Web Animations 1 §4.3.1) and `new DocumentTimeline({originTime})`. The document's own timeline
// holds the time the engine sets each frame (already scaled by the --freeze-animations time scale); a script-made one
// reads that time minus its origin.
class DocumentTimeline final : public AnimationTimeline {
  DEFINE_WRAPPERTYPEINFO();

 public:
  DocumentTimeline() = default;
  DocumentTimeline(AnimationEngine* engine, double originTime, DocumentTimeline* main);
  std::optional<double> currentTime() const override;
  void setCurrentTime(std::optional<double> t) { currentTime_ = t; }
  bool isDocumentTimeline() const override { return true; }
  std::optional<double> originRelativeTime(std::optional<double> t) const override;
  double originTime() const { return originTime_; }

 private:
  std::optional<double> currentTime_;
  double originTime_ = 0;
  RefPtr<DocumentTimeline> main_;   // null for the document's own timeline
};

// The resolved start/end of an attachment range as percentages of the timeline (Scroll-driven Animations 1 §4.3).
struct TimelineRange {
  double start = 0, end = 100;
};

// scroll() / scroll-timeline / new ScrollTimeline (§2); `snapshot` is the progress (percent) taken at the start of
// the frame (ARCHITECTURE.md §8.4 step 7) and re-taken after layout (step 11).
class ScrollTimeline : public AnimationTimeline {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // How the scroller is found (Scroll-driven Animations 1 §2.2.1 scroll()): an explicit element, the nearest
  // scroll container ancestor of `reference`, the root scroller, or `reference` itself.
  enum class Scroller : uint8_t { Explicit, Nearest, Root, Self };
  ScrollTimeline(dom::Element* source, Axis axis) : source(source), axis(axis), sourceKeep_(source) {}
  std::optional<double> currentTime() const override { return snapshot; }
  std::optional<double> duration() const override { return 100; }
  bool isScrollTimeline() const override { return true; }
  dom::Element* source;
  Axis axis;
  std::optional<double> snapshot;

  // Additions. `reference` is the element scroll(nearest|self) resolves from (the animated element).
  void setScrollerLookup(Scroller kind, dom::Element* reference);
  Scroller scrollerKind() const { return kind_; }
  dom::Element* reference() const { return reference_.get(); }
  dom::Element* sourceForBindings() const;   // IDL `source`: the resolved scroller (null when none)
  Axis scrollAxis() const { return axis; }
  // The scroller this frame (null when none); `self` timelines and nearest lookups follow the DOM and styles.
  dom::Element* resolveScroller() const;
  // Takes the snapshot; true when the progress changed.
  virtual bool takeSnapshot(ScrollTimelineSource*);
  // The attachment range of an animation as timeline percentages (§4.3); null when the timeline is inactive.
  virtual std::optional<TimelineRange> resolveRange(const RangeOffset& start, const RangeOffset& end) const;
  const ScrollTimelineData& data() const { return data_; }
  // The document is going away: drop the element references (breaks element -> timeline -> element cycles).
  virtual void releaseElements() {
    source = nullptr;
    sourceKeep_ = nullptr;
    reference_ = nullptr;
  }

 protected:
  ScrollTimelineData data_;
  bool hasData_ = false;
  RefPtr<dom::Element> sourceKeep_;
  RefPtr<dom::Element> reference_;
  Scroller kind_ = Scroller::Explicit;
};

// view() / view-timeline / new ViewTimeline (§3): progress through the subject's cover range in its nearest
// scroll container.
class ViewTimeline final : public ScrollTimeline {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ViewTimeline(dom::Element* subject, Axis axis) : ScrollTimeline(nullptr, axis), subject(subject), subjectKeep_(subject) {
    kind_ = Scroller::Nearest;
    reference_ = subject;
  }
  dom::Element* subject;

  // Additions: the view-timeline-inset (auto = the scroller's scroll-padding, Scroll-driven Animations 1 §3.3).
  struct Inset {
    std::optional<double> startPx, endPx;   // nullopt = auto
    std::optional<double> startPercent, endPercent;
  };
  void setInset(const Inset& inset) { inset_ = inset; }
  dom::Element* subjectElement() const { return subject; }
  bool takeSnapshot(ScrollTimelineSource*) override;
  std::optional<TimelineRange> resolveRange(const RangeOffset& start, const RangeOffset& end) const override;
  // §3.2 named ranges in scroll offsets (px); null when inactive.
  std::optional<std::pair<double, double>> rangeOffsets(int /*RangeOffset::Name*/ name) const;
  void releaseElements() override {
    ScrollTimeline::releaseElements();
    subject = nullptr;
    subjectKeep_ = nullptr;
  }

 private:
  ViewTimelineData view_;
  Inset inset_;
  RefPtr<dom::Element> subjectKeep_;
};

// Web Animations 1 §4.5-§4.10: the timing node shared by every effect.
class AnimationEffect : public RefCounted<AnimationEffect>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ~AnimationEffect() override;
  EffectTiming timing() const { return timing_; }
  void setTiming(EffectTiming);   // updates the owning animation (finished state, style)
  // §4.8 at the owning animation's current time (Web Animations 2 §4.4: normalized for progress-based timelines).
  ComputedTiming computedTiming() const;
  // The timing the calculations use: auto durations resolved and, on a progress-based timeline, every time scaled
  // to the timeline's percentage space (Web Animations 2 §4.4.1 "normalize specified timing").
  EffectTiming normalizedTiming() const;
  std::optional<double> localTime() const;   // §4.6.1: the animation's current time
  Animation* animation() const { return animation_; }
  virtual void setAnimation(Animation* a) { animation_ = a; }
  // §4.6.? "in play", "current", "in effect".
  bool isInPlay() const;
  bool isCurrent() const;
  bool isInEffect() const;
  virtual bool isKeyframeEffect() const { return false; }

 protected:
  AnimationEffect() = default;
  void timingChanged();
  EffectTiming timing_;
  Animation* animation_ = nullptr;
};

class KeyframeEffect final : public AnimationEffect {
  DEFINE_WRAPPERTYPEINFO();

 public:
  KeyframeEffect(dom::Element* target, dom::Element::PseudoId pseudo, std::vector<Keyframe> k, EffectTiming t);
  ~KeyframeEffect() override;
  bool isKeyframeEffect() const override { return true; }
  void setAnimation(Animation*) override;   // registers the animation with the target's data
  dom::Element* target() const { return target_.get(); }
  void setTarget(dom::Element*);
  dom::Element::PseudoId pseudo() const { return pseudo_; }
  String pseudoElement() const;   // IDL: "::before" or null
  void setPseudoElement(std::optional<String>, ExceptionState&);
  std::vector<Keyframe> keyframes() const { return keyframes_; }
  const std::vector<Keyframe>& keyframeList() const { return keyframes_; }
  void setKeyframes(std::vector<Keyframe> k, ExceptionState&);
  CompositeOperation composite() const { return composite_; }
  void setComposite(CompositeOperation);
  IterationCompositeOperation iterationComposite() const { return iterationComposite_; }
  void setIterationComposite(IterationCompositeOperation);
  // The longhands the keyframes animate (Web Animations 1 §5.3.1 "target property set").
  const std::vector<PropertyKey>& properties() const { return properties_; }
  bool affects(const PropertyKey& p) const;
  // §5.4 the effect value of `property`: null when the effect has no value for it now. `underlying` is called at
  // most once, for neutral keyframes and additive composition.
  // `fontSize`: the animated font-size of the target this frame (font-relative keyframe values resolve against it,
  // as in Chrome), null when font-size is not animated.
  RefPtr<const css::CSSValue> sample(const PropertyKey& property, class StyleResolverState& state,
                                     const std::function<RefPtr<const css::CSSValue>()>& underlying,
                                     const css::CSSValue* fontSize = nullptr);
  // Bumped by every keyframe or target change (CSS animations compare it to decide whether script changed them).
  uint64_t version() const { return version_; }
  // The keyframes computed for the element (cleared on keyframe changes).
  void invalidateComputedValues() { cache_.clear(); }

 private:
  friend class AnimationEngine;
  struct CacheEntry {
    uint64_t fingerprint = 0;
    std::vector<RefPtr<const css::CSSValue>> values;   // per keyframe; null where the keyframe lacks the property
  };
  void rebuildProperties();
  void targetWillChange();
  RefPtr<const css::CSSValue> keyframeValue(size_t index, const PropertyKey&, StyleResolverState&, CacheEntry&,
                                            const css::CSSValue* fontSize);

  RefPtr<dom::Element> target_;
  dom::Element::PseudoId pseudo_;
  std::vector<Keyframe> keyframes_;
  std::vector<PropertyKey> properties_;
  std::vector<RefPtr<const css::CSSPropertyValueSet>> sets_;   // per keyframe, built lazily
  std::unordered_map<std::string, CacheEntry> cache_;          // by property name
  CompositeOperation composite_ = CompositeOperation::Replace;
  IterationCompositeOperation iterationComposite_ = IterationCompositeOperation::Replace;
  uint64_t version_ = 0;
};

// Web Animations 1 §4.4.18 AnimationPlaybackEvent (finish, cancel, remove).
class AnimationPlaybackEvent final : public dom::Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : dom::EventInit {
    std::optional<double> currentTime, timelineTime;
  };
  AnimationPlaybackEvent(const AtomicString& type, const Init& init);
  // new AnimationPlaybackEvent(type, init): script-made events are untrusted.
  static RefPtr<AnimationPlaybackEvent> create(const String& type, const Init& init);
  const char* interfaceName() const override { return "AnimationPlaybackEvent"; }
  std::optional<double> currentTime() const { return currentTime_; }
  std::optional<double> timelineTime() const { return timelineTime_; }

 private:
  std::optional<double> currentTime_, timelineTime_;
};

class Animation : public dom::EventTarget {  // Web Animations §4.4
  DEFINE_WRAPPERTYPEINFO();

 public:
  enum class PlayState : uint8_t { Idle, Running, Paused, Finished };
  enum class ReplaceState : uint8_t { Active, Removed, Persisted };
  enum class Kind : uint8_t { Script, CSSAnimation, CSSTransition };

  Animation(RefPtr<KeyframeEffect> effect, RefPtr<AnimationTimeline> timeline);
  ~Animation() override;
  // new Animation(effect, timeline) (custom binding: an absent timeline is the document's).
  static RefPtr<Animation> create(dom::Document&, AnimationEffect* effect, AnimationTimeline* timeline);

  virtual Kind kind() const { return Kind::Script; }
  // IDL
  const String& id() const { return id_; }
  void setId(const String& id) { id_ = id; }
  AnimationEffect* effect() const { return effect_.get(); }
  KeyframeEffect* keyframeEffect() const;
  void setEffect(AnimationEffect*);
  AnimationTimeline* timeline() const { return timeline_.get(); }
  void setTimeline(AnimationTimeline*);
  double playbackRate() const { return playbackRate_; }
  void setPlaybackRate(double rate);
  PlayState playState() const;
  ReplaceState replaceState() const { return replaceState_; }
  bool pending() const { return pendingTask_ != PendingTask::None; }
  RefPtr<Promise> ready();
  RefPtr<Promise> finished();
  virtual void play(ExceptionState&);
  virtual void pause(ExceptionState&);
  void finish(ExceptionState&);
  virtual void cancel();
  void reverse(ExceptionState&);
  void updatePlaybackRate(double rate);
  void persist();
  void commitStyles(ExceptionState&);
  std::optional<double> currentTime() const;
  void setCurrentTime(std::optional<double>, ExceptionState&);
  std::optional<double> startTime() const { return startTime_; }
  void setStartTime(std::optional<double>, ExceptionState&);
  std::optional<double> overallProgress() const;   // Web Animations 2 §4.4.? overall progress
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(finish)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(cancel)
  HTML_DECLARE_EVENT_HANDLER_ACCESSOR(remove)
  dom::EventListener* attributeEventHandler(const AtomicString& type) override { return handlers_.get(type); }
  void setAttributeEventHandler(const AtomicString& type, RefPtr<dom::EventListener> listener) {
    handlers_.set(this, type, std::move(listener));
  }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override;
  void traceJS(JSTracer&) const override;

  // --- engine-facing ---
  double effectivePlaybackRate() const { return pendingPlaybackRate_.value_or(playbackRate_); }
  double effectEndTime() const;   // the associated effect end (§4.5.2), 0 without an effect
  bool hasPendingPlayTask() const { return pendingTask_ == PendingTask::Play; }
  bool hasPendingPauseTask() const { return pendingTask_ == PendingTask::Pause; }
  // Runs the pending play or pause task with the timeline's current time as the ready time (§4.4.8, §4.4.10).
  void commitPendingTask();
  // §4.4.15 at a timeline update ("update animations and send events" step 1).
  void timelineTicked();
  // §4.6.? relevant animations: those whose effect is current or in effect.
  bool isRelevant() const;
  // Whether the effect's output can change as time advances (the engine keeps producing frames).
  bool needsTicks() const;
  uint64_t sequence() const { return sequence_; }
  void setSequence(uint64_t s) { sequence_ = s; }
  dom::Element* effectTarget() const;
  AnimationEngine* engine() const;
  void markTargetDirty();
  void setReplaceStateRemoved();   // §5.5 remove a replaced animation
  // §4.4.1 "the timeline time" (null when there is no active timeline).
  std::optional<double> timelineTime() const;
  // Scroll-driven Animations 1 §4.3 the attachment range (animation-range / rangeStart, rangeEnd).
  void setRange(const RangeOffset& start, const RangeOffset& end);
  const RangeOffset& rangeStart() const { return rangeStart_; }
  const RangeOffset& rangeEnd() const { return rangeEnd_; }
  // The resolved range on a progress-based timeline (percent of the timeline); {0, 100} when it cannot resolve.
  TimelineRange resolvedRange() const;

 protected:
  // The last reference can go inside a garbage collection (an event or promise wrapper finalized); the effect's
  // WrapperRef may not be released then (WrapperRefBase::retarget skips it in GC), so deletion waits for a task.
  void removedLastRef() override;
  WrappableRef selfValue();
  enum class PendingTask : uint8_t { None, Play, Pause };
  // §4.4.8 "play an animation" with the auto-rewind flag.
  void playInternal(bool autoRewind, ExceptionState&);
  void pauseInternal(ExceptionState&);
  void cancelInternal(bool queueCancelEvent);
  void silentlySetCurrentTime(std::optional<double>, ExceptionState&);
  void applyPendingPlaybackRate();
  void updateFinishedState(bool didSeek, bool synchronously);
  void finishNotificationSteps();
  void resetPendingTasks();
  void schedulePendingTask(PendingTask);
  void queuePlaybackEvent(const AtomicString& type, std::optional<double> currentTime,
                          std::optional<double> scheduledTime);
  std::optional<double> unconstrainedCurrentTime() const;
  // CSS animations and transitions observe their own phase changes for their events (Animations 2 §4.2,
  // Transitions 2 §4); called after every timing update.
  virtual void timingUpdated() {}

  WrapperRef<AnimationEffect> effect_;
  RefPtr<AnimationTimeline> timeline_;
  String id_ = String::emptyString();
  std::optional<double> startTime_, holdTime_, previousCurrentTime_;
  double playbackRate_ = 1;
  std::optional<double> pendingPlaybackRate_;
  PendingTask pendingTask_ = PendingTask::None;
  ReplaceState replaceState_ = ReplaceState::Active;
  RefPtr<Promise> ready_, finished_;
  bool finishedPromiseResolved_ = false;
  bool destroying_ = false;
  bool finishNotificationQueued_ = false;
  uint32_t finishNotificationToken_ = 0;
  uint32_t pendingEvents_ = 0;
  uint64_t sequence_ = 0;
  RangeOffset rangeStart_, rangeEnd_;
  RefPtr<dom::Document> document_;   // the document for timing (the timeline's document, or the creating one)
  html::EventHandlerMap handlers_;
  friend class AnimationEngine;
};

// Driven by the animation-* properties (CSS Animations 2 §3).
class CSSAnimation final : public Animation {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSAnimation(RefPtr<KeyframeEffect> e, RefPtr<AnimationTimeline> t, const AtomicString& name, dom::Element& owner)
      : Animation(std::move(e), std::move(t)), animationName(name), owningElement(&owner), ownerKeep_(&owner) {}
  AtomicString animationName;
  dom::Element* owningElement;
  dom::PseudoId owningPseudo = dom::PseudoId::None;   // the owning pseudo-element (none: the element itself)

  Kind kind() const override { return Kind::CSSAnimation; }
  String animationNameForBindings() const { return animationName.string(); }
  // CSS Animations 2 §3: calls through the API override the matching animation-* properties from then on.
  void play(ExceptionState&) override;
  void pause(ExceptionState&) override;
  void cancel() override;
  bool playStateOverridden() const { return playStateOverridden_; }
  // Engine-owned state (css_animations.cpp).
  size_t nameIndex = 0;              // position in animation-name (composite order)
  uint64_t keyframesVersion = 0;     // the @keyframes rule version the keyframes were built from
  const void* keyframesRule = nullptr;
  uint64_t effectVersion = 0;        // KeyframeEffect::version() after the last style-driven update
  bool timingOverridden = false;     // updateTiming() was called
  bool sentStart = false;
  ComputedTiming::Phase previousPhase = ComputedTiming::Phase::Idle;
  std::optional<double> previousIteration;
  TimelineRef timelineRef;           // the animation-timeline item the timeline came from
  void dispatchEventsForPhase();     // §4.2 (called from timingUpdated and cancel)
  void forgetOwner();

 protected:
  void timingUpdated() override { dispatchEventsForPhase(); }

 private:
  bool playStateOverridden_ = false;
  RefPtr<dom::Element> ownerKeep_;
};

// Created on before/after-change style differences (CSS Transitions 2 §3).
class CSSTransition final : public Animation {
  DEFINE_WRAPPERTYPEINFO();

 public:
  CSSTransition(RefPtr<KeyframeEffect> e, RefPtr<AnimationTimeline> t, css::PropertyId p, dom::Element& owner)
      : Animation(std::move(e), std::move(t)), transitionProperty(p), owningElement(&owner), ownerKeep_(&owner) {}
  css::PropertyId transitionProperty;
  dom::Element* owningElement;
  dom::PseudoId owningPseudo = dom::PseudoId::None;

  Kind kind() const override { return Kind::CSSTransition; }
  String transitionPropertyName() const;
  void cancel() override;
  // Engine-owned state (css_transitions.cpp): CSS Transitions 1 §3.
  AtomicString customProperty;
  RefPtr<const css::CSSValue> startValue, endValue, reversingAdjustedStartValue;
  double reversingShorteningFactor = 1;
  uint64_t generation = 0;           // transition generation (composite order)
  ComputedTiming::Phase previousPhase = ComputedTiming::Phase::Idle;
  bool sentRun = false;
  void dispatchEventsForPhase();     // Transitions 2 §4 (transitionrun/start/end/cancel)
  void forgetOwner();

 protected:
  void timingUpdated() override { dispatchEventsForPhase(); }

 private:
  RefPtr<dom::Element> ownerKeep_;
};

}  // namespace web::style
