// AnimationEngine (HTML "update animations and send events", Web Animations 1 §4.3-§4.4, CSS Animations/Transitions)
// and interpolation (Web Animations 1 §5, CSS Values 4 §3). Declared by w0-style; owned by style-animations.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "style/animation/animation.h"
#include "style/cascade.h"

namespace web::style {

class ComputedStyle;
class StyleEngine;
class StyleResolverState;
class ElementAnimations;

class AnimationEngine {
 public:
  explicit AnimationEngine(StyleEngine& engine);
  ~AnimationEngine();
  AnimationEngine(const AnimationEngine&) = delete;
  AnimationEngine& operator=(const AnimationEngine&) = delete;
  void updateAnimations(double timelineTimeMs);  // HTML "update animations and send events"
  void updateCSSAnimations(dom::Element&, dom::Element::PseudoId, const ComputedStyle* oldStyle,
                           const ComputedStyle& newStyle);  // called from recalc
  void updateCSSTransitions(dom::Element&, dom::Element::PseudoId, const ComputedStyle& beforeChange,
                            const ComputedStyle& afterChange);
  const ActiveInterpolations* interpolationsFor(dom::Element&, dom::Element::PseudoId, CascadeOrigin) const;
  bool hasRunningAnimations() const;
  // Inside "update animations and send events", the animation events' listeners (script) are running.
  bool dispatchingEvents() const { return dispatching_; }
  std::optional<double> nextServiceTime() const;
  // --freeze-animations: scales the DocumentTimeline's time (0 freezes); not visible as animation.playbackRate.
  void setTimelineTimeScale(double scale) { timeScale_ = scale; }
  double timelineTimeScale() const { return timeScale_; }
  StyleEngine& engine() const { return engine_; }
  // ARCHITECTURE.md §8.4 steps 7 and 11: true when a scroll timeline snapshot changed after layout.
  bool snapshotScrollTimelines();
  std::vector<RefPtr<Animation>> getAnimations(dom::Document&);
  std::vector<RefPtr<Animation>> getAnimations(dom::Element&, bool subtree);
  DocumentTimeline& documentTimeline();

  // --- additions ---
  dom::Document& document() const;
  // The engine of `document` (null when it has no StyleEngine: documents without a browsing context).
  static AnimationEngine* from(const dom::Document&);
  // document.timeline for any document: the engine's timeline, else an inactive timeline kept per document.
  static DocumentTimeline& timelineFor(dom::Document&);
  // An animation whose state may affect rendering is serviced every frame while it needs ticks (play state not idle).
  void animationStateChanged(Animation&);
  void animationDestroyed(Animation&);
  void timelineAttached(AnimationTimeline&);
  void timelineDetached(AnimationTimeline&);
  // Queues an animation event for the next "update animations and send events" (scheduled time null: in queue order
  // after the timed ones, Web Animations 1 §4.4.? "pending animation event queue").
  void queueEvent(dom::EventTarget& target, RefPtr<dom::Event> event, std::optional<double> scheduledTime,
                  const Animation* source);
  // A rendering update is wanted (frames are produced only while something animates).
  void scheduleFrame();
  uint64_t nextSequence() { return ++sequence_; }
  // Restyles `element` (and its pseudo-elements) at the next opportunity: inside the frame (step 11) or at the next
  // one (step 7).
  void requestRestyle(dom::Element&);
  // Composite order (Web Animations 1 §5.4.1, CSS Animations 2 §4.1, CSS Transitions 2 §3.1).
  static bool compositeOrderLess(const Animation&, const Animation&);
  // The current value of a property for `element` (or its pseudo-element: state.pseudoId()) from its CSS animations
  // and script animations (the Animation origin): the effect stack sampled now. Used by transitions (before-change values) and commitStyles.
  RefPtr<const css::CSSValue> sampleStack(ElementAnimations&, const PropertyKey&, StyleResolverState&, bool transitions,
                                          const Animation* upTo = nullptr);
  // The style of `element` (or of its `pseudo`-element) without the Animation and Transition origins (CSS
  // Transitions 1 §3 "after-change style"), with or without @starting-style rules. For a pseudo-element `parent` is
  // the originating element's style.
  std::shared_ptr<const ComputedStyle> baseStyle(dom::Element&, const ComputedStyle* parent,
                                                 const ComputedStyle* layoutParent, bool startingStyle,
                                                 dom::PseudoId pseudo = dom::PseudoId::None);
  std::optional<double> timelineTime() const;
  uint64_t transitionGeneration() { return ++transitionGeneration_; }
  void releaseElementData(dom::Element&);
  // Recalc hook (contract change request for StyleEngine::updatePseudoStyles): `element`'s `pseudo`-element stopped
  // generating a box, which cancels the CSS animations and transitions it owns (CSS Animations 1 §3).
  void pseudoElementRemoved(dom::Element&, dom::PseudoId);
  // Marks the elements whose CSS animations or transitions started inside a recalc (they could not be restyled from
  // the recalc hook); true when there were any. Runs at step 11 and from getAnimations(); a forced style update after
  // it applies them.
  bool applyDeferredRestyles();

 private:
  struct PendingEvent {
    RefPtr<dom::EventTarget> target;
    RefPtr<dom::Event> event;
    std::optional<double> scheduledTime;
    RefPtr<const Animation> source;
    uint64_t order = 0;
  };
  void dispatchPendingEvents();
  static bool wrapperHeld(const PendingEvent&);
  void keepIfWrapperHeld(const PendingEvent&);
  void removeReplacedAnimations();
  void processDeferredRestyles();
  void commitPendingTasks();
  void pruneServiced();
  std::vector<RefPtr<Animation>> relevantAnimations(const std::function<bool(const Animation&)>& filter);

  StyleEngine& engine_;
  RefPtr<DocumentTimeline> timeline_;
  std::vector<RefPtr<Animation>> animations_;     // serviced animations, in no particular order
  std::vector<AnimationTimeline*> timelines_;     // attached timelines (raw: they detach when destroyed)
  std::vector<PendingEvent> events_;
  std::vector<RefPtr<dom::Element>> deferredRestyles_;
  std::vector<RefPtr<dom::Event>> keptEvents_;   // see dispatchPendingEvents
  std::vector<dom::Element*> elementsWithData_;
  double timeScale_ = 1;
  uint64_t sequence_ = 0, eventOrder_ = 0, transitionGeneration_ = 0;
  bool dispatching_ = false;
  bool inUpdate_ = false;
  bool inRecalcHook_ = false;   // inside updateCSSAnimations (called from the recalc walk)
  friend class ElementAnimations;
};

// Interpolates two computed values of a property at `progress` (Web Animations 1 §5.3); nullopt when the values are
// not interpolable (then the animation is discrete).
std::optional<RefPtr<const css::CSSValue>> interpolate(css::PropertyId, const css::CSSValue& from,
                                                       const css::CSSValue& to, double progress, StyleResolverState&);

}  // namespace web::style
