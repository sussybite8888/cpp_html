// Animation timing model types (Web Animations 1 §4.5-§4.8, CSS Easing 2). Declared by w0-style; owned by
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
};

struct Keyframe {
  std::optional<double> offset;
  RefPtr<const TimingFunction> easing;
  CompositeOperation composite{};
  std::vector<css::CSSPropertyValue> properties;
};

}  // namespace web::style
