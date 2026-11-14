// Per-element animation state (dom::Element::animationData()): the animations whose effects target the element, the
// CSS animations and transitions it owns, and the per-recalc sampling state. Internal to style/animation.
#pragma once

#include <memory>
#include <vector>

#include "style/animation/animation.h"
#include "style/cascade.h"

namespace web::style {

class AnimationEngine;
class ComputedStyle;

class ElementAnimations final : public RefCounted<ElementAnimations> {
 public:
  static ElementAnimations* get(const dom::Element&);
  static ElementAnimations& ensure(dom::Element&);
  ~ElementAnimations() override;

  dom::Element* element = nullptr;
  AnimationEngine* engine = nullptr;               // the engine that tracks this data (null without one)
  std::vector<Animation*> animations;              // animations whose keyframe effect targets the element
  std::vector<RefPtr<CSSAnimation>> cssAnimations; // in animation-name order
  std::vector<RefPtr<CSSTransition>> transitions;  // the running transitions, one per property
  // CSS Transitions 1 §3: the after-change style of the last style change event (the before-change values of
  // properties without a running transition).
  std::shared_ptr<const ComputedStyle> lastAfterChange;
  // One resolution ("pass"): the interpolations handed to the cascade and the base style computed for them.
  ActiveInterpolations animationInterpolations, transitionInterpolations;
  bool sampledThisPass = false;
  std::shared_ptr<const ComputedStyle> passBase;
  // Scroll-driven Animations 1 §4-§5: the scroll-timeline-name / view-timeline-name timelines this element declares.
  std::vector<std::pair<AtomicString, RefPtr<AnimationTimeline>>> namedTimelines;

  void addAnimation(Animation&);
  void removeAnimation(Animation&);
  CSSTransition* transitionFor(const PropertyKey&) const;
  void removeTransition(const CSSTransition&);
  bool empty() const { return animations.empty() && cssAnimations.empty() && transitions.empty(); }
};

}  // namespace web::style
