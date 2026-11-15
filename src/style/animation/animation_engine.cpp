// AnimationEngine: the document's animation bookkeeping (HTML §8.1.7.3 "update animations and send events", Web
// Animations 1 §4.3-§4.4.18, §5.4.1 composite order, §5.5 replacement), the effect stack handed to the cascade as the
// Animation and Transition origins (style.md §10), and getAnimations().
//
// Frame model (ARCHITECTURE.md §8.4): step 7 runs updateAnimations(t) (the timeline time, pending tasks, finished
// states, replaced animations, events, and restyles of the animated elements); step 10 restyles, which samples every
// effect through interpolationsFor(); step 11 (snapshotScrollTimelines) commits play/pause tasks that became ready
// in this frame, re-takes the scroll timeline snapshots and applies CSS animations and transitions created during
// step 10's recalc (the recalc hook cannot restyle the element it is called for; see the report).
#include "style/animation/animation_engine.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

#include "css/parser/parser_context.h"
#include "dom/document.h"
#include "dom/events/ui_events.h"
#include "dom/node_traversal.h"
#include "dom/shadow_root.h"
#include "style/animation/element_animations.h"
#include "style/animation/interpolation.h"
#include "style/computed/computed_value.h"
#include "style/computed_style.h"
#include "style/style_engine.h"
#include "style/style_resolver.h"

namespace web::style {

// StyleEngine creates the engine before styling anything; one created later (after elements were styled without it)
// has the next recalc revisit every element so that their CSS animations and transitions start.
AnimationEngine::AnimationEngine(StyleEngine& engine) : engine_(engine) {
  if (dom::Element* root = engine.document().documentElement()) {
    if (root->computedStyle()) root->setNeedsStyleRecalc(dom::StyleChangeType::SubtreeChange);
  }
}

AnimationEngine::~AnimationEngine() {
  // The document is going away: break the element <-> CSS animation cycles and detach every timeline, so animations
  // script still holds see no engine.
  std::vector<dom::Element*> elements = elementsWithData_;
  for (dom::Element* e : elements) {
    if (ElementAnimations* d = ElementAnimations::get(*e)) {
      d->engine = nullptr;
      d->clearState();
      for (const auto& slot : d->pseudoSlots) slot->clearState();
      d->namedTimelines.clear();
    }
  }
  elementsWithData_.clear();
  std::vector<AnimationTimeline*> timelines = timelines_;
  for (AnimationTimeline* t : timelines) {
    t->engine_ = nullptr;
    if (t->isScrollTimeline()) static_cast<ScrollTimeline*>(t)->releaseElements();
  }
  timelines_.clear();
  // Undispatched events may hold a count on their animation's wrapper too (dom::ForeignRef): kept like dispatched ones.
  for (const PendingEvent& e : events_) keepIfWrapperHeld(e);
  events_.clear();
  deferredRestyles_.clear();
  animations_.clear();
  // The kept events may still hold a wrapper count the JS runtime releases at its shutdown (which can come after
  // this engine): they stay allocated (see dispatchPendingEvents).
  if (!keptEvents_.empty()) new std::vector<RefPtr<dom::Event>>(std::move(keptEvents_));
}

dom::Document& AnimationEngine::document() const { return engine_.document(); }

AnimationEngine* AnimationEngine::from(const dom::Document& document) {
  dom::RenderingHost* host = const_cast<dom::Document&>(document).renderingHost();
  if (!host) return nullptr;
  return &static_cast<StyleEngine*>(host)->animations();
}

namespace {

// document.timeline of a document without a rendering host: an inactive timeline kept until the document's context
// is destroyed.
class DetachedTimelines final : public dom::ContextDestroyedObserver {
 public:
  static DetachedTimelines& get() {
    static DetachedTimelines* t = new DetachedTimelines();
    return *t;
  }
  DocumentTimeline& timelineFor(dom::Document& d) {
    auto it = map_.find(&d);
    if (it != map_.end()) return *it->second;
    RefPtr<DocumentTimeline> t = makeRef<DocumentTimeline>();
    DocumentTimeline& ref = *t;
    map_.emplace(&d, std::move(t));
    d.addContextDestroyedObserver(this);
    return ref;
  }
  void contextDestroyed(dom::ExecutionContext& c) override {
    for (auto it = map_.begin(); it != map_.end(); ++it) {
      if (static_cast<dom::ExecutionContext*>(it->first) == &c) {
        map_.erase(it);
        return;
      }
    }
  }

