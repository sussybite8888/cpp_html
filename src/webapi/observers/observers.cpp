// Intersection Observer (https://w3c.github.io/IntersectionObserver/) and Resize Observer
// (https://drafts.csswg.org/resize-observer-1/). Owner: webapi-observers-perf.
#include "webapi/observers/observers.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "base/event_loop.h"
#include "dom/document.h"
#include "dom/execution_context.h"
#include "dom/node_traversal.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "style/computed_style.h"
#include "style/types/box.h"

namespace web::webapi {

namespace {

const char kIntersectionControllerKey = 0;
const char kResizeControllerKey = 0;

template <class Controller>
Controller& controllerFor(dom::Document& document, const void* key) {
  if (RefCountedBase* data = document.supplement(key)) return static_cast<Controller&>(*data);
  RefPtr<Controller> controller = adoptRef(new Controller());
  Controller& result = *controller;
  document.setSupplement(key, std::move(controller));
  return result;
}

template <class T>
void eraseValue(std::vector<T*>& list, T* value) {
  list.erase(std::remove(list.begin(), list.end(), value), list.end());
}

constexpr double kInfinity = std::numeric_limits<double>::infinity();

gfx::DoubleRect boundsOf(const std::vector<gfx::DoubleQuad>& quads) {
  gfx::DoubleRect result;
  bool first = true;
  for (const gfx::DoubleQuad& q : quads) {
    gfx::DoubleRect r = q.boundingBox();
    result = first ? r : result.uniteEvenIfEmpty(r);
    first = false;
  }
  return result;
}

RefPtr<dom::DOMRectReadOnly> rectOf(const gfx::DoubleRect& r) { return dom::DOMRectReadOnly::create(r.x, r.y, r.width, r.height); }

// Intersection Observer §3.2.8: the intersection of two rects where touching edges count as an intersection (the
// result may have no width or height). False when they are apart.
bool intersectEdgeInclusive(gfx::DoubleRect& a, const gfx::DoubleRect& b) {
  const double l = std::max(a.x, b.x), t = std::max(a.y, b.y);
  const double r = std::min(a.right(), b.right()), bottom = std::min(a.bottom(), b.bottom());
  if (l > r || t > bottom) return false;
  a = gfx::DoubleRect(l, t, r - l, bottom - t);
  return true;
}

// CSS Overflow 3 §3: whether the box clips what is inside it, per axis (§3.3: not what the viewport took from the root);
// contain: paint clips both (CSS Containment 2 §3.4).
struct ClipAxes {
  bool x = false, y = false;
};
ClipAxes clippedAxes(const layout::LayoutBox& box) {
  ClipAxes axes;
  const style::ComputedStyle& s = box.style();
  if (!layout::overflowPropagatesToViewport(box)) {
    axes.x = s.overflowX() != style::EOverflow::Visible;
    axes.y = s.overflowY() != style::EOverflow::Visible;
  }
  if (style::containFlags(s).paint) axes.x = axes.y = true;
  return axes;
}

constexpr uint32_t kGeometryFlags = layout::kIncludeScroll | layout::kIncludeSticky | layout::kIncludeAnchorScroll;

// A box's padding box in the viewport coordinates of its document (scroll and transforms of what contains it applied).
std::optional<gfx::DoubleRect> viewportRectOf(const layout::LayoutBox& box) {
  const layout::PhysicalBoxFragment* fragment = box.firstFragment();
  if (!fragment) return std::nullopt;
  return layout::mapLocalRectToAncestor(box, fragment->paddingBoxRect(), nullptr, kGeometryFlags).boundingBox();
}

}  // namespace

// --- IntersectionObserver ---------------------------------------------------------------------------------------

bool IntersectionObserver::Margin::isZero() const {
  for (double v : value)
    if (v != 0) return false;
  return true;
}

gfx::DoubleRect IntersectionObserver::Margin::applyTo(const gfx::DoubleRect& rect) const {
  auto resolve = [&](int side, double basis) { return percent[side] ? value[side] * basis / 100.0 : value[side]; };
  const double top = resolve(0, rect.height), right = resolve(1, rect.width), bottom = resolve(2, rect.height),
               left = resolve(3, rect.width);
  return gfx::DoubleRect(rect.x - left, rect.y - top, rect.width + left + right, rect.height + top + bottom);
}

String IntersectionObserver::Margin::serialize() const {
  StringBuilder sb;
  for (int i = 0; i < 4; ++i) {
    if (i) sb.append(StringView(u" "));
    sb.append(String::number(value[i]));
    sb.append(StringView(percent[i] ? u"%" : u"px"));
  }
  return sb.releaseString();
}

// Intersection Observer §3.2.5 "parse a margin from a string": whitespace-separated <length>px or <percentage> values, one
// to four of them, expanded like the CSS margin shorthand (top, right, bottom, left).
std::optional<IntersectionObserver::Margin> IntersectionObserver::parseMargin(const String& text, bool* tooMany) {
  std::vector<std::pair<double, bool>> parts;
  const std::string s = text.toUtf8();
  if (tooMany) *tooMany = false;
  size_t i = 0;
  auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; };
  while (i < s.size()) {
    while (i < s.size() && isSpace(s[i])) ++i;
    if (i >= s.size()) break;
    size_t start = i;
    while (i < s.size() && !isSpace(s[i])) ++i;
    const std::string token = s.substr(start, i - start);
    size_t pos = 0;
    double number;
    try {
      number = std::stod(token, &pos);
    } catch (...) {
      return std::nullopt;
    }
    if (pos == 0 || !std::isfinite(number)) return std::nullopt;
    const std::string unit = token.substr(pos);
    if (unit == "px") parts.push_back({number, false});
    else if (unit == "%") parts.push_back({number, true});
    else return std::nullopt;
  }
  if (parts.size() > 4 && tooMany) *tooMany = true;
  if (parts.empty() || parts.size() > 4) return std::nullopt;
  Margin m;
  // 1 value: all sides; 2: vertical, horizontal; 3: top, horizontal, bottom; 4: top, right, bottom, left.
  static const int kSource[4][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}};
  for (int side = 0; side < 4; ++side) {
    const auto& p = parts[kSource[parts.size() - 1][side]];
    m.value[side] = p.first;
    m.percent[side] = p.second;
  }
  return m;
}

