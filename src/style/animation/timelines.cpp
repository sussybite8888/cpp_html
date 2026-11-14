// Timelines: the document timeline (Web Animations 1 §4.3.1) and the scroll and view progress timelines
// (Scroll-driven Animations 1 §2-§4: progress, named ranges, attachment ranges).
#include <algorithm>
#include <cmath>

#include "dom/document.h"
#include "dom/node_traversal.h"
#include "style/animation/animation_engine.h"
#include "style/computed_style.h"

namespace web::style {

// --- AnimationTimeline ---------------------------------------------------------------------------------------------

AnimationTimeline::~AnimationTimeline() {
  if (engine_) engine_->timelineDetached(*this);
}

void AnimationTimeline::attach(AnimationEngine* engine) {
  if (engine == engine_) return;
  if (engine_) engine_->timelineDetached(*this);
  engine_ = engine;
  if (engine_) engine_->timelineAttached(*this);
}

// --- DocumentTimeline ----------------------------------------------------------------------------------------------

DocumentTimeline::DocumentTimeline(AnimationEngine* engine, double originTime, DocumentTimeline* main)
    : originTime_(originTime), main_(main) {
  attach(engine);
}

std::optional<double> DocumentTimeline::currentTime() const {
  // §4.3.1: the timeline time is the document's now minus the origin time; null while the document has no
  // rendering (no engine) or before the first update.
  if (main_) {
    std::optional<double> t = main_->currentTime();
    if (!t || !engine_) return std::nullopt;
    return *t - originTime_;
  }
  return currentTime_;
}

std::optional<double> DocumentTimeline::originRelativeTime(std::optional<double> t) const {
  if (!t) return t;
  return *t + originTime_;
}

// --- ScrollTimeline ------------------------------------------------------------------------------------------------

namespace {

bool isScrollContainer(const ComputedStyle& s) {
  auto scrolls = [](EOverflow v) { return v == EOverflow::Auto || v == EOverflow::Scroll || v == EOverflow::Hidden; };
  return !s.isDisplayNone() && !s.isDisplayContents() && (scrolls(s.overflowX()) || scrolls(s.overflowY()));
}

dom::Element* rootScroller(dom::Document& d) { return d.documentElement(); }

}  // namespace

void ScrollTimeline::setScrollerLookup(Scroller kind, dom::Element* reference) {
  kind_ = kind;
  reference_ = reference;
}

// §2.2.1 the scroller of scroll(): nearest = the nearest ancestor scroll container (the root scroller when none),
// root = the document's root scroller, self = the element itself.
dom::Element* ScrollTimeline::resolveScroller() const {
  switch (kind_) {
    case Scroller::Explicit: return source;
    case Scroller::Root: return reference_ ? rootScroller(reference_->document()) : nullptr;
    case Scroller::Self: return reference_.get();
    case Scroller::Nearest: {
      if (!reference_) return nullptr;
      for (dom::Element* e = dom::FlatTreeTraversal::parentElement(*reference_); e;
           e = dom::FlatTreeTraversal::parentElement(*e)) {
        if (e == e->document().documentElement()) return e;
        if (const auto& s = e->computedStyle(); s && isScrollContainer(*s)) return e;
      }
      return rootScroller(reference_->document());
    }
  }
  return nullptr;
}

dom::Element* ScrollTimeline::sourceForBindings() const { return resolveScroller(); }

// §2.? scroll progress: the scroll offset over the scroll range in the axis; inactive without a scroll container or
// a layout box.
bool ScrollTimeline::takeSnapshot(ScrollTimelineSource* src) {
  std::optional<double> before = snapshot;
  dom::Element* scroller = resolveScroller();
  std::optional<ScrollTimelineData> d =
      src && scroller && scroller->isConnected() ? src->scrollData(*scroller, axis) : std::nullopt;
  hasData_ = d && d->isActive;
  if (hasData_) {
    data_ = *d;
    const double offset = std::abs(data_.scrollOffset);
    snapshot = data_.scrollRange > 0 ? std::clamp(offset / data_.scrollRange, 0.0, 1.0) * 100 : 100.0;
  } else {
    snapshot.reset();
  }
  return before != snapshot;
}

namespace {

// A range offset on a range of `length` px starting at 0: percentages of the length, lengths in px.
double offsetWithin(const Length& l, double length) {
  if (l.isPercent()) return l.value() / 100 * length;
  if (l.isFixed()) return l.value();
  if (l.isCalculated()) return l.resolveFloat(static_cast<float>(length));
  return 0;
}

}  // namespace

// §4.3 animation-range on a scroll timeline: named ranges do not apply, so offsets are relative to the scroll range.
std::optional<TimelineRange> ScrollTimeline::resolveRange(const RangeOffset& start, const RangeOffset& end) const {
  if (!hasData_) return std::nullopt;
  const double range = data_.scrollRange;
  TimelineRange r;
  auto pct = [&](const RangeOffset& o, double dflt) {
    if (o.normal) return dflt;
    if (range <= 0) return o.offset.isPercent() ? static_cast<double>(o.offset.value()) : dflt;
    return offsetWithin(o.offset, range) / range * 100;
  };
  r.start = pct(start, 0);
  r.end = pct(end, 100);
  return r;
}

// --- ViewTimeline --------------------------------------------------------------------------------------------------

// §3.2 the named timeline ranges in scroll offsets (px): cover, contain, entry, exit, entry-crossing, exit-crossing.
std::optional<std::pair<double, double>> ViewTimeline::rangeOffsets(int nameValue) const {
  if (!hasData_) return std::nullopt;
  using N = RangeOffset::Name;
  const N name = static_cast<N>(nameValue);
  const double size = view_.viewportEnd - view_.viewportStart;
  const double startInset = inset_.startPx ? *inset_.startPx : inset_.startPercent ? *inset_.startPercent / 100 * size : view_.startInset;
  const double endInset = inset_.endPx ? *inset_.endPx : inset_.endPercent ? *inset_.endPercent / 100 * size : view_.endInset;
  const double visible = size - startInset - endInset;
  const double subject = view_.subjectEnd - view_.subjectStart;
  const double coverStart = view_.subjectStart - (size - endInset);
  const double coverEnd = view_.subjectEnd - startInset;
  double containStart, containEnd;
  if (subject <= visible) {
    containStart = view_.subjectEnd - (size - endInset);
    containEnd = view_.subjectStart - startInset;
  } else {
    containStart = view_.subjectStart - startInset;
    containEnd = view_.subjectEnd - (size - endInset);
  }
  switch (name) {
    case N::None:
    case N::Cover: return std::pair{coverStart, coverEnd};
    case N::Contain: return std::pair{containStart, containEnd};
    case N::Entry: return std::pair{coverStart, containStart};
    case N::Exit: return std::pair{containEnd, coverEnd};
    case N::EntryCrossing: return std::pair{coverStart, coverStart + subject};
    case N::ExitCrossing: return std::pair{coverEnd - subject, coverEnd};
  }
  return std::nullopt;
}

// §3.? view progress: the scroll offset's position in the cover range.
bool ViewTimeline::takeSnapshot(ScrollTimelineSource* src) {
  std::optional<double> before = snapshot;
  dom::Element* scroller = resolveScroller();
  std::optional<ViewTimelineData> d;
  if (src && scroller && subject && subject->isConnected() && scroller->isConnected())
    d = src->viewData(*subject, *scroller, axis);
  hasData_ = d && d->isActive;
  if (hasData_) {
    view_ = *d;
    std::optional<std::pair<double, double>> cover = rangeOffsets(static_cast<int>(RangeOffset::Name::Cover));
    const double offset = view_.viewportStart;
    if (cover && cover->second != cover->first) snapshot = (offset - cover->first) / (cover->second - cover->first) * 100;
    else snapshot.reset();
  } else {
    snapshot.reset();
  }
  return before != snapshot;
}

// §4.3 animation-range on a view timeline: offsets within a named range, as percentages of the cover range.
std::optional<TimelineRange> ViewTimeline::resolveRange(const RangeOffset& start, const RangeOffset& end) const {
  std::optional<std::pair<double, double>> cover = rangeOffsets(static_cast<int>(RangeOffset::Name::Cover));
  if (!cover || cover->second == cover->first) return std::nullopt;
  auto pct = [&](const RangeOffset& o, double dflt) {
    if (o.normal) return dflt;
    std::optional<std::pair<double, double>> r = rangeOffsets(static_cast<int>(o.name));
    if (!r) return dflt;
    const double px = r->first + offsetWithin(o.offset, r->second - r->first);
    return (px - cover->first) / (cover->second - cover->first) * 100;
  };
  return TimelineRange{pct(start, 0), pct(end, 100)};
}

}  // namespace web::style