 private:
  std::unordered_map<dom::Document*, RefPtr<DocumentTimeline>> map_;
};

}  // namespace

DocumentTimeline& AnimationEngine::timelineFor(dom::Document& document) {
  if (AnimationEngine* e = from(document)) return e->documentTimeline();
  return DetachedTimelines::get().timelineFor(document);
}

DocumentTimeline& AnimationEngine::documentTimeline() {
  if (!timeline_) {
    timeline_ = makeRef<DocumentTimeline>(this, 0, nullptr);
    // Before the first rendering update the timeline reads 0 (Chrome: a number, never null, once rendering).
    timeline_->setCurrentTime(0.0);
  }
  return *timeline_;
}

std::optional<double> AnimationEngine::timelineTime() const {
  return timeline_ ? timeline_->currentTime() : std::nullopt;
}

void AnimationEngine::timelineAttached(AnimationTimeline& t) {
  if (std::find(timelines_.begin(), timelines_.end(), &t) == timelines_.end()) timelines_.push_back(&t);
}

void AnimationEngine::timelineDetached(AnimationTimeline& t) {
  timelines_.erase(std::remove(timelines_.begin(), timelines_.end(), &t), timelines_.end());
  t.engine_ = nullptr;
}

void AnimationEngine::animationStateChanged(Animation& a) {
  if (a.playState() == Animation::PlayState::Idle && !a.pending()) return;
  for (const auto& x : animations_)
    if (x.get() == &a) return;
  animations_.push_back(RefPtr<Animation>(&a));
  if (a.needsTicks()) scheduleFrame();
}

void AnimationEngine::animationDestroyed(Animation& a) {
  // Only reached when nothing (this list included) holds the animation.
  events_.erase(std::remove_if(events_.begin(), events_.end(),
                               [&](const PendingEvent& e) {
                                 if (e.source.get() != &a) return false;
                                 keepIfWrapperHeld(e);
                                 return true;
                               }),
                events_.end());
}

// dom::ForeignRef (AnimationEvent / TransitionEvent .animation) has no destructor releasing the animation's wrapper:
// an event without a wrapper of its own whose CSS animation or transition is wrapped stays allocated, so the JS
// runtime's held-ref bookkeeping never reads freed memory (contract change request: ~ForeignRef() { retarget(nullptr); }).
bool AnimationEngine::wrapperHeld(const PendingEvent& e) {
  return e.source && e.source->kind() != Animation::Kind::Script && e.source->hasWrapper() && !e.event->hasWrapper();
}

void AnimationEngine::keepIfWrapperHeld(const PendingEvent& e) {
  if (wrapperHeld(e)) keptEvents_.push_back(e.event);
}

void AnimationEngine::releaseElementData(dom::Element& e) {
  elementsWithData_.erase(std::remove(elementsWithData_.begin(), elementsWithData_.end(), &e), elementsWithData_.end());
}

void AnimationEngine::scheduleFrame() {
  if (dom::DocumentHost* host = document().host()) host->scheduleRenderingUpdate();
}

void AnimationEngine::requestRestyle(dom::Element& e) {
  // An element with interpolations skips the matched-properties cache (StyleResolver::cascadeAndBuild), which needs
  // no clearing here.
  if (&e.document() != &document() || !e.isConnected()) return;
  // Inside the recalc hook a dirty bit would be cleared by the walk (and leave stale child bits on the ancestors it
  // already visited): defer to the end of the frame.
  if (inRecalcHook_) {
    deferredRestyles_.push_back(RefPtr<dom::Element>(&e));
    return;
  }
  e.setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
}

void AnimationEngine::queueEvent(dom::EventTarget& target, RefPtr<dom::Event> event, std::optional<double> scheduledTime,
                                 const Animation* source) {
  events_.push_back({RefPtr<dom::EventTarget>(&target), std::move(event), scheduledTime, RefPtr<const Animation>(source), ++eventOrder_});
  scheduleFrame();
}

// Web Animations 1 §4.4.18 / HTML "update animations and send events" steps 3-4: the pending animation events,
// sorted by scheduled event time (unscheduled ones last), then composite order, then queue order.
void AnimationEngine::dispatchPendingEvents() {
  if (dispatching_ || events_.empty()) return;
  dispatching_ = true;
  std::vector<PendingEvent> events;
  events.swap(events_);
  std::stable_sort(events.begin(), events.end(), [](const PendingEvent& a, const PendingEvent& b) {
    if (a.scheduledTime.has_value() != b.scheduledTime.has_value()) return a.scheduledTime.has_value();
    if (a.scheduledTime && *a.scheduledTime != *b.scheduledTime) return *a.scheduledTime < *b.scheduledTime;
    if (a.source && b.source && a.source != b.source) return compositeOrderLess(*a.source, *b.source);
    return a.order < b.order;
  });
  for (PendingEvent& e : events) {
    if (e.source && e.source->pendingEvents_) --const_cast<Animation&>(*e.source).pendingEvents_;
    // An event that got a wrapper during dispatch dies through that wrapper's finalizer; see keepIfWrapperHeld.
    const bool animationWrapped = wrapperHeld(e);
    e.target->dispatchEvent(*e.event);
    if (animationWrapped && !e.event->hasWrapper()) keptEvents_.push_back(e.event);
  }
  dispatching_ = false;
}

// Web Animations 1 §5.5 "remove replaced animations": a finished, replaceable animation whose every target property
// is overridden by a later animation (in composite order) on the same target is removed.
void AnimationEngine::removeReplacedAnimations() {
  std::vector<RefPtr<Animation>> candidates;
  for (const auto& a : animations_) {
    if (a->replaceState() != Animation::ReplaceState::Active || a->kind() != Animation::Kind::Script) continue;
    if (a->playState() != Animation::PlayState::Finished) continue;
    if (!a->timeline() || !a->timeline()->isDocumentTimeline()) continue;
    KeyframeEffect* k = a->keyframeEffect();
    if (!k || !k->target() || k->properties().empty()) continue;
    candidates.push_back(a);
  }
  if (candidates.empty()) return;
  std::vector<RefPtr<Animation>> removed;
  for (const auto& a : candidates) {
    KeyframeEffect* k = a->keyframeEffect();
    ElementAnimations* d = ElementAnimations::get(*k->target());
    if (!d) continue;
    bool allReplaced = true;
    for (const PropertyKey& p : k->properties()) {
      bool replaced = false;
      for (Animation* other : d->animations) {
        if (other == a.get() || other->replaceState() == Animation::ReplaceState::Removed) continue;
        KeyframeEffect* ok = other->keyframeEffect();
        if (!ok || ok->pseudo() != k->pseudo() || !ok->affects(p)) continue;
        if (other->kind() != Animation::Kind::Script || !compositeOrderLess(*a, *other)) continue;
        // "replaceable": finished or filling, i.e. its effect is in effect now.
        if (!ok->isInEffect() && other->playState() != Animation::PlayState::Finished) continue;
        replaced = true;
        break;
      }
      if (!replaced) {
        allReplaced = false;
        break;
      }
    }
    if (allReplaced) removed.push_back(a);
  }
  for (const auto& a : removed) a->setReplaceStateRemoved();
}

void AnimationEngine::commitPendingTasks() {
  std::vector<RefPtr<Animation>> list = animations_;
  for (const auto& a : list) {
    if (a->pending()) a->commitPendingTask();
  }
}

bool AnimationEngine::applyDeferredRestyles() {
  const bool any = !deferredRestyles_.empty();
  processDeferredRestyles();
  return any;
}

void AnimationEngine::processDeferredRestyles() {
  if (deferredRestyles_.empty()) return;
  std::vector<RefPtr<dom::Element>> list;
  list.swap(deferredRestyles_);
  for (const auto& e : list) requestRestyle(*e);
}

// Drops animations that no longer need servicing: idle ones and finished script animations that no longer affect
// rendering (script keeps them alive while it holds them).
void AnimationEngine::pruneServiced() {
  animations_.erase(std::remove_if(animations_.begin(), animations_.end(),
                                   [](const RefPtr<Animation>& a) {
                                     if (a->pending()) return false;
                                     const Animation::PlayState s = a->playState();
                                     if (s == Animation::PlayState::Idle) return true;
                                     if (a->kind() != Animation::Kind::Script) return false;
                                     if (a->replaceState() == Animation::ReplaceState::Removed) return true;
                                     return s == Animation::PlayState::Finished && !a->isRelevant() &&
                                            !(a->effect() && a->effect()->isInEffect());
                                   }),
                    animations_.end());
}

namespace {

AnimationSlot* slotOf(dom::Element& owner, dom::PseudoId pseudo) {
  ElementAnimations* d = ElementAnimations::get(owner);
  return d ? d->slot(pseudo) : nullptr;
}

// CSS animations and transitions live while their owner (element or pseudo-element) has a box.
bool ownerRendered(dom::Element& owner, dom::PseudoId pseudo) {
  if (!owner.isConnected() || !owner.computedStyle()) return false;
  return pseudo == dom::PseudoId::None || owner.pseudoElementStyle(dom::PseudoKey(pseudo));
}

}  // namespace

// HTML §8.1.7.3 step 7 / Web Animations 1 §4.3.? "update animations and send events".
void AnimationEngine::updateAnimations(double timeMs) {
  if (inUpdate_) return;
  inUpdate_ = true;
  processDeferredRestyles();
  // §4.3.1: the document timeline's time, scaled by the --freeze-animations time scale (time scale 0 freezes it).
  documentTimeline().setCurrentTime(timeMs * timeScale_);
  // Tasks pending since an earlier frame are ready now (a page without step 11, e.g. a unit test).
  commitPendingTasks();
  // §4.4.15 for every animation: finished states, CSS animation and transition events, and the restyle of
  // everything that animates.
  std::vector<RefPtr<Animation>> list = animations_;
  for (const auto& a : list) {
    // CSS animations and transitions die with their owner's box (CSS Animations 1 §3, Transitions 1 §3).
    if (a->kind() == Animation::Kind::CSSAnimation) {
      auto& c = static_cast<CSSAnimation&>(*a);
      if (c.owningElement && !ownerRendered(*c.owningElement, c.owningPseudo)) {
        dom::Element* owner = c.owningElement;
        c.cancel();
        if (AnimationSlot* d = slotOf(*owner, c.owningPseudo)) {
          d->cssAnimations.erase(std::remove(d->cssAnimations.begin(), d->cssAnimations.end(), &c), d->cssAnimations.end());
        }
        continue;
      }
    } else if (a->kind() == Animation::Kind::CSSTransition) {
      auto& t = static_cast<CSSTransition&>(*a);
      if (t.owningElement && !ownerRendered(*t.owningElement, t.owningPseudo)) {
        dom::Element* owner = t.owningElement;
        t.cancel();
        if (AnimationSlot* d = slotOf(*owner, t.owningPseudo)) d->removeTransition(t);
        continue;
      }
    }
    // A finished animation's output stopped changing when it finished: it is restyled in the update that finishes it,
    // not in every later one (each restyle asks for another rendering update, so the page never went idle).
    const bool wasFinished = a->playState() == Animation::PlayState::Finished;
    a->timelineTicked();
    if (a->needsTicks() || (a->playState() == Animation::PlayState::Finished && !wasFinished)) {
      if (dom::Element* target = a->effectTarget()) requestRestyle(*target);
    }
  }
  removeReplacedAnimations();
  // Finished transitions are no longer running (CSS Transitions 1 §3 "completed transitions").
  for (const auto& a : list) {
    if (a->kind() != Animation::Kind::CSSTransition) continue;
    auto& t = static_cast<CSSTransition&>(*a);
    if (t.playState() == Animation::PlayState::Finished && t.owningElement) {
      if (AnimationSlot* d = slotOf(*t.owningElement, t.owningPseudo)) {
        if (d->transitionFor({t.transitionProperty, t.customProperty}) == &t) {
          d->removeTransition(t);
          requestRestyle(*t.owningElement);
        }
      }
    }
  }
  pruneServiced();
  inUpdate_ = false;
  dispatchPendingEvents();
}

// ARCHITECTURE.md §8.4 step 11.
bool AnimationEngine::snapshotScrollTimelines() {
  commitPendingTasks();
  bool changed = false;
  ScrollTimelineSource* src = engine_.scrollTimelineSource();
  std::vector<AnimationTimeline*> timelines = timelines_;
  std::vector<AnimationTimeline*> changedTimelines;
  for (AnimationTimeline* t : timelines) {
    if (!t->isScrollTimeline()) continue;
    if (static_cast<ScrollTimeline*>(t)->takeSnapshot(src)) changedTimelines.push_back(t);
  }
  if (!changedTimelines.empty()) {
    for (const auto& a : animations_) {
      if (std::find(changedTimelines.begin(), changedTimelines.end(), a->timeline()) == changedTimelines.end()) continue;
      if (a->pending()) a->commitPendingTask();
      a->timelineTicked();
      if (dom::Element* target = a->effectTarget()) {
        requestRestyle(*target);
        changed = true;
      }
    }
  }
  if (!deferredRestyles_.empty()) {
    processDeferredRestyles();
    changed = true;
  }
  dispatchPendingEvents();
  return changed;
}

bool AnimationEngine::hasRunningAnimations() const {
  if (!deferredRestyles_.empty() || !events_.empty()) return true;
  for (const auto& a : animations_) {
    if (a->needsTicks()) return true;
  }
  return false;
}

// The next time an animation's output changes (null: every frame or never). Running animations change every frame.
std::optional<double> AnimationEngine::nextServiceTime() const {
  std::optional<double> now = timelineTime();
  for (const auto& a : animations_) {
    if (a->needsTicks()) return now;
  }
  return std::nullopt;
}

// --- composite order and getAnimations ------------------------------------------------------------------------------

namespace {

int animationClass(const Animation& a) {
  if (a.kind() == Animation::Kind::CSSTransition && static_cast<const CSSTransition&>(a).owningElement) return 0;
  if (a.kind() == Animation::Kind::CSSAnimation && static_cast<const CSSAnimation&>(a).owningElement) return 1;
  return 2;
}

bool treeOrderLess(const dom::Element* a, const dom::Element* b) {
  if (a == b || !a || !b) return false;
  return (a->compareDocumentPosition(*b) & 0x04) != 0;   // DOCUMENT_POSITION_FOLLOWING: b follows a
}

// CSS Animations 2 §4.1 / Transitions 2 §3.1: an element, then its ::marker, ::before, other pseudos, ::after.
int pseudoOrder(dom::PseudoId p) {
  switch (p) {
    case dom::PseudoId::None: return 0;
    case dom::PseudoId::Marker: return 1;
    case dom::PseudoId::Before: return 2;
    case dom::PseudoId::After: return 4;
    default: return 3;
  }
}

}  // namespace

// Web Animations 1 §5.4.1 composite order with the animation classes of CSS Transitions 2 §3.1 (transitions first, by
// owning element, generation, then property name) and CSS Animations 2 §4.1 (by owning element, then position in
// animation-name), then the rest by their place in the global animation list.
bool AnimationEngine::compositeOrderLess(const Animation& a, const Animation& b) {
  const int ca = animationClass(a), cb = animationClass(b);
  if (ca != cb) return ca < cb;
  if (ca == 0) {
    const auto& x = static_cast<const CSSTransition&>(a);
    const auto& y = static_cast<const CSSTransition&>(b);
    if (x.owningElement != y.owningElement) return treeOrderLess(x.owningElement, y.owningElement);
    if (x.owningPseudo != y.owningPseudo) return pseudoOrder(x.owningPseudo) < pseudoOrder(y.owningPseudo);
    if (x.generation != y.generation) return x.generation < y.generation;
    return x.transitionPropertyName().toUtf8() < y.transitionPropertyName().toUtf8();
  }
  if (ca == 1) {
    const auto& x = static_cast<const CSSAnimation&>(a);
    const auto& y = static_cast<const CSSAnimation&>(b);
    if (x.owningElement != y.owningElement) return treeOrderLess(x.owningElement, y.owningElement);
    if (x.owningPseudo != y.owningPseudo) return pseudoOrder(x.owningPseudo) < pseudoOrder(y.owningPseudo);
    return x.nameIndex < y.nameIndex;
  }
  return a.sequence() < b.sequence();
}

std::vector<RefPtr<Animation>> AnimationEngine::relevantAnimations(const std::function<bool(const Animation&)>& filter) {
  // Pending style changes can create, update or cancel CSS animations and transitions (CSS Animations 2 §4.3: a
  // style flush first); the caller's binding flushes style, and deferred restyles are applied here.
  processDeferredRestyles();
  std::vector<RefPtr<Animation>> out;
  for (const auto& a : animations_) {
    if (!a->isRelevant() || !filter(*a)) continue;
    out.push_back(a);
  }
  std::stable_sort(out.begin(), out.end(), [](const RefPtr<Animation>& x, const RefPtr<Animation>& y) {
    return compositeOrderLess(*x, *y);
  });
  return out;
}

std::vector<RefPtr<Animation>> AnimationEngine::getAnimations(dom::Document& doc) {
  return relevantAnimations([&](const Animation& a) {
    dom::Element* t = a.effectTarget();
    return t && &t->document() == &doc && t->isConnected();
  });
}

std::vector<RefPtr<Animation>> AnimationEngine::getAnimations(dom::Element& element, bool subtree) {
  return relevantAnimations([&](const Animation& a) {
    dom::Element* t = a.effectTarget();
    if (!t) return false;
    // The effect target of a pseudo-element animation is the pseudo-element, a descendant (Web Animations 1 §6.?
    // getAnimations(): only with subtree).
    const bool pseudo = a.keyframeEffect() && a.keyframeEffect()->pseudo() != dom::PseudoId::None;
    if (t == &element) return !pseudo || subtree;
    if (!subtree) return false;
    for (dom::Node* n = t->parentNode() ? static_cast<dom::Node*>(t->parentNode()) : nullptr; n;
         n = n->parentNode() ? static_cast<dom::Node*>(n->parentNode()) : static_cast<dom::Node*>(n->shadowHost())) {
      if (n == &element) return true;
    }
    return false;
  });
}

// --- the effect stack for the cascade -----------------------------------------------------------------------------

std::shared_ptr<const ComputedStyle> AnimationEngine::baseStyle(dom::Element& element, const ComputedStyle* parent,
                                                                const ComputedStyle* layoutParent, bool startingStyle,
                                                                dom::PseudoId pseudo) {
  const dom::PseudoKey key = pseudo == dom::PseudoId::None ? dom::PseudoKey() : dom::PseudoKey(pseudo);
  StyleResolverState state(engine_, element, key, parent, layoutParent);
  MatchResult result;
  bool any = false;
  engine_.resolver().matchAllRules(element, key, result, any, nullptr, startingStyle);
  StyleCascade cascade(state);
  cascade.addMatchResult(result);
  cascade.apply();
  state.recordUnitFlags();
  adjustComputedStyle(state);
  return state.style().build();
}

namespace {

std::vector<Animation*> stackFor(ElementAnimations& d, dom::PseudoId pseudo, const PropertyKey& p, bool transitions,
                                 const Animation* upTo) {
  std::vector<Animation*> stack;
  for (Animation* a : d.animations) {
    const bool isTransition = a->kind() == Animation::Kind::CSSTransition;
    if (isTransition != transitions) continue;
    if (a->replaceState() == Animation::ReplaceState::Removed) continue;
    KeyframeEffect* k = a->keyframeEffect();
    if (!k || k->pseudo() != pseudo || !k->affects(p)) continue;
    stack.push_back(a);
  }
  std::stable_sort(stack.begin(), stack.end(), [](Animation* x, Animation* y) { return AnimationEngine::compositeOrderLess(*x, *y); });
  if (upTo) {
    auto it = std::find(stack.begin(), stack.end(), upTo);
    if (it != stack.end()) stack.erase(it + 1, stack.end());
  }
  return stack;
}

}  // namespace

// Web Animations 1 §5.4.? "the effect stack": every effect on the property in composite order, each compositing
// onto the result of those below it; the bottom's underlying value is the base computed value.
RefPtr<const css::CSSValue> AnimationEngine::sampleStack(ElementAnimations& d, const PropertyKey& p,
                                                         StyleResolverState& state, bool transitions, const Animation* upTo) {
  const dom::PseudoId pseudo = state.pseudoId();
  std::vector<Animation*> stack = stackFor(d, pseudo, p, transitions, upTo);
  if (stack.empty()) return nullptr;
  dom::Element& element = state.element();
  AnimationSlot& slot = d.ensureSlot(pseudo);
  auto baseValue = [&]() -> RefPtr<const css::CSSValue> {
    if (!slot.passBase) slot.passBase = baseStyle(element, state.parentStyle(), state.layoutParentStyle(), false, pseudo);
    if (p.id == css::PropertyId::Variable) {
      const css::CSSValue* v = slot.passBase->customProperty(p.custom);
      return v ? RefPtr<const css::CSSValue>(v) : nullptr;
    }
    ComputedValueContext ctx;
    ctx.element = &element;
    ctx.zoom = slot.passBase->effectiveZoom();
    return computedValueForProperty(p.id, *slot.passBase, ctx);
  };
  // Font-relative keyframe values resolve against this frame's animated font-size (Chrome samples font-size first).
  RefPtr<const css::CSSValue> fontSize;
  if (p.id != css::PropertyId::FontSize && p.id != css::PropertyId::Variable) {
    const PropertyKey fs{css::PropertyId::FontSize, AtomicString()};
    if (!stackFor(d, pseudo, fs, false, nullptr).empty()) fontSize = sampleStack(d, fs, state, false);
    if (!fontSize && !stackFor(d, pseudo, fs, true, nullptr).empty()) fontSize = sampleStack(d, fs, state, true);
  }
  RefPtr<const css::CSSValue> result;
  bool haveResult = false;
  for (Animation* a : stack) {
    RefPtr<const css::CSSValue> below = result;
    const bool belowKnown = haveResult;
    RefPtr<const css::CSSValue> v = a->keyframeEffect()->sample(p, state, [&]() -> RefPtr<const css::CSSValue> {
      return belowKnown ? below : baseValue();
    }, fontSize.get());
    if (v) {
      result = std::move(v);
      haveResult = true;
    }
  }
  if (!haveResult || !result) return nullptr;
  // Computed-value forms of structured values (basic shapes, transform and filter lists, shadows) go back through the
  // property's parser, so the style builder receives the specified-value shape it converts.
  if (p.id != css::PropertyId::Variable &&
      (result->is<css::CSSFunctionValue>() || result->is<css::CSSValueList>() || result->is<css::CSSPairValue>())) {
    css::ParserContext ctx;
    RefPtr<css::CSSPropertyValueSet> set = css::CSSPropertyValueSet::create(css::ParserMode::Standards);
    if (set->setFromString(p.id, AtomicString(), result->cssText().view(), false, ctx)) {
      if (const css::CSSPropertyValue* v = set->find(p.id); v && v->value) return v->value;
    }
  }
  return result;
}

const ActiveInterpolations* AnimationEngine::interpolationsFor(dom::Element& element, dom::Element::PseudoId pseudo,
                                                               CascadeOrigin origin) const {
  ElementAnimations* d = ElementAnimations::get(element);
  if (!d || (d->animations.empty())) return nullptr;
  const bool transitions = origin == CascadeOrigin::Transition;
  std::vector<PropertyKey> props;
  for (Animation* a : d->animations) {
    if ((a->kind() == Animation::Kind::CSSTransition) != transitions) continue;
    if (a->replaceState() == Animation::ReplaceState::Removed) continue;
    KeyframeEffect* k = a->keyframeEffect();
    if (!k || k->pseudo() != pseudo || !k->isInEffect()) continue;
    for (const PropertyKey& p : k->properties())
      if (std::find(props.begin(), props.end(), p) == props.end()) props.push_back(p);
  }
  AnimationSlot* slot = props.empty() ? d->slot(pseudo) : &d->ensureSlot(pseudo);
  if (slot && !transitions) slot->passBase.reset();   // the Animation origin is asked first: a new resolution starts
  if (props.empty()) return nullptr;
  ActiveInterpolations& list = transitions ? slot->transitionInterpolations : slot->animationInterpolations;
  list.clear();
  slot->sampledThisPass = true;
  auto* self = const_cast<AnimationEngine*>(this);
  for (const PropertyKey& p : props) {
    ActiveInterpolation ai;
    ai.id = p.id;
    ai.customName = p.custom;
    ai.sample = [self, d, p, transitions](StyleResolverState& state) { return self->sampleStack(*d, p, state, transitions); };
    list.push_back(std::move(ai));
  }
  return &list;
}

std::optional<RefPtr<const css::CSSValue>> interpolate(css::PropertyId id, const css::CSSValue& from,
                                                       const css::CSSValue& to, double progress, StyleResolverState&) {
  PropertyKey key{id, AtomicString()};
  if (!animation::isInterpolable(key, from, to)) return std::nullopt;
  return animation::interpolateValues(key, from, to, progress);
}

}  // namespace web::style

namespace web::style::bindings {

DocumentTimeline* documentTimeline(dom::Document& document) { return &AnimationEngine::timelineFor(document); }

// The event's animation is whatever the init dictionary or the engine gave it (a CSSAnimation / CSSTransition).
CSSAnimation* animationEventAnimation(dom::AnimationEvent& e) {
  auto* a = e.animation() ? dynamic_cast<Animation*>(e.animation()) : nullptr;
  return a && a->kind() == Animation::Kind::CSSAnimation ? static_cast<CSSAnimation*>(a) : nullptr;
}

CSSTransition* transitionEventAnimation(dom::TransitionEvent& e) {
  auto* a = e.animation() ? dynamic_cast<Animation*>(e.animation()) : nullptr;
  return a && a->kind() == Animation::Kind::CSSTransition ? static_cast<CSSTransition*>(a) : nullptr;
}

}  // namespace web::style::bindings
