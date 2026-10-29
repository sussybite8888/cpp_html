// Timing functions (CSS Easing 1 §2.2-§2.3, Easing 2 §2.2) and animation-list equality.
#include "style/types/animations.h"

#include <algorithm>
#include <cmath>

#include "css/om/serialize.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"

namespace web::style {

namespace {

String num(double d) { return css::serializeNumber(d); }

// CSS Easing 1 §2.2: x(t) = 3(1-t)^2 t x1 + 3(1-t) t^2 x2 + t^3 solved for t by Newton's method with a bisection
// fallback (the same scheme as Blink's UnitBezier), then y(t).
struct Bezier {
  double ax, bx, cx, ay, by, cy;
  Bezier(double x1, double y1, double x2, double y2) {
    cx = 3 * x1, bx = 3 * (x2 - x1) - cx, ax = 1 - cx - bx;
    cy = 3 * y1, by = 3 * (y2 - y1) - cy, ay = 1 - cy - by;
  }
  double sx(double t) const { return ((ax * t + bx) * t + cx) * t; }
  double sy(double t) const { return ((ay * t + by) * t + cy) * t; }
  double dx(double t) const { return (3 * ax * t + 2 * bx) * t + cx; }
  double solveX(double x) const {
    double t = x;
    for (int i = 0; i < 8; ++i) {   // Newton
      double err = sx(t) - x;
      if (std::fabs(err) < 1e-7) return t;
      double d = dx(t);
      if (std::fabs(d) < 1e-6) break;
      t -= err / d;
    }
    double lo = 0, hi = 1;
    t = x;
    if (t < lo) return lo;
    if (t > hi) return hi;
    while (lo < hi) {   // bisection
      double v = sx(t);
      if (std::fabs(v - x) < 1e-7) return t;
      (x > v ? lo : hi) = t;
      t = (hi - lo) / 2 + lo;
      if (hi - lo < 1e-12) break;
    }
    return t;
  }
};

}  // namespace

// CSS Easing 2 §2.2.1 "linear easing function output": find the surrounding points; extrapolate with the first / last
// segment outside the range; equal inputs jump (the later point wins after the input, the earlier before it).
double LinearPointsTimingFunction::evaluate(double x, bool) const {
  if (points_.empty()) return x;
  if (points_.size() == 1) return points_[0].output;
  size_t i = 0;   // the last point whose input <= x (the first segment when x is before all)
  while (i + 1 < points_.size() && points_[i + 1].input <= x) ++i;
  size_t a = i, b = i + 1;
  if (b >= points_.size()) a = points_.size() - 2, b = points_.size() - 1;   // after the last point
  if (x < points_.front().input) a = 0, b = 1;
  double dx = points_[b].input - points_[a].input;
  if (dx == 0) return points_[b].output;
  return points_[a].output + (points_[b].output - points_[a].output) * (x - points_[a].input) / dx;
}

String LinearPointsTimingFunction::serialize() const {
  std::string s = "linear(";
  for (size_t i = 0; i < points_.size(); ++i) {
    if (i) s += ", ";
    s += num(points_[i].output).toUtf8() + " " + num(points_[i].input * 100).toUtf8() + "%";
  }
  return String::fromUtf8(s + ")");
}

RefPtr<const CubicBezierTimingFunction> CubicBezierTimingFunction::preset(Preset p) {
  static const RefPtr<const CubicBezierTimingFunction> kEase = makeRef<CubicBezierTimingFunction>(0.25, 0.1, 0.25, 1, Preset::Ease);
  static const RefPtr<const CubicBezierTimingFunction> kIn = makeRef<CubicBezierTimingFunction>(0.42, 0, 1, 1, Preset::EaseIn);
  static const RefPtr<const CubicBezierTimingFunction> kOut = makeRef<CubicBezierTimingFunction>(0, 0, 0.58, 1, Preset::EaseOut);
  static const RefPtr<const CubicBezierTimingFunction> kInOut = makeRef<CubicBezierTimingFunction>(0.42, 0, 0.58, 1, Preset::EaseInOut);
  switch (p) {
    case Preset::EaseIn: return kIn;
    case Preset::EaseOut: return kOut;
    case Preset::EaseInOut: return kInOut;
    default: return kEase;
  }
}

// CSS Easing 1 §2.2 with the extension outside [0, 1] Chrome uses (the tangent at the nearest end point).
double CubicBezierTimingFunction::evaluate(double x, bool) const {
  if (x < 0 || x > 1) {
    const bool low = x < 0;
    double slope;
    if (low) slope = x1_ > 0 ? y1_ / x1_ : (y1_ == 0 && x2_ > 0 ? y2_ / x2_ : 0);
    else slope = x2_ < 1 ? (1 - y2_) / (1 - x2_) : (y2_ == 1 && x1_ < 1 ? (1 - y1_) / (1 - x1_) : 0);
    return low ? slope * x : 1 + slope * (x - 1);
  }
  Bezier b(x1_, y1_, x2_, y2_);
  return b.sy(b.solveX(x));
}

String CubicBezierTimingFunction::serialize() const {
  switch (preset_) {
    case Preset::Ease: return String("ease");
    case Preset::EaseIn: return String("ease-in");
    case Preset::EaseOut: return String("ease-out");
    case Preset::EaseInOut: return String("ease-in-out");
    case Preset::Custom: break;
  }
  return String::fromUtf8("cubic-bezier(" + num(x1_).toUtf8() + ", " + num(y1_).toUtf8() + ", " + num(x2_).toUtf8() + ", " +
                          num(y2_).toUtf8() + ")");
}

// CSS Easing 1 §2.3 "step easing function output" (jump-* positions, the before flag for the boundary at jumps).
double StepsTimingFunction::evaluate(double x, bool beforeFlag) const {
  const bool start = position_ == Position::Start || position_ == Position::JumpStart || position_ == Position::JumpBoth;
  const int jumps = position_ == Position::JumpBoth ? steps_ + 1 : position_ == Position::JumpNone ? steps_ - 1 : steps_;
  double currentStep = std::floor(x * steps_);
  if (start) currentStep += 1;
  if (x >= 0 && std::fmod(x * steps_, 1.0) == 0 && beforeFlag) currentStep -= 1;   // on a jump, "before" is the previous step
  if (x >= 0 && currentStep < 0) currentStep = 0;
  if (x < 0 && std::fabs(x * steps_) > 0 && currentStep < 0) currentStep = std::min(currentStep, 0.0) ;
  if (x >= 0 && currentStep > jumps) currentStep = jumps;
  if (jumps <= 0) return x >= 1 ? 1 : 0;
  return currentStep / jumps;
}

String StepsTimingFunction::serialize() const {
  std::string s = "steps(" + std::to_string(steps_);
  switch (position_) {
    case Position::Start: s += ", start"; break;
    case Position::End: break;
    case Position::JumpStart: s += ", jump-start"; break;
    case Position::JumpEnd: break;
    case Position::JumpBoth: s += ", jump-both"; break;
    case Position::JumpNone: s += ", jump-none"; break;
  }
  return String::fromUtf8(s + ")");
}

RefPtr<const TimingFunction> initialTimingFunction() { return CubicBezierTimingFunction::preset(CubicBezierTimingFunction::Preset::Ease); }

RefPtr<const css::CSSValue> timingFunctionValue(const TimingFunction& f) {
  using FN = css::FunctionName;
  auto n = [](double d) -> RefPtr<const css::CSSValue> { return css::CSSNumericValue::create(d, css::Unit::Number); };
  switch (f.type()) {
    case TimingFunction::Type::Linear: return computedKeyword(css::Keyword::Linear);
    case TimingFunction::Type::CubicBezier: {
      const auto& c = static_cast<const CubicBezierTimingFunction&>(f);
      switch (c.presetKind()) {
        case CubicBezierTimingFunction::Preset::Ease: return computedKeyword(css::Keyword::Ease);
        case CubicBezierTimingFunction::Preset::EaseIn: return computedKeyword(css::Keyword::EaseIn);
        case CubicBezierTimingFunction::Preset::EaseOut: return computedKeyword(css::Keyword::EaseOut);
        case CubicBezierTimingFunction::Preset::EaseInOut: return computedKeyword(css::Keyword::EaseInOut);
        case CubicBezierTimingFunction::Preset::Custom: break;
      }
      return css::CSSFunctionValue::create(FN::CubicBezier, {n(c.x1()), n(c.y1()), n(c.x2()), n(c.y2())});
    }
    case TimingFunction::Type::Steps: {
      const auto& st = static_cast<const StepsTimingFunction&>(f);
      css::CSSValueVector items{n(st.steps())};
      switch (st.position()) {
        case StepsTimingFunction::Position::Start: items.push_back(computedKeyword(css::Keyword::Start)); break;
        case StepsTimingFunction::Position::JumpStart: items.push_back(computedKeyword(css::Keyword::JumpStart)); break;
        case StepsTimingFunction::Position::JumpBoth: items.push_back(computedKeyword(css::Keyword::JumpBoth)); break;
        case StepsTimingFunction::Position::JumpNone: items.push_back(computedKeyword(css::Keyword::JumpNone)); break;
        default: break;
      }
      return css::CSSFunctionValue::create(FN::Steps, std::move(items));
    }
    case TimingFunction::Type::LinearPoints: {
      css::CSSValueVector items;
      for (const auto& p : static_cast<const LinearPointsTimingFunction&>(f).points())
        items.push_back(css::CSSValueList::create(css::CSSValueList::Separator::Space,
                                                  {n(p.output), css::CSSNumericValue::create(p.input * 100, css::Unit::Percentage)}));
      return css::CSSFunctionValue::create(FN::Linear, std::move(items));
    }
  }
  return computedKeyword(css::Keyword::Ease);
}

bool timingFunctionsEqual(const TimingFunction* a, const TimingFunction* b) {
  if (a == b) return true;
  if (!a || !b || a->type() != b->type()) return false;
  switch (a->type()) {
    case TimingFunction::Type::Linear: return true;
    case TimingFunction::Type::CubicBezier: {
      auto& x = static_cast<const CubicBezierTimingFunction&>(*a);
      auto& y = static_cast<const CubicBezierTimingFunction&>(*b);
      return x.x1() == y.x1() && x.y1() == y.y1() && x.x2() == y.x2() && x.y2() == y.y2() && x.presetKind() == y.presetKind();
    }
    case TimingFunction::Type::Steps: {
      auto& x = static_cast<const StepsTimingFunction&>(*a);
      auto& y = static_cast<const StepsTimingFunction&>(*b);
      return x.steps() == y.steps() && x.position() == y.position();
    }
    case TimingFunction::Type::LinearPoints: {
      auto& x = static_cast<const LinearPointsTimingFunction&>(*a).points();
      auto& y = static_cast<const LinearPointsTimingFunction&>(*b).points();
      if (x.size() != y.size()) return false;
      for (size_t i = 0; i < x.size(); ++i)
        if (x[i].input != y[i].input || x[i].output != y[i].output) return false;
      return true;
    }
  }
  return false;
}

namespace {
bool timingListsEqual(const std::vector<RefPtr<const TimingFunction>>& a, const std::vector<RefPtr<const TimingFunction>>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (!timingFunctionsEqual(a[i].get(), b[i].get())) return false;
  return true;
}
}  // namespace

TimingFunctionList TimingFunctionList::initial() { return TimingFunctionList{{initialTimingFunction()}}; }
bool TimingFunctionList::operator==(const TimingFunctionList& o) const { return timingListsEqual(list, o.list); }

bool TransitionList::operator==(const TransitionList& o) const {
  return properties == o.properties && durations == o.durations && delays == o.delays && behaviors == o.behaviors &&
         timingListsEqual(timingFunctions, o.timingFunctions);
}

bool AnimationList::operator==(const AnimationList& o) const {
  return names == o.names && durations == o.durations && delays == o.delays && iterationCounts == o.iterationCounts &&
         directions == o.directions && fillModes == o.fillModes && playStates == o.playStates &&
         compositions == o.compositions && timelines == o.timelines && rangeStarts == o.rangeStarts &&
         rangeEnds == o.rangeEnds && timingListsEqual(timingFunctions, o.timingFunctions);
}

}  // namespace web::style

namespace web::style {

TransitionList TransitionList::of(const ComputedStyle& s) {
  TransitionList t;
  t.properties = s.transitionProperty();
  t.durations = s.transitionDuration();
  t.delays = s.transitionDelay();
  t.timingFunctions = s.transitionTimingFunction().list;
  t.behaviors = s.transitionBehavior();
  return t;
}

AnimationList AnimationList::of(const ComputedStyle& s) {
  AnimationList a;
  a.names = s.animationName();
  a.durations = s.animationDuration();
  a.delays = s.animationDelay();
  a.timingFunctions = s.animationTimingFunction().list;
  a.iterationCounts = s.animationIterationCount();
  a.directions = s.animationDirection();
  a.fillModes = s.animationFillMode();
  a.playStates = s.animationPlayState();
  a.compositions = s.animationComposition();
  a.timelines = s.animationTimeline();
  a.rangeStarts = s.animationRangeStart();
  a.rangeEnds = s.animationRangeEnd();
  return a;
}

}  // namespace web::style
