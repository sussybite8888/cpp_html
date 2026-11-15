// ScrollManager core: programmatic scrolling, smooth scroll animations, scroll and scrollend events, scrollIntoView and
// fragment scrolling, and the glue to snapping and anchoring. Wheel and keyboard scrolling is in scroll_input.cpp.
#include "browser/scroll/scroll_manager.h"

#include <algorithm>
#include <cmath>

#include "browser/frame.h"
#include "browser/page.h"
#include "browser/rendering.h"
#include "browser/scroll/scroll_state.h"
#include "browser/scroll/scroll_util.h"
#include "browser/window.h"
#include "dom/document.h"
#include "dom/element.h"
#include "dom/event_target.h"
#include "dom/geometry/dom_rect.h"
#include "dom/node_traversal.h"
#include "layout/cssom_view.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "layout/scroll/scrollable_area.h"

namespace web::browser {

ScrollManager::ScrollManager(Page& page) : page_(page) {}
ScrollManager::~ScrollManager() = default;

// --- per-scroller state ----------------------------------------------------------------------------------------------------

bool PendingTargets::add(dom::EventTarget& target) {
  if (!set.insert(&target).second) return false;
  list.push_back(&target);
  return true;
}
void PendingTargets::rebuild() {
  set.clear();
  for (const auto& t : list) set.insert(t.get());
}

ScrollerState* ScrollManager::stateFor(dom::Node& node, bool create) {
  auto found = index_.find(&node);
  if (found != index_.end()) return found->second;
  if (!create) return nullptr;
  // Scrollers whose element left the document, or whose document is no longer shown, have nothing left to track. Looked for
  // when the count has doubled since the last time, so a page with many scrollers pays for it once per doubling.
  if (states_.size() >= pruneAt_) {
    states_.erase(std::remove_if(states_.begin(), states_.end(),
                                 [](const std::unique_ptr<ScrollerState>& s) {
                                   if (s->anim) return false;
                                   if (s->node->isDocumentNode()) return scroll::frameOfDocument(static_cast<dom::Document&>(*s->node)) == nullptr;
                                   return !s->node->isConnected();
                                 }),
                  states_.end());
    index_.clear();
    for (const auto& s : states_) index_[s->node.get()] = s.get();
    pruneAt_ = std::max<size_t>(64, states_.size() * 2);
  }
  states_.push_back(std::make_unique<ScrollerState>());
  states_.back()->node = &node;
  index_[&node] = states_.back().get();
  return states_.back().get();
}

ScrollerState* ScrollManager::stateFor(const layout::ScrollableArea& area, bool create) {
  dom::Node* node = scroll::nodeOf(area);
  return node ? stateFor(*node, create) : nullptr;
}

// A scroll, its animation or its events want a frame; nothing painted is stale by that (Frame::scrollOffsetChanged).
void ScrollManager::requestFrame(dom::Node& node) {
  if (Frame* frame = scroll::frameOf(node)) frame->scrollOffsetChanged();
}

bool ScrollManager::isAnimating(const layout::ScrollableArea& area) const {
  dom::Node* node = scroll::nodeOf(area);
  if (!node) return false;
  auto found = index_.find(node);
  return found != index_.end() && found->second->anim.has_value();
}

bool ScrollManager::hasPendingWork() const {
  for (const auto& s : states_)
    if (s->anim || s->scrollEndDueMs >= 0) return true;
  return !pendingScrollEvents_.list.empty() || !pendingScrollEndEvents_.list.empty();
}

// --- applying offsets ------------------------------------------------------------------------------------------------------

// Sets the offset (clamped by the area) and does what every scroll implies: the scroll event is queued, the anchor is kept
// current, positioned boxes anchored inside the scroller follow (CSS Anchor Positioning 1 §4.2) and a frame is requested so the
// new offset is painted. False when the offset did not change.
bool ScrollManager::applyOffset(layout::ScrollableArea& area, gfx::Point target, layout::ScrollType type) {
  const gfx::Point before = area.scrollOffset();
  area.setScrollOffset(target, type);
  if (area.scrollOffset() == before) return false;
  dom::Node* node = scroll::nodeOf(area);
  if (!node) return true;
  markScrolled(*node);
  Frame* frame = scroll::frameOf(*node);
  if (ScrollerState* st = stateFor(*node, true)) {
    st->scrolledSinceEnd = true;
    // §2.2: scrolling is what makes a new anchor necessary; it is chosen at once while layout is clean, since the next
    // layout needs the position from before it.
    if (type != layout::ScrollType::Anchoring && frame && scroll::layoutIsClean(*frame)) st->anchor.save(area);
  }
  if (frame) {
    if (frame->hasLayoutView()) layout::updateAnchorScrollOffsets(frame->layoutView());
    frame->scrollOffsetChanged();
  }
  return true;
}

bool ScrollManager::scrollFromCompositor(Frame& frame, gfx::Point delta) {
  if (!frame.hasLayoutView()) return false;
  layout::ScrollableArea& area = frame.layoutView().viewportScroller();
  const gfx::Point before = area.scrollOffset();
  area.setScrollOffset(before + delta, layout::ScrollType::User);
  if (area.scrollOffset() == before) return false;
  dom::Node* node = scroll::nodeOf(area);
  if (!node) return true;
  markScrolled(*node);
  if (ScrollerState* st = stateFor(*node, true)) {
    if (st->anim) cancelAnimation(*st);
    st->scrolledSinceEnd = true;
    if (scroll::layoutIsClean(frame)) st->anchor.save(area);
  }
  layout::updateAnchorScrollOffsets(frame.layoutView());
  frame.scrollOffsetChanged();
  return true;
}

void ScrollManager::cancelAnimation(ScrollerState& st) {
  st.anim.reset();
  st.animStarted = false;
}

// `scrollend` is due once the scroller stopped moving: no animation running.
void ScrollManager::finishIfIdle(ScrollerState& st) {
  if (st.anim || !st.scrolledSinceEnd) return;
  st.scrollEndDueMs = -1;
  st.scrolledSinceEnd = false;
  queueScrollEnd(*st.node);
}

void ScrollManager::queueScrollEnd(dom::EventTarget& target) {
  pendingScrollEndEvents_.add(target);
  if (target.isNode()) requestFrame(static_cast<dom::Node&>(target));
}

void ScrollManager::markScrolled(dom::EventTarget& target) {
  pendingScrollEvents_.add(target);
}

// --- smooth scrolling ------------------------------------------------------------------------------------------------------

// CSSOM View §12.2 step "behavior": `auto` is the scroll-behavior of the scrolling box's element (the root element's for the
// viewport). Frozen animations (screenshots and tests) scroll at once.
ScrollBehavior ScrollManager::resolveBehavior(const layout::ScrollableArea& area, ScrollBehavior behavior) const {
  if (page_.settings().freezeAnimations) return ScrollBehavior::Instant;
  if (behavior != ScrollBehavior::Auto) return behavior;
  const style::ComputedStyle* style = scroll::scrollerStyle(area);
  return style && style->scrollBehavior() == style::EScrollBehavior::Smooth ? ScrollBehavior::Smooth : ScrollBehavior::Instant;
}

void ScrollManager::startAnimation(layout::ScrollableArea& area, ScrollerState& st, gfx::Point target, DurationBehavior behavior,
                                   bool user) {
  const double now = page_.nowMs();
  if (st.anim && st.animUser == user) {
    st.anim->retarget(now, target);  // cc UpdateTarget: keeps the speed
  } else {
    st.anim.emplace(area.scrollOffset(), target, now, behavior);
    st.animStarted = false;
  }
  st.animUser = user;
  st.scrollEndDueMs = -1;  // `scrollend` waits for this animation
  requestFrame(*st.node);
}

// One frame of an animation. The first frame after the request already shows one frame of progress: Chrome's samples at the
// k-th frame are the curve at k/60 s (tests/probes/browser-scrolling/smooth.js).
void ScrollManager::tickState(ScrollerState& st, double nowMs) {
  if (!st.anim) return;
  layout::ScrollableArea* area = scroll::areaOf(*st.node);
  if (!area) {
    cancelAnimation(st);
    return;
  }
  if (!st.animStarted) {
    st.anim->restartClock(nowMs - kScrollFrameMs);
    st.animStarted = true;
  }
  const bool done = st.anim->finishedAt(nowMs);
  applyOffset(*area, st.anim->valueAt(nowMs), st.animUser ? layout::ScrollType::User : layout::ScrollType::Programmatic);
  if (done) {
    cancelAnimation(st);
    st.scrollEndDueMs = nowMs + 1;  // `scrollend` at the next frame
    requestFrame(*st.node);
  } else {
    requestFrame(*st.node);
  }
}

void ScrollManager::tickAnimations(double timeMs) {
  for (size_t i = 0; i < states_.size(); ++i)
    if (states_[i]->anim) tickState(*states_[i], timeMs);
}

// --- programmatic scrolling ------------------------------------------------------------------------------------------------

// CSS Scroll Snap 1 §6.1: a scroll ending at `target` ends at a snap position instead, along the axes it moves. scrollTo()
// chooses the closest position to where it ends; scrollBy() (`directional`) only among those past where it started in its
// direction (Chrome: SnapSelectionStrategy::CreateForEndAndDirection), so it cannot snap back to the position it left, and
// scroll-snap-stop: always limits it (tests/probes/browser-scrolling/snap.js). An axis that moved to a place that is not a snap
// position is no longer "snapped to" an area (the re-snap after layout leaves it alone).
static gfx::Point snapProgrammatic(layout::ScrollableArea& area, ScrollerState* st, gfx::Point current, gfx::Point target,
                                   bool directional) {
  const style::ComputedStyle* style = scroll::scrollerStyle(area);
  if (!style || style->scrollSnapType().axis == style::ScrollSnapType::Axis::None) return target;
  SnapContainer container = buildSnapContainer(area);
  SnapRequest request;
  request.kind = directional ? SnapRequest::Kind::EndAndDirection : SnapRequest::Kind::EndPosition;
  request.start = current;
  request.end = target;
  request.snapX = target.x != current.x;
  request.snapY = target.y != current.y;
  std::optional<SnapResult> snapped = findSnapPosition(container, request);
  if (st) {
    st->snap = container;
    st->snapKnown = true;
    if (request.snapX) st->snapTargetX = snapped && snapped->snappedX ? snapped->targetX : nullptr;
    if (request.snapY) st->snapTargetY = snapped && snapped->snappedY ? snapped->targetY : nullptr;
  }
  return snapped ? snapped->offset : target;
}

void ScrollManager::scrollTo(layout::ScrollableArea& area, gfx::Point offset, ScrollBehavior behavior) {
  performScroll(area, offset, behavior, false);
}

void ScrollManager::scrollBy(layout::ScrollableArea& area, gfx::Point delta, ScrollBehavior behavior) {
  const gfx::Point at = area.scrollOffset();
  performScroll(area, gfx::Point(at.x + delta.x, at.y + delta.y), behavior, true);
}

void ScrollManager::performScroll(layout::ScrollableArea& area, gfx::Point offset, ScrollBehavior behavior, bool directional) {
  ScrollerState* st = stateFor(area, true);
  const gfx::Point current = area.scrollOffset();
  gfx::Point target = scroll::clampOffset(area, offset);
  if (target != current) target = scroll::clampOffset(area, snapProgrammatic(area, st, current, target, directional));
  if (st && target != current && resolveBehavior(area, behavior) == ScrollBehavior::Smooth) {
    startAnimation(area, *st, target, DurationBehavior::DeltaBased, false);
    return;
  }
  // An instant scroll ends a running animation where it stands before moving on.
  if (st) cancelAnimation(*st);
  applyOffset(area, target, layout::ScrollType::Programmatic);
  if (st) finishIfIdle(*st);
}

namespace {

using Align = layout::ScrollIntoViewOptions::Align;

// CSSOM View §6.6 "scroll an element into view" along one axis: the change of the scroll offset that aligns the target
// interval [t0, t1] with the scrollport [p0, p1] (start edge first; `high` mirrors an axis whose start is the high edge).
double alignDelta(Align align, bool high, double t0, double t1, double p0, double p1) {
  if (high) {
    const double r = alignDelta(align, false, -t1, -t0, -p1, -p0);
    return -r;
  }
  switch (align) {
    case Align::Start: return t0 - p0;
    case Align::End: return t1 - p1;
    case Align::Center: return (t0 + t1) / 2 - (p0 + p1) / 2;
    case Align::Nearest: break;
  }
  const double targetSize = t1 - t0, portSize = p1 - p0;
  if (t0 >= p0 && t1 <= p1) return 0;
  if (t0 < p0 && t1 > p1) return 0;
  if (t0 < p0 && targetSize < portSize) return t0 - p0;
  if (t1 > p1 && targetSize > portSize) return t0 - p0;
  return t1 - p1;
}

double resolvePx(const style::Length& l, double base) { return l.isSpecified() ? static_cast<double>(l.resolveFloat(static_cast<float>(base))) : 0.0; }

// The viewport's step of the plan, with the root element's scroll-padding (CSS Scroll Snap 1 §3.2: the viewport takes the
// scroll-padding of the root element, which layout's plan, reading the view box's own style, does not know) and the
// target's current scroll-margin. `inner` are the scrolls of the containers inside the viewport, applied for the measurement.
// Horizontal writing modes only; others keep the plan's value.
std::optional<gfx::Point> viewportStep(Frame& frame, dom::Element& element, const layout::ScrollIntoViewOptions& plan,
                                       const std::vector<layout::ScrollIntoViewStep>& steps, layout::ScrollableArea& viewport) {
  const style::ComputedStyle* rootStyle = scroll::scrollerStyle(viewport);
  if (!rootStyle || !rootStyle->writingDirection().isHorizontal() || !element.layoutObject()) return std::nullopt;
  struct Saved {
    layout::ScrollableArea* area;
    gfx::Point offset;
  };
  std::vector<Saved> saved;
  for (const layout::ScrollIntoViewStep& step : steps) {
    if (!step.area || step.area == &viewport) continue;
    saved.push_back({step.area, step.area->scrollOffset()});
    step.area->setScrollOffset(step.offset, layout::ScrollType::Programmatic);
  }
  RefPtr<dom::DOMRect> rect = layout::getBoundingClientRect(element);
  for (auto it = saved.rbegin(); it != saved.rend(); ++it) it->area->setScrollOffset(it->offset, layout::ScrollType::Programmatic);
  if (!rect) return std::nullopt;
  const style::ComputedStyle& target = scroll::currentStyle(*element.layoutObject());
  const gfx::IntSize size = frame.frameViewportSize();
  const double w = size.width, h = size.height;
  const double pt = resolvePx(rootStyle->scrollPaddingTop(), h), pb = resolvePx(rootStyle->scrollPaddingBottom(), h),
               pl = resolvePx(rootStyle->scrollPaddingLeft(), w), pr = resolvePx(rootStyle->scrollPaddingRight(), w);
  const double mt = resolvePx(target.scrollMarginTop(), 0), mb = resolvePx(target.scrollMarginBottom(), 0),
               ml = resolvePx(target.scrollMarginLeft(), 0), mr = resolvePx(target.scrollMarginRight(), 0);
  const bool rtl = !rootStyle->writingDirection().isLtr();
  const double dx = alignDelta(plan.inlineAlign, rtl, rect->left() - ml, rect->right() + mr, pl, std::max(pl, w - pr));
  const double dy = alignDelta(plan.block, false, rect->top() - mt, rect->bottom() + mb, pt, std::max(pt, h - pb));
  const gfx::Point at = viewport.scrollOffset();
  return gfx::Point(at.x + static_cast<float>(dx), at.y + static_cast<float>(dy));
}

}  // namespace

void ScrollManager::scrollIntoView(dom::Element& element, const ScrollIntoViewOptions& options) {
  auto align = [](ScrollLogicalPosition p) {
    switch (p) {
      case ScrollLogicalPosition::Start: return Align::Start;
      case ScrollLogicalPosition::Center: return Align::Center;
      case ScrollLogicalPosition::End: return Align::End;
      case ScrollLogicalPosition::Nearest: break;
    }
    return Align::Nearest;
  };
  layout::ScrollIntoViewOptions plan;
  plan.block = align(options.block);
  plan.inlineAlign = align(options.inlinePosition);
  plan.container = layout::ScrollIntoViewOptions::Container::All;
  std::vector<layout::ScrollIntoViewStep> steps = layout::planScrollIntoView(element, plan);
  Frame* frame = scroll::frameOf(element);
  for (layout::ScrollIntoViewStep& step : steps) {
    if (!step.area) continue;
    if (frame && scroll::isViewport(*step.area))
      if (std::optional<gfx::Point> corrected = viewportStep(*frame, element, plan, steps, *step.area)) step.offset = *corrected;
    scrollTo(*step.area, step.offset, options.behavior);
  }
}

// An empty inline (`<a name=x></a>`) has no box to report; where it sits is where the next box in the document starts.
static dom::Element* elementWithGeometry(dom::Element& element) {
  auto empty = [](dom::Element& e) {
    RefPtr<dom::DOMRect> r = layout::getBoundingClientRect(e);
    return !r || (r->width() == 0 && r->height() == 0 && r->top() == 0 && r->left() == 0);
  };
  dom::Element* e = &element;
  for (int tries = 0; e && empty(*e) && tries < 64; ++tries) {
    dom::Element* next = dom::ElementTraversal::next(*e);
    if (!next) break;
    e = next;
  }
  return e;
}

// HTML §7.4.6.3 "scroll to the fragment" steps 3-5: the element is scrolled into view with block start, inline nearest;
// "top" (a null element) is the beginning of the document.
void ScrollManager::scrollToFragment(dom::Document& document, dom::Element* indicated, ScrollBehavior behavior) {
  Frame* frame = scroll::frameOfDocument(document);
  if (!frame) return;
  frame->updateStyleAndLayout();
  if (!frame->hasLayoutView()) return;
  if (!indicated) {
    scrollTo(frame->layoutView().viewportScroller(), gfx::Point(0, 0), behavior);
    return;
  }
  if (!indicated->layoutObject()) return;  // display: none: nothing to show, as in Chrome
  dom::Element* target = elementWithGeometry(*indicated);
  ScrollIntoViewOptions options;
  options.behavior = behavior;
  options.block = ScrollLogicalPosition::Start;
  options.inlinePosition = ScrollLogicalPosition::Nearest;
  scrollIntoView(target ? *target : *indicated, options);
}

// --- snapping and anchoring ------------------------------------------------------------------------------------------------

// CSS Scroll Snap 1 §6.3 "Re-snapping After Layout": when the container's snap areas or snapport changed, the scroller moves
// to where the areas it was snapped to are now, else to the closest snap position (Blink's SnapAfterLayout). Instant.
void ScrollManager::resnap(layout::ScrollableArea& area, ScrollerState& st, const void* layout) {
  const style::ComputedStyle* style = scroll::scrollerStyle(area);
  const bool snaps = style && style->scrollSnapType().axis != style::ScrollSnapType::Axis::None;
  if (!snaps) {
    if (st.snapKnown) {
      st.snapKnown = false;
      st.snap = SnapContainer();
      st.snapTargetX = st.snapTargetY = nullptr;
      publishSnapData(area, st.snap);
    }
    return;
  }
  // The data only changes with layout, or with a style that needs none (scroll-margin, scroll-snap-stop): the second is checked
  // every frame for small containers and not at all while the scroller animates or for huge ones.
  const bool layoutChanged = layout != st.snapLayout;
  if (st.snapKnown && !layoutChanged && (st.anim || st.snap.areas.size() > 200)) return;
  st.snapLayout = layout;
  SnapContainer now = buildSnapContainer(area);
  if (st.snapKnown && now == st.snap) return;
  st.snap = now;
  st.snapKnown = true;
  publishSnapData(area, now);
  if (st.anim) return;  // the animation is going to a position that was chosen before; it is not interrupted
  SnapRequest request;
  request.kind = SnapRequest::Kind::Target;
  request.start = request.end = area.scrollOffset();
  request.targetX = st.snapTargetX;
  request.targetY = st.snapTargetY;
  std::optional<SnapResult> result = findSnapPosition(now, request);
  if (!result) return;
  if (result->snappedX) st.snapTargetX = result->targetX;
  if (result->snappedY) st.snapTargetY = result->targetY;
  const gfx::Point target = scroll::clampOffset(area, result->offset);
  if (target != area.scrollOffset()) {
    applyOffset(area, target, layout::ScrollType::Programmatic);
    finishIfIdle(st);
  }
}

void ScrollManager::applySnap(layout::ScrollableArea& area) {
  ScrollerState* st = stateFor(area, true);
  if (st) {
    st->snapKnown = false;  // the data is taken afresh and the scroller snaps whatever the old data said
    resnap(area, *st, nullptr);
  }
}

// CSS Scroll Anchoring 1 §2.4: after layout, the scroller moves by how far the anchor node moved. The anchor is chosen
// again when a suppression trigger fired.
void ScrollManager::adjustAnchor(layout::ScrollableArea& area, ScrollerState& st) {
  if (!st.anchor.node()) {
    st.anchor.save(area);
    return;
  }
  const gfx::Point delta = st.anchor.adjustmentFor(area);
  if (delta.x != 0 || delta.y != 0) {
    const gfx::Point at = area.scrollOffset();
    applyOffset(area, gfx::Point(at.x + delta.x, at.y + delta.y), layout::ScrollType::Anchoring);
  }
  st.anchor.save(area);
}

void ScrollManager::applyScrollAnchoring(layout::ScrollableArea& area) {
  if (ScrollerState* st = stateFor(area, false)) adjustAnchor(area, *st);
}

// Every scroll container whose scroll-snap-type is set is tracked, whether or not it was ever scrolled, so that its initial
// snap position (and later layout changes) are applied. The tree is scanned when the root fragment changed.
void ScrollManager::discoverSnapContainers(Frame& frame) {
  layout::LayoutView& view = frame.layoutView();
  ScrollerState* root = stateFor(*frame.document(), true);
  if (!root) return;
  const void* signature = view.rootFragment();
  if (signature && root->scannedLayout == signature) return;
  root->scannedLayout = signature;
  std::vector<const layout::LayoutObject*> stack{&view};
  while (!stack.empty()) {
    const layout::LayoutObject* o = stack.back();
    stack.pop_back();
    if (o->isBox() && static_cast<const layout::LayoutBox*>(o)->scrollableArea() && !o->isView() && o->node() &&
        o->style().scrollSnapType().axis != style::ScrollSnapType::Axis::None)
      stateFor(*o->node(), true);
    for (const layout::LayoutObject* c = o->firstChild(); c; c = c->nextSibling()) stack.push_back(c);
  }
}

void ScrollManager::maintain(Frame& frame) {
  dom::Document* document = frame.document();
  if (!document || !frame.hasLayoutView()) return;
  if (!scroll::layoutIsClean(frame)) {
    // Changes are pending: layout runs later in this update, and what anchoring and snapping do afterwards is seen at the next one.
    for (const auto& s : states_)
      if (s->anchor.node() && !s->deferred && &s->node->document() == document) {
        s->deferred = true;  // once: a document that never gets clean must not keep frames coming
        frame.scheduleRenderingUpdate();
      }
    return;
  }
  discoverSnapContainers(frame);
  const void* layout = frame.layoutView().rootFragment();
  for (size_t i = 0; i < states_.size(); ++i) {
    ScrollerState& st = *states_[i];
    if (&st.node->document() != document) continue;
    layout::ScrollableArea* area = scroll::areaOf(*st.node);
    if (!area) continue;
    st.deferred = false;
    adjustAnchor(*area, st);
    resnap(*area, st, layout);
  }
}

void ScrollManager::willLayout(Frame& frame) {
  dom::Document* document = frame.document();
  if (!document || !frame.hasLayoutView()) return;
  for (const auto& s : states_) {
    if (&s->node->document() != document || s->anchor.node()) continue;
    if (layout::ScrollableArea* area = scroll::areaOf(*s->node)) s->anchor.save(*area);
  }
}

void ScrollManager::didLayout(Frame& frame) { maintain(frame); }

// Scrollers and pending events of documents that are no longer shown (navigated away, frames gone) are let go, so the
// manager never keeps a retired document alive.
void ScrollManager::pruneDead() {
  const size_t before = states_.size();
  states_.erase(std::remove_if(states_.begin(), states_.end(),
                               [](const std::unique_ptr<ScrollerState>& s) { return !s->anim && scroll::frameOf(*s->node) == nullptr; }),
                states_.end());
  if (states_.size() != before) {
    index_.clear();
    for (const auto& s : states_) index_[s->node.get()] = s.get();
  }
  auto gone = [](const RefPtr<dom::EventTarget>& t) { return t->isNode() && scroll::frameOf(static_cast<dom::Node&>(*t)) == nullptr; };
  for (PendingTargets* pending : {&pendingScrollEvents_, &pendingScrollEndEvents_}) {
    const size_t n = pending->list.size();
    pending->list.erase(std::remove_if(pending->list.begin(), pending->list.end(), gone), pending->list.end());
    if (pending->list.size() != n) pending->rebuild();
  }
}

// --- "run the scroll steps" ---------------------------------------------------------------------------------------------

// HTML §8.4 "run the scroll steps" and the matching CSSOM View step for `scrollend`: for each pending target of this
// document, fire `scroll` (bubbling at the document for the viewport, not at elements), then `scrollend` for the scrollers that
// finished moving.
void ScrollManager::runScrollSteps(dom::Document& document) {
  pruneDead();
  const double now = page_.nowMs();
  for (size_t i = 0; i < states_.size(); ++i) {
    ScrollerState& st = *states_[i];
    if (&st.node->document() != &document) continue;
    if (st.anim) tickState(st, now);
    if (st.scrollEndDueMs >= 0 && !st.anim) {
      if (now >= st.scrollEndDueMs) finishIfIdle(st);
      else requestFrame(*st.node);
    }
  }
  if (Frame* frame = scroll::frameOfDocument(document)) maintain(*frame);

  auto take = [&](PendingTargets& pending) {
    std::vector<RefPtr<dom::EventTarget>> targets, rest;
    for (auto& t : pending.list) {
      if (t->isNode() && &static_cast<dom::Node&>(*t).document() == &document) targets.push_back(t);
      else rest.push_back(t);
    }
    if (!targets.empty()) {
      pending.list = std::move(rest);
      pending.rebuild();
    }
    return targets;
  };
  std::vector<RefPtr<dom::EventTarget>> scrolls = take(pendingScrollEvents_);
  std::vector<RefPtr<dom::EventTarget>> ends = take(pendingScrollEndEvents_);
  for (auto& t : scrolls) t->dispatchSimpleEvent(AtomicString("scroll"), t.get() == &document);
  for (auto& t : ends) t->dispatchSimpleEvent(AtomicString("scrollend"), t.get() == &document);
}

}  // namespace web::browser
