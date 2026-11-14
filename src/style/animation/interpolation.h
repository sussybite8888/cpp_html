// Combining computed values (Web Animations 1 §5.3.? "animation types"; CSS Values 4 §3 "combining values"):
// interpolation, addition and accumulation of the computed CSSValue forms style produces. Internal to
// style/animation.
#pragma once

#include "css/values/css_value.h"
#include "style/animation/animation.h"

namespace web::style::animation {

using Value = RefPtr<const css::CSSValue>;

// a * wa + b * wb where the animation type allows it (null: not combinable).
Value combine(const PropertyKey&, const css::CSSValue& a, const css::CSSValue& b, double wa, double wb);
// Interpolation at `p` (CSS Values 4 §3.1): discrete (50% flip) when the values cannot be combined. Never null.
Value interpolateValues(const PropertyKey&, const css::CSSValue& a, const css::CSSValue& b, double p);
// Whether `a` and `b` interpolate smoothly (not discretely); CSS Transitions 1 §3 "transitionable".
bool isInterpolable(const PropertyKey&, const css::CSSValue& a, const css::CSSValue& b);
// Web Animations 1 §5.4.4 composite operations: `value` added to / accumulated onto `underlying`.
Value composite(const PropertyKey&, const css::CSSValue& underlying, const css::CSSValue& value, CompositeOperation);
// Web Animations 2 §5.4.3 iteration composite: `value` with `last` accumulated `count` times.
Value accumulateIterations(const PropertyKey&, const css::CSSValue& value, const css::CSSValue& last, double count);
// Animatable at all (Web Animations 1 §5.1; CSS Animations 1 §3: animation-*, transition-* and friends are not).
bool isAnimatable(const PropertyKey&);
// Discretely animatable only (animation type "discrete").
bool isDiscrete(const PropertyKey&);
// Display-like properties whose discrete step favours the non-`none` value (CSS Transitions 2 §3, Web Animations 1).
bool hasSpecialDiscreteStep(const PropertyKey&);

}  // namespace web::style::animation
