// CSS Animations 1/2 (animation-* lists, @keyframes per tree scope, play-state, API overrides, animation events),
// CSS Transitions 1/2 (before/after-change styles, @starting-style, allow-discrete, reversing shortening, transition
// events) and the animation-timeline lookup of Scroll-driven Animations 1 §4-§5 (scroll(), view(), named timelines,
// timeline-scope). Run from the recalc hook AnimationEngine::updateCSSAnimations.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "css/om/css_rule.h"
#include "css/properties/property_registry.h"
#include "css/values/color_value.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "style/animation/animation_engine.h"
#include "style/animation/element_animations.h"
#include "style/animation/interpolation.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"
#include "style/types/scroll.h"

namespace web::style {

namespace {

RefPtr<const css::CSSValue> computedOf(const PropertyKey& p, const ComputedStyle& s, dom::Element& e) {
  if (p.id == css::PropertyId::Variable) {
    const css::CSSValue* v = s.customProperty(p.custom);
    return v ? RefPtr<const css::CSSValue>(v) : nullptr;
  }
  ComputedValueContext ctx;
  ctx.element = &e;
  ctx.zoom = s.effectiveZoom();
  return computedValueForProperty(p.id, s, ctx);
}

const ComputedStyle* parentStyleOf(dom::Element& e) {
  dom::Element* p = dom::FlatTreeTraversal::parentElement(e);
  return p ? p->computedStyle().get() : nullptr;
}

double seconds(double ms) { return ms / 1000; }

// AnimationEvent / TransitionEvent pseudoElement: "::before" etc., or the empty string for the element itself.
String pseudoElementName(dom::PseudoId p) {
  switch (p) {
    case dom::PseudoId::Before: return String("::before");
    case dom::PseudoId::After: return String("::after");
    case dom::PseudoId::Marker: return String("::marker");
    case dom::PseudoId::Backdrop: return String("::backdrop");
    default: return String::emptyString();
  }
}

void track(AnimationEngine& engine, ElementAnimations& d, std::vector<dom::Element*>& list, dom::Element& e) {
  if (d.engine == &engine) return;
  d.engine = &engine;
  list.push_back(&e);
}

}  // namespace

// --- CSSAnimation ------------------------------------------------------------------------------------------------

void CSSAnimation::play(ExceptionState& es) {
  playStateOverridden_ = true;   // CSS Animations 2 §3: play()/pause() override animation-play-state
  Animation::play(es);
}

void CSSAnimation::pause(ExceptionState& es) {
  playStateOverridden_ = true;
  Animation::pause(es);
}

void CSSAnimation::cancel() {
  Animation::cancel();
}

void CSSAnimation::forgetOwner() {
  owningElement = nullptr;
  ownerKeep_ = nullptr;
}

// CSS Animations 2 §4.2 the events of a CSS animation from its phase transitions.
void CSSAnimation::dispatchEventsForPhase() {
  dom::Element* owner = owningElement;
  AnimationEffect* effect = this->effect();
  if (!owner || !effect) return;
  AnimationEngine* engine = this->engine();
  if (!engine) return;
  ComputedTiming t = effect->computedTiming();
  const EffectTiming timing = effect->normalizedTiming();
  ComputedTiming::Phase phase = t.phase;
  if (playState() == PlayState::Idle) phase = ComputedTiming::Phase::Idle;
  else if (pending() && !startTime()) phase = ComputedTiming::Phase::Before;   // nothing starts before it is ready
  const double iterationDuration = t.iterationDuration;
  const double intervalStart = std::max(std::min(-timing.delay, t.activeDuration), 0.0) + 0.0;
  const double intervalEnd = std::max(std::min(t.endTime - timing.delay, t.activeDuration), 0.0) + 0.0;
  std::optional<double> st = startTime();
  auto scheduled = [&](double localTime) -> std::optional<double> {
    if (!st || playbackRate() == 0) return timelineTime();
    return *st + localTime / playbackRate();
  };
  auto queue = [&](const char* type, double elapsedMs, std::optional<double> when) {
    dom::AnimationEvent::Init init;
    init.bubbles = true;
    init.animationName = animationName.string();
    init.pseudoElement = pseudoElementName(owningPseudo);
    init.elapsedTime = seconds(elapsedMs) + 0.0;
    init.animation = WrappableRef::of(this);
    RefPtr<dom::AnimationEvent> e = makeRef<dom::AnimationEvent>(AtomicString(type), init);
    ++pendingEvents_;
    engine->queueEvent(*owner, e, timeline() ? timeline()->originRelativeTime(when) : when, this);
  };
  using P = ComputedTiming::Phase;
  const P prev = previousPhase;
  if (phase == P::Idle) {
    if (prev != P::Idle && prev != P::After) queue("animationcancel", t.activeTime.value_or(0), timelineTime());
  } else if (prev == P::Idle || prev == P::Before) {
    if (phase == P::Active) {
      queue("animationstart", intervalStart, scheduled(timing.delay + intervalStart));
    } else if (phase == P::After) {
      queue("animationstart", intervalStart, scheduled(timing.delay + intervalStart));
      queue("animationend", intervalEnd, scheduled(timing.delay + intervalEnd));
    }
  } else if (prev == P::Active) {
    if (phase == P::Before) queue("animationend", intervalStart, scheduled(timing.delay + intervalStart));
    else if (phase == P::After) queue("animationend", intervalEnd, scheduled(timing.delay + intervalEnd));
    else if (phase == P::Active && previousIteration && t.currentIteration && *t.currentIteration != *previousIteration) {
      const double iterationBoundary = std::max(*t.currentIteration, *previousIteration) - timing.iterationStart;
      const double elapsed = std::max(0.0, iterationBoundary * iterationDuration);
      queue("animationiteration", elapsed, scheduled(timing.delay + elapsed));
    }
  } else if (prev == P::After) {
    if (phase == P::Active) {
      queue("animationstart", intervalEnd, scheduled(timing.delay + intervalEnd));
    } else if (phase == P::Before) {
      queue("animationstart", intervalEnd, scheduled(timing.delay + intervalEnd));
      queue("animationend", intervalStart, scheduled(timing.delay + intervalStart));
    }
  }
  previousPhase = phase;
  previousIteration = phase == P::Idle ? std::nullopt : t.currentIteration;
}

// --- CSSTransition -------------------------------------------------------------------------------------------------

String CSSTransition::transitionPropertyName() const {
  if (transitionProperty == css::PropertyId::Variable) return customProperty.string();
  return String::fromUtf8(std::string(css::propertyName(transitionProperty)));
}

void CSSTransition::cancel() {
  Animation::cancel();
}

void CSSTransition::forgetOwner() {
  owningElement = nullptr;
  ownerKeep_ = nullptr;
}

// CSS Transitions 2 §4.1 transition events: run on creation, start at the end of the delay, end at the effect end,
// cancel when cancelled before ending.
void CSSTransition::dispatchEventsForPhase() {
  dom::Element* owner = owningElement;
  AnimationEffect* effect = this->effect();
  if (!owner || !effect) return;
  AnimationEngine* engine = this->engine();
  if (!engine) return;
  ComputedTiming t = effect->computedTiming();
  const EffectTiming timing = effect->normalizedTiming();
  using P = ComputedTiming::Phase;
  P phase = t.phase;
  if (playState() == PlayState::Idle) phase = P::Idle;
  // A pending transition (no start time yet) counts as "pending", a sub-state of before.
  else if (pending() && !startTime()) phase = P::Before;
  const double intervalStart = std::max(std::min(-timing.delay, t.activeDuration), 0.0) + 0.0;
  const double intervalEnd = std::max(std::min(t.endTime - timing.delay, t.activeDuration), 0.0) + 0.0;
  std::optional<double> st = startTime();
  auto scheduled = [&](double localTime) -> std::optional<double> {
    if (!st || playbackRate() == 0) return timelineTime();
    return *st + localTime / playbackRate();
  };
  auto queue = [&](const char* type, double elapsedMs, std::optional<double> when) {
    dom::TransitionEvent::Init init;
    init.bubbles = true;
    init.propertyName = transitionPropertyName();
    init.pseudoElement = pseudoElementName(owningPseudo);
    init.elapsedTime = seconds(elapsedMs) + 0.0;
    init.animation = WrappableRef::of(this);
    RefPtr<dom::TransitionEvent> e = makeRef<dom::TransitionEvent>(AtomicString(type), init);
    ++pendingEvents_;
    engine->queueEvent(*owner, e, timeline() ? timeline()->originRelativeTime(when) : when, this);
  };
  const P prev = previousPhase;
  if (phase == P::Idle) {
    if (sentRun && prev != P::Idle && prev != P::After) queue("transitioncancel", t.activeTime.value_or(0), timelineTime());
  } else {
    if (!sentRun) {
      sentRun = true;
      queue("transitionrun", intervalStart, timelineTime());
    }
    if ((prev == P::Idle || prev == P::Before) && phase == P::Active) {
      queue("transitionstart", intervalStart, scheduled(timing.delay + intervalStart));
    } else if ((prev == P::Idle || prev == P::Before) && phase == P::After) {
      queue("transitionstart", intervalStart, scheduled(timing.delay + intervalStart));
      queue("transitionend", intervalEnd, scheduled(timing.delay + intervalEnd));
    } else if (prev == P::Active && phase == P::After) {
      queue("transitionend", intervalEnd, scheduled(timing.delay + intervalEnd));
    } else if (prev == P::Active && phase == P::Before) {
      queue("transitionend", intervalStart, scheduled(timing.delay + intervalStart));
    } else if (prev == P::After && phase == P::Active) {
      queue("transitionstart", intervalEnd, scheduled(timing.delay + intervalEnd));
    } else if (prev == P::After && phase == P::Before) {
      queue("transitionstart", intervalEnd, scheduled(timing.delay + intervalEnd));
      queue("transitionend", intervalStart, scheduled(timing.delay + intervalStart));
    }
  }
  previousPhase = phase;
}

// --- timelines for animation-timeline -------------------------------------------------------------------------------

namespace {

ViewTimeline::Inset insetOf(const Length& start, const Length& end) {
  ViewTimeline::Inset in;
  auto set = [](const Length& l, std::optional<double>& px, std::optional<double>& pct) {
    if (l.isFixed()) px = l.value();
    else if (l.isPercent()) pct = l.value();
  };
  set(start, in.startPx, in.startPercent);
  set(end, in.endPx, in.endPercent);
  return in;
}

}  // namespace

// Scroll-driven Animations 1 §4.? named timeline lookup: the nearest inclusive ancestor declaring the name (scroll or
// view), or the unique declaring descendant of an ancestor whose timeline-scope names it.
static RefPtr<AnimationTimeline> namedTimeline(AnimationEngine& engine, dom::Element& element, const AtomicString& name) {
  auto declared = [&](dom::Element& e) -> RefPtr<AnimationTimeline> {
    const auto& s = e.computedStyle();
    if (!s) return nullptr;
    auto make = [&](bool view, Axis axis, const TimelineInset* inset) -> RefPtr<AnimationTimeline> {
      ElementAnimations& d = ElementAnimations::ensure(e);
      for (const auto& t : d.namedTimelines) {
        if (t.first != name) continue;
        auto* st = static_cast<ScrollTimeline*>(t.second.get());
        const bool isView = dynamic_cast<ViewTimeline*>(st) != nullptr;
        if (isView == view && st->axis == axis) {
          if (view && inset) static_cast<ViewTimeline*>(st)->setInset(insetOf(inset->start, inset->end));
          return t.second;
        }
      }
      RefPtr<ScrollTimeline> t;
      if (view) {
        auto v = makeRef<ViewTimeline>(&e, axis);
        if (inset) v->setInset(insetOf(inset->start, inset->end));
        t = v;
      } else {
        t = makeRef<ScrollTimeline>(&e, axis);
        t->setScrollerLookup(ScrollTimeline::Scroller::Self, &e);
      }
      t->attach(&engine);
      t->takeSnapshot(engine.engine().scrollTimelineSource());
      d.namedTimelines.erase(std::remove_if(d.namedTimelines.begin(), d.namedTimelines.end(),
                                            [&](const auto& x) { return x.first == name; }),
                             d.namedTimelines.end());
      d.namedTimelines.push_back({name, t});
      return t;
    };
    const auto& names = s->scrollTimelineName();
    for (size_t i = 0; i < names.size(); ++i) {
      if (names[i] != name) continue;
      const auto& axes = s->scrollTimelineAxis();
      return make(false, axes.empty() ? Axis::Block : axes[std::min(i, axes.size() - 1)], nullptr);
    }
    const auto& vnames = s->viewTimelineName();
    for (size_t i = 0; i < vnames.size(); ++i) {
      if (vnames[i] != name) continue;
      const auto& axes = s->viewTimelineAxis();
      const auto& insets = s->viewTimelineInset();
      const TimelineInset* inset = insets.empty() ? nullptr : &insets[std::min(i, insets.size() - 1)];
      return make(true, axes.empty() ? Axis::Block : axes[std::min(i, axes.size() - 1)], inset);
    }
    return nullptr;
  };
  for (dom::Element* a = &element; a; a = dom::FlatTreeTraversal::parentElement(*a)) {
    if (RefPtr<AnimationTimeline> t = declared(*a)) return t;
    const auto& s = a->computedStyle();
    if (!s) continue;
    const TimelineScope& scope = s->timelineScope();
    const bool inScope = scope.kind == TimelineScope::Kind::All ||
                         (scope.kind == TimelineScope::Kind::Names &&
                          std::find(scope.names.begin(), scope.names.end(), name) != scope.names.end());
    if (!inScope) continue;
    // timeline-scope: the unique descendant declaring the name (none or several: an inactive timeline).
    dom::Element* found = nullptr;
    int count = 0;
    for (dom::Node* n = dom::FlatTreeTraversal::firstChild(*a); n && count < 2;) {
      if (n->isElementNode()) {
        auto& e = static_cast<dom::Element&>(*n);
        const auto& es = e.computedStyle();
        if (es) {
          const auto& sn = es->scrollTimelineName();
          const auto& vn = es->viewTimelineName();
          if (std::find(sn.begin(), sn.end(), name) != sn.end() || std::find(vn.begin(), vn.end(), name) != vn.end()) {
            found = &e;
            ++count;
          }
        }
      }
      // pre-order walk of a's flat subtree
      dom::Node* next = dom::FlatTreeTraversal::firstChild(*n);
      if (!next) {
        for (dom::Node* up = n; up && up != a; up = dom::FlatTreeTraversal::parent(*up)) {
          if ((next = dom::FlatTreeTraversal::nextSibling(*up))) break;
        }
      }
      n = next;
    }
    if (count == 1) return declared(*found);
    return makeRef<ScrollTimeline>(nullptr, Axis::Block);   // inactive
  }
  return makeRef<ScrollTimeline>(nullptr, Axis::Block);
}

static RefPtr<AnimationTimeline> timelineForRef(AnimationEngine& engine, dom::Element& element, const TimelineRef& ref) {
  switch (ref.kind) {
    case TimelineRef::Kind::Auto: return RefPtr<AnimationTimeline>(&engine.documentTimeline());
    case TimelineRef::Kind::None: return nullptr;
    case TimelineRef::Kind::Named: return namedTimeline(engine, element, ref.name);
    case TimelineRef::Kind::Scroll: {
      auto t = makeRef<ScrollTimeline>(nullptr, ref.axis);
      t->setScrollerLookup(ref.scroller == TimelineRef::Scroller::Root   ? ScrollTimeline::Scroller::Root
                           : ref.scroller == TimelineRef::Scroller::Self ? ScrollTimeline::Scroller::Self
                                                                         : ScrollTimeline::Scroller::Nearest,
                           &element);
      t->attach(&engine);
      t->takeSnapshot(engine.engine().scrollTimelineSource());
      return t;
    }
    case TimelineRef::Kind::View: {
      auto t = makeRef<ViewTimeline>(&element, ref.axis);
      t->setInset(insetOf(ref.insetStart, ref.insetEnd));
      t->attach(&engine);
      t->takeSnapshot(engine.engine().scrollTimelineSource());
      return t;
    }
  }
  return nullptr;
}

// --- keyframes from @keyframes ------------------------------------------------------------------------------------

namespace {

uint64_t ruleVersion(const css::CSSKeyframesRule& rule) {
  uint64_t h = 1469598103934665603ull;
  auto mix = [&](uint64_t v) { h = (h ^ v) * 1099511628211ull; };
  mix(reinterpret_cast<uintptr_t>(&rule));
  for (const auto& r : rule.keyframes()) {
    const auto& k = static_cast<const css::CSSKeyframeRule&>(*r);
    mix(reinterpret_cast<uintptr_t>(&k.properties()));
    mix(k.properties().version());
    for (const auto& o : k.offsets()) {
      uint64_t bits;
      std::memcpy(&bits, &o.percent, sizeof bits);
      mix(bits);
    }
  }
  return h;
}

// CSS Animations 1 §3 / Web Animations 1 §5.? keyframes of a @keyframes rule: one per selector offset, with the
// keyframe's animation-timing-function (else the element's) and animation-composition; keyframes with equal offset,
// easing and composite merge (later declarations win); !important declarations are ignored.
std::vector<Keyframe> keyframesFromRule(const css::CSSKeyframesRule& rule, const RefPtr<const TimingFunction>& defaultEasing) {
  struct Entry {
    double offset;
    RefPtr<const TimingFunction> easing;
    CompositeOperation composite;
    std::vector<css::CSSPropertyValue> props;
    size_t order;
  };
  std::vector<Entry> entries;
  size_t order = 0;
  for (const auto& r : rule.keyframes()) {
    const auto& k = static_cast<const css::CSSKeyframeRule&>(*r);
    RefPtr<const TimingFunction> easing = defaultEasing;
    CompositeOperation composite = CompositeOperation::Auto;
    std::vector<css::CSSPropertyValue> props;
    const css::CSSPropertyValueSet& set = k.properties();
    for (size_t i = 0; i < set.size(); ++i) {
      const css::CSSPropertyValue& v = set.at(i);
      if (v.important || !v.value) continue;
      if (v.id == css::PropertyId::AnimationTimingFunction) {
        String text = v.value->cssText();
        if (RefPtr<const TimingFunction> e = parseEasing(text)) easing = e;
        continue;
      }
      if (v.id == css::PropertyId::AnimationComposition) {
        if (v.value->is<css::CSSKeywordValue>() || v.value->is<css::CSSValueList>()) {
          const css::CSSValue* kv = v.value.get();
          if (kv->is<css::CSSValueList>() && !kv->to<css::CSSValueList>().items().empty()) kv = kv->to<css::CSSValueList>().items()[0].get();
          if (kv && kv->is<css::CSSKeywordValue>()) {
            switch (kv->to<css::CSSKeywordValue>().keyword()) {
              case css::Keyword::Add: composite = CompositeOperation::Add; break;
              case css::Keyword::Accumulate: composite = CompositeOperation::Accumulate; break;
              case css::Keyword::Replace: composite = CompositeOperation::Replace; break;
              default: break;
            }
          }
        }
        continue;
      }
      if (!animation::isAnimatable({v.id, v.customName})) continue;
      props.push_back(v);
    }
    for (const auto& o : k.offsets()) {
      if (!o.rangeName.isNull()) continue;   // timeline-range keyframe selectors (only with view timelines; not supported)
      entries.push_back({o.percent / 100, easing, composite, props, order++});
    }
  }
  std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.offset < b.offset; });
  std::vector<Keyframe> out;
  for (Entry& e : entries) {
    if (e.offset < 0 || e.offset > 1) continue;
    Keyframe* target = nullptr;
    for (Keyframe& k : out) {
      if (k.offset == e.offset && timingFunctionsEqual(k.easing.get(), e.easing.get()) && k.composite == e.composite) target = &k;
    }
    if (!target) {
      Keyframe k;
      k.offset = e.offset;
      k.computedOffset = e.offset;
      k.easing = e.easing;
      k.composite = e.composite;
      out.push_back(std::move(k));
      target = &out.back();
    }
    for (css::CSSPropertyValue& v : e.props) {
      auto it = std::find_if(target->properties.begin(), target->properties.end(), [&](const css::CSSPropertyValue& x) {
        return x.id == v.id && x.customName == v.customName;
      });
      if (it != target->properties.end()) *it = v;
      else target->properties.push_back(v);
    }
  }
  return out;
}

