// Intersection Observer and Resize Observer, with the per-document controllers that browser calls from "update
// the rendering" (ARCHITECTURE.md §8.4 steps 13 and 15; docs/design/webapi.md §1.1). Geometry comes only from the
// layout geometry mapper (layout/geometry/geometry_mapper.h). Owner: webapi-observers-perf.
//
// Deliberate deviations (also in the report): an implicit intersection root is the target's own document viewport
// (Chrome uses the top-level viewport and nulls rootBounds across origins); `trackVisibility` is accepted but
// isVisible is always false (no occlusion tracking); SVG targets of a ResizeObserver report 0x0 (svg-dom is deferred).
#pragma once

#include <variant>

#include "dom/element.h"
#include "dom/geometry/dom_rect.h"
#include "gfx/geometry.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

class IntersectionObserver;
class IntersectionObserverEntry;
class ResizeObserver;
class ResizeObserverEntry;

// IDL callback functions (ARCHITECTURE.md §6.6): the generator emits the JS-backed subclasses.
class IntersectionObserverCallback : public RefCounted<IntersectionObserverCallback> {
 public:
  ~IntersectionObserverCallback() override = default;
  virtual void call(const std::vector<RefPtr<IntersectionObserverEntry>>& entries, IntersectionObserver& observer) = 0;
  virtual void traceJS(JSTracer&) const {}
};
class ResizeObserverCallback : public RefCounted<ResizeObserverCallback> {
 public:
  ~ResizeObserverCallback() override = default;
  virtual void call(const std::vector<RefPtr<ResizeObserverEntry>>& entries, ResizeObserver& observer) = 0;
  virtual void traceJS(JSTracer&) const {}
};

// --- Intersection Observer ----------------------------------------------------------------------------------

// IDL `(Element or Document)?`.
using IntersectionObserverRoot = std::optional<std::variant<RefPtr<dom::Element>, RefPtr<dom::Document>>>;

// IDL `(double or sequence<double>) threshold = 0`: the generated default assigns the integer 0.
struct ThresholdValue : std::variant<double, std::vector<double>> {
  using variant::variant;
  ThresholdValue() : variant(0.0) {}
  ThresholdValue(int v) : variant(static_cast<double>(v)) {}
  ThresholdValue(const variant& v) : variant(v) {}
  ThresholdValue(variant&& v) : variant(std::move(v)) {}
  ThresholdValue& operator=(int v) { return *this = ThresholdValue(v); }
  ThresholdValue& operator=(const variant& v) { variant::operator=(v); return *this; }
  ThresholdValue& operator=(variant&& v) { variant::operator=(std::move(v)); return *this; }
  ThresholdValue& operator=(const ThresholdValue&) = default;
  ThresholdValue& operator=(ThresholdValue&&) = default;
  ThresholdValue(const ThresholdValue&) = default;
  ThresholdValue(ThresholdValue&&) = default;
};

struct IntersectionObserverInit {
  IntersectionObserverRoot root;
  String rootMargin = "0px";
  String scrollMargin = "0px";
  ThresholdValue threshold;
  int32_t delay = 0;
  bool trackVisibility = false;
};

class IntersectionObserverEntry final : public RefCounted<IntersectionObserverEntry>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Data {
    double time = 0;
    gfx::DoubleRect rootBounds, boundingClientRect, intersectionRect;
    bool hasRootBounds = false, isIntersecting = false, isVisible = false;
    double intersectionRatio = 0;
  };
  IntersectionObserverEntry(dom::Element& target, const Data& data);
  double time() const { return data_.time; }
  const Data& data() const { return data_; }
  RefPtr<dom::DOMRectReadOnly> rootBounds() const { return rootBounds_; }
  RefPtr<dom::DOMRectReadOnly> boundingClientRect() const { return boundingClientRect_; }
  RefPtr<dom::DOMRectReadOnly> intersectionRect() const { return intersectionRect_; }
  bool isIntersecting() const { return data_.isIntersecting; }
  bool isVisible() const { return data_.isVisible; }
  double intersectionRatio() const { return data_.intersectionRatio; }
  dom::Element* target() const { return target_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  WrapperRef<dom::Element> target_;
  Data data_;
  RefPtr<dom::DOMRectReadOnly> rootBounds_, boundingClientRect_, intersectionRect_;
};

