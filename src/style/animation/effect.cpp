// AnimationEffect and KeyframeEffect (Web Animations 1 §4.5-§4.10 timing, §5.3 keyframes, §5.4 the effect value),
// and the per-element animation data.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

#include "css/properties/property_registry.h"
#include "dom/document.h"
#include "style/animation/animation_engine.h"
#include "style/animation/element_animations.h"
#include "style/animation/interpolation.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"

namespace web::style {

String PropertyKey::name() const {
  if (id == css::PropertyId::Variable) return custom.string();
  std::string_view n = css::cssomPropertyName(id);
  return String::fromUtf8(std::string(n));
}

// --- ElementAnimations ---------------------------------------------------------------------------------------------

ElementAnimations* ElementAnimations::get(const dom::Element& e) { return static_cast<ElementAnimations*>(e.animationData()); }

ElementAnimations& ElementAnimations::ensure(dom::Element& e) {
  if (ElementAnimations* d = get(e)) return *d;
  RefPtr<ElementAnimations> d = makeRef<ElementAnimations>();
  d->element = &e;
  ElementAnimations* raw = d.get();
  e.setAnimationData(std::move(d));
  return *raw;
}

ElementAnimations::~ElementAnimations() {
  if (engine && element) engine->releaseElementData(*element);
}

void ElementAnimations::addAnimation(Animation& a) {
  if (std::find(animations.begin(), animations.end(), &a) == animations.end()) animations.push_back(&a);
}

void ElementAnimations::removeAnimation(Animation& a) {
  animations.erase(std::remove(animations.begin(), animations.end(), &a), animations.end());
}

AnimationSlot* ElementAnimations::slot(dom::PseudoId pseudo) {
  if (pseudo == dom::PseudoId::None) return this;
  for (const auto& s : pseudoSlots)
    if (s->pseudo == pseudo) return s.get();
  return nullptr;
}

AnimationSlot& ElementAnimations::ensureSlot(dom::PseudoId pseudo) {
  if (AnimationSlot* s = slot(pseudo)) return *s;
  pseudoSlots.push_back(std::make_unique<AnimationSlot>());
  pseudoSlots.back()->pseudo = pseudo;
  return *pseudoSlots.back();
}

CSSTransition* AnimationSlot::transitionFor(const PropertyKey& p) const {
  for (const auto& t : transitions) {
    if (t->transitionProperty == p.id && (p.id != css::PropertyId::Variable || t->customProperty == p.custom)) return t.get();
  }
  return nullptr;
}

void AnimationSlot::removeTransition(const CSSTransition& t) {
  transitions.erase(std::remove_if(transitions.begin(), transitions.end(), [&](const RefPtr<CSSTransition>& x) { return x.get() == &t; }),
                    transitions.end());
}

// --- AnimationEffect -----------------------------------------------------------------------------------------------

AnimationEffect::~AnimationEffect() = default;

void AnimationEffect::setTiming(EffectTiming t) {
  timing_ = std::move(t);
  timingChanged();
}

void AnimationEffect::timingChanged() {
  if (!animation_) return;
  ExceptionState ignored;
  // Web Animations 1 §6.5.? "updateTiming": the owning animation's finished state and the target's style follow.
  animation_->timelineTicked();
  animation_->markTargetDirty();
}

std::optional<double> AnimationEffect::localTime() const {
  return animation_ ? animation_->currentTime() : std::nullopt;   // §4.6.1
}

// Web Animations 2 §4.4.1 "normalize specified timing": on a progress-based timeline every time is a percentage of
// the timeline duration; an auto iteration duration fills what the delays leave.
EffectTiming AnimationEffect::normalizedTiming() const {
  EffectTiming t = timing_;
  AnimationTimeline* timeline = animation_ ? animation_->timeline() : nullptr;
  std::optional<double> timelineDuration = timeline ? timeline->duration() : std::nullopt;
  if (!timelineDuration) {
    if (!t.duration) t.duration = 0;   // §4.5.? auto is zero on a monotonic timeline
    return t;
  }
  double total = *timelineDuration;
  if (animation_) {
    const TimelineRange r = animation_->resolvedRange();
    total = std::max(0.0, r.end - r.start);
  }
  const double iterations = std::isfinite(t.iterations) ? t.iterations : 0;
  if (t.duration) {
    const double end = t.delay + *t.duration * iterations + t.endDelay;
    if (end > 0 && std::isfinite(end)) {
      const double scale = total / end;
      t.delay *= scale, t.endDelay *= scale, *t.duration *= scale;
    } else {
      t.delay = t.endDelay = 0;
      t.duration = 0;
    }
  } else {
    // Delays given in time units have no meaning on a progress timeline (Chrome treats them as zero).
    t.delay = t.endDelay = 0;
    t.duration = iterations > 0 ? total / iterations : 0;
  }
  return t;
}

ComputedTiming AnimationEffect::computedTiming() const {
  const bool backwards = animation_ && animation_->playbackRate() < 0;
  return calculateTiming(normalizedTiming(), localTime(), backwards);
}

// §4.6.? "in play": active phase with a playing animation; "current": in play, or before phase with a forward rate, or
// after phase with a backward rate; "in effect": active time resolved.
bool AnimationEffect::isInPlay() const {
  return animation_ && computedTiming().phase == ComputedTiming::Phase::Active &&
         animation_->playState() != Animation::PlayState::Finished;
}

bool AnimationEffect::isCurrent() const {
  if (!animation_) return false;
  ComputedTiming t = computedTiming();
  if (t.phase == ComputedTiming::Phase::Active && animation_->playState() != Animation::PlayState::Finished) return true;
  const double rate = animation_->effectivePlaybackRate();
  if (t.phase == ComputedTiming::Phase::Before && rate > 0) return true;
  if (t.phase == ComputedTiming::Phase::After && rate < 0) return true;
  return animation_->playState() == Animation::PlayState::Paused && t.phase != ComputedTiming::Phase::Idle &&
         t.phase != ComputedTiming::Phase::After;
}

bool AnimationEffect::isInEffect() const { return computedTiming().activeTime.has_value(); }

// --- KeyframeEffect ------------------------------------------------------------------------------------------------

KeyframeEffect::KeyframeEffect(dom::Element* target, dom::Element::PseudoId pseudo, std::vector<Keyframe> k, EffectTiming t)
    : target_(target), pseudo_(pseudo), keyframes_(std::move(k)) {
  timing_ = std::move(t);
  rebuildProperties();
}

KeyframeEffect::~KeyframeEffect() = default;

void KeyframeEffect::rebuildProperties() {
  properties_.clear();
  sets_.assign(keyframes_.size(), nullptr);
  cache_.clear();
  ++version_;
  for (const Keyframe& k : keyframes_) {
    for (const css::CSSPropertyValue& v : k.properties) {
      PropertyKey key{v.id, v.id == css::PropertyId::Variable ? v.customName : AtomicString()};
      if (!animation::isAnimatable(key)) continue;
      if (std::find(properties_.begin(), properties_.end(), key) == properties_.end()) properties_.push_back(key);
    }
  }
}

bool KeyframeEffect::affects(const PropertyKey& p) const {
  return std::find(properties_.begin(), properties_.end(), p) != properties_.end();
}

void KeyframeEffect::targetWillChange() {
  if (animation_) animation_->markTargetDirty();
  if (animation_ && target_) {
    if (ElementAnimations* d = ElementAnimations::get(*target_)) d->removeAnimation(*animation_);
  }
}

void KeyframeEffect::setAnimation(Animation* a) {
  if (a == animation_) return;
  targetWillChange();
  animation_ = a;
  if (animation_ && target_) ElementAnimations::ensure(*target_).addAnimation(*animation_);
  if (animation_) animation_->markTargetDirty();
}

void KeyframeEffect::setTarget(dom::Element* target) {
  if (target == target_.get()) return;
  targetWillChange();
  target_ = target;
  cache_.clear();
  ++version_;
  if (animation_ && target_) ElementAnimations::ensure(*target_).addAnimation(*animation_);
  if (animation_) animation_->markTargetDirty();
}

String KeyframeEffect::pseudoElement() const {
  switch (pseudo_) {
    case dom::PseudoId::Before: return String("::before");
    case dom::PseudoId::After: return String("::after");
    case dom::PseudoId::Marker: return String("::marker");
    default: return String();
  }
}

// Web Animations 1 §6.6.? pseudoElement setter: null, or a valid ::before / ::after / ::marker (the legacy one-colon
// spellings are accepted); anything else is a SyntaxError.
void KeyframeEffect::setPseudoElement(std::optional<String> value, ExceptionState& es) {
  dom::PseudoId id = dom::PseudoId::None;
  if (value) {
    std::string s = value->toUtf8();
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (s == "::before" || s == ":before") id = dom::PseudoId::Before;
    else if (s == "::after" || s == ":after") id = dom::PseudoId::After;
    else if (s == "::marker") id = dom::PseudoId::Marker;
    else {
      es.throwDOMException(DOMExceptionCode::SyntaxError,
                           String("Failed to set the 'pseudoElement' property on 'KeyframeEffect': A valid pseudo-selector must be null or start with ::."));
      return;
    }
  }
  if (id == pseudo_) return;
  targetWillChange();
  pseudo_ = id;
  if (animation_ && target_) ElementAnimations::ensure(*target_).addAnimation(*animation_);
  if (animation_) animation_->markTargetDirty();
}

void KeyframeEffect::setKeyframes(std::vector<Keyframe> k, ExceptionState&) {
  keyframes_ = std::move(k);
  rebuildProperties();
  if (animation_) animation_->markTargetDirty();
}

void KeyframeEffect::setComposite(CompositeOperation c) {
  if (c == CompositeOperation::Auto) return;
  composite_ = c;
  if (animation_) animation_->markTargetDirty();
}

void KeyframeEffect::setIterationComposite(IterationCompositeOperation c) {
  iterationComposite_ = c;
  if (animation_) animation_->markTargetDirty();
}

namespace {

// A cheap summary of everything a keyframe's computed value may depend on besides its own text (font sizes for em
// and rem, zoom, the viewport, currentcolor and the inherited values): a change recomputes the keyframes.
uint64_t contextFingerprint(const dom::Element& e, const ComputedStyle& base, const ComputedStyle* parent, StyleEngine& se) {
  uint64_t h = 1469598103934665603ull;
  auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
  auto mixd = [&](double d) {
    uint64_t bits;
    static_assert(sizeof bits == sizeof d);
    std::memcpy(&bits, &d, sizeof d);
    mix(bits);
  };
  mixd(base.fontDescription().computedSize);
  mixd(base.effectiveZoom());
  mix(reinterpret_cast<uintptr_t>(parent));
  if (const dom::Element* root = e.document().documentElement(); root && root->computedStyle())
    mixd(root->computedStyle()->fontDescription().computedSize);
  mixd(se.mediaEnvironment().viewportWidth);
  mixd(se.mediaEnvironment().viewportHeight);
  if (RefPtr<const css::CSSValue> c = computedValueForProperty(css::PropertyId::Color, base, {})) {
    for (char16_t ch : c->cssText().view()) mix(ch);
  }
  mix(static_cast<uint64_t>(base.isHorizontalWritingMode()));
  return h;
}

bool dependsOnCustomProperties(const css::CSSValue& v) { return v.is<css::CSSUnparsedValue>() || v.is<css::CSSPendingSubstitutionValue>(); }

}  // namespace

// Web Animations 1 §5.3.? "computed keyframes": each keyframe's specified values computed for the target element (in
// the target's context: em, currentcolor, var(), inherit).
RefPtr<const css::CSSValue> KeyframeEffect::keyframeValue(size_t index, const PropertyKey& p, StyleResolverState& state,
                                                         CacheEntry& entry, const css::CSSValue* fontSize) {
  if (index >= keyframes_.size()) return nullptr;
  if (!fontSize && entry.values.size() == keyframes_.size() && entry.values[index]) return entry.values[index];
  if (entry.values.size() != keyframes_.size()) entry.values.assign(keyframes_.size(), nullptr);
  const Keyframe& k = keyframes_[index];
  const css::CSSPropertyValue* spec = nullptr;
  for (const css::CSSPropertyValue& v : k.properties) {
    if (v.id == p.id && (p.id != css::PropertyId::Variable || v.customName == p.custom)) spec = &v;
  }
  if (!spec || !spec->value) return nullptr;
  if (!sets_[index]) {
    RefPtr<css::CSSPropertyValueSet> set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
    for (const css::CSSPropertyValue& v : k.properties) {
      css::CSSPropertyValue copy = v;
      copy.important = false;
      set->setValue(std::move(copy));
    }
    sets_[index] = std::move(set);
  }
  dom::Element& element = state.element();
  StyleEngine& se = state.engine();
  std::shared_ptr<const ComputedStyle> base = element.computedStyle();
  if (!base) base = std::make_shared<const ComputedStyle>(state.parentStyle() ? *state.parentStyle() : se.initialStyle());
  RefPtr<const css::CSSPropertyValueSet> set = sets_[index];
  if (fontSize && p.id != css::PropertyId::FontSize) {
    RefPtr<css::CSSPropertyValueSet> withFont = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
    for (size_t i = 0; i < set->size(); ++i) withFont->setValue(set->at(i));
    // The animated font-size wins over the keyframe's own (Chrome resolves em against the current font-size).
    withFont->setValue({css::PropertyId::FontSize, AtomicString(), RefPtr<const css::CSSValue>(fontSize)});
    set = withFont;
  }
  std::shared_ptr<const ComputedStyle> style = se.resolver().styleForKeyframe(element, *base, *set);
  RefPtr<const css::CSSValue> value;
  if (p.id == css::PropertyId::Variable) {
    if (const css::CSSValue* c = style->customProperty(p.custom)) value = RefPtr<const css::CSSValue>(c);
  } else {
    ComputedValueContext ctx;
    ctx.element = &element;
    ctx.zoom = style->effectiveZoom();
    value = computedValueForProperty(p.id, *style, ctx);
  }
  if (!fontSize && !dependsOnCustomProperties(*spec->value)) entry.values[index] = value;
  return value;
}

// Web Animations 1 §5.4.? "the effect value of a keyframe effect" for one target property.
RefPtr<const css::CSSValue> KeyframeEffect::sample(const PropertyKey& p, StyleResolverState& state,
                                                   const std::function<RefPtr<const css::CSSValue>()>& underlyingFn,
                                                   const css::CSSValue* fontSize) {
  ComputedTiming ct = computedTiming();
  if (!ct.progress || !affects(p)) return nullptr;
  const double progress = *ct.progress;
  const double iteration = ct.currentIteration.value_or(0);

  // Recompute the keyframes when their context changed.
  CacheEntry& entry = cache_[p.name().toUtf8()];
  {
    dom::Element& e = state.element();
    std::shared_ptr<const ComputedStyle> base = e.computedStyle();
    const uint64_t fp = base ? contextFingerprint(e, *base, state.parentStyle(), state.engine()) : 0;
    if (!base || fp != entry.fingerprint) {
      entry.values.clear();
      entry.fingerprint = fp;
    }
  }

  // §5.4.? property-specific keyframes, with neutral keyframes at 0 and 1 when missing.
  struct PK {
    double offset;
    long index;   // -1: neutral keyframe
    const TimingFunction* easing;
    CompositeOperation composite;
  };
  std::vector<PK> list;
  for (size_t i = 0; i < keyframes_.size(); ++i) {
    const Keyframe& k = keyframes_[i];
    bool has = false;
    for (const auto& v : k.properties) {
      if (v.id == p.id && (p.id != css::PropertyId::Variable || v.customName == p.custom)) has = true;
    }
    if (has) list.push_back({k.computedOffset, static_cast<long>(i), k.easing.get(), k.composite});
  }
  if (list.empty()) return nullptr;
  if (list.front().offset != 0) list.insert(list.begin(), PK{0, -1, nullptr, CompositeOperation::Add});
  if (list.back().offset != 1) list.push_back(PK{1, -1, nullptr, CompositeOperation::Add});

  RefPtr<const css::CSSValue> underlying;
  bool haveUnderlying = false;
  auto getUnderlying = [&]() -> RefPtr<const css::CSSValue> {
    if (!haveUnderlying) {
      underlying = underlyingFn ? underlyingFn() : nullptr;
      haveUnderlying = true;
    }
    return underlying;
  };
  auto rawValue = [&](const PK& k) -> RefPtr<const css::CSSValue> {
    if (k.index < 0) return getUnderlying();
    return keyframeValue(static_cast<size_t>(k.index), p, state, entry, fontSize);
  };
  // §5.4.? interval endpoints.
  std::vector<size_t> endpoints;
  auto countAt = [&](double o) { return std::count_if(list.begin(), list.end(), [&](const PK& k) { return k.offset == o; }); };
  if (progress < 0 && countAt(0) > 1) {
    endpoints.push_back(0);
  } else if (progress >= 1 && countAt(1) > 1) {
    endpoints.push_back(list.size() - 1);
  } else {
    long start = -1;
    for (size_t i = 0; i < list.size(); ++i) {
      if (list[i].offset <= progress && list[i].offset < 1) start = static_cast<long>(i);
    }
    if (start < 0) {
      for (size_t i = 0; i < list.size(); ++i)
        if (list[i].offset == 0) start = static_cast<long>(i);
      if (start < 0) start = 0;
    }
    endpoints.push_back(static_cast<size_t>(start));
    if (static_cast<size_t>(start) + 1 < list.size()) endpoints.push_back(static_cast<size_t>(start) + 1);
  }
  // Web Animations 2 §5.4.3 iteration composite: the last keyframe value accumulated per iteration.
  RefPtr<const css::CSSValue> lastValue;
  if (iterationComposite_ == IterationCompositeOperation::Accumulate && iteration > 0 && std::isfinite(iteration))
    lastValue = rawValue(list.back());
  std::vector<RefPtr<const css::CSSValue>> values;
  for (size_t idx : endpoints) {
    const PK& k = list[idx];
    RefPtr<const css::CSSValue> v = rawValue(k);
    if (!v) return nullptr;
    if (k.index < 0) {   // a neutral keyframe composites onto the underlying value: it is the underlying value
      values.push_back(v);
      continue;
    }
    if (lastValue) v = animation::accumulateIterations(p, *v, *lastValue, iteration);
    const CompositeOperation op = k.composite == CompositeOperation::Auto ? composite_ : k.composite;
    if (op != CompositeOperation::Replace) {
      RefPtr<const css::CSSValue> u = getUnderlying();
      if (u) v = animation::composite(p, *u, *v, op);
    }
    values.push_back(v);
  }
  if (values.size() == 1) return values[0];
  const PK& a = list[endpoints[0]];
  const PK& b = list[endpoints[1]];
  if (b.offset == a.offset) return values[1];
  const double distance = (progress - a.offset) / (b.offset - a.offset);
  const bool beforeFlag = ct.phase == ComputedTiming::Phase::Before;
  const double eased = a.easing ? a.easing->evaluate(distance, beforeFlag) : distance;
  return animation::interpolateValues(p, *values[0], *values[1], eased);
}

}  // namespace web::style