IntersectionObserverEntry::IntersectionObserverEntry(dom::Element& target, const Data& data)
    : target_(&target),
      data_(data),
      rootBounds_(data.hasRootBounds ? rectOf(data.rootBounds) : nullptr),
      boundingClientRect_(rectOf(data.boundingClientRect)),
      intersectionRect_(rectOf(data.intersectionRect)) {}

void IntersectionObserverEntry::traceJS(JSTracer& tracer) const {
  tracer.trace(target_);
  ScriptWrappable::traceJS(tracer);
}

// Intersection Observer §3.2.2 constructor steps.
RefPtr<IntersectionObserver> IntersectionObserver::create(dom::ExecutionContext&, RefPtr<IntersectionObserverCallback> callback,
                                                          const IntersectionObserverInit& init, ExceptionState& es) {
  const char* prefix = "";  // the binding prefixes "Failed to construct 'IntersectionObserver': "
  RefPtr<IntersectionObserver> observer = adoptRef(new IntersectionObserver());
  // Step 1-2: the margins parse (Chrome's SyntaxError texts).
  bool tooMany = false;
  std::optional<Margin> rootMargin = parseMargin(init.rootMargin, &tooMany);
  if (!rootMargin) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String(prefix) + (tooMany ? "Extra text found at the end of rootMargin." : "rootMargin must be specified in absolute length units or percent."));
    return nullptr;
  }
  std::optional<Margin> scrollMargin = parseMargin(init.scrollMargin, &tooMany);
  if (!scrollMargin) {
    es.throwDOMException(DOMExceptionCode::SyntaxError,
                         String(prefix) + (tooMany ? "Extra text found at the end of scrollMargin." : "scrollMargin must be specified in absolute length units or percent."));
    return nullptr;
  }
  // Step 3-4: thresholds are numbers in [0, 1], sorted ascending.
  std::vector<double> thresholds;
  const std::variant<double, std::vector<double>>& thresholdValue = init.threshold;
  if (const double* single = std::get_if<double>(&thresholdValue)) thresholds.push_back(*single);
  else thresholds = std::get<std::vector<double>>(thresholdValue);
  for (double t : thresholds) {
    if (!(t >= 0 && t <= 1)) {
      es.throwRangeError(String(prefix) + "Threshold values must be numbers between 0 and 1");
      return nullptr;
    }
  }
  std::sort(thresholds.begin(), thresholds.end());
  if (thresholds.empty()) thresholds.push_back(0);
  // Intersection Observer v2: tracking visibility needs a delay of at least 100 ms.
  if (init.trackVisibility && init.delay < 100) {
    es.throwDOMException(DOMExceptionCode::NotSupportedError,
                         String(prefix) +
                             "To enable the 'trackVisibility' option, you must also use a 'delay' option with a value of at least 100. "
                             "Visibility is more expensive to compute than the basic intersection; enabling this option may negatively "
                             "affect your page's performance. Please make sure you *really* need visibility tracking before enabling the "
                             "'trackVisibility' option.");
    return nullptr;
  }
  observer->rootMargin_ = *rootMargin;
  observer->scrollMargin_ = *scrollMargin;
  observer->thresholds_ = std::move(thresholds);
  observer->delay_ = std::max<int32_t>(init.delay, 0);
  observer->trackVisibility_ = init.trackVisibility;
  observer->callback_ = std::move(callback);
  if (init.root) {
    if (const auto* element = std::get_if<RefPtr<dom::Element>>(&*init.root)) observer->root_ = *element;
    else observer->root_ = std::get<RefPtr<dom::Document>>(*init.root);
  }
  return observer;
}

