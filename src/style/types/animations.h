// Timing functions and the animation / transition lists (CSS Easing 2, CSS Animations 1/2, CSS Transitions 1/2).
// Owned by props-effects-animation. The abstract TimingFunction is declared in animation/timing.h (style-animations).
#pragma once

#include <limits>
#include <optional>
#include <vector>

#include "style/animation/scroll_timeline_source.h"
#include "style/animation/timing.h"
#include "style/style_types.h"

namespace web::style {

class ComputedStyle;

// <easing-function> implementations (CSS Easing 2 §2-§4). `evaluate(fraction, beforeFlag)` is the output progress for
// an input progress; `serialize()` is Chrome's computed-value form.
class LinearTimingFunction final : public TimingFunction {
 public:
  Type type() const override { return Type::Linear; }
  double evaluate(double fraction, bool) const override { return fraction; }
  String serialize() const override { return String("linear"); }
};

// linear(<stop>, ...): the piecewise-linear easing function of Easing 2 §2.2 (stops carry resolved input progress).
class LinearPointsTimingFunction final : public TimingFunction {
 public:
  struct Point { double input, output; };
  explicit LinearPointsTimingFunction(std::vector<Point> points) : points_(std::move(points)) {}
  Type type() const override { return Type::LinearPoints; }
  double evaluate(double fraction, bool beforeFlag) const override;
  String serialize() const override;
  const std::vector<Point>& points() const { return points_; }

 private:
  std::vector<Point> points_;
};

class CubicBezierTimingFunction final : public TimingFunction {
 public:
  enum class Preset : uint8_t { Ease, EaseIn, EaseOut, EaseInOut, Custom };
  CubicBezierTimingFunction(double x1, double y1, double x2, double y2, Preset p = Preset::Custom)
      : x1_(x1), y1_(y1), x2_(x2), y2_(y2), preset_(p) {}
  static RefPtr<const CubicBezierTimingFunction> preset(Preset);
  Type type() const override { return Type::CubicBezier; }
  double evaluate(double fraction, bool beforeFlag) const override;
  String serialize() const override;
  double x1() const { return x1_; }
  double y1() const { return y1_; }
  double x2() const { return x2_; }
  double y2() const { return y2_; }
  Preset presetKind() const { return preset_; }

 private:
  double x1_, y1_, x2_, y2_;
  Preset preset_;
};

class StepsTimingFunction final : public TimingFunction {
 public:
  // Start / End are the legacy spellings Chrome keeps distinct from jump-start / jump-end when serializing.
  enum class Position : uint8_t { Start, End, JumpStart, JumpEnd, JumpBoth, JumpNone };
  StepsTimingFunction(int steps, Position p) : steps_(steps), position_(p) {}
  Type type() const override { return Type::Steps; }
  double evaluate(double fraction, bool beforeFlag) const override;
  String serialize() const override;
  int steps() const { return steps_; }
  Position position() const { return position_; }

 private:
  int steps_;
  Position position_;
};

RefPtr<const TimingFunction> initialTimingFunction();   // ease
// The computed value of a timing function as a css::CSSValue (keyword or function), matching serialize().
RefPtr<const css::CSSValue> timingFunctionValue(const TimingFunction&);
bool timingFunctionsEqual(const TimingFunction* a, const TimingFunction* b);

// transition-timing-function / animation-timing-function: a list compared by value.
struct TimingFunctionList {
  std::vector<RefPtr<const TimingFunction>> list;
  static TimingFunctionList initial();
  bool operator==(const TimingFunctionList&) const;
};

// CSS Transitions 1 §2.1 transition-property items.
struct TransitionProperty {
  enum class Kind : uint8_t { All, None, Property, Custom, Unknown } kind = Kind::All;
  css::PropertyId id = css::PropertyId::Invalid;
  AtomicString name;   // Custom (--x) and Unknown identifiers
  bool operator==(const TransitionProperty&) const = default;
};
enum class TransitionBehavior : uint8_t { Normal, AllowDiscrete };

// The five transition-* longhands (each an independent list); item i of a shorter list is list[i % size]
// (Transitions 1 §2: lists repeat to the length of transition-property).
struct TransitionList {
  std::vector<TransitionProperty> properties{TransitionProperty{}};
  std::vector<double> durations{0};   // seconds
  std::vector<double> delays{0};
  std::vector<RefPtr<const TimingFunction>> timingFunctions{initialTimingFunction()};
  std::vector<TransitionBehavior> behaviors{TransitionBehavior::Normal};
  size_t size() const { return properties.size(); }
  double duration(size_t i) const { return durations[i % durations.size()]; }
  double delay(size_t i) const { return delays[i % delays.size()]; }
  const TimingFunction& timing(size_t i) const { return *timingFunctions[i % timingFunctions.size()]; }
  TransitionBehavior behavior(size_t i) const { return behaviors[i % behaviors.size()]; }
  bool operator==(const TransitionList&) const;
  static TransitionList of(const ComputedStyle&);   // assembled from the transition-* fields
};

// animation-timeline items (Scroll-driven Animations 1 §4.2, §5.2).
struct TimelineRef {
  enum class Kind : uint8_t { Auto, None, Named, Scroll, View } kind = Kind::Auto;
  enum class Scroller : uint8_t { Nearest, Root, Self } scroller = Scroller::Nearest;
  AtomicString name;           // Named: the <dashed-ident>
  Axis axis = Axis::Block;     // Scroll / View
  Length insetStart, insetEnd; // View: view(<axis> <'view-timeline-inset'>), auto = the scroll-padding
  bool operator==(const TimelineRef&) const = default;
};

// animation-range-start / -end items (Scroll-driven Animations 1 §6.1).
struct RangeOffset {
  enum class Name : uint8_t { None, Cover, Contain, Entry, Exit, EntryCrossing, ExitCrossing } name = Name::None;
  bool normal = true;          // the `normal` keyword (no offset at all)
  Length offset = Length::percent(0);
  bool operator==(const RangeOffset&) const = default;
};

enum class AnimationPlayState : uint8_t { Running, Paused };
inline constexpr double kInfiniteIterations = std::numeric_limits<double>::infinity();

// animation-* longhands (each an independent list repeated to the length of animation-name, Animations 1 §3).
struct AnimationList {
  struct Name {
    bool none = true;
    AtomicString name;
    bool isString = false;   // written as a <string> that spells "none"
    bool operator==(const Name&) const = default;
  };
  std::vector<Name> names{Name{}};
  std::vector<std::optional<double>> durations{std::nullopt};   // seconds; nullopt = auto
  std::vector<double> delays{0};
  std::vector<RefPtr<const TimingFunction>> timingFunctions{initialTimingFunction()};
  std::vector<double> iterationCounts{1};
  std::vector<PlaybackDirection> directions{PlaybackDirection::Normal};
  std::vector<FillMode> fillModes{FillMode::None};
  std::vector<AnimationPlayState> playStates{AnimationPlayState::Running};
  std::vector<CompositeOperation> compositions{CompositeOperation::Replace};
  std::vector<TimelineRef> timelines{TimelineRef{}};
  std::vector<RangeOffset> rangeStarts{RangeOffset{}};
  std::vector<RangeOffset> rangeEnds{RangeOffset{}};
  size_t size() const { return names.size(); }
  template <class T>
  static const T& at(const std::vector<T>& v, size_t i) { return v[i % v.size()]; }
  bool operator==(const AnimationList&) const;
  static AnimationList of(const ComputedStyle&);    // assembled from the animation-* fields
};

}  // namespace web::style
