// Page (docs/design/browser.md §2) and "update the rendering" (ARCHITECTURE.md §8.4). Owner after wave 0:
// browser-core.
#include "browser/page.h"

#include <algorithm>
#include <cstdio>
#include <functional>

#include "browser/engine.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigator.h"
#include "browser/rendering.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/view_transition_hooks.h"
#include "browser/visual_viewport.h"
#include "browser/window.h"
#include "dom/element.h"
#include "dom/events/more_events.h"
#include "dom/node_traversal.h"
#include "html/elements/embedded/html_image_element.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "layout/geometry/geometry_mapper.h"
#include "layout/layout_view.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "loader/fetcher.h"
#include "loader/resource_loader.h"
#include "paint/display_list.h"
#include "paint/hit_test/hit_test.h"
#include "style/animation/animation_engine.h"
#include "style/style_engine.h"
#include "base/log.h"
#include "base/time.h"
#include "layout/layout_object.h"
#include "webapi/console/console.h"
#include "webapi/crypto/crypto.h"
#include "webapi/observers/observers.h"
#include "webapi/performance/resource_timing.h"
#include "webapi/storage/storage.h"
#include "style/perf_stats.h"

namespace web::browser {

namespace {
// The lifecycle updates "update the rendering" runs itself (not those script forces), for style::PerfStats.
class RenderingLifecycleScope {
 public:
  RenderingLifecycleScope() : saved_(style::perfStats().inRenderingUpdate) { style::perfStats().inRenderingUpdate = true; }
  ~RenderingLifecycleScope() { style::perfStats().inRenderingUpdate = saved_; }
  RenderingLifecycleScope(const RenderingLifecycleScope&) = delete;
  RenderingLifecycleScope& operator=(const RenderingLifecycleScope&) = delete;

 private:
  bool saved_;
};
}  // namespace

namespace {

uint64_t g_nextPageId = 1;

// The user agent override of html_render --user-agent (FetchPolicy::userAgent feeds the User-Agent header).
class UserAgentPolicy final : public loader::FetchPolicy {
 public:
  explicit UserAgentPolicy(std::string ua) : ua_(std::move(ua)) {}
  std::string userAgent() const override { return ua_; }