// The targets keep their documents alive, so the controllers they are registered with can be reached.
IntersectionObserver::~IntersectionObserver() { disconnect(); }

IntersectionObserverRoot IntersectionObserver::root() const {
  if (!root_) return std::nullopt;
  if (root_->isElementNode()) return RefPtr<dom::Element>(static_cast<dom::Element*>(root_.get()));
  return RefPtr<dom::Document>(static_cast<dom::Document*>(root_.get()));
}
String IntersectionObserver::rootMargin() const { return rootMargin_.serialize(); }
String IntersectionObserver::scrollMargin() const { return scrollMargin_.serialize(); }

void IntersectionObserver::traceJS(JSTracer& tracer) const {
  if (callback_) callback_->traceJS(tracer);
  ScriptWrappable::traceJS(tracer);
}

// §3.2.3 observe(): a target already observed is ignored; the observation starts with no previous threshold.
void IntersectionObserver::observe(dom::Element& target) {
  for (const Observation& o : observations_)
    if (o.target.get() == &target) return;
  observations_.push_back({&target, -1, false});
  IntersectionObserverController::of(target.document()).addObserver(*this);
  // The first entry comes with the next rendering update, which a page that is otherwise idle would not run.
  if (dom::DocumentHost* host = target.document().host()) host->scheduleRenderingUpdate();
}

// §3.2.4 unobserve().
void IntersectionObserver::unobserve(dom::Element& target) {
  dom::Document& document = target.document();
  observations_.erase(std::remove_if(observations_.begin(), observations_.end(), [&](const Observation& o) { return o.target.get() == &target; }),
                      observations_.end());
  for (const Observation& o : observations_)
    if (&o.target->document() == &document) return;
  IntersectionObserverController::of(document).removeObserver(*this);
}

// §3.2.5 disconnect().
void IntersectionObserver::disconnect() {
  std::vector<Observation> observations;
  observations.swap(observations_);
  for (const Observation& o : observations) IntersectionObserverController::of(o.target->document()).removeObserver(*this);
}

std::vector<RefPtr<IntersectionObserverEntry>> IntersectionObserver::takeRecords() {
  std::vector<RefPtr<IntersectionObserverEntry>> out;
  out.swap(queued_);
  return out;
}

// §3.2.8 "notify intersection observers", for one observer: the queue is emptied before the callback runs.
void IntersectionObserver::notify() {
  if (queued_.empty() || !callback_) {
    queued_.clear();
    return;
  }
  RefPtr<IntersectionObserver> keep(this);
  RefPtr<IntersectionObserverCallback> callback = callback_;
  std::vector<RefPtr<IntersectionObserverEntry>> entries;
  entries.swap(queued_);
  callback->call(entries, *this);
}

// --- IntersectionObserverController: the geometry ---------------------------------------------------------------

IntersectionObserverController& IntersectionObserverController::of(dom::Document& document) {
  return controllerFor<IntersectionObserverController>(document, &kIntersectionControllerKey);
}

void IntersectionObserverController::addObserver(IntersectionObserver& o) {
  if (std::find(observers_.begin(), observers_.end(), &o) == observers_.end()) observers_.push_back(&o);
}
void IntersectionObserverController::removeObserver(IntersectionObserver& o) { eraseValue(observers_, &o); }