EffectTiming timingFromList(const AnimationList& list, size_t i) {
  EffectTiming t;
  std::optional<double> d = AnimationList::at(list.durations, i);
  if (d) t.duration = std::max(0.0, *d * 1000);
  t.delay = AnimationList::at(list.delays, i) * 1000;
  t.iterations = AnimationList::at(list.iterationCounts, i);
  t.direction = AnimationList::at(list.directions, i);
  t.fill = AnimationList::at(list.fillModes, i);
  t.easing = linearEasing();   // the timing function applies per keyframe (CSS Animations 1 §3.? animation-timing-function)
  return t;
}

bool timingEqual(const EffectTiming& a, const EffectTiming& b) {
  return a.delay == b.delay && a.endDelay == b.endDelay && a.iterationStart == b.iterationStart &&
         a.iterations == b.iterations && a.duration == b.duration && a.fill == b.fill && a.direction == b.direction;
}

}  // namespace

// --- the recalc hook ------------------------------------------------------------------------------------------------

void AnimationEngine::updateCSSAnimations(dom::Element& element, dom::Element::PseudoId pseudo, const ComputedStyle* oldStyle,
                                          const ComputedStyle& newStyle) {
  // Pseudo-elements (::before, ::after, ::marker, ::backdrop) own their CSS animations and transitions in a slot of
  // the originating element's data; their styles inherit from the element's (already set when they are resolved).
  if (pseudo != dom::PseudoId::None && pseudo != dom::PseudoId::Before && pseudo != dom::PseudoId::After &&
      pseudo != dom::PseudoId::Marker && pseudo != dom::PseudoId::Backdrop)
    return;
  const bool isPseudo = pseudo != dom::PseudoId::None;
  ElementAnimations* d = ElementAnimations::get(element);
  AnimationSlot* existing = d ? d->slot(pseudo) : nullptr;
  if (!existing) {   // the common case, checked without copying the lists: nothing animates or can transition
    bool any = false;
    for (const auto& n : newStyle.animationName()) any |= !n.none;
    for (double v : newStyle.transitionDuration()) any |= v > 0;
    for (double v : newStyle.transitionDelay()) any |= v > 0;
    if (!any) return;
  }
  const AnimationList list = AnimationList::of(newStyle);
  bool hasNames = false;
  for (const auto& n : list.names) hasNames |= !n.none;
  const TransitionList transitions = TransitionList::of(newStyle);
  bool hasTransitions = false;
  for (size_t i = 0; i < transitions.size(); ++i) {
    if (transitions.properties[i].kind == TransitionProperty::Kind::None) continue;
    hasTransitions |= std::max(0.0, transitions.duration(i)) + transitions.delay(i) > 0;
  }
  if (!existing && !hasNames && !hasTransitions) return;
  struct HookScope {
    bool& flag;
    bool saved;
    explicit HookScope(bool& f) : flag(f), saved(f) { flag = true; }
    ~HookScope() { flag = saved; }
  } hookScope(inRecalcHook_);
  ElementAnimations& elementData = d ? *d : ElementAnimations::ensure(element);
  AnimationSlot& data = elementData.ensureSlot(pseudo);
  // Whether this resolution included the Animation/Transition origins (StyleResolver::cascadeAndBuild asks for them
  // before the matched-properties cache, which an animated element skips).
  const bool sampled = data.sampledThisPass;
  data.sampledThisPass = false;
  if (!hasNames && !hasTransitions && data.cssAnimations.empty() && data.transitions.empty()) {
    data.lastAfterChange.reset();
    data.passBase.reset();
    return;
  }
  // The after-change style: this resolution without the Animation and Transition origins. A pseudo-element's parent
  // is its originating element (whose new style is set before its pseudo-elements are resolved).
  const ComputedStyle* parent = isPseudo ? element.computedStyle().get() : parentStyleOf(element);
  if (isPseudo && !parent) return;
  std::shared_ptr<const ComputedStyle> after;
  if (sampled) after = data.passBase ? data.passBase : baseStyle(element, parent, parent, false, pseudo);
  else after = std::make_shared<const ComputedStyle>(newStyle);
  data.passBase.reset();

  // ---- CSS Animations 2 §3 -------------------------------------------------------------------------------------
  bool created = false;
  if (hasNames || !data.cssAnimations.empty()) {
    track(*this, elementData, elementsWithData_, element);
    std::vector<RefPtr<CSSAnimation>> previous = data.cssAnimations;
    std::vector<RefPtr<CSSAnimation>> next;
    const bool rendered = !after->isDisplayNone();
    for (size_t i = 0; rendered && i < list.size(); ++i) {
      const AnimationList::Name& name = list.names[i];
      if (name.none) continue;
      const css::CSSKeyframesRule* rule = engine_.keyframesRule(name.name, element.treeScope());
          if (!rule) continue;
      const RefPtr<const TimingFunction> easing = AnimationList::at(list.timingFunctions, i);
      const EffectTiming timing = timingFromList(list, i);
      const CompositeOperation composite = AnimationList::at(list.compositions, i);
      const TimelineRef& timelineRef = AnimationList::at(list.timelines, i);
      // Match an existing animation of the same name, from the end (CSS Animations 2 §3 "match").
      RefPtr<CSSAnimation> anim;
      for (size_t j = previous.size(); j-- > 0;) {
        if (previous[j]->animationName == name.name) {
          anim = previous[j];
          previous.erase(previous.begin() + static_cast<long>(j));
          break;
        }
      }
      const uint64_t version = ruleVersion(*rule);
      if (anim) {
        KeyframeEffect* effect = anim->keyframeEffect();
        if (effect && !anim->timingOverridden && !timingEqual(effect->timing(), timing)) {
          effect->setTiming(timing);
        }
        if (effect && effect->version() == anim->effectVersion && version != anim->keyframesVersion) {
          ExceptionState ignored;
          effect->setKeyframes(keyframesFromRule(*rule, easing), ignored);
          anim->effectVersion = effect->version();
        }
        if (effect && effect->composite() != composite && effect->version() == anim->effectVersion) effect->setComposite(composite);
        anim->keyframesVersion = version;
        if (!(anim->timelineRef == timelineRef)) {
          anim->timelineRef = timelineRef;
          anim->setTimeline(timelineForRef(*this, element, timelineRef).get());
        }
      } else {
        auto effect = makeRef<KeyframeEffect>(&element, pseudo, keyframesFromRule(*rule, easing), timing);
        effect->setComposite(composite);
        RefPtr<AnimationTimeline> timeline = timelineForRef(*this, element, timelineRef);
        anim = makeRef<CSSAnimation>(effect, timeline, name.name, element);
        anim->owningPseudo = pseudo;
        anim->timelineRef = timelineRef;
        if (!anim->sequence()) anim->setSequence(nextSequence());
        anim->keyframesVersion = version;
        anim->effectVersion = effect->version();
        anim->setRange(AnimationList::at(list.rangeStarts, i), AnimationList::at(list.rangeEnds, i));
        ExceptionState ignored;
        anim->playInternal(true, ignored);
        created = true;
      }
      anim->setRange(AnimationList::at(list.rangeStarts, i), AnimationList::at(list.rangeEnds, i));
      anim->nameIndex = i;
      // animation-play-state (unless script overrode it with play()/pause()).
      if (!anim->playStateOverridden()) {
        const bool paused = AnimationList::at(list.playStates, i) == AnimationPlayState::Paused;
        const Animation::PlayState s = anim->playState();
        ExceptionState ignored;
        if (paused && s != Animation::PlayState::Paused && !anim->hasPendingPauseTask()) anim->pauseInternal(ignored);
        else if (!paused && (s == Animation::PlayState::Paused || anim->hasPendingPauseTask())) anim->playInternal(false, ignored);
      }
      next.push_back(anim);
    }
    // Names no longer listed: cancelled and disassociated (CSS Animations 2 §3).
    for (const auto& gone : previous) {
      gone->cancel();
      gone->forgetOwner();
    }
    data.cssAnimations = std::move(next);
  }

  // ---- CSS Transitions 1 §3 / 2 §3 ---------------------------------------------------------------------------------
  if (hasTransitions || !data.transitions.empty()) {
    track(*this, elementData, elementsWithData_, element);
    StyleResolverState state(engine_, element, isPseudo ? dom::PseudoKey(pseudo) : dom::PseudoKey(), parent, parent);
    if (after->isDisplayNone()) {
      // A box that stops being rendered cancels its transitions (display itself may transition with allow-discrete).
      bool displayTransition = false;
      for (const auto& t : data.transitions) displayTransition |= t->transitionProperty == css::PropertyId::Display;
      for (size_t i = 0; i < transitions.size(); ++i) {
        const TransitionProperty& tp = transitions.properties[i];
        if (transitions.behavior(i) == TransitionBehavior::AllowDiscrete &&
            (tp.kind == TransitionProperty::Kind::All || (tp.kind == TransitionProperty::Kind::Property && tp.id == css::PropertyId::Display)))
          displayTransition = true;
      }
      if (!displayTransition) {
        for (const auto& t : std::vector<RefPtr<CSSTransition>>(data.transitions)) t->cancel();
        data.transitions.clear();
      }
    }
    // The before-change style: the last after-change style (running transitions contribute their current values
    // below), or @starting-style when the element had none (CSS Transitions 2 §3.1).
    std::shared_ptr<const ComputedStyle> before = data.lastAfterChange;
    if (!before && oldStyle && !oldStyle->isDisplayNone()) before = std::make_shared<const ComputedStyle>(*oldStyle);
    if (!before && hasTransitions && !after->isDisplayNone()) before = baseStyle(element, parent, parent, true, pseudo);
    // Which transition-property item applies to each property (the last match wins).
    std::vector<std::pair<PropertyKey, size_t>> matched;
    auto addMatch = [&](const PropertyKey& p, size_t i) {
      for (auto& m : matched)
        if (m.first == p) {
          m.second = i;
          return;
        }
      matched.push_back({p, i});
    };
    for (size_t i = 0; i < transitions.size(); ++i) {
      const TransitionProperty& tp = transitions.properties[i];
      switch (tp.kind) {
        case TransitionProperty::Kind::All:
          for (size_t id = 2; id < css::kPropertyCount; ++id) {
            const auto pid = static_cast<css::PropertyId>(id);
            if (css::isShorthand(pid) || !css::isEnabled(pid) || css::propertyMeta(pid).logical) continue;
            if (!animation::isAnimatable({pid, AtomicString()})) continue;
            addMatch({pid, AtomicString()}, i);
          }
          break;
        case TransitionProperty::Kind::Property:
          if (css::isShorthand(tp.id)) {
            for (css::PropertyId l : css::longhandsOf(tp.id))
              if (animation::isAnimatable({l, AtomicString()})) addMatch({l, AtomicString()}, i);
          } else if (animation::isAnimatable({tp.id, AtomicString()})) {
            addMatch({tp.id, AtomicString()}, i);
          }
          break;
        case TransitionProperty::Kind::Custom: addMatch({css::PropertyId::Variable, tp.name}, i); break;
        default: break;
      }
    }
    // Running transitions whose property is no longer transitioned are cancelled.
    for (const auto& t : std::vector<RefPtr<CSSTransition>>(data.transitions)) {
      PropertyKey key{t->transitionProperty, t->customProperty};
      bool listed = false;
      for (const auto& m : matched) listed |= m.first == key;
      if (!listed) {
        t->cancel();
        data.removeTransition(*t);
      }
    }
    const bool styleChanged = before && before.get() != after.get() &&
                              !(before->inheritedEqual(*after) && before->nonInheritedEqual(*after));
    // CSS Transitions 2 §3: a box becoming display:none keeps transitioning only through an allow-discrete display
    // transition (which keeps it rendered until it ends).
    bool displayTransitions = false;
    for (const auto& [p, i] : matched)
      if (p.id == css::PropertyId::Display && transitions.behavior(i) == TransitionBehavior::AllowDiscrete) displayTransitions = true;
    const uint64_t generation = transitionGeneration();   // one per style change event (Transitions 2 §3.1)
    if (styleChanged && (!after->isDisplayNone() || (displayTransitions && before && !before->isDisplayNone()))) {
      for (const auto& [p, i] : matched) {
        // Properties a CSS or script animation drives do not transition (Blink parity).
        bool animated = false;
        for (Animation* a : elementData.animations) {
          KeyframeEffect* k = a->keyframeEffect();
          if (a->kind() != Animation::Kind::CSSTransition && k && k->pseudo() == pseudo && k->affects(p) && k->isInEffect())
            animated = true;
        }
        if (animated) continue;
        RefPtr<const css::CSSValue> endValue = computedOf(p, *after, element);
        CSSTransition* running = data.transitionFor(p);
        RefPtr<const css::CSSValue> beforeValue = computedOf(p, *before, element);
        // A color that is currentcolor on both sides follows `color` and has nothing of its own to transition (its
        // computed value is currentcolor, CSS Color 4 §4.4); the resolved values compared here would differ.
        if (!running && beforeValue && endValue && p.id != css::PropertyId::Color && p.id != css::PropertyId::Variable &&
            beforeValue->is<css::CSSColorValue>()) {
          RefPtr<const css::CSSValue> bc = computedOf({css::PropertyId::Color, AtomicString()}, *before, element);
          RefPtr<const css::CSSValue> ac = computedOf({css::PropertyId::Color, AtomicString()}, *after, element);
          if (bc && ac && bc->equals(*beforeValue) && ac->equals(*endValue)) continue;
        }
        if (!endValue) continue;
        if (!running && (!beforeValue || beforeValue->equals(*endValue))) continue;
        if (running && running->endValue && running->endValue->equals(*endValue)) continue;
        const double duration = std::max(0.0, transitions.duration(i)) * 1000;
        const double delay = transitions.delay(i) * 1000;
        const double combined = duration + delay;
        const bool allowDiscrete = transitions.behavior(i) == TransitionBehavior::AllowDiscrete;
        auto transitionable = [&](const css::CSSValue& a, const css::CSSValue& b) {
          return allowDiscrete ? animation::isAnimatable(p) : animation::isInterpolable(p, a, b);
        };
        RefPtr<const css::CSSValue> startValue = beforeValue;
        double factor = 1;
        RefPtr<const css::CSSValue> reversingStart;
        if (running) {
          // §3 step 4: the running transition's current value starts the new one.
          RefPtr<const css::CSSValue> current;
          if (running->keyframeEffect()) {
            current = running->keyframeEffect()->sample(p, state, [&]() { return running->startValue; });
          }
          if (!current) current = running->startValue;
          if (!current || current->equals(*endValue) || !transitionable(*current, *endValue) || combined <= 0) {
            running->cancel();
            data.removeTransition(*running);
            continue;
          }
          startValue = current;
          if (running->reversingAdjustedStartValue && running->reversingAdjustedStartValue->equals(*endValue)) {
            // Reversing shortening (§3 step 4.3): the new duration is the old one scaled by how far it got.
            ComputedTiming rt = running->effect()->computedTiming();
            const double progress = rt.progress.value_or(0);
            factor = std::clamp(std::abs(progress * running->reversingShorteningFactor + (1 - running->reversingShorteningFactor)), 0.0, 1.0);
            reversingStart = running->endValue;
          }
          running->cancel();
          data.removeTransition(*running);
        } else if (combined <= 0 || !transitionable(*startValue, *endValue)) {
          continue;
        }
        // Start the transition (§3 step 1): keyframes from the start to the end value, fill backwards, the
        // transition's timing function as the effect easing.
        EffectTiming timing;
        timing.duration = duration * factor;
        timing.delay = delay < 0 ? delay * factor : delay;
        timing.fill = FillMode::Backwards;
        timing.easing = RefPtr<const TimingFunction>(&transitions.timing(i));
        std::vector<Keyframe> frames(2);
        frames[0].offset = 0, frames[0].computedOffset = 0;
        frames[1].offset = 1, frames[1].computedOffset = 1;
        frames[0].easing = frames[1].easing = linearEasing();
        frames[0].composite = frames[1].composite = CompositeOperation::Replace;
        frames[0].properties.push_back({p.id, p.custom, startValue});
        frames[1].properties.push_back({p.id, p.custom, endValue});
        auto effect = makeRef<KeyframeEffect>(&element, pseudo, std::move(frames), timing);
        auto t = makeRef<CSSTransition>(effect, RefPtr<AnimationTimeline>(&documentTimeline()), p.id, element);
        t->owningPseudo = pseudo;
        t->customProperty = p.custom;
        t->startValue = startValue;
        t->endValue = endValue;
        t->reversingAdjustedStartValue = reversingStart ? reversingStart : startValue;
        t->reversingShorteningFactor = factor;
        t->generation = generation;
        if (!t->sequence()) t->setSequence(nextSequence());
        ExceptionState ignored;
        t->playInternal(true, ignored);
        t->dispatchEventsForPhase();
        data.transitions.push_back(t);
        created = true;
      }
    }
    data.lastAfterChange = after;
  } else {
    data.lastAfterChange.reset();
  }
  if (created) deferredRestyles_.push_back(RefPtr<dom::Element>(&element));
}

