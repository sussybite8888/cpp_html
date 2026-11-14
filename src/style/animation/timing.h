// Animation timing model types (Web Animations 1 §4.5-§4.10, CSS Easing 2). Declared by w0-style; owned by
// style-animations.
#pragma once

#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "base/string.h"
#include "css/om/property_value_set.h"

namespace web::style {

enum class FillMode : uint8_t { None, Forwards, Backwards, Both, Auto };
enum class PlaybackDirection : uint8_t { Normal, Reverse, Alternate, AlternateReverse };
enum class CompositeOperation : uint8_t { Replace, Add, Accumulate, Auto };
enum class IterationCompositeOperation : uint8_t { Replace, Accumulate };   // Web Animations 2 §5.4.3

// linear(), cubic-bezier(), steps() and the easing keywords (CSS Easing 2 §2-§4).
class TimingFunction : public RefCounted<TimingFunction> {
 public:
  enum class Type : uint8_t { Linear, LinearPoints, CubicBezier, Steps };
  virtual Type type() const = 0;
  virtual double evaluate(double fraction, bool beforeFlag) const = 0;
  virtual String serialize() const = 0;
};

struct EffectTiming {
  double delay = 0, endDelay = 0, iterationStart = 0, iterations = 1;
  std::optional<double> duration;  // ms; nullopt = auto
  FillMode fill = FillMode::Auto;
  PlaybackDirection direction{};
  RefPtr<const TimingFunction> easing;
};

struct ComputedTiming {
  std::optional<double> localTime, progress, currentIteration;
  double endTime = 0, activeDuration = 0;
  enum class Phase : uint8_t { Before, Active, After, Idle } phase = Phase::Idle;
  // Additions (Web Animations 1 §4.8-§4.10): the resolved iteration duration, active time, overall progress and the
  // directed progress (before easing); `goingForwards` is the current direction.
  double iterationDuration = 0;
  std::optional<double> activeTime, overallProgress, simpleProgress, directedProgress;
  bool goingForwards = true;
  FillMode resolvedFill = FillMode::None;
};

struct Keyframe {
  std::optional<double> offset;
  RefPtr<const TimingFunction> easing;
  CompositeOperation composite{};
  std::vector<css::CSSPropertyValue> properties;
  double computedOffset = 0;   // Web Animations 1 §5.3.3 "compute missing keyframe offsets"
  // The property values as script gave them (IDL attribute name, value text), for getKeyframes(); empty for
  // keyframes from @keyframes and transitions (their longhands serialize instead).
  std::vector<std::pair<String, String>> specified;
};

// Web Animations 1 §4.8-§4.10: the calculated timing of an effect with `timing` at `localTime`; `backwards` is the
// animation direction (the owning animation's playback rate is negative). `fill` Auto resolves to None.
ComputedTiming calculateTiming(const EffectTiming& timing, std::optional<double> localTime, bool backwards);

// CSS Easing 2 §2-§4: an <easing-function> parsed from text (the `easing` members of Web Animations); null when the
// text is not a valid easing function. serializeEasing gives the Web Animations serialization ("linear" for null).
RefPtr<const TimingFunction> parseEasing(const String& text);
String serializeEasing(const TimingFunction*);
// The linear easing shared by keyframes without one.
const RefPtr<const TimingFunction>& linearEasing();

}  // namespace web::style