// Intersection Observer §3.2 IntersectionObserver.
class IntersectionObserver final : public RefCounted<IntersectionObserver>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IntersectionObserver> create(dom::ExecutionContext&, RefPtr<IntersectionObserverCallback>,
                                             const IntersectionObserverInit&, ExceptionState&);
  ~IntersectionObserver() override;
  IntersectionObserverRoot root() const;
  String rootMargin() const;
  String scrollMargin() const;
  const std::vector<double>& thresholds() const { return thresholds_; }
  int32_t delay() const { return delay_; }
  bool trackVisibility() const { return trackVisibility_; }
  void observe(dom::Element& target);
  void unobserve(dom::Element& target);
  void disconnect();
  std::vector<RefPtr<IntersectionObserverEntry>> takeRecords();

  // "Margin" of §3.2.2: top, right, bottom, left, each a length in px or a percentage.
  struct Margin {
    double value[4] = {0, 0, 0, 0};
    bool percent[4] = {false, false, false, false};
    bool isZero() const;
    // The rect grown by the margin (percentages of the rect's own size).
    gfx::DoubleRect applyTo(const gfx::DoubleRect&) const;
    String serialize() const;
  };
  // Intersection Observer §3.2.5 "parse a margin from a string": nullopt for a string that is not 1 to 4 lengths in px
  // or percentages.
  static std::optional<Margin> parseMargin(const String&, bool* tooMany = nullptr);

  // The observation state of §3.2.7 "IntersectionObserverRegistration" per target.
  struct Observation {
    RefPtr<dom::Element> target;
    int previousThresholdIndex = -1;
    bool previousIsIntersecting = false;
  };
  std::vector<Observation>& observations() { return observations_; }
  dom::Node* rootNode() const { return root_.get(); }
  const Margin& rootMarginValue() const { return rootMargin_; }
  const Margin& scrollMarginValue() const { return scrollMargin_; }
  void queueEntry(RefPtr<IntersectionObserverEntry> entry) { queued_.push_back(std::move(entry)); }
  bool hasQueuedEntries() const { return !queued_.empty(); }
  IntersectionObserverCallback* callback() const { return callback_.get(); }
  void notify();  // "notify intersection observers" for this observer
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return !observations_.empty(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  IntersectionObserver() = default;
  RefPtr<IntersectionObserverCallback> callback_;
  RefPtr<dom::Node> root_;  // Element or Document; null = implicit root
  Margin rootMargin_, scrollMargin_;
  std::vector<double> thresholds_{0};
  int32_t delay_ = 0;
  bool trackVisibility_ = false;
  std::vector<Observation> observations_;
  std::vector<RefPtr<IntersectionObserverEntry>> queued_;
};

// One per Document: the observers that observe at least one target in it.
class IntersectionObserverController : public RefCounted<IntersectionObserverController> {
 public:
  static IntersectionObserverController& of(dom::Document&);
  // Intersection Observer §3.2.8 "run the update intersection observations steps"; `timestamp` is the document's
  // relative time of the rendering opportunity.
  void updateObservations(dom::Document&, double timestamp);
  bool needsUpdate() const { return !observers_.empty(); }
  void addObserver(IntersectionObserver&);
  void removeObserver(IntersectionObserver&);
  void scheduleNotification(dom::Document&);

 private:
  void notify();
  std::vector<IntersectionObserver*> observers_;  // raw: an observer unregisters when it stops observing here
  bool notifyQueued_ = false;
};

// --- Resize Observer ------------------------------------------------------------------------------------------

enum class ResizeObserverBoxOptions : uint8_t { BorderBox, ContentBox, DevicePixelContentBox };
struct ResizeObserverOptions {
  ResizeObserverBoxOptions box = ResizeObserverBoxOptions::ContentBox;
};

