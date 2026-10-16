// Page (docs/design/browser.md §2) and "update the rendering" (ARCHITECTURE.md §8.4). Owner after wave 0:
// browser-core.
#include "browser/page.h"

#include <algorithm>
#include <functional>

#include "browser/engine.h"
#include "browser/focus/focus_controller.h"
#include "browser/frame.h"
#include "browser/navigation/frame_loader.h"
#include "browser/rendering.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/view_transition_hooks.h"
#include "browser/window.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "layout/layout_view.h"
#include "loader/resource_loader.h"
#include "style/animation/animation_engine.h"
#include "style/style_engine.h"
#include "webapi/crypto/crypto.h"
#include "webapi/observers/observers.h"
#include "webapi/storage/storage.h"

namespace web::browser {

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

void collectFrames(Frame& frame, std::vector<Frame*>& out) {
  out.push_back(&frame);
  for (const auto& child : frame.children()) collectFrames(*child, out);
}

bool frameIsInTree(Frame& root, Frame* frame) {
  std::vector<Frame*> all;
  collectFrames(root, all);
  return std::find(all.begin(), all.end(), frame) != all.end();
}

}  // namespace

Page::Page(const PageSettings& settings, PageClient* client)
    : settings_(settings), client_(client), id_(g_nextPageId++) {
  initializeEngine();
  loop_ = std::make_unique<EventLoop>();
  EventLoop::setCurrent(loop_.get());
  if (settings_.virtualTime) loop_->setVirtualTime(true);
  fetcher_ = std::make_unique<loader::ResourceFetcher>(*loop_);
  if (!settings_.userAgent.empty()) fetcher_->setPolicy(std::make_unique<UserAgentPolicy>(settings_.userAgent));
  if (settings_.scriptingEnabled) {
    runtime_ = std::make_unique<js::Runtime>(*loop_);
    runtime_->setExecutionTimeLimit(settings_.scriptTimeLimitSeconds);
  }
  scriptHost_ = std::make_unique<js::ScriptHostImpl>(runtime_.get());
  storage_ = std::make_unique<webapi::StorageNamespace>();
  webapi::setStorageNamespaceResolver(&storageForContext);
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
  retiredFrames_.push_back(std::move(frame));
  if (tornDown_) return;
  loop_->postTask(TaskSource::DOMManipulation, [this] { retiredFrames_.clear(); }, &tasks_);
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

// ARCHITECTURE.md §8.4 "update the rendering", for every fully active document in frame-tree order. Steps that
// run script re-check that the frame still exists and still shows the same document.
void Page::updateRendering(double frameTimeMs) {
  if (tornDown_) return;
  std::vector<Frame*> frames;
  collectFrames(*mainFrame_, frames);
  const ViewTransitionHooks& vt = viewTransitionHooks();
  for (Frame* frame : frames) {
    if (!frameIsInTree(*mainFrame_, frame) || !frame->document() || !frame->hasLayoutView()) continue;
    RefPtr<dom::Document> doc = frame->document();
    auto stillActive = [&] { return frameIsInTree(*mainFrame_, frame) && frame->document() == doc.get(); };
    // 1. Documents with pending render-blocking resources are skipped.
    if (doc->renderBlockingResourceCount() > 0) continue;
    if (vt.isRenderingSuppressed && vt.isRenderingSuppressed(*doc)) continue;
    Window& window = frame->window();
    RefPtr<Window> keepWindow(&window);
    // 2. Reveal the document (HTML §7.4.6.4 "reveal": pagereveal once, before the first rAF).
    if (frame->reveal()) window.dispatchSimpleEvent(AtomicString("pagereveal"));
    // 3. Autofocus candidates: browser-input-focus. 4. Resize steps.
    if (frame->takeViewportResized()) window.dispatchSimpleEvent(AtomicString("resize"));
    if (!stillActive()) continue;
    // 5. Scroll steps. 6. Media query change events.
    scroll_->runScrollSteps(*doc);
    window.evaluateMediaQueriesAndReportChanges();
    if (!stillActive()) continue;
    // 7. Update animations and send events.
    double docTime = frameTimeMs - frame->timeOriginMs();
    frame->styleEngine().animations().updateAnimations(docTime);
    // 8. Fullscreen steps: no fullscreen (webapi-device-stubs rejects requests). 9. Animation frame callbacks.
    window.runAnimationFrameCallbacks(docTime);
    if (!stillActive()) continue;
    // 10. Style and layout.
    frame->updateLifecycle(LifecycleTarget::Layout);
    // 11. Scroll-timeline snapshot; re-run animations and layout once when it changed.
    if (frame->styleEngine().animations().snapshotScrollTimelines()) {
      frame->styleEngine().animations().updateAnimations(docTime);
      frame->updateLifecycle(LifecycleTarget::Layout);
    }
    // 12. Pending view transition operations.
    if (vt.performPendingOperations) vt.performPendingOperations(*doc);
    // 13. ResizeObserver loop (Resize Observer §3.4.1 depth-limited delivery).
    webapi::ResizeObserverController& ro = webapi::ResizeObserverController::of(*doc);
    if (ro.hasObservers()) {
      size_t depth = 0;
      ro.gatherActiveObservationsAtDepth(depth);
      while (ro.hasActiveObservations() && stillActive()) {
        depth = ro.broadcastActiveObservations();
        frame->updateLifecycle(LifecycleTarget::Layout);
        ro.gatherActiveObservationsAtDepth(depth);
      }
      if (ro.hasSkippedObservations()) ro.deliverLoopLimitError();
    }
    if (!stillActive()) continue;
    // 14. content-visibility: auto relevance (layout). 15. Intersection observations.
    webapi::IntersectionObserverController& io = webapi::IntersectionObserverController::of(*doc);
    if (io.needsUpdate()) io.updateObservations(*doc, docTime);
    if (!stillActive()) continue;
    // 16. View transition capture (before paint).
    if (vt.captureState) vt.captureState(*doc);
    frame->didRunAnimationFrame();
  }
  // 17. Pre-paint and paint: headless rasterizes on demand (HeadlessRenderer::renderBitmap), so frames stop at
  // pre-paint; interactive mode paints every frame (child frames first inside updateLifecycle).
  mainFrame_->updateLifecycle(settings_.headless ? LifecycleTarget::PrePaint : LifecycleTarget::Paint);
}

}  // namespace web::browser