namespace {

// The LayoutView at the top of an object's tree: its viewport (the initial containing block) is the implicit root.
const layout::LayoutView* viewOf(const layout::LayoutObject* object) {
  while (object && !object->isView()) object = object->parent();
  return static_cast<const layout::LayoutView*>(object);
}

struct Geometry {
  bool hasRootBounds = false;
  gfx::DoubleRect rootBounds, targetRect, intersectionRect;
  bool isIntersecting = false;
  double ratio = 0;
};

// Intersection Observer §3.2.9 "compute the intersection" with Blink's rules (IntersectionGeometry): the target's border
// box (the union of an inline's boxes) in the viewport coordinates of its document, clipped by each ancestor that clips
// overflow between it and the root, then by the root's rectangle grown by rootMargin; edges count (§3.2.9 step 2.4).
Geometry computeGeometry(const IntersectionObserver& observer, dom::Element& target) {
  Geometry g;
  dom::Document& document = target.document();
  const dom::Node* rootNode = observer.rootNode();
  const layout::LayoutBox* rootBox = nullptr;
  bool rootUsable = true;
  if (rootNode && rootNode->isElementNode()) {
    const layout::LayoutObject* rootObject = rootNode->layoutObject();
    rootBox = rootObject && rootObject->isBox() ? static_cast<const layout::LayoutBox*>(rootObject) : nullptr;
    rootUsable = rootBox && &rootNode->document() == &document;
  } else if (rootNode) {
    rootUsable = rootNode == &document;  // a Document root is that document's viewport
  }

  // The root's rectangle (§3.2.8 "root intersection rectangle"): an explicit element root has its scrollport (padding box,
  // Blink's OverflowClipRect; the spec says content area) when it clips and its border box otherwise; the implicit root
  // (and a Document root) is the viewport. A target without a box gets a zero root rectangle (Blink).
  if (rootUsable) {
    gfx::DoubleRect rect;
    if (rootBox) {
      const ClipAxes axes = clippedAxes(*rootBox);
      std::optional<gfx::DoubleRect> mapped;
      if (axes.x || axes.y) {
        mapped = viewportRectOf(*rootBox);
      } else if (const layout::PhysicalBoxFragment* f = rootBox->firstFragment()) {
        mapped = layout::mapLocalRectToAncestor(*rootBox, f->borderBoxRect(), nullptr, kGeometryFlags).boundingBox();
      }
      if (mapped) rect = *mapped;
      else rootUsable = false;
    } else if (const layout::LayoutView* view = viewOf(target.layoutObject())) {
      rect = gfx::DoubleRect(0, 0, view->viewportSize().width.toDouble(), view->viewportSize().height.toDouble());
    }
    if (rootUsable) {
      g.rootBounds = observer.rootMarginValue().applyTo(rect);
      g.hasRootBounds = true;
    }
  }

  const layout::LayoutObject* object = target.layoutObject();
  if (!object) {  // no box (display: none): zero rects, not intersecting
    g.rootBounds = gfx::DoubleRect();
    return g;
  }
  if (!rootUsable) return g;
  const std::vector<gfx::DoubleQuad> quads = layout::mapLocalQuadsToViewport(*object, kGeometryFlags);
  if (quads.empty()) return g;
  g.targetRect = boundsOf(quads);

  // Clip by every overflow-clipping ancestor in the containing block chain, up to the root.
  gfx::DoubleRect rect = g.targetRect;
  const layout::LayoutBox* container =
      object->isBox() ? static_cast<const layout::LayoutBox*>(object)->fragmentContainer() : object->parentBox();
  bool reachedRoot = !rootBox;
  bool apart = false;
  for (; container && !container->isView(); container = container->fragmentContainer()) {
    if (container == rootBox) {
      reachedRoot = true;
      break;
    }
    const ClipAxes axes = clippedAxes(*container);
    if (!axes.x && !axes.y) continue;
    std::optional<gfx::DoubleRect> clip = viewportRectOf(*container);
    if (!clip) continue;
    // Intersection Observer §3.2.6 scrollMargin grows the scrollport of intermediate scroll containers.
    gfx::DoubleRect grown = observer.scrollMarginValue().isZero() ? *clip : observer.scrollMarginValue().applyTo(*clip);
    if (!axes.x) grown.x = -kInfinity, grown.width = kInfinity * 2;
    if (!axes.y) grown.y = -kInfinity, grown.height = kInfinity * 2;
    if (!intersectEdgeInclusive(rect, grown)) {
      apart = true;
      break;
    }
  }
  if (!reachedRoot) {  // the root is not an ancestor in the containing block chain: nothing to report but "not intersecting"
    g.hasRootBounds = true;
    return g;
  }
  if (!apart) apart = !intersectEdgeInclusive(rect, g.rootBounds);
  g.isIntersecting = !apart;
  if (g.isIntersecting) g.intersectionRect = rect;
  const double targetArea = g.targetRect.width * g.targetRect.height;
  const double intersectionArea = g.intersectionRect.width * g.intersectionRect.height;
  // Step 2.7: a target with no area is fully intersecting when it touches the root.
  if (targetArea > 0) g.ratio = std::min(1.0, intersectionArea / targetArea);
  else g.ratio = g.isIntersecting ? 1.0 : 0.0;
  return g;
}

}  // namespace

