// Frame (docs/design/browser.md §2, ARCHITECTURE.md §8.1). Owner after wave 0: browser-core.
#include "browser/frame.h"

#include <algorithm>

#include "browser/editing/editor.h"
#include "browser/focus/focus_controller.h"
#include "browser/input/event_handler.h"
#include "browser/navigation/frame_loader.h"
#include "browser/navigator.h"
#include "browser/rendering.h"
#include "browser/window.h"
#include "js/realm.h"
#include "js/runtime.h"
#include "js/script/script_host.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "paint/display_list.h"
#include "paint/paint_layer.h"
#include "paint/painter.h"
#include "paint/property_trees.h"
#include "style/animation/animation_engine.h"
#include "style/style_engine.h"

namespace web::browser {

namespace {
// chrome_ref.mjs --deterministic (tools/chrome/chrome_ref.mjs INIT_SCRIPT): the same seeded Math.random, run in
// every new realm before page scripts.
const char kDeterministicScript[] =
    "{ let a = 0x9E3779B9; Math.random = () => { a = (a + 0x6D2B79F5) | 0;\n"
    "  let t = Math.imul(a ^ (a >>> 15), 1 | a); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;\n"
    "  return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }";
}  // namespace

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
  displayList_ = nullptr;
  layoutTreeBuilt_ = false;
  sheetsNeedUpdate_ = true;
  revealed_ = false;
  viewportResized_ = false;
  lifecycle_ = DocumentLifecycle::VisualUpdatePending;
  timeOriginSeconds_ = page_.eventLoop().now();
  html::setFrameOwnerHost(*doc, this);

  if (window_) retired_.emplace_back(std::move(window_), std::move(realm_));
  window_ = Window::create(*this, *doc);
  if (js::Runtime* runtime = page_.jsRuntime()) {
    realm_ = std::make_unique<js::Realm>(*runtime, js::Realm::GlobalKind::Window, *window_, *doc);
    realm_->addRoot(*doc);  // the document wrapper is a realm root (ARCHITECTURE.md §6.3)
    if (page_.settings().deterministic && realm_->isAlive())
      js::runClassicScript(*realm_, String(kDeterministicScript), url::URL::parse(std::string_view("about:blank")), 1);
  }
  scheduleRenderingUpdate();
}

// Releases everything the current document's frame-side objects hold (navigation away or detach).
void Frame::teardownDocument() {
  if (!document_) return;
  RefPtr<dom::Document> doc = document_;
  doc->setDocumentHasLoadEventPending(nullptr);
  for (const auto& child : children_) child->detach();
  children_.clear();
  html::setFrameOwnerHost(*doc, nullptr);
  page_.scriptHost().documentDetached(*doc);
  doc->notifyContextDestroyed();  // cancels the document's tasks and timers
  if (window_) window_->detachFromFrame();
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
  loader_->stopAllLoaders();
  loader_->resetParsers();
  teardownDocument();
}

// --- lifecycle ----------------------------------------------------------------------------------------------

void Frame::runStyle() {
  lifecycle_ = DocumentLifecycle::InStyleRecalc;
  if (sheetsNeedUpdate_ || document_->styleSheetsDirty()) {
    styleEngine_->updateActiveStyleSheets();
    sheetsNeedUpdate_ = false;
  }
  if (styleEngine_->needsStyleRecalc()) styleEngine_->recalcStyle();
  lifecycle_ = DocumentLifecycle::StyleClean;
}

void Frame::runLayoutTree() {
  lifecycle_ = DocumentLifecycle::InLayoutTree;
  std::vector<style::StyleRecalcChange> changes = styleEngine_->takeRecalcChanges();
  if (!layoutTreeBuilt_) {
    layoutView_->treeBuilder().rebuildAll(*document_);
    layoutTreeBuilt_ = true;
  } else if (!changes.empty()) {
    layoutView_->treeBuilder().update(*document_, changes);
  }
  lifecycle_ = DocumentLifecycle::LayoutTreeClean;
}

// ARCHITECTURE.md §8.1: advance only as far as `target`; style, layout and paint never run script.
void Frame::updateLifecycle(LifecycleTarget target) {
  if (inLifecycle_ || detached_ || !document_ || !styleEngine_ || !layoutView_) return;
  inLifecycle_ = true;
  RefPtr<dom::Document> keep = document_;
  runStyle();
  if (target >= LifecycleTarget::LayoutTree) runLayoutTree();
  if (target >= LifecycleTarget::Layout) {
    lifecycle_ = DocumentLifecycle::InLayout;
    gfx::IntSize size = frameViewportSize();
    layoutView_->setViewportSize(gfx::LayoutSize(gfx::LayoutUnit(size.width), gfx::LayoutUnit(size.height)));
    layoutView_->layout();
    document_->setNeedsLayout(false);
    lifecycle_ = DocumentLifecycle::LayoutClean;
  }
  if (target >= LifecycleTarget::PrePaint) {
    // Nested frames update before their parent pre-paints and paints.
    for (const auto& child : children_) child->updateLifecycle(target);
    lifecycle_ = DocumentLifecycle::InPrePaint;
    layers_->update(*layoutView_);
    paint::PaintPropertyTreeBuilder().update(*layoutView_, *layers_, *trees_);
    lifecycle_ = DocumentLifecycle::PrePaintClean;
  }
  if (target >= LifecycleTarget::Paint) {
    lifecycle_ = DocumentLifecycle::InPaint;
    paint::PaintOptions options;
    options.headless = page_.settings().headless;
    options.paintCaret = !page_.settings().headless;  // the caret is never painted in headless dumps (§8.5)
    options.animationTime = timelineTimeMs();
    displayList_ = paint::paintDocument(*layoutView_, *layers_, *trees_, options);
    lifecycle_ = DocumentLifecycle::PaintClean;
  }
  inLifecycle_ = false;
}

