// Frame (docs/design/browser.md §2, ARCHITECTURE.md §8.1). Owner after wave 0: browser-core.
#include "browser/frame.h"

#include <algorithm>
#include <cmath>
#include <functional>

#include "browser/editing/editor.h"
#include "browser/focus/focus_controller.h"
#include "browser/input/event_handler.h"
#include "browser/input/input_bindings.h"
#include "browser/scroll/scroll_manager.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigator.h"
#include "browser/rendering.h"
#include "browser/window.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "dom/geometry/dom_rect.h"
#include "layout/cssom_view.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "layout/scroll/scrollable_area.h"
#include "paint/compositing.h"
#include "paint/display_list.h"
#include "paint/paint_layer.h"
#include "paint/painter.h"
#include "paint/property_trees.h"
#include "style/animation/animation_engine.h"
#include "style/perf_stats.h"
#include "style/style_engine.h"
#include "webapi/performance/performance.h"

namespace web::browser {

namespace {
// chrome_ref.mjs --deterministic (tools/chrome/chrome_ref.mjs INIT_SCRIPT): the same seeded Math.random, run in
// every new realm before page scripts.
const char kDeterministicScript[] =
    "{ let a = 0x9E3779B9; Math.random = () => { a = (a + 0x6D2B79F5) | 0;\n"
    "  let t = Math.imul(a ^ (a >>> 15), 1 | a); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;\n"
    "  return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }";
Frame::ChildFrameHook g_childFrameHook = nullptr;
}  // namespace

void Frame::setChildFrameHook(ChildFrameHook hook) { g_childFrameHook = hook; }

Frame::Frame(Page& page, Frame* parent, html::HTMLFrameOwnerElement* owner)
    : page_(page),
      parent_(parent),
      owner_(owner),
      loader_(std::make_unique<FrameLoader>(*this)),
      eventHandler_(std::make_unique<EventHandler>(*this)),
      editor_(std::make_unique<Editor>(*this)),
      layers_(std::make_unique<paint::PaintLayerTree>()),
      trees_(std::make_unique<paint::PropertyTrees>()) {}

// The realm goes before its Window, the Window before its document (js.md §2: a Realm lives with its global).
Frame::~Frame() {
  detach();
  children_.clear();
  loader_.reset();
  displayList_ = nullptr;
  realm_.reset();
  window_ = nullptr;
  for (auto& [window, realm] : retired_) realm.reset();
  retired_.clear();
  document_ = nullptr;
}

Window& Frame::window() { return *window_; }
RefPtr<const paint::DisplayList> Frame::displayList() const { return displayList_; }

// --- documents --------------------------------------------------------------------------------------------------

void Frame::installDocument(RefPtr<dom::Document> doc) {
  teardownDocument();
  detached_ = false;
  document_ = doc;
  doc->setHost(this);
  doc->setScriptHost(&page_.scriptHost());
  // ARCHITECTURE.md §13: the StyleEngine is the document's RenderingHost and SelectorEngine; constructing the
  // LayoutView installs layout's style hooks (detach client, scroll timelines, resolved values).
  styleEngine_ = std::make_unique<style::StyleEngine>(*doc);
  doc->setRenderingHost(styleEngine_.get());
  doc->setSelectorEngine(styleEngine_.get());
  styleEngine_->setMediaEnvironment(mediaEnvironment());
  // ARCHITECTURE.md §8.5 --freeze-animations: the DocumentTimeline runs at time scale 0.
  if (page_.settings().freezeAnimations) styleEngine_->animations().setTimelineTimeScale(0);
  layoutView_ = std::make_unique<layout::LayoutView>(*doc, *styleEngine_);
  gfx::IntSize size = frameViewportSize();
  layoutView_->setViewportSize(gfx::LayoutSize(gfx::LayoutUnit(size.width), gfx::LayoutUnit(size.height)));
  layers_ = std::make_unique<paint::PaintLayerTree>();
  trees_ = std::make_unique<paint::PropertyTrees>();
  prePaintValid_ = false;
  composited_.reset();
  interestRect_ = gfx::Rect();
  compositingBlocked_ = false;
  displayList_ = nullptr;
  layoutTreeBuilt_ = false;
  sheetsNeedUpdate_ = true;
  revealed_ = false;
  viewportResized_ = false;
  environmentChanged_ = false;
  // A child's viewport is unknown (0x0 in Chrome) until its owner's first layout, which counts as a resize even when the
  // box has the default 300x150 (tests/probes/browser-core/frame_events.chrome.json).
  reportedViewportSize_ = parent_ && !sizedByOwner_ ? gfx::IntSize{0, 0} : size;
  lifecycle_ = DocumentLifecycle::VisualUpdatePending;
  timeOriginSeconds_ = page_.eventLoop().now();
  webapi::PerformanceTimeline::of(*doc);  // HR Time §4: performance.now() and frame timestamps share this time origin
  html::setFrameOwnerHost(*doc, this);
  html::setFormSubmitHost(*doc, this);

  retireWindow();
  window_ = Window::create(*this, *doc);
  if (js::Runtime* runtime = page_.jsRuntime()) {
    realm_ = std::make_unique<js::Realm>(*runtime, js::Realm::GlobalKind::Window, *window_, *doc);
    realm_->addRoot(*doc);  // the document wrapper is a realm root (ARCHITECTURE.md §6.3)
    if (page_.settings().deterministic && realm_->isAlive())
      js::runClassicScript(*realm_, String(kDeterministicScript), url::URL::parse(std::string_view("about:blank")), 1);
    installInputBindings(*this);  // Element pointer capture members and, in script tests, cpp_html_test
  }
  scheduleRenderingUpdate();
}

// Releases everything the current document's frame-side objects hold (navigation away or detach).
void Frame::teardownDocument() {
  if (!document_) return;
  RefPtr<dom::Document> doc = document_;
  eventHandler_->documentDetached();
  editor_->documentDetached();
  doc->dropPendingFocusRemovals();
  doc->setDocumentHasLoadEventPending(nullptr);
  for (auto& child : children_) {
    child->detach();
    child->owner_ = nullptr;
    page_.retireFrame(std::move(child));
  }
  children_.clear();
  html::setFrameOwnerHost(*doc, nullptr);
  html::setFormSubmitHost(*doc, nullptr);
  page_.scriptHost().documentDetached(*doc);
  doc->notifyContextDestroyed();  // cancels the document's tasks and timers
  if (window_) window_->detachFromFrame();
  prePaintValid_ = false;  // the trees point into the layout objects going away
  layoutView_.reset();   // before the StyleEngine: it unregisters its style hooks
  styleEngine_.reset();  // clears the document's RenderingHost and SelectorEngine
  displayList_ = nullptr;
  if (doc->scriptHost() == &page_.scriptHost()) doc->setScriptHost(nullptr);
  if (doc->host() == this) doc->setHost(nullptr);
  lifecycle_ = DocumentLifecycle::Inactive;
}

void Frame::detach() {
  if (detached_) return;
  detached_ = true;
  for (const auto& child : children_) child->detach();
  page_.focusController().frameDetached(*this);
  loader_->stopAllLoaders();
  loader_->resetParsers();
  teardownDocument();
}

// A frame's previous Window is destroyed by the Page after this task (timers and tasks were cancelled with the document), which
// cost a megabyte per navigation when it was kept. A child frame's whose window a script asked for (contentWindow, contentDocument,
// frames[i]) or whose own script reached another realm (parent, top, frameElement: it can store its objects there) stays instead
// (HTML §7.4: a holder of the old window sees a detached window and calls it): until the Page's main frame navigates.
void Frame::retireWindow() {
  if (!window_) return;
  if (page_.jsRuntime() && !(parent_ && windowExposed_))
    page_.retireWindow(std::move(window_), std::move(realm_), !parent_);
  else
    retired_.emplace_back(std::move(window_), std::move(realm_));
  window_ = nullptr;
  realm_ = nullptr;
}

void Frame::takeWindows(std::vector<WindowAndRealm>& released, std::vector<WindowAndRealm>& kept) {
  std::vector<WindowAndRealm>& out = windowExposed_ ? kept : released;
  for (auto& entry : retired_) out.push_back(std::move(entry));
  retired_.clear();
  if (window_) out.emplace_back(std::move(window_), std::move(realm_));
  window_ = nullptr;
  realm_ = nullptr;
}

// --- lifecycle ----------------------------------------------------------------------------------------------

bool Frame::styleIsDirty() const {
  return sheetsNeedUpdate_ || document_->styleSheetsDirty() || styleEngine_->needsStyleRecalc();
}

void Frame::runStyle() {
  if (!styleIsDirty()) return;
  lifecycle_ = DocumentLifecycle::InStyleRecalc;
  const bool sheets = sheetsNeedUpdate_ || document_->styleSheetsDirty();
  if (sheets) {
    styleEngine_->updateActiveStyleSheets();
    sheetsNeedUpdate_ = false;
  }
  if (styleEngine_->needsStyleRecalc()) styleEngine_->recalcStyle();
  // Transforms, effects, clips and stacking come from style: the trees are rebuilt when a style changed (runLayoutTree takes
  // the recalc's changes; a recalc that changed nothing, an animation holding its value, leaves them and the paint as they are).
  if (sheets) prePaintValid_ = false;
  lifecycle_ = DocumentLifecycle::StyleClean;
}

// update() also picks up DOM-only changes (inserted and removed nodes, child lists), so it runs with an empty change
// list too; it does nothing when nothing changed, and then later stages stay clean.
void Frame::runLayoutTree() {
  style::PerfTimer timer(style::perfStats().layoutTreeMs);
  std::vector<style::StyleRecalcChange> changes = styleEngine_->takeRecalcChanges();
  bool first = !layoutTreeBuilt_;
  DocumentLifecycle before = lifecycle_;
  lifecycle_ = DocumentLifecycle::InLayoutTree;
  if (first) {
    layoutView_->treeBuilder().rebuildAll(*document_);
    layoutTreeBuilt_ = true;
  } else {
    layoutView_->treeBuilder().update(*document_, changes);
  }
  bool unchanged = !first && changes.empty() && before > DocumentLifecycle::LayoutTreeClean && !layoutView_->needsLayout() &&
                   !layoutView_->childNeedsLayout();
  // DOM-only changes show up as boxes that need layout once the builder has picked them up.
  if (first || !changes.empty() || layoutView_->needsLayout() || layoutView_->childNeedsLayout()) prePaintValid_ = false;
  lifecycle_ = unchanged ? before : DocumentLifecycle::LayoutTreeClean;
}

void Frame::runLayout() {
  gfx::IntSize size = frameViewportSize();
  layoutView_->setViewportSize(gfx::LayoutSize(gfx::LayoutUnit(size.width), gfx::LayoutUnit(size.height)));
  if (lifecycle_ >= DocumentLifecycle::LayoutClean && !layoutView_->needsLayout() && !layoutView_->childNeedsLayout()) return;
  lifecycle_ = DocumentLifecycle::InLayout;
  style::PerfTimer timer(style::perfStats().layoutMs);
  ++style::perfStats().layouts;
  // browser.md §7: scroll anchoring picks its anchors before the layout and adjusts after it; snap containers re-snap.
  page_.scrollManager().willLayout(*this);
  const layout::PhysicalBoxFragment* rootBefore = layoutView_->rootFragment();
  const bool dirty = layoutView_->needsLayout() || layoutView_->childNeedsLayout();
  layoutView_->layout();
  if (dirty || layoutView_->rootFragment() != rootBefore) prePaintValid_ = false;
  document_->setNeedsLayout(false);
  updateChildFrameSizes();
  lifecycle_ = DocumentLifecycle::LayoutClean;
  page_.scrollManager().didLayout(*this);
  // Content may have moved under a still mouse: the hover state follows at the next rendering update.
  eventHandler_->updateHoverAfterLayout();
}

// HTML §4.8.5: a child navigable's viewport is its container's content box (0x0 without a box: display: none).
void Frame::updateChildFrameSizes() {
  for (const auto& child : children_) {
    gfx::IntSize size{0, 0};
    if (child->owner_ && child->owner_->layoutObject() && child->owner_->layoutObject()->isBox()) {
      auto* box = static_cast<layout::LayoutBox*>(child->owner_->layoutObject());
      if (const layout::PhysicalBoxFragment* fragment = box->firstFragment()) {
        const layout::PhysicalBoxStrut& borders = fragment->borders();
        const layout::PhysicalBoxStrut& padding = fragment->padding();
        layout::PhysicalSize border = fragment->size();
        double width = border.width.toDouble() - (borders.left + borders.right + padding.left + padding.right).toDouble();
        double height = border.height.toDouble() - (borders.top + borders.bottom + padding.top + padding.bottom).toDouble();
        size = {static_cast<int>(std::lround(std::max(0.0, width))), static_cast<int>(std::lround(std::max(0.0, height)))};
      } else {
        size = child->ownerContentSize_;
      }
    }
    bool first = !child->sizedByOwner_;
    child->sizedByOwner_ = true;
    if (first || size.width != child->ownerContentSize_.width || size.height != child->ownerContentSize_.height) {
      child->ownerContentSize_ = size;
      child->viewportChanged();
    }
  }
}

// Pre-paint rebuilds the PaintLayerTree and the property trees only when style or layout changed since the last one; otherwise
// it brings their scroll and sticky offsets up to date in place (Blink's PaintPropertyTreeBuilder updates the scroll
// translation alone on a scroll), and a moved offset makes the painted list stale.
void Frame::runPrePaint(LifecycleTarget target) {
  // Nested frames update before their parent pre-paints and paints.
  for (const auto& child : children_) child->updateLifecycle(target);
  if (prePaintValid_) {
    const int moved = trees_->updateScrollOffsets();
    if (moved & paint::PropertyTrees::kAnchorMoved) paintInvalidated_ = true;
    if (moved && lifecycle_ > DocumentLifecycle::PrePaintClean) lifecycle_ = DocumentLifecycle::PrePaintClean;
    if (lifecycle_ < DocumentLifecycle::PrePaintClean) lifecycle_ = DocumentLifecycle::PrePaintClean;
    return;
  }
  lifecycle_ = DocumentLifecycle::InPrePaint;
  style::PerfTimer timer(style::perfStats().prePaintMs);
  layers_->update(*layoutView_);
  paint::PaintPropertyTreeBuilder().update(*layoutView_, *layers_, *trees_);
  prePaintValid_ = true;
  paintInvalidated_ = true;
  ++pageChanges_;
  compositingBlocked_ = false;   // style or layout changed: what kept the compositor out may be gone
  lifecycle_ = DocumentLifecycle::PrePaintClean;
}

bool Frame::treesForHitTest(const paint::PaintLayerTree*& layers, const paint::PropertyTrees*& trees) {
  if (inLifecycle_ || detached_ || !document_ || !layoutView_) return false;
  updateLifecycle(LifecycleTarget::PrePaint);
  if (!prePaintValid_ || lifecycle_ < DocumentLifecycle::PrePaintClean) return false;
  layers = layers_.get();
  trees = trees_.get();
  return true;
}

void Frame::setCompositing(std::optional<CompositingPolicy> policy) {
  compositing_ = policy;
  interestRect_ = gfx::Rect();
  if (lifecycle_ > DocumentLifecycle::PrePaintClean) lifecycle_ = DocumentLifecycle::PrePaintClean;
}

// Blink's CullRectUpdater for the root scroller (kPixelDistanceToExpand): after layout, so the scrollable extent is current.
void Frame::chooseInterestRect() {
  if (!compositing_ || parent_ || !layoutView_) {
    interestRect_ = gfx::Rect();
    return;
  }
  const layout::ScrollableArea& area = layoutView_->viewportScroller();
  const gfx::IntSize size = frameViewportSize();
  const gfx::Point s = area.scrollOffset(), lo = area.minimumScrollOffset(), hi = area.maximumScrollOffset();
  const gfx::Rect extent(lo.x, lo.y, hi.x - lo.x + static_cast<float>(size.width), hi.y - lo.y + static_cast<float>(size.height));
  const gfx::Rect visible(s.x, s.y, static_cast<float>(size.width), static_cast<float>(size.height));
  const float margin = compositing_->reRecordMargin, expansion = compositing_->expansion;
  if (!interestRect_.isEmpty() && interestRect_.contains(visible.inflated(margin, margin).intersection(extent))) return;
  const gfx::Rect wanted = visible.inflated(expansion, expansion).intersection(extent);
  const float cw = compositing_->grid.width, ch = compositing_->grid.height;
  if (wanted.isEmpty() || !(cw > 0) || !(ch > 0)) {
    interestRect_ = gfx::Rect();
    return;
  }
  interestRect_ = gfx::Rect::fromEdges(std::floor(wanted.x / cw) * cw, std::floor(wanted.y / ch) * ch, std::ceil(wanted.right() / cw) * cw,
                                       std::ceil(wanted.bottom() / ch) * ch);
}

// Paint for the compositor (compositor.md §3): the viewport's scroll translation goes to zero for the recording, so what scrolls
// is recorded in document space, and comes back for hit testing and geometry.
bool Frame::paintComposited(paint::PaintOptions& options) {
  const float dsf = page_.settings().deviceScaleFactor;
  if (std::fabs(dsf - std::round(dsf)) > 1e-3) {
    compositingReason_ = "a fractional device scale factor";
    return false;
  }
  layout::ScrollableArea& viewport = layoutView_->viewportScroller();
  const gfx::Point scroll = viewport.scrollOffset();
  const gfx::IntSize size = frameViewportSize();
  options.cullRect = gfx::Rect(0, 0, static_cast<float>(size.width), static_cast<float>(size.height));
  options.interestRect = interestRect_;
  // The canvas: every position the viewport can scroll to, and the document.
  const gfx::Point lo = viewport.minimumScrollOffset(), hi = viewport.maximumScrollOffset();
  options.canvasRect = gfx::Rect(lo.x, lo.y, hi.x - lo.x + static_cast<float>(size.width), hi.y - lo.y + static_cast<float>(size.height))
                           .unionRect(gfx::Rect(layoutView_->documentRect().x.toFloat(), layoutView_->documentRect().y.toFloat(),
                                                     layoutView_->documentRect().width.toFloat(), layoutView_->documentRect().height.toFloat()));
  trees_->setViewportScrollTranslation(gfx::Point());
  paint::CompositedPaint painted = paint::paintDocumentForCompositing(*layoutView_, *layers_, *trees_, options);
  trees_->setViewportScrollTranslation(scroll);
  if (!painted.unsupported.empty()) {
    compositingReason_ = std::move(painted.unsupported);
    compositingBlocked_ = true;
    return false;
  }
  compositingReason_.clear();
  composited_ = std::make_unique<paint::CompositedPaint>(std::move(painted));
  compositedInterest_ = interestRect_;
  return true;
}

void Frame::runPaint() {
  if (lifecycle_ >= DocumentLifecycle::PaintClean && displayList_) return;
  lifecycle_ = DocumentLifecycle::InPaint;
  style::PerfTimer timer(style::perfStats().paintMs);
  paint::PaintOptions options;
  options.headless = page_.settings().headless;
  options.paintCaret = !page_.settings().headless;  // the caret is never painted in headless dumps (§8.5)
  options.animationTime = timelineTimeMs();
  options.cullRect = captureRect_;
  options.deviceScaleFactor = page_.settings().deviceScaleFactor;
  // paint.md §3.3 step 5: the display list of the frame an <iframe> or <frame> box hosts (the children paint before their parent).
  options.childFrameList = [this](const layout::LayoutObject& o) -> RefPtr<const paint::DisplayList> {
    for (const auto& child : children_)
      if (child->owner() && child->owner()->layoutObject() == &o) return child->displayList();
    return nullptr;
  };
  options.selection = editor_->selectionForPainting();  // CSS Pseudo 4 ::selection
  chooseInterestRect();
  const bool compositing = !parent_ && !interestRect_.isEmpty();
  const gfx::Point scroll = layoutView_->viewportScroller().scrollOffset();
  if (compositing && composited_ && !paintInvalidated_ && compositedInterest_ == interestRect_) {
    // Only scroll offsets moved: the layers stand; the scrollbar is recorded again and everything composed at the new offset.
    options.cullRect = gfx::Rect(0, 0, static_cast<float>(frameViewportSize().width), static_cast<float>(frameViewportSize().height));
    for (paint::PaintSegment& s : composited_->segments)
      if (s.key.kind == paint::SegmentKind::Scrollbar) s.list = paint::paintViewportScrollbar(*layoutView_, *layers_, *trees_, options);
    displayList_ = paint::composeSegments(*composited_, *trees_, scroll);
    lifecycle_ = DocumentLifecycle::PaintClean;
    return;
  }
  ++paintCount_;
  paintInvalidated_ = false;
  if (compositing && !compositingBlocked_ && paintComposited(options)) {
    displayList_ = paint::composeSegments(*composited_, *trees_, scroll);
  } else {
    composited_.reset();
    options.cullRect = captureRect_;
    options.interestRect = options.canvasRect = gfx::Rect();
    displayList_ = paint::paintDocument(*layoutView_, *layers_, *trees_, options);
  }
  // The caret of the focused frame's collapsed editable selection, over the page (never in headless dumps, §8.5). The
  // page's list is wrapped as a child list so that the caret item can follow it.
  if (options.paintCaret && &page_.focusController().focusedFrame() == this) {
    const CaretRect caret = editor_->caretRectInViewport();
    if (caret.visible && caret.rect.height > 0 && displayList_ && composited_) {
      // Composited: the caret is a last layer that scrolls with the document (document space).
      paint::DisplayListBuilder builder;
      builder.drawCaret({caret.rect.moved(scroll), caret.color});
      paint::PaintSegment caretSegment;
      caretSegment.list = builder.finish();
      caretSegment.scrollsWithViewport = true;
      composited_->segments.push_back(std::move(caretSegment));
      displayList_ = paint::composeSegments(*composited_, *trees_, scroll);
    } else if (caret.visible && caret.rect.height > 0 && displayList_) {
      paint::DisplayListBuilder builder;
      builder.drawChildFrame({displayList_, gfx::Rect(), gfx::Point()});
      builder.drawCaret({caret.rect, caret.color});
      displayList_ = builder.finish();
    }
  }
  lifecycle_ = DocumentLifecycle::PaintClean;
}

// ARCHITECTURE.md §8.1: advance only as far as `target`; style, layout and paint never run script. A stage that is
// already clean does nothing, so a forced update (getComputedStyle, scrollTop) after an earlier one is cheap, and the
// state never goes backwards except through invalidation (scheduleRenderingUpdate).
void Frame::updateLifecycle(LifecycleTarget target) {
  if (inLifecycle_ || detached_ || !document_ || !styleEngine_ || !layoutView_) return;
  inLifecycle_ = true;
  RefPtr<dom::Document> keep = document_;
  runStyle();
  if (target >= LifecycleTarget::LayoutTree) runLayoutTree();
  if (target >= LifecycleTarget::Layout) runLayout();
  if (target >= LifecycleTarget::PrePaint) runPrePaint(target);
  if (target >= LifecycleTarget::Paint) runPaint();
  inLifecycle_ = false;
}

// CSSOM View: a forced layout of a child frame needs its parent's first, since the child's viewport is the owner's box.
void Frame::updateStyleAndLayout() {
  if (parent_) parent_->updateStyleAndLayout();
  updateLifecycle(LifecycleTarget::Layout);
}

gfx::Point Frame::ownerContentOrigin() const {
  if (!owner_ || !owner_->layoutObject() || !owner_->layoutObject()->isBox()) return {0, 0};
  auto* box = static_cast<layout::LayoutBox*>(owner_->layoutObject());
  const layout::PhysicalBoxFragment* fragment = box->firstFragment();
  RefPtr<dom::DOMRect> rect = layout::getBoundingClientRect(*owner_);
  if (!fragment || !rect) return {0, 0};
  return {static_cast<float>(rect->x() + (fragment->borders().left + fragment->padding().left).toDouble()),
          static_cast<float>(rect->y() + (fragment->borders().top + fragment->padding().top).toDouble())};
}

void Frame::scrollOffsetChanged() {
  if (detached_ || page_.isTornDown()) return;
  if (lifecycle_ > DocumentLifecycle::PrePaintClean) lifecycle_ = DocumentLifecycle::PrePaintClean;
  if (eventHandler_) eventHandler_->updateHoverAfterScroll();
  page_.renderingScheduler().scheduleFrame();
}

void Frame::invalidatePaint() {
  paintInvalidated_ = true;
  if (lifecycle_ > DocumentLifecycle::PrePaintClean) lifecycle_ = DocumentLifecycle::PrePaintClean;
  if (eventHandler_) eventHandler_->updateHoverAfterLayout();  // a scroll moved content under the mouse
  for (const auto& child : children_) child->invalidatePaint();
}

bool Frame::needsRendering() const {
  if (detached_ || !document_ || !styleEngine_ || !layoutView_) return false;
  if (window_ && !window_->animationFrameCallbacks().empty()) return true;
  if (styleIsDirty()) return true;
  if (!layoutTreeBuilt_ || layoutView_->needsLayout() || layoutView_->childNeedsLayout()) return true;
  if (!page_.settings().freezeAnimations && styleEngine_->animations().hasRunningAnimations()) return true;
  return false;
}

double Frame::timelineTimeMs() const { return (page_.eventLoop().now() - timeOriginSeconds_) * 1000.0; }

bool Frame::reveal() {
  if (revealed_) return false;
  revealed_ = true;
  return true;
}

bool Frame::takeEnvironmentChanged() {
  bool changed = environmentChanged_;
  environmentChanged_ = false;
  return changed;
}

bool Frame::takeViewportResized() {
  bool resized = viewportResized_;
  viewportResized_ = false;
  return resized;
}

// ARCHITECTURE.md §15 media defaults; the device is the top-level viewport.
css::MediaEnvironment Frame::mediaEnvironment() const {
  const PageSettings& s = page_.settings();
  css::MediaEnvironment env;
  gfx::IntSize size = frameViewportSize();
  env.viewportWidth = size.width;
  env.viewportHeight = size.height;
  env.deviceWidth = s.viewportWidth;
  env.deviceHeight = s.viewportHeight;
  env.devicePixelRatio = s.deviceScaleFactor;
  env.colorScheme = s.colorScheme;
  env.reducedMotion = s.reducedMotion;
  env.scripting = s.scriptingEnabled && page_.jsRuntime() && page_.scriptHost().scriptingEnabled();
  return env;
}

void Frame::viewportChanged() {
  gfx::IntSize current = frameViewportSize();
  if (current.width != reportedViewportSize_.width || current.height != reportedViewportSize_.height) {
    reportedViewportSize_ = current;
    viewportResized_ = true;
  }
  environmentChanged_ = true;
  if (styleEngine_) {
    styleEngine_->setMediaEnvironment(mediaEnvironment());
    sheetsNeedUpdate_ = true;
  }
  if (layoutView_) {
    gfx::IntSize size = frameViewportSize();
    layoutView_->setViewportSize(gfx::LayoutSize(gfx::LayoutUnit(size.width), gfx::LayoutUnit(size.height)));
  }
  for (const auto& child : children_) child->viewportChanged();
  scheduleRenderingUpdate();
}

gfx::IntSize Frame::frameViewportSize() const {
  if (!parent_) return {page_.settings().viewportWidth, page_.settings().viewportHeight};
  return ownerContentSize_;
}

// --- dom::DocumentHost ----------------------------------------------------------------------------------

EventLoop& Frame::eventLoop() { return page_.eventLoop(); }
loader::ResourceFetcher& Frame::fetcher() { return page_.fetcher(); }
dom::EventTarget* Frame::windowEventTarget() { return window_.get(); }
float Frame::deviceScaleFactor() const { return page_.settings().deviceScaleFactor; }
bool Frame::hasFocus() const { return page_.settings().headless || page_.focusController().isFocused(); }

void Frame::scheduleRenderingUpdate() {
  if (detached_ || page_.isTornDown()) return;
  // What asked for the update may change what is painted (a canvas, an image), except a restyle by an animation (its
  // listeners are script, which may draw).
  if (!updatingAnimations_ || styleEngine_->animations().dispatchingEvents()) paintInvalidated_ = true;
  ++pageChanges_;
  if (lifecycle_ != DocumentLifecycle::Inactive) lifecycle_ = DocumentLifecycle::VisualUpdatePending;
  page_.renderingScheduler().scheduleFrame();
}

void Frame::scheduleAnimationFrame() {
  if (detached_ || page_.isTornDown()) return;
  if (lifecycle_ != DocumentLifecycle::Inactive) lifecycle_ = DocumentLifecycle::VisualUpdatePending;
  page_.renderingScheduler().scheduleFrame();
}

Frame* Frame::findFrameForTarget(const String& target) {
  if (target.isEmpty() || target.equalsIgnoringASCIICase(u"_self")) return this;
  if (target.equalsIgnoringASCIICase(u"_parent")) return parent_ ? parent_ : this;
  if (target.equalsIgnoringASCIICase(u"_top")) {
    Frame* frame = this;
    while (frame->parent_) frame = frame->parent_;
    return frame;
  }
  if (target.equalsIgnoringASCIICase(u"_blank")) return nullptr;
  // A name: this frame's subtree first, then the rest of the page (every frame here shares one top-level traversable).
  std::function<Frame*(Frame&)> search = [&](Frame& f) -> Frame* {
    if (f.name_ == target) return &f;
    for (const auto& child : f.children_)
      if (Frame* found = search(*child)) return found;
    return nullptr;
  };
  if (Frame* found = search(*this)) return found;
  return search(page_.mainFrame());
}

bool Frame::isSameOrigin(Frame& other) {
  if (!document_ || !other.document_) return false;
  if (document_->origin() != other.document_->origin()) return false;
  if (document_->origin() != "null") return true;
  auto originFrame = [](Frame* f) {
    while (f->parent_ && f->document_ && f->document_->url().scheme() == "about") f = f->parent_;
    return f;
  };
  return originFrame(this) == originFrame(&other);
}

// HTML §7.4.2 navigate with a target name: _self, _parent, _top and the named frames; _blank and unknown names would
// create a window, which only an interactive client can do (ARCHITECTURE.md §13).
void Frame::navigate(const url::URL& u, const String& target, bool replace) {
  Frame* frame = findFrameForTarget(target);
  if (!frame) {
    if (page_.client()) page_.client()->openNewWindow(u);
    return;
  }
  NavigationRequest request;
  request.url = u;
  request.replace = replace;
  request.target = target;
  if (document_) request.referrer = document_->url();
  frame->loader().navigate(std::move(request));
}

String Frame::userAgent() const {
  const std::string& ua = page_.settings().userAgent;
  return ua.empty() ? Navigator::defaultUserAgent() : String::fromUtf8(ua);
}

void Frame::didChangeTitle(const String& title) {
  if (!parent_ && page_.client()) page_.client()->titleChanged(title);
}

void Frame::didFinishParsing() {}

void Frame::submitForm(dom::Document& document, html::FormSubmission submission) {
  if (&document == document_.get() && !detached_) loader_->submitForm(std::move(submission));
}

// The child's load event releases the parent's load-event delay and fires `load` at the owner (HTML §4.8.5
// "iframe load event steps").
// HTML §4.8.5 "iframe load event steps": every load of a child's document after the initial about:blank fires `load` at
// the owner (a navigation after the parent's own load too); the first one also releases the parent's load-event delay.
void Frame::didFireLoadEvent() {
  if (!parent_) page_.didFireMainFrameLoad();  // ARCHITECTURE.md §6.8: a GC after the load event
  if (!parent_ || !owner_) return;
  bool delaying = delayingParentLoad_;
  delayingParentLoad_ = false;
  if (delaying || !loader_->isInitialEmptyDocument()) {
    RefPtr<html::HTMLFrameOwnerElement> owner(owner_);
    owner->contentFrameLoaded();
  }
  if (delaying)
    if (dom::Document* parentDoc = parent_->document()) parentDoc->decrementLoadEventDelayCount();
}

void Frame::setCursor(const String& cursor) {
  if (page_.client()) page_.client()->setCursor(cursor);
}

// HTML §6.6.4: focus() runs the focusing steps, blur() (null) the unfocusing steps for this frame's document.
void Frame::requestFocusChange(dom::Element* element) {
  if (detached_ || page_.isTornDown()) return;
  if (!element) return page_.focusController().unfocus(*this);
  RefPtr<dom::Element> keep(element);
  page_.focusController().setFocusedElement(element, FocusType::Script, FocusOptions());
  if (!detached_) editor_->elementFocused(*element);
}

void Frame::requestFocusWithOptions(dom::Element* element, bool preventScroll, std::optional<bool> focusVisible) {
  if (detached_ || page_.isTornDown()) return;
  if (!element) {
    page_.focusController().unfocus(*this);
    return;
  }
  FocusOptions options;
  options.preventScroll = preventScroll;
  options.focusVisibleSpecified = focusVisible.has_value();
  options.focusVisible = focusVisible.value_or(false);
  RefPtr<dom::Element> keep(element);
  page_.focusController().setFocusedElement(element, FocusType::Script, options);
  if (!detached_) editor_->elementFocused(*element);
}

// --- html::FrameOwnerHost ----------------------------------------------------------------------------

Frame* Frame::childFor(const html::HTMLFrameOwnerElement& owner) const {
  for (const auto& child : children_)
    if (child->owner_ == &owner) return child.get();
  return nullptr;
}

// HTML §7.3.1 "create a new child navigable": an initial about:blank document.
void Frame::frameOwnerInserted(html::HTMLFrameOwnerElement& owner) {
  if (detached_ || childFor(owner)) return;
  children_.push_back(std::make_unique<Frame>(page_, this, &owner));
  children_.back()->name_ = owner.getAttribute(dom::QualifiedName::attribute(AtomicString("name"))).string();
  if (children_.back()->name_.isNull()) children_.back()->name_ = String::emptyString();
  children_.back()->loader().loadInitialEmptyDocument();
  if (g_childFrameHook) g_childFrameHook(*this);
}

// HTML §7.3.1 "destroy a child navigable". This runs inside a DOM removal, so the frame is only detached here and
// destroyed by a later task (Page::retireFrame).
void Frame::frameOwnerRemoved(html::HTMLFrameOwnerElement& owner) {
  auto it = std::find_if(children_.begin(), children_.end(), [&](const auto& c) { return c->owner_ == &owner; });
  if (it == children_.end()) return;
  std::unique_ptr<Frame> doomed = std::move(*it);
  children_.erase(it);
  if (doomed->delayingParentLoad_) {
    doomed->delayingParentLoad_ = false;
    if (document_) document_->decrementLoadEventDelayCount();
  }
  doomed->owner_ = nullptr;
  if (dom::Document* childDoc = doomed->document()) page_.scriptHost().documentDetached(*childDoc);
  doomed->detach();
  page_.retireFrame(std::move(doomed));
}

void Frame::navigateFrameOwner(html::HTMLFrameOwnerElement& owner, const html::FrameNavigation& navigation) {
  if (detached_) return;
  Frame* child = childFor(owner);
  if (!child) {
    frameOwnerInserted(owner);
    child = childFor(owner);
    if (!child) return;
  }
  // HTML §4.8.5: the child's load delays the parent's load event.
  if (!child->delayingParentLoad_ && document_ && !document_->loadEventFinished()) {
    document_->incrementLoadEventDelayCount();
    child->delayingParentLoad_ = true;
  }
  NavigationRequest request;
  request.replace = navigation.replace;
  if (navigation.isSrcdoc) {
    request.kind = NavigationRequest::Kind::Srcdoc;
    request.srcdoc = navigation.srcdoc;
    request.url = url::URL::parse(std::string_view("about:srcdoc"));
  } else {
    request.url = navigation.url;
  }
  if (document_) request.referrer = document_->url();
  child->loader().navigate(std::move(request));
}

// HTML §4.8.5 contentDocument: null unless the child's document is same origin-domain with the accessing one.
dom::Document* Frame::contentDocument(const html::HTMLFrameOwnerElement& owner) {
  Frame* child = childFor(owner);
  if (!child) return nullptr;
  child->markWindowExposed();
  return isSameOrigin(*child) ? child->document() : nullptr;
}

unsigned Frame::frameDepth(const html::HTMLFrameOwnerElement&) {
  unsigned depth = 0;
  for (Frame* f = parent_; f; f = f->parent_) ++depth;
  return depth;
}

// HTML §4.8.5 "process the iframe attributes" refuses a URL an ancestor already shows only as a loop guard; Chrome (Blink's
// HTMLFrameElementBase::IsURLAllowed) deviates by allowing one level of self-reference, "because some sites depend on that": a
// page that embeds its own URL (also `src="#x"`, `src=location.href`) loads once, and its inner copy cannot embed it again. The
// comparison ignores the fragment, so `#x` is the document itself. Here `this` is the embedding frame, the first ancestor.
bool Frame::ancestorHasURL(const html::HTMLFrameOwnerElement&, const url::URL& u) {
  const std::string wanted = u.serialize(true);
  bool foundSelfReference = false;
  for (Frame* f = this; f; f = f->parent_) {
    if (!f->document_ || f->document_->url().serialize(true) != wanted) continue;
    if (foundSelfReference) return true;
    foundSelfReference = true;
  }
  return false;
}

dom::EventTarget* Frame::contentWindow(const html::HTMLFrameOwnerElement& owner) {
  Frame* child = childFor(owner);
  if (child) child->markWindowExposed();
  return child ? child->windowIfExists() : nullptr;
}

}  // namespace web::browser
