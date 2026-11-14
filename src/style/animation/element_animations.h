// Per-element animation state (dom::Element::animationData()): the animations whose effects target the element or
// its pseudo-elements, the CSS animations and transitions it owns per pseudo-element, and the per-recalc sampling state. Internal to style/animation.
#pragma once

#include <memory>
#include <vector>

#include "style/animation/animation.h"
#include "style/cascade.h"

namespace web::style {

class AnimationEngine;
class ComputedStyle;

// The state of one (element, pseudo-element) pair: the CSS animations and transitions it owns and the sampling state
// of one resolution. The element's own state is the ElementAnimations itself; ::before, ::after, ::marker and
// ::backdrop each get a slot of their own (style.md §10: every hook carries a PseudoId).
struct AnimationSlot {
  dom::PseudoId pseudo = dom::PseudoId::None;
  std::vector<RefPtr<CSSAnimation>> cssAnimations; // in animation-name order
  std::vector<RefPtr<CSSTransition>> transitions;  // the running transitions, one per property
  // CSS Transitions 1 §3: the after-change style of the last style change event (the before-change values of
  // properties without a running transition).
  std::shared_ptr<const ComputedStyle> lastAfterChange;
  // One resolution ("pass"): the interpolations handed to the cascade and the base style computed for them.
  ActiveInterpolations animationInterpolations, transitionInterpolations;
  bool sampledThisPass = false;
  std::shared_ptr<const ComputedStyle> passBase;

  CSSTransition* transitionFor(const PropertyKey&) const;
  void removeTransition(const CSSTransition&);
  void clearState() {
    cssAnimations.clear();
    transitions.clear();
    lastAfterChange.reset();
    passBase.reset();
  }
};

class ElementAnimations final : public RefCounted<ElementAnimations>, public AnimationSlot {
 public:
  static ElementAnimations* get(const dom::Element&);
  static ElementAnimations& ensure(dom::Element&);
  ~ElementAnimations() override;

  dom::Element* element = nullptr;
  AnimationEngine* engine = nullptr;               // the engine that tracks this data (null without one)
  std::vector<Animation*> animations;              // animations whose keyframe effect targets the element or a pseudo
  // Scroll-driven Animations 1 §4-§5: the scroll-timeline-name / view-timeline-name timelines this element declares.
  std::vector<std::pair<AtomicString, RefPtr<AnimationTimeline>>> namedTimelines;
  // The pseudo-element slots (stable addresses: interpolation samplers point at them).
  std::vector<std::unique_ptr<AnimationSlot>> pseudoSlots;

  AnimationSlot* slot(dom::PseudoId);
  AnimationSlot& ensureSlot(dom::PseudoId);
  void addAnimation(Animation&);
  void removeAnimation(Animation&);
  bool empty() const { return animations.empty() && cssAnimations.empty() && transitions.empty() && pseudoSlots.empty(); }
};

}  // namespace web::style