// §3.2.8 "run the update intersection observations steps" for a document: every observation whose target is in it is
// recomputed; a changed threshold index or intersecting state queues an entry.
void IntersectionObserverController::updateObservations(dom::Document& document, double timestamp) {
  std::vector<RefPtr<IntersectionObserver>> observers(observers_.begin(), observers_.end());
  bool queued = false;
  for (const RefPtr<IntersectionObserver>& observer : observers) {
    for (size_t i = 0; i < observer->observations().size(); ++i) {
      IntersectionObserver::Observation& observation = observer->observations()[i];
      if (&observation.target->document() != &document) continue;
      const Geometry g = computeGeometry(*observer, *observation.target);
      // Step 2.9: the threshold index is the first threshold above the ratio (0 while not intersecting).
      int index = 0;
      if (g.isIntersecting) {
        const std::vector<double>& thresholds = observer->thresholds();
        index = static_cast<int>(std::upper_bound(thresholds.begin(), thresholds.end(), g.ratio) - thresholds.begin());
      }
      if (index == observation.previousThresholdIndex && g.isIntersecting == observation.previousIsIntersecting) continue;
      IntersectionObserverEntry::Data data;
      data.time = timestamp;
      data.hasRootBounds = g.hasRootBounds;
      data.rootBounds = g.rootBounds;
      data.boundingClientRect = g.targetRect;
      data.intersectionRect = g.intersectionRect;
      data.isIntersecting = g.isIntersecting;
      data.intersectionRatio = g.ratio;
      observer->queueEntry(adoptRef(new IntersectionObserverEntry(*observation.target, data)));
      observation.previousThresholdIndex = index;
      observation.previousIsIntersecting = g.isIntersecting;
      queued = true;
    }
  }
  if (queued) scheduleNotification(document);
}

// §3.2.8 "queue an intersection observer task": one task per document at a time.
void IntersectionObserverController::scheduleNotification(dom::Document& document) {
  if (notifyQueued_ || document.isContextDestroyed()) return;
  notifyQueued_ = true;
  RefPtr<IntersectionObserverController> self(this);
  document.eventLoop().postTask(
      TaskSource::DOMManipulation, [self] { self->notify(); }, &document.taskGroup());
}

void IntersectionObserverController::notify() {
  notifyQueued_ = false;
  std::vector<RefPtr<IntersectionObserver>> observers(observers_.begin(), observers_.end());
  for (const RefPtr<IntersectionObserver>& observer : observers)
    if (observer->hasQueuedEntries()) observer->notify();
}

// --- ResizeObserver ---------------------------------------------------------------------------------------------

ResizeObserverEntry::ResizeObserverEntry(dom::Element& target) : target_(&target) {}

void ResizeObserverEntry::setSizes(RefPtr<dom::DOMRectReadOnly> contentRect, RefPtr<ResizeObserverSize> border,
                                   RefPtr<ResizeObserverSize> content, RefPtr<ResizeObserverSize> devicePixel) {
  contentRect_ = std::move(contentRect);
  borderBoxSize_ = {std::move(border)};
  contentBoxSize_ = {std::move(content)};
  devicePixelContentBoxSize_ = {std::move(devicePixel)};
}

void ResizeObserverEntry::traceJS(JSTracer& tracer) const {
  tracer.trace(target_);
  ScriptWrappable::traceJS(tracer);
}