class ResizeObserverSize final : public RefCounted<ResizeObserverSize>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  ResizeObserverSize(double inlineSize, double blockSize) : inlineSize_(inlineSize), blockSize_(blockSize) {}
  double inlineSize() const { return inlineSize_; }
  double blockSize() const { return blockSize_; }

 private:
  double inlineSize_, blockSize_;
};

class ResizeObserverEntry final : public RefCounted<ResizeObserverEntry>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  explicit ResizeObserverEntry(dom::Element& target);
  dom::Element* target() const { return target_.get(); }
  RefPtr<dom::DOMRectReadOnly> contentRect() const { return contentRect_; }
  const std::vector<RefPtr<ResizeObserverSize>>& borderBoxSize() const { return borderBoxSize_; }
  const std::vector<RefPtr<ResizeObserverSize>>& contentBoxSize() const { return contentBoxSize_; }
  const std::vector<RefPtr<ResizeObserverSize>>& devicePixelContentBoxSize() const { return devicePixelContentBoxSize_; }
  void setSizes(RefPtr<dom::DOMRectReadOnly> contentRect, RefPtr<ResizeObserverSize> border, RefPtr<ResizeObserverSize> content,
                RefPtr<ResizeObserverSize> devicePixel);
  void traceJS(JSTracer& tracer) const override;

 private:
  WrapperRef<dom::Element> target_;
  RefPtr<dom::DOMRectReadOnly> contentRect_;
  std::vector<RefPtr<ResizeObserverSize>> borderBoxSize_, contentBoxSize_, devicePixelContentBoxSize_;
};

class ResizeObserver final : public RefCounted<ResizeObserver>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<ResizeObserver> create(dom::ExecutionContext&, RefPtr<ResizeObserverCallback>, ExceptionState&);
  ~ResizeObserver() override;
  void observe(dom::Element& target, const ResizeObserverOptions&);
  void unobserve(dom::Element& target);
  void disconnect();

  // Resize Observer §3.2 ResizeObservation: the observed box and the size last reported for it.
  struct Observation {
    RefPtr<dom::Element> target;
    ResizeObserverBoxOptions box;
    double lastInlineSize = 0, lastBlockSize = 0;
    bool active = false;  // set by gather: the size differs from the last reported one
    size_t depth = 0;
  };
  std::vector<Observation>& observations() { return observations_; }
  ResizeObserverCallback* callback() const { return callback_.get(); }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return !observations_.empty(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  ResizeObserver() = default;
  RefPtr<ResizeObserverCallback> callback_;
  std::vector<Observation> observations_;
};

// One per Document. Resize Observer §3.4 with HTML's update-the-rendering loop (ARCHITECTURE.md §8.4 step 13).
class ResizeObserverController : public RefCounted<ResizeObserverController> {
 public:
  static ResizeObserverController& of(dom::Document&);
  // "Gather active resize observations at depth": observations of this document whose size changed and whose target is
  // deeper than `depth` become active; the shallower ones that changed are skipped.
  void gatherActiveObservationsAtDepth(size_t depth);
  bool hasActiveObservations() const { return activeCount_ > 0; }
  // "Broadcast active resize observations": returns the shallowest depth of the notified targets (infinity when none).
  size_t broadcastActiveObservations();
  bool hasSkippedObservations() const { return skippedCount_ > 0; }
  void deliverLoopLimitError();  // "ResizeObserver loop completed with undelivered notifications."
  void addObserver(ResizeObserver&);
  void removeObserver(ResizeObserver&);
  bool hasObservers() const { return !observers_.empty(); }
  static const char* loopLimitErrorMessage() { return "ResizeObserver loop completed with undelivered notifications."; }

 private:
  dom::Document* document_ = nullptr;
  std::vector<ResizeObserver*> observers_;
  size_t activeCount_ = 0, skippedCount_ = 0;
};

}  // namespace web::webapi