bool Frame::needsRendering() const {
  if (detached_ || !document_ || !styleEngine_ || !layoutView_) return false;
  if (window_ && !window_->animationFrameCallbacks().empty()) return true;
  if (sheetsNeedUpdate_ || document_->styleSheetsDirty() || styleEngine_->needsStyleRecalc()) return true;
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
  viewportResized_ = true;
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

// A child navigable's viewport is its owner's content box: 300x150, the replaced-element default, until
// html-elements-embedded sizes iframes (the owner's layout box is not consulted in wave 0).
gfx::IntSize Frame::frameViewportSize() const {
  if (!parent_) return {page_.settings().viewportWidth, page_.settings().viewportHeight};
  return {300, 150};
}

// --- dom::DocumentHost ----------------------------------------------------------------------------------

EventLoop& Frame::eventLoop() { return page_.eventLoop(); }
loader::ResourceFetcher& Frame::fetcher() { return page_.fetcher(); }
dom::EventTarget* Frame::windowEventTarget() { return window_.get(); }
float Frame::deviceScaleFactor() const { return page_.settings().deviceScaleFactor; }
bool Frame::hasFocus() const { return page_.settings().headless || page_.focusController().isFocused(); }

void Frame::scheduleRenderingUpdate() {
  if (detached_ || page_.isTornDown()) return;
  if (lifecycle_ != DocumentLifecycle::Inactive) lifecycle_ = DocumentLifecycle::VisualUpdatePending;
  page_.renderingScheduler().scheduleFrame();
}

// HTML §7.4.2 navigate with a target name (wave 0: _self, _parent, _top; _blank and named windows open nothing in
// headless mode, ARCHITECTURE.md §13).
void Frame::navigate(const url::URL& u, const String& target, bool replace) {
  Frame* frame = this;
  if (target == "_parent" && parent_) frame = parent_;
  if (target == "_top")
    while (frame->parent_) frame = frame->parent_;
  if (!target.isEmpty() && target != "_self" && target != "_parent" && target != "_top") return;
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

// The child's load event releases the parent's load-event delay and fires `load` at the owner (HTML §4.8.5
// "iframe load event steps").
void Frame::didFireLoadEvent() {
  if (!parent_ || !owner_) return;
  if (delayingParentLoad_) {
    delayingParentLoad_ = false;
    RefPtr<html::HTMLFrameOwnerElement> owner(owner_);
    owner->contentFrameLoaded();
    if (dom::Document* parentDoc = parent_->document()) parentDoc->decrementLoadEventDelayCount();
  }
}

void Frame::setCursor(const String& cursor) {
  if (page_.client()) page_.client()->setCursor(cursor);
}

void Frame::requestFocusChange(dom::Element* element) {
  page_.focusController().setFocusedElement(element, FocusType::Script, FocusOptions());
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
  children_.back()->loader().loadInitialEmptyDocument();
}

// HTML §7.3.1 "destroy a child navigable". This runs inside a DOM removal, so the frame is only detached here and
// destroyed by a later task (destruction frees JS objects, which mutation algorithms must never do, §6.3).
void Frame::frameOwnerRemoved(html::HTMLFrameOwnerElement& owner) {
  auto it = std::find_if(children_.begin(), children_.end(), [&](const auto& c) { return c->owner_ == &owner; });
  if (it == children_.end()) return;
  std::shared_ptr<Frame> doomed(it->release());
  children_.erase(it);
  if (doomed->delayingParentLoad_) {
    doomed->delayingParentLoad_ = false;
    if (document_) document_->decrementLoadEventDelayCount();
  }
  doomed->owner_ = nullptr;
  if (dom::Document* childDoc = doomed->document()) page_.scriptHost().documentDetached(*childDoc);
  doomed->detach();
  page_.eventLoop().postTask(TaskSource::DOMManipulation, [doomed] {});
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

dom::Document* Frame::contentDocument(const html::HTMLFrameOwnerElement& owner) {
  Frame* child = childFor(owner);
  return child ? child->document() : nullptr;
}

dom::EventTarget* Frame::contentWindow(const html::HTMLFrameOwnerElement& owner) {
  Frame* child = childFor(owner);
  return child ? child->windowIfExists() : nullptr;
}

}  // namespace web::browser
