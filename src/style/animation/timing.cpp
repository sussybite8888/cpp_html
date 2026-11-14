// The timing model of an animation effect (Web Animations 1 §4.5-§4.10) and <easing-function> parsing for the Web
// Animations `easing` members (CSS Easing 2 §2-§4).
#include "style/animation/timing.h"

#include <cmath>
#include <limits>

#include "css/parser/parser_context.h"
#include "css/values/calc.h"
#include "style/types/animations.h"

namespace web::style {

namespace {

bool fillsBackwards(FillMode f) { return f == FillMode::Backwards || f == FillMode::Both; }
bool fillsForwards(FillMode f) { return f == FillMode::Forwards || f == FillMode::Both; }

double numberOf(const css::CSSValue* v, bool percentAsFraction) {
  if (!v) return 0;
  if (v->is<css::CSSNumericValue>()) {
    const auto& n = v->to<css::CSSNumericValue>();
    return n.unit() == css::Unit::Percentage && percentAsFraction ? n.value() / 100 : n.value();
  }
  if (v->is<css::CSSCalcValue>()) {
    std::optional<double> r = css::evaluateContextFree(v->to<css::CSSCalcValue>().root());
    const bool percent = v->to<css::CSSCalcValue>().type().percentHint.has_value() ||
                         v->to<css::CSSCalcValue>().type().exponents[css::CalcType::kPercent] == 1;
    return r ? (percent && percentAsFraction ? *r / 100 : *r) : 0;
  }
  return 0;
}

css::Keyword keywordOf(const css::CSSValue* v) {
  return v && v->is<css::CSSKeywordValue>() ? v->to<css::CSSKeywordValue>().keyword() : css::Keyword::Invalid;
}

// The items of a value as a flat sequence (a space list or a single value).
std::vector<const css::CSSValue*> itemsOf(const css::CSSValue& v) {
  std::vector<const css::CSSValue*> out;
  if (v.is<css::CSSValueList>()) {
    for (const auto& i : v.to<css::CSSValueList>().items()) out.push_back(i.get());
  } else {
    out.push_back(&v);
  }
  return out;
}

// CSS Easing 2: the easing function a parsed <easing-function> value denotes (the same mapping as the
// animation-timing-function builder, which needs a style state).
RefPtr<const TimingFunction> easingFromValue(const css::CSSValue& v) {
  using TF = CubicBezierTimingFunction;
  switch (keywordOf(&v)) {
    case css::Keyword::Ease: return TF::preset(TF::Preset::Ease);
    case css::Keyword::EaseIn: return TF::preset(TF::Preset::EaseIn);
    case css::Keyword::EaseOut: return TF::preset(TF::Preset::EaseOut);
    case css::Keyword::EaseInOut: return TF::preset(TF::Preset::EaseInOut);
    case css::Keyword::Linear: return linearEasing();
    case css::Keyword::StepStart: return makeRef<StepsTimingFunction>(1, StepsTimingFunction::Position::Start);
    case css::Keyword::StepEnd: return makeRef<StepsTimingFunction>(1, StepsTimingFunction::Position::End);
    default: break;
  }
  if (!v.is<css::CSSFunctionValue>()) return nullptr;
  const auto& f = v.to<css::CSSFunctionValue>();
  const auto& a = f.items();
  if (f.name() == css::FunctionName::CubicBezier && a.size() == 4) {
    return makeRef<TF>(numberOf(a[0].get(), false), numberOf(a[1].get(), false), numberOf(a[2].get(), false),
                       numberOf(a[3].get(), false));
  }
  if (f.name() == css::FunctionName::Steps && !a.empty()) {
    using P = StepsTimingFunction::Position;
    P p = P::End;
    switch (a.size() > 1 ? keywordOf(a[1].get()) : css::Keyword::End) {
      case css::Keyword::Start: p = P::Start; break;
      case css::Keyword::JumpStart: p = P::JumpStart; break;
      case css::Keyword::JumpEnd: p = P::JumpEnd; break;
      case css::Keyword::JumpBoth: p = P::JumpBoth; break;
      case css::Keyword::JumpNone: p = P::JumpNone; break;
      default: break;
    }
    const double n = numberOf(a[0].get(), false);
    if (!(n >= 1) || n > 1e6) return nullptr;
    return makeRef<StepsTimingFunction>(static_cast<int>(std::lround(n)), p);
  }
  if (f.name() == css::FunctionName::Linear) {
    std::vector<LinearPointsTimingFunction::Point> pts;
    for (const auto& stop : a) {
      if (!stop) return nullptr;
      std::vector<const css::CSSValue*> io = itemsOf(*stop);
      if (io.size() != 2) return nullptr;
      pts.push_back({numberOf(io[1], true), numberOf(io[0], false)});
    }
    if (pts.size() < 2) return nullptr;
    return makeRef<LinearPointsTimingFunction>(std::move(pts));
  }
  return nullptr;
}

}  // namespace

const RefPtr<const TimingFunction>& linearEasing() {
  static const RefPtr<const TimingFunction> kLinear = makeRef<LinearTimingFunction>();
  return kLinear;
}

RefPtr<const TimingFunction> parseEasing(const String& text) {
  css::ParserContext ctx;
  RefPtr<css::CSSPropertyValueSet> set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
  if (!set->setFromString(css::PropertyId::AnimationTimingFunction, AtomicString(), text.view(), false, ctx))
    return nullptr;
  const css::CSSPropertyValue* p = set->find(css::PropertyId::AnimationTimingFunction);
  if (!p || !p->value) return nullptr;
  const css::CSSValue* v = p->value.get();
  if (v->is<css::CSSValueList>()) {
    const auto& list = v->to<css::CSSValueList>();
    if (list.separator() != css::CSSValueList::Separator::Comma) return easingFromValue(*v);
    if (list.size() != 1) return nullptr;   // a list is not one easing function
    v = list.items()[0].get();
  }
  return v ? easingFromValue(*v) : nullptr;
}

String serializeEasing(const TimingFunction* f) { return f ? f->serialize() : String("linear"); }

// Web Animations 1 §4.8-§4.10.
ComputedTiming calculateTiming(const EffectTiming& t, std::optional<double> localTime, bool backwards) {
  ComputedTiming r;
  r.resolvedFill = t.fill == FillMode::Auto ? FillMode::None : t.fill;
  const double inf = std::numeric_limits<double>::infinity();
  // §4.5.? iteration duration (auto is zero for an effect on a monotonic timeline) and §4.8.1 active duration: zero
  // when either factor is zero (so 0 * infinity is 0).
  const double iterationDuration = std::max(0.0, t.duration.value_or(0));
  const double iterations = std::isnan(t.iterations) ? 1 : std::max(0.0, t.iterations);
  r.iterationDuration = iterationDuration;
  r.activeDuration = iterationDuration == 0 || iterations == 0 ? 0 : iterationDuration * iterations;
  // §4.5.2 end time.
  r.endTime = std::max(t.delay + r.activeDuration + t.endDelay, 0.0);
  if (std::isnan(r.endTime)) r.endTime = 0;
  r.localTime = localTime;
  if (!localTime) return r;
  // §4.8.2 animation effect phases: the before-active and active-after boundary times.
  const double beforeActive = std::max(std::min(t.delay, r.endTime), 0.0);
  const double activeAfter = std::max(std::min(t.delay + r.activeDuration, r.endTime), 0.0);
  const double lt = *localTime;
  if (lt < beforeActive || (backwards && lt == beforeActive)) r.phase = ComputedTiming::Phase::Before;
  else if (lt > activeAfter || (!backwards && lt == activeAfter)) r.phase = ComputedTiming::Phase::After;
  else r.phase = ComputedTiming::Phase::Active;
  // §4.8.3.1 active time.
  switch (r.phase) {
    case ComputedTiming::Phase::Before:
      if (fillsBackwards(r.resolvedFill)) r.activeTime = std::max(lt - t.delay, 0.0);
      break;
    case ComputedTiming::Phase::Active: r.activeTime = lt - t.delay; break;
    case ComputedTiming::Phase::After:
      if (fillsForwards(r.resolvedFill)) r.activeTime = std::max(std::min(lt - t.delay, r.activeDuration), 0.0);
      break;
    case ComputedTiming::Phase::Idle: break;
  }
  if (!r.activeTime) return r;
  // §4.8.3.2 overall progress.
  double overall;
  if (iterationDuration == 0) overall = r.phase == ComputedTiming::Phase::Before ? 0 : iterations;
  else overall = *r.activeTime / iterationDuration;
  overall += t.iterationStart;
  r.overallProgress = overall;
  // §4.8.3.3 simple iteration progress.
  double simple = std::isinf(overall) ? std::fmod(t.iterationStart, 1.0) : std::fmod(overall, 1.0);
  if (simple == 0 && (r.phase == ComputedTiming::Phase::Active || r.phase == ComputedTiming::Phase::After) &&
      *r.activeTime == r.activeDuration && iterations != 0) {
    simple = 1;
  }
  r.simpleProgress = simple;
  // §4.8.4 current iteration.
  double current;
  if (r.phase == ComputedTiming::Phase::After && std::isinf(iterations)) current = inf;
  else if (simple == 1) current = std::floor(overall) - 1;
  else current = std::floor(overall);
  r.currentIteration = current;
  // §4.9.1 directed progress.
  bool forwards = true;
  switch (t.direction) {
    case PlaybackDirection::Normal: forwards = true; break;
    case PlaybackDirection::Reverse: forwards = false; break;
    case PlaybackDirection::Alternate:
    case PlaybackDirection::AlternateReverse: {
      bool even = std::isinf(current) || std::fmod(current, 2.0) == 0;
      forwards = t.direction == PlaybackDirection::Alternate ? even : !even;
      break;
    }
  }
  r.goingForwards = forwards;
  const double directed = forwards ? simple : 1 - simple;
  r.directedProgress = directed;
  // §4.10.1 transformed progress, with the before flag.
  const bool beforeFlag = (r.phase == ComputedTiming::Phase::Before && forwards) ||
                          (r.phase == ComputedTiming::Phase::After && !forwards);
  double progress = t.easing ? t.easing->evaluate(directed, beforeFlag) : directed;
  // Hostile easing parameters can overflow (a 1e308 control point far outside [0, 1]): keep the progress finite.
  if (std::isnan(progress)) progress = directed;
  r.progress = std::clamp(progress, -1e9, 1e9);
  return r;
}

}  // namespace web::style