 private:
  std::string ua_;
};

// webapi's localStorage/sessionStorage find the Page through the document's Frame.
webapi::StorageNamespace* storageForContext(dom::ExecutionContext& context) {
  dom::Document* doc = context.responsibleDocument();
  if (!doc || !doc->host()) return nullptr;
  return &static_cast<Frame*>(doc->host())->page().storage();
}

// The Page whose client receives the console messages of every document (one process-wide console sink).
Page* g_consoleOwner = nullptr;

// Resource Timing 2 §4.1: a fetch ends in the document that started it. The loader does not say which one that is, so the
// request's referrer (the document's URL, which the fetch sites compute) names it; an unmatched one belongs to the main frame.
Frame* frameWithURL(Frame& frame, const std::string& url) {
  if (frame.document() && frame.document()->url().serialize(true) == url) return &frame;
  for (const auto& child : frame.children())
    if (Frame* found = frameWithURL(*child, url)) return found;
  return nullptr;
}

// Paint Timing §3.1 "contentful": a rendered box with text (not just white space) or a replaced element such as an image.
bool hasContentfulBox(const layout::LayoutObject& root) {
  int budget = 20000;  // a hostile tree costs time, not memory
  for (const layout::LayoutObject* o = &root; o && budget-- > 0; o = o->nextInPreOrder(&root)) {
    if (o->kind() == layout::LayoutObjectKind::Replaced) return true;
    if (o->kind() == layout::LayoutObjectKind::Text && !static_cast<const layout::LayoutText*>(o)->isWhitespaceOnly() &&
        o->style().visibility() == style::EVisibility::Visible)
      return true;
  }
  return false;
}

// Script run inside a rendering step can remove `frame` (its Window goes at once, Frame::takeWindows) or navigate it.
bool stillShows(const Frame& frame, const dom::Document& doc) { return !frame.isDetached() && frame.document() == &doc; }

void collectFrames(Frame& frame, std::vector<Frame*>& out) {
  out.push_back(&frame);
  for (const auto& child : frame.children()) collectFrames(*child, out);
}

bool frameIsInTree(Frame& root, Frame* frame) {
  std::vector<Frame*> all;
  collectFrames(root, all);
  return std::find(all.begin(), all.end(), frame) != all.end();
}

// A viewport or device scale change re-runs "update the source set" for every image with responsive candidates.
void reselectImageSources(dom::Document& doc) {
  for (dom::Node* node = doc.firstChild(); node; node = dom::NodeTraversal::next(*node)) {
    if (!node->isElementNode()) continue;
    auto& element = static_cast<dom::Element&>(*node);
    if (element.isHTMLElement() && element.localName() == "img" &&
        (element.hasAttribute(dom::QualifiedName::attribute(AtomicString("srcset"))) ||
         (element.parentNode() && element.parentNode()->isElementNode() && static_cast<dom::Element*>(element.parentNode())->localName() == "picture")))
      static_cast<html::HTMLImageElement&>(element).sourceSetChanged();
  }
}


}  // namespace

namespace {

// Hit tests over a frame's document use the trees its pre-paint built (view-perf: rebuilding them per hit test was 28% of a
// Wikipedia scroll). The document's host is its Frame.
class FrameTreeSource final : public paint::HitTestTreeSource {
 public:
  bool treesFor(const layout::LayoutView& view, const paint::PaintLayerTree*& layers, const paint::PropertyTrees*& trees) override {
    auto* frame = dynamic_cast<Frame*>(view.document().host());
    if (!frame || !frame->hasLayoutView() || &frame->layoutView() != &view) return false;
    return frame->treesForHitTest(layers, trees);
  }
};

}  // namespace

Page::Page(const PageSettings& settings, PageClient* client)
    : settings_(settings), client_(client), id_(g_nextPageId++) {
  initializeEngine();
  static FrameTreeSource treeSource;
  paint::setHitTestTreeSource(&treeSource);
  loop_ = std::make_unique<EventLoop>();
  EventLoop::setCurrent(loop_.get());
  if (settings_.virtualTime) loop_->setVirtualTime(true);
  fetcher_ = std::make_unique<loader::ResourceFetcher>(*loop_);
  loader::setResourceTimingSink(*fetcher_, [this](const loader::ResourceTimingEvent& event) {
    if (tornDown_ || !mainFrame_ || !webapi::reportsResourceTiming(*event.resource)) return;
    Frame* frame = frameWithURL(*mainFrame_, event.resource->request().referrer.serialize(true));
    dom::Document* document = (frame ? frame : mainFrame_.get())->document();
    if (!document) return;
    webapi::PerformanceTimeline& timeline = webapi::PerformanceTimeline::of(*document);
    timeline.queueEntry(webapi::makeResourceTimingEntry(timeline, event, document->origin()));
  });
  // console.* of every document goes to the client; headless filters like html_render --log-level (the process log threshold).
  g_consoleOwner = this;
  webapi::Console::setSink([this](const webapi::ConsoleMessage& message) {
    using webapi::ConsoleLevel;
    const int level = message.level == ConsoleLevel::Error ? 2 : message.level == ConsoleLevel::Warn ? 1 : 0;
    if (settings_.headless && level < (logThreshold() == LogLevel::Error ? 2 : logThreshold() == LogLevel::Warning ? 1 : 0)) return;
    if (client_) client_->consoleMessage(level, message.text);
    else std::fprintf(stderr, "%s\n", message.text.toUtf8().c_str());
  });
  // navigator.userAgent and the User-Agent header are one string.
  fetcher_->setPolicy(std::make_unique<UserAgentPolicy>(settings_.userAgent.empty() ? Navigator::defaultUserAgent().toUtf8() : settings_.userAgent));
  if (settings_.scriptingEnabled) {
    runtime_ = std::make_unique<js::Runtime>(*loop_);
    runtime_->setExecutionTimeLimit(settings_.scriptTimeLimitSeconds);
  }
  scriptHost_ = std::make_unique<js::ScriptHostImpl>(runtime_.get());
  storage_ = std::make_unique<webapi::StorageNamespace>();
  webapi::setStorageNamespaceResolver(&storageForContext);
  // kIncludeChildFrameOffset walks from a frame's viewport to its owner element, which layout cannot know (it does not depend on
  // browser): the frame is the DocumentHost of its document.
  layout::setFrameOwnerLookup([](const layout::LayoutView& view) -> dom::Element* {
    auto* frame = dynamic_cast<Frame*>(view.document().host());
    return frame ? frame->owner() : nullptr;
  });
  focus_ = std::make_unique<FocusController>(*this);
  scroll_ = std::make_unique<ScrollManager>(*this);
  scheduler_ = std::make_unique<RenderingScheduler>(*this);
  // ARCHITECTURE.md §8.3: virtual time stands still while fetches or decodes are in flight (Chrome's
  // pauseIfNetworkFetchesPending policy).
  if (settings_.headless) loop_->setVirtualTimePauser([this] { return !isNetworkIdle(); });
  if (settings_.deterministic) webapi::Crypto::setRandomSource(webapi::Crypto::deterministicSource(0x5EED));
  mainFrame_ = std::make_unique<Frame>(*this, nullptr, nullptr);
  mainFrame_->loader().loadInitialEmptyDocument();
}

Page::~Page() {
  teardown();
  // Step 5: destroy the frames (Windows, realms, retired documents), then the runtime and the loop.
  for (auto& [window, realm] : retiredWindows_) realm.reset();
  retiredWindows_.clear();
  for (auto& [window, realm] : staleChildWindows_) realm.reset();
  staleChildWindows_.clear();
  retiredFrames_.clear();
  mainFrame_.reset();
  scheduler_.reset();
  scroll_.reset();
  focus_.reset();
  scriptHost_.reset();
  runtime_.reset();
  storage_.reset();
  fetcher_.reset();
  if (EventLoop::current() == loop_.get()) EventLoop::setCurrent(nullptr);
  loop_.reset();
  // The seeded crypto source is process-global; a later non-deterministic Page must get real randomness again.
  if (settings_.deterministic) webapi::Crypto::setRandomSource(nullptr);
  if (g_consoleOwner == this) {
    g_consoleOwner = nullptr;
    webapi::Console::setSink(nullptr);
  }
}

// ARCHITECTURE.md §6.9 teardown order.
void Page::teardown() {
  if (tornDown_) return;
  tornDown_ = true;
  scheduler_->cancel();
  loop_->setVirtualTimePauser(nullptr);
  // (1) no loader callback may run after this point.
  fetcher_->cancelAll();
  // (2) bottom-up: ScriptHost::documentDetached, then Frame::detach.
  std::function<void(Frame&)> detachTree = [&](Frame& frame) {
    for (const auto& child : frame.children()) detachTree(*child);
    if (dom::Document* doc = frame.document()) scriptHost_->documentDetached(*doc);
    frame.detach();
  };
  detachTree(*mainFrame_);
  // (3) queued tasks may capture ScriptValues.
  loop_->clear();
  // (4) frees every live slot, every context, runs the GC and CHECKs zero live wrappers / objects.
  if (runtime_) runtime_->shutdown();
}

webapi::StorageNamespace& Page::storage() { return *storage_; }

void Page::retireFrame(std::unique_ptr<Frame> frame) {
  if (!frame) return;
  frame->takeWindows(retiredWindows_, staleChildWindows_);
  retiredFrames_.push_back(std::move(frame));
  if (tornDown_) return;
  scheduleRetiredRelease();
}

// Destruction frees JS objects and must not happen under script or a DOM mutation (ARCHITECTURE.md §6.3): a later task
// does it, the realm before its Window (js.md §2), then collects what the old page left in cycles.
void Page::retireWindow(RefPtr<Window> window, std::unique_ptr<js::Realm> realm, bool mainFrame) {
  retiredWindows_.emplace_back(std::move(window), std::move(realm));
  if (mainFrame) {
    for (auto& entry : staleChildWindows_) retiredWindows_.push_back(std::move(entry));
    staleChildWindows_.clear();
  }
  if (tornDown_) return;
  scheduleRetiredRelease();
}

// One later task frees what navigations and removed frames left: the realms first (js.md §2), then the Windows, then the frames,
// then the GC collects the cycles. Only windows no script can hold arrive here: a child frame whose window was asked for, or that
// reached `parent`, `top` or `frameElement`, goes to staleChildWindows_ (a detached window) until the main frame navigates. A
// global of a realm released here would throw "Illegal invocation" if called, so nothing may reach it.
void Page::scheduleRetiredRelease() {
  if (releaseScheduled_) return;
  releaseScheduled_ = true;
  loop_->postTask(
      TaskSource::DOMManipulation,
      [this] {
        releaseScheduled_ = false;
        for (auto& [window, realm] : retiredWindows_) realm.reset();
        retiredWindows_.clear();
        retiredFrames_.clear();
        if (runtime_ && !runtime_->isShutdown()) runtime_->runGC();
      },
      &tasks_);
}

void Page::didFireMainFrameLoad() {
  if (!runtime_ || tornDown_) return;
  loop_->postIdleTask([this] {
    if (runtime_ && !runtime_->isShutdown()) runtime_->runGC();
  });
}

void Page::load(const url::URL& u) {
  NavigationRequest request;
  request.url = u;
  mainFrame_->loader().navigate(std::move(request));
}

void Page::loadHTML(const String& html, const url::URL& baseURL) { mainFrame_->loader().loadHTMLString(html, baseURL); }

void Page::setViewportSize(int w, int h) {
  if (w == settings_.viewportWidth && h == settings_.viewportHeight) return;
  settings_.viewportWidth = w;
  settings_.viewportHeight = h;
  mainFrame_->viewportChanged();
  scheduler_->scheduleFrame();
}

void Page::setDeviceScaleFactor(float dsf) {
  if (dsf == settings_.deviceScaleFactor) return;
  settings_.deviceScaleFactor = dsf;
  mainFrame_->viewportChanged();
  scheduler_->scheduleFrame();
}

double Page::nowMs() const { return loop_->now() * 1000.0; }

bool Page::isRenderingNeeded() const {
  std::vector<Frame*> frames;
  collectFrames(*mainFrame_, frames);
  return std::any_of(frames.begin(), frames.end(), [](Frame* f) { return f->needsRendering(); });
}

bool Page::loadFailed() const { return mainFrame_->loader().lastNavigationFailed(); }

bool Page::isLoadComplete() const {
  FrameLoader& loader = mainFrame_->loader();
  if (loader.lastNavigationFailed()) return true;
  dom::Document* doc = mainFrame_->document();
  return !loader.isLoading() && doc && doc->loadEventFinished();
}

bool Page::isNetworkIdle() const { return fetcher_->inFlightCount() == 0 && pendingDecodes() == 0; }

// ARCHITECTURE.md §8.4 / HTML §8.1.7.3 "update the rendering": each step runs for every fully active document in frame
// tree order before the next step starts. Steps that run script can remove frames or replace documents, so every
// visit re-checks that the frame still exists and still shows the same document.
void Page::updateRendering(double frameTimeMs) {
  if (tornDown_) return;
  RenderingTimes& times = renderingTimes_;
  times = RenderingTimes();
  ++style::perfStats().renderingUpdates;
  double mark = monotonicNow();
  auto lap = [&mark](double& bucket) {
    const double now = monotonicNow();
    bucket += (now - mark) * 1000.0;
    mark = now;
  };
  struct Entry {
    Frame* frame;
    RefPtr<dom::Document> document;
    double docTime;
  };
  const ViewTransitionHooks& vt = viewTransitionHooks();
  std::vector<Frame*> frames;
  collectFrames(*mainFrame_, frames);
  std::vector<Entry> docs;
  for (Frame* frame : frames) {
    if (!frame->document() || !frame->hasLayoutView()) continue;
    dom::Document* doc = frame->document();
    // Step 1. Documents with pending render-blocking resources are skipped ("rendering opportunity" of §8.1.7.3);
    // so are those a view transition suppresses during its update callback.
    if (doc->renderBlockingResourceCount() > 0) continue;
    if (vt.isRenderingSuppressed && vt.isRenderingSuppressed(*doc)) continue;
    docs.push_back({frame, doc, frameTimeMs - frame->timeOriginMs()});
  }
  auto forEach = [&](const std::function<void(Frame&, dom::Document&, double)>& step) {
    for (const Entry& e : docs) {
      if (!frameIsInTree(*mainFrame_, e.frame) || e.frame->document() != e.document.get()) continue;
      RefPtr<Window> keep(e.frame->windowIfExists());
      step(*e.frame, *e.document, e.docTime);
    }
  };
  // 2. Reveal the document (HTML §7.4.6.4 "reveal": pagereveal once, before the first rAF).
  forEach([](Frame& frame, dom::Document&, double) {
    if (frame.reveal()) frame.window().dispatchEvent(*dom::PageRevealEvent::create(AtomicString("pagereveal"), {}));
  });
  // 3. Flush autofocus candidates.
  if (autofocusFlusher_)
    forEach([&](Frame&, dom::Document& doc, double) { autofocusFlusher_(doc); });
  // 4. Resize steps (CSSOM View §13.1): `resize` at the window, then at the visual viewport; a changed viewport can also
  // change the source an <img srcset> or <picture> selects (HTML §4.8.4.3.5 "environment changes").
  forEach([](Frame& frame, dom::Document& doc, double) {
    if (frame.takeViewportResized()) {
      frame.window().dispatchSimpleEvent(AtomicString("resize"));
      if (stillShows(frame, doc)) frame.window().visualViewport().dispatchSimpleEvent(AtomicString("resize"));
    }
    if (stillShows(frame, doc) && frame.takeEnvironmentChanged()) reselectImageSources(doc);
  });
  // 5. Scroll steps. 6. Media query change events.
  forEach([&](Frame&, dom::Document& doc, double) { scroll_->runScrollSteps(doc); });
  forEach([](Frame& frame, dom::Document&, double) { frame.window().evaluateMediaQueriesAndReportChanges(); });
  // 7. Update animations and send events.
  forEach([](Frame& frame, dom::Document&, double docTime) {
    frame.setUpdatingAnimations(true);
    frame.styleEngine().animations().updateAnimations(docTime);
    frame.setUpdatingAnimations(false);
  });
  // 8. Fullscreen steps: nothing can enter fullscreen (webapi-device-stubs rejects requests).
  // 9. Animation frame callbacks.
  forEach([](Frame& frame, dom::Document&, double docTime) { frame.window().runAnimationFrameCallbacks(docTime); });
  // 10. Style and layout (style first on its own: the stages are incremental, so the split is only for the timing).
  lap(times.script);
  forEach([&](Frame& frame, dom::Document&, double) {
    RenderingLifecycleScope rendering;
    frame.updateLifecycle(LifecycleTarget::Style);
    lap(times.style);
    frame.updateStyleAndLayout();
    lap(times.layout);
  });
  // 11. Scroll-timeline snapshot; re-run animations and layout once when it changed.
  forEach([](Frame& frame, dom::Document&, double docTime) {
    frame.setUpdatingAnimations(true);
    const bool changed = frame.styleEngine().animations().snapshotScrollTimelines();
    if (changed) frame.styleEngine().animations().updateAnimations(docTime);
    frame.setUpdatingAnimations(false);
    if (changed) {
      RenderingLifecycleScope rendering;
      frame.updateStyleAndLayout();
    }
  });
  // 12. Pending view transition operations.
  if (vt.performPendingOperations)
    forEach([&](Frame&, dom::Document& doc, double) { vt.performPendingOperations(doc); });
  // 13. ResizeObserver loop (Resize Observer §3.4.1 depth-limited delivery).
  forEach([&](Frame& frame, dom::Document& doc, double) {
    webapi::ResizeObserverController& ro = webapi::ResizeObserverController::of(doc);
    if (!ro.hasObservers()) return;
    size_t depth = 0;
    ro.gatherActiveObservationsAtDepth(depth);
    while (ro.hasActiveObservations() && stillShows(frame, doc)) {
      depth = ro.broadcastActiveObservations();
      if (!stillShows(frame, doc)) return;
      RenderingLifecycleScope rendering;
      frame.updateStyleAndLayout();
      ro.gatherActiveObservationsAtDepth(depth);
    }
    if (stillShows(frame, doc) && ro.hasSkippedObservations()) ro.deliverLoopLimitError();
  });
  // CSS Anchor Positioning 1 §5.2: the position option that worked is remembered once per rendering update, after the layout the
  // ResizeObservers ran on and never on a forced layout, so a script's measurement does not change which fallback is "last".
  forEach([](Frame& frame, dom::Document&, double) {
    if (frame.hasLayoutView()) layout::recordLastSuccessfulPositionOptions(frame.layoutView());
  });
  // 14. content-visibility: auto relevance is computed by layout itself. 15. Intersection observations.
  forEach([](Frame&, dom::Document& doc, double docTime) {
    webapi::IntersectionObserverController& io = webapi::IntersectionObserverController::of(doc);
    if (io.needsUpdate()) io.updateObservations(doc, docTime);
  });
  // Paint Timing §3.1: the first rendering update with content queues "first-paint" and "first-contentful-paint".
  forEach([&](Frame& frame, dom::Document& doc, double) {
    webapi::PerformanceTimeline& timeline = webapi::PerformanceTimeline::of(doc);
    if (timeline.hasPaint(true) || !frame.hasLayoutView() || !hasContentfulBox(frame.layoutView())) return;
    timeline.recordPaint(false, frameTimeMs / 1000.0);
    timeline.recordPaint(true, frameTimeMs / 1000.0);
  });
  // 16. View transition capture (before paint).
  forEach([&](Frame& frame, dom::Document& doc, double) {
    if (vt.captureState) vt.captureState(doc);
    frame.didRunAnimationFrame();
  });
  lap(times.script);
  if (tornDown_) return;
  // 17. Pre-paint and paint: headless rasterizes on demand (HeadlessRenderer::renderBitmap), so frames stop at
  // pre-paint; interactive mode paints (child frames first inside updateLifecycle) and hands the list to the client.
  RenderingLifecycleScope rendering;
  if (settings_.headless) {
    mainFrame_->updateLifecycle(LifecycleTarget::PrePaint);
    lap(times.prePaint);
    return;
  }
  // A frame only runs when something changed, and not every change passes through Frame::scheduleRenderingUpdate (a
  // decoded image): an interactive frame repaints (with the property trees of the last pre-paint unless style or layout
  // changed; scroll offsets are updated in place); the client diffs for damage. After compositor scrolls alone the frame
  // knows what is stale (a composited paint only re-records its scrollbar).
  if (!skipPaintInvalidation_) mainFrame_->invalidatePaint();
  skipPaintInvalidation_ = false;
  mainFrame_->updateLifecycle(LifecycleTarget::PrePaint);
  lap(times.prePaint);
  mainFrame_->updateLifecycle(LifecycleTarget::Paint);
  lap(times.paint);
  if (client_) client_->didRenderFrame(mainFrame_->displayList().get());
  lap(times.client);
}

}  // namespace web::browser
