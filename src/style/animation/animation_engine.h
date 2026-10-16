// AnimationEngine (HTML "update animations and send events", Web Animations 1 §4.3-§4.4, CSS Animations/Transitions)
// and interpolation (Web Animations 1 §5, CSS Values 4 §3). Declared by w0-style; owned by style-animations.
#pragma once

#include <optional>
#include <vector>

#include "style/animation/animation.h"
#include "style/cascade.h"

namespace web::style {

class ComputedStyle;
class StyleEngine;
class StyleResolverState;

class AnimationEngine {
 public:
  explicit AnimationEngine(StyleEngine& engine) : engine_(engine) {}
  void updateAnimations(double timelineTimeMs);  // HTML "update animations and send events"
  void updateCSSAnimations(dom::Element&, dom::Element::PseudoId, const ComputedStyle* oldStyle,
                           const ComputedStyle& newStyle);  // called from recalc
  void updateCSSTransitions(dom::Element&, dom::Element::PseudoId, const ComputedStyle& beforeChange,
                            const ComputedStyle& afterChange);
  const ActiveInterpolations* interpolationsFor(dom::Element&, dom::Element::PseudoId, CascadeOrigin) const;
  bool hasRunningAnimations() const;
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

 private:
  StyleEngine& engine_;
  RefPtr<DocumentTimeline> timeline_;
  std::vector<RefPtr<Animation>> animations_;
  double timeScale_ = 1;
};

// Interpolates two computed values of a property at `progress` (Web Animations 1 §5.3); nullopt when the values are
// not interpolable (then the animation is discrete).
std::optional<RefPtr<const css::CSSValue>> interpolate(css::PropertyId, const css::CSSValue& from,
                                                       const css::CSSValue& to, double progress, StyleResolverState&);

}  // namespace web::style