RefPtr<ResizeObserver> ResizeObserver::create(dom::ExecutionContext&, RefPtr<ResizeObserverCallback> callback, ExceptionState&) {
  RefPtr<ResizeObserver> observer = adoptRef(new ResizeObserver());
  observer->callback_ = std::move(callback);
  return observer;
}

ResizeObserver::~ResizeObserver() { disconnect(); }

void ResizeObserver::traceJS(JSTracer& tracer) const {
  if (callback_) callback_->traceJS(tracer);
  ScriptWrappable::traceJS(tracer);
}

// Resize Observer §4.1 observe(): observing a target again with the same box changes nothing; with another box the
// observation starts over (its last reported size is zero again).
void ResizeObserver::observe(dom::Element& target, const ResizeObserverOptions& options) {
  for (size_t i = 0; i < observations_.size(); ++i) {
    if (observations_[i].target.get() != &target) continue;
    if (observations_[i].box == options.box) return;
    observations_.erase(observations_.begin() + static_cast<std::ptrdiff_t>(i));
    break;
  }
  Observation observation;
  observation.target = &target;
  observation.box = options.box;
  observations_.push_back(std::move(observation));
  ResizeObserverController::of(target.document()).addObserver(*this);
  if (dom::DocumentHost* host = target.document().host()) host->scheduleRenderingUpdate();
}

void ResizeObserver::unobserve(dom::Element& target) {
  dom::Document& document = target.document();
  observations_.erase(std::remove_if(observations_.begin(), observations_.end(), [&](const Observation& o) { return o.target.get() == &target; }),
                      observations_.end());
  for (const Observation& o : observations_)
    if (&o.target->document() == &document) return;
  ResizeObserverController::of(document).removeObserver(*this);
}

void ResizeObserver::disconnect() {
  std::vector<Observation> observations;
  observations.swap(observations_);
  for (const Observation& o : observations) ResizeObserverController::of(o.target->document()).removeObserver(*this);
}

ResizeObserverController& ResizeObserverController::of(dom::Document& document) {
  ResizeObserverController& c = controllerFor<ResizeObserverController>(document, &kResizeControllerKey);
  c.document_ = &document;
  return c;
}

namespace {

// Resize Observer §3.1.2 "calculate box size": the three boxes of an element, in CSS pixels. An element without a box
// (display: none, display: contents, a non-replaced inline) has size 0x0 (§3.3 step 2).
struct BoxSizes {
  double borderInline = 0, borderBlock = 0, contentInline = 0, contentBlock = 0, deviceInline = 0, deviceBlock = 0;
  gfx::DoubleRect contentRect;  // relative to the padding box origin (§3.2 "contentRect")
};

BoxSizes computeBoxSizes(dom::Element& element) {
  BoxSizes sizes;
  const layout::LayoutObject* object = element.layoutObject();
  if (!object || !object->isBox()) return sizes;
  const auto& box = static_cast<const layout::LayoutBox&>(*object);
  const layout::PhysicalBoxFragment* fragment = box.firstFragment();
  if (!fragment) return sizes;
  const layout::PhysicalRect border = fragment->borderBoxRect(), padding = fragment->paddingBoxRect(), content = fragment->contentBoxRect();
  const bool horizontal = box.style().isHorizontalWritingMode();
  auto assign = [&](double& inlineSize, double& blockSize, double w, double h) {
    inlineSize = horizontal ? w : h;
    blockSize = horizontal ? h : w;
  };
  const gfx::DoubleRect b = border.toDoubleRect(), p = padding.toDoubleRect(), c = content.toDoubleRect();
  assign(sizes.borderInline, sizes.borderBlock, b.width, b.height);
  assign(sizes.contentInline, sizes.contentBlock, c.width, c.height);
  sizes.contentRect = gfx::DoubleRect(c.x - p.x, c.y - p.y, c.width, c.height);
  // §3.1.2 device-pixel-content-box: the content box snapped to the device pixel grid from the document origin.
  float scale = 1;
  if (element.document().host()) scale = element.document().host()->deviceScaleFactor();
  const layout::PhysicalOffset origin = layout::fragmentOffsetInRoot(box, 0);
  const double left = (origin.left.toDouble() + c.x) * scale, top = (origin.top.toDouble() + c.y) * scale;
  assign(sizes.deviceInline, sizes.deviceBlock, std::round(left + c.width * scale) - std::round(left),
         std::round(top + c.height * scale) - std::round(top));
  return sizes;
}

void sizeOfObservedBox(const BoxSizes& s, ResizeObserverBoxOptions box, double& inlineSize, double& blockSize) {
  switch (box) {
    case ResizeObserverBoxOptions::BorderBox: inlineSize = s.borderInline, blockSize = s.borderBlock; break;
    case ResizeObserverBoxOptions::ContentBox: inlineSize = s.contentInline, blockSize = s.contentBlock; break;
    case ResizeObserverBoxOptions::DevicePixelContentBox: inlineSize = s.deviceInline, blockSize = s.deviceBlock; break;
  }
}

// §3.1.3 "calculate depth for node": the number of ancestors in the flat tree. One more is counted so that a detached target
// (no parent, depth 0 by the spec) is still deeper than the first gather's depth 0 and reports its change instead of
// being skipped for good.
size_t depthOf(const dom::Node& node) {
  size_t depth = 1;
  for (const dom::Node* p = dom::FlatTreeTraversal::parent(node); p; p = dom::FlatTreeTraversal::parent(*p)) ++depth;
  return depth;
}

}  // namespace

