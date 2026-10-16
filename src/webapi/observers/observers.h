// Intersection Observer and Resize Observer, with the per-document controllers that browser calls from "update
// the rendering" (ARCHITECTURE.md §8.4 steps 13 and 15; docs/design/webapi.md §1.1). Geometry comes only from the
// layout geometry mapper (layout/geometry/geometry_mapper.h, kApplyClips for intersections).
// Owner after wave 0: webapi-observers-perf. Wave 0: observation lists are real; the controllers compute no
// geometry, so no entries are ever queued.
#pragma once

#include "dom/element.h"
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

struct IntersectionObserverInit {
  RefPtr<dom::Node> root;  // Element or Document; null = implicit root
  String rootMargin = "0px";
  String scrollMargin = "0px";
  std::vector<double> threshold{0};
  double delay = 0;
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
  bool isIntersecting() const { return data_.isIntersecting; }
  bool isVisible() const { return data_.isVisible; }
  double intersectionRatio() const { return data_.intersectionRatio; }
  dom::Element* target() const { return target_.get(); }
  void traceJS(JSTracer& tracer) const override;

 private:
  WrapperRef<dom::Element> target_;
  Data data_;
};

class IntersectionObserver final : public RefCounted<IntersectionObserver>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<IntersectionObserver> create(dom::ExecutionContext&, RefPtr<IntersectionObserverCallback>,
                                             const IntersectionObserverInit&, ExceptionState&);
  ~IntersectionObserver() override;
  dom::Node* root() const { return root_.get(); }
  String rootMargin() const { return rootMargin_; }
  String scrollMargin() const { return scrollMargin_; }
  const std::vector<double>& thresholds() const { return thresholds_; }
  double delay() const { return 0; }
  bool trackVisibility() const { return false; }
  void observe(dom::Element& target);
  void unobserve(dom::Element& target);
  void disconnect();
  std::vector<RefPtr<IntersectionObserverEntry>> takeRecords();

  const std::vector<RefPtr<dom::Element>>& targets() const { return targets_; }
  void queueEntry(RefPtr<IntersectionObserverEntry> entry) { queued_.push_back(std::move(entry)); }
  IntersectionObserverCallback* callback() const { return callback_.get(); }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return !targets_.empty(); }

 private:
  IntersectionObserver() = default;
  dom::Document* document_ = nullptr;
  RefPtr<IntersectionObserverCallback> callback_;
  RefPtr<dom::Node> root_;
  String rootMargin_ = "0px 0px 0px 0px", scrollMargin_ = "0px 0px 0px 0px";
  std::vector<double> thresholds_{0};
  std::vector<RefPtr<dom::Element>> targets_;
  std::vector<RefPtr<IntersectionObserverEntry>> queued_;
};

// One per Document: the observers that observe at least one target in it.
class IntersectionObserverController : public RefCounted<IntersectionObserverController> {
 public:
  static IntersectionObserverController& of(dom::Document&);
  // Intersection Observer §3.2.8 "run the update intersection observations steps".
  void updateObservations(dom::Document&, double timestamp);
  bool needsUpdate() const { return !observers_.empty(); }
  void addObserver(IntersectionObserver&);
  void removeObserver(IntersectionObserver&);

 private:
  std::vector<IntersectionObserver*> observers_;  // raw: an observer unregisters when it stops observing
};

// --- Resize Observer ------------------------------------------------------------------------------------------

enum class ResizeObserverBoxOptions : uint8_t { ContentBox, BorderBox, DevicePixelContentBox };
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
  gfx::DoubleRect contentRect() const { return contentRect_; }
  const std::vector<RefPtr<ResizeObserverSize>>& borderBoxSize() const { return borderBoxSize_; }
  const std::vector<RefPtr<ResizeObserverSize>>& contentBoxSize() const { return contentBoxSize_; }
  const std::vector<RefPtr<ResizeObserverSize>>& devicePixelContentBoxSize() const { return devicePixelContentBoxSize_; }
  void traceJS(JSTracer& tracer) const override;

 private:
  WrapperRef<dom::Element> target_;
  gfx::DoubleRect contentRect_;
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

  struct Observation {
    RefPtr<dom::Element> target;
    ResizeObserverBoxOptions box;
    double lastInlineSize = 0, lastBlockSize = 0;
  };
  const std::vector<Observation>& observations() const { return observations_; }
  ResizeObserverCallback* callback() const { return callback_.get(); }
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override { return !observations_.empty(); }

 private:
  ResizeObserver() = default;
  dom::Document* document_ = nullptr;
  RefPtr<ResizeObserverCallback> callback_;
  std::vector<Observation> observations_;
};

// One per Document. Resize Observer §3.4 with HTML's update-the-rendering loop (ARCHITECTURE.md §8.4 step 13).
class ResizeObserverController : public RefCounted<ResizeObserverController> {
 public:
  static ResizeObserverController& of(dom::Document&);
  void gatherActiveObservationsAtDepth(size_t depth);  // "gather active resize observations at depth"
  bool hasActiveObservations() const { return activeCount_ > 0; }
  size_t broadcastActiveObservations();                // returns the shallowest depth broadcast
  bool hasSkippedObservations() const { return skippedCount_ > 0; }
  void deliverLoopLimitError();  // "ResizeObserver loop completed with undelivered notifications."
  void addObserver(ResizeObserver&);
  void removeObserver(ResizeObserver&);
  bool hasObservers() const { return !observers_.empty(); }
  static const char* loopLimitErrorMessage() {
    return "ResizeObserver loop completed with undelivered notifications.";
  }

 private:
  dom::Document* document_ = nullptr;
  std::vector<ResizeObserver*> observers_;
  size_t activeCount_ = 0, skippedCount_ = 0;
};

}  // namespace web::webapi