void AnimationEngine::pseudoElementRemoved(dom::Element& element, dom::PseudoId pseudo) {
  ElementAnimations* d = pseudo == dom::PseudoId::None ? nullptr : ElementAnimations::get(element);
  AnimationSlot* slot = d ? d->slot(pseudo) : nullptr;
  if (!slot) return;
  const bool saved = inRecalcHook_;
  inRecalcHook_ = true;   // the restyles the cancellations ask for run after the recalc walk
  for (const auto& a : std::vector<RefPtr<CSSAnimation>>(slot->cssAnimations)) a->cancel();
  for (const auto& t : std::vector<RefPtr<CSSTransition>>(slot->transitions)) t->cancel();
  inRecalcHook_ = saved;
  slot->clearState();
}

void AnimationEngine::updateCSSTransitions(dom::Element& element, dom::Element::PseudoId pseudo, const ComputedStyle& beforeChange,
                                           const ComputedStyle& afterChange) {
  // The recalc hook (updateCSSAnimations) runs transitions with the stored before-change style; an explicit call
  // replaces that style first.
  AnimationSlot& d = ElementAnimations::ensure(element).ensureSlot(pseudo);
  d.lastAfterChange = std::make_shared<const ComputedStyle>(beforeChange);
  updateCSSAnimations(element, pseudo, &beforeChange, afterChange);
}

}  // namespace web::style