// §3.4.2 "gather active resize observations at depth".
void ResizeObserverController::gatherActiveObservationsAtDepth(size_t depth) {
  activeCount_ = 0;
  skippedCount_ = 0;
  if (!document_) return;
  std::vector<RefPtr<ResizeObserver>> observers(observers_.begin(), observers_.end());
  for (const RefPtr<ResizeObserver>& observer : observers) {
    for (ResizeObserver::Observation& observation : observer->observations()) {
      observation.active = false;
      if (&observation.target->document() != document_) continue;
      double inlineSize, blockSize;
      sizeOfObservedBox(computeBoxSizes(*observation.target), observation.box, inlineSize, blockSize);
      if (inlineSize == observation.lastInlineSize && blockSize == observation.lastBlockSize) continue;
      const size_t targetDepth = depthOf(*observation.target);
      observation.depth = targetDepth;
      if (targetDepth > depth) {
        observation.active = true;
        ++activeCount_;
      } else {
        ++skippedCount_;
      }
    }
  }
}

// §3.4.3 "broadcast active resize observations": each observer with active observations gets one callback with an entry
// per active target, whose last reported size becomes the size just reported.
size_t ResizeObserverController::broadcastActiveObservations() {
  size_t shallowest = std::numeric_limits<size_t>::max();
  std::vector<RefPtr<ResizeObserver>> observers(observers_.begin(), observers_.end());
  for (const RefPtr<ResizeObserver>& observer : observers) {
    std::vector<RefPtr<ResizeObserverEntry>> entries;
    for (ResizeObserver::Observation& observation : observer->observations()) {
      if (!observation.active) continue;
      observation.active = false;
      dom::Element& target = *observation.target;
      const BoxSizes s = computeBoxSizes(target);
      RefPtr<ResizeObserverEntry> entry = adoptRef(new ResizeObserverEntry(target));
      entry->setSizes(dom::DOMRectReadOnly::create(s.contentRect.x, s.contentRect.y, s.contentRect.width, s.contentRect.height),
                      adoptRef(new ResizeObserverSize(s.borderInline, s.borderBlock)),
                      adoptRef(new ResizeObserverSize(s.contentInline, s.contentBlock)),
                      adoptRef(new ResizeObserverSize(s.deviceInline, s.deviceBlock)));
      sizeOfObservedBox(s, observation.box, observation.lastInlineSize, observation.lastBlockSize);
      shallowest = std::min(shallowest, observation.depth);
      entries.push_back(std::move(entry));
    }
    if (!entries.empty() && observer->callback()) observer->callback()->call(entries, *observer);
  }
  activeCount_ = 0;
  return shallowest;
}

// §3.4.6 "deliver resize loop error notification": an ErrorEvent at the window, as Chrome reports it (the document's URL
// as the filename, line and column 0, no error object).
void ResizeObserverController::deliverLoopLimitError() {
  if (document_) document_->reportException(loopLimitErrorMessage(), document_->url(), 0, 0);
  skippedCount_ = 0;
}

void ResizeObserverController::addObserver(ResizeObserver& o) {
  if (std::find(observers_.begin(), observers_.end(), &o) == observers_.end()) observers_.push_back(&o);
}
void ResizeObserverController::removeObserver(ResizeObserver& o) { eraseValue(observers_, &o); }

}  // namespace web::webapi
