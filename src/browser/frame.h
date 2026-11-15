// Frame: a browsing context / navigable (docs/design/browser.md §2). Implements dom::DocumentHost for its current
// Document and html::FrameOwnerHost for its child frames. Per document it creates the style::StyleEngine (installed
// as the document's RenderingHost and SelectorEngine), the layout::LayoutView, the Window and the window's
// js::Realm; it runs the rendering lifecycle (ARCHITECTURE.md §8.1):
//   VisualUpdatePending -> InStyleRecalc -> StyleClean -> InLayoutTree -> LayoutTreeClean -> InLayout -> LayoutClean
//   -> InPrePaint -> PrePaintClean -> InPaint -> PaintClean.
// Owner after wave 0: browser-core.
//
// Deviation (ARCHITECTURE.md §6.9): every document gets a new Window and realm, including the replacement of the
// initial about:blank document (HTML §7.4 reuses that Window); a child frame's retired Windows stay alive until the Frame
// is destroyed so that stale references behave as detached windows. A main frame's can have no reference from any live
// realm, so the Page destroys them right after the navigation commits.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "base/ref_counted.h"
#include "browser/page.h"
#include "css/conditional/media_query.h"
#include "dom/document.h"
#include "html/elements/forms/html_form_element.h"
#include "html/frame_owner.h"

namespace web::style {
class StyleEngine;
}
namespace web::layout {
class LayoutView;
}
namespace web::paint {
class DisplayList;
class PaintLayerTree;
class PropertyTrees;
struct CompositedPaint;
struct PaintOptions;
}  // namespace web::paint
namespace web::js {
class Realm;
}

namespace web::browser {

class EventHandler;
class Editor;
class FrameLoader;
class Window;

enum class DocumentLifecycle : uint8_t {
  Inactive, VisualUpdatePending, InStyleRecalc, StyleClean, InLayoutTree, LayoutTreeClean, InLayout, LayoutClean,
  InPrePaint, PrePaintClean, InPaint, PaintClean
};

class Frame final : public dom::DocumentHost, public html::FrameOwnerHost, public html::FormSubmitHost {
 public:
  Frame(Page& page, Frame* parent, html::HTMLFrameOwnerElement* owner);
  ~Frame() override;
  Frame(const Frame&) = delete;
  Frame& operator=(const Frame&) = delete;

  Page& page() { return page_; }
  Frame* parent() { return parent_; }
  const std::vector<std::unique_ptr<Frame>>& children() { return children_; }
  html::HTMLFrameOwnerElement* owner() const { return owner_; }  // null for the main frame
  dom::Document* document() const { return document_.get(); }
  Window& window();
  Window* windowIfExists() const { return window_.get(); }
  js::Realm* realm() { return realm_.get(); }
  style::StyleEngine& styleEngine() { return *styleEngine_; }
  layout::LayoutView& layoutView() { return *layoutView_; }
  bool hasLayoutView() const { return layoutView_ != nullptr; }
  FrameLoader& loader() { return *loader_; }
  EventHandler& eventHandler() { return *eventHandler_; }
  Editor& editor() { return *editor_; }

  // Advances the lifecycle up to `target` (style -> layout tree -> layout -> pre-paint -> paint); nested frames
  // update before their parent pre-paints.
  void updateLifecycle(LifecycleTarget);
  DocumentLifecycle lifecycleState() const { return lifecycle_; }
  // Clears Document::host_, the hosts installed on the document and every raw back-pointer (the frame tree below
  // too). The Window and realm stay until the Frame is destroyed.
  void detach();
  bool isDetached() const { return detached_; }
  RefPtr<const paint::DisplayList> displayList() const;  // after Paint

  // Makes `document` the active document: installs the hosts, creates the StyleEngine, LayoutView, Window and
  // realm (FrameLoader calls it when a navigation commits).
  void installDocument(RefPtr<dom::Document> document);
  // Media features of this frame's viewport (ARCHITECTURE.md §15 defaults, settings overrides).
  css::MediaEnvironment mediaEnvironment() const;
  void viewportChanged();  // page viewport/DSF changed: new media environment, relayout
  gfx::IntSize frameViewportSize() const;  // CSS px (a child frame: its owner's content box; 300x150 before layout)
  bool needsRendering() const;  // dirty style/layout, pending rAF callbacks or running animations
  double timeOriginMs() const { return timeOriginSeconds_ * 1000.0; }  // loop time of the document's time origin
  double timelineTimeMs() const;  // ms since the document's time origin (rAF timestamps, animations)
  void didRunAnimationFrame() { ++animationFrames_; }
  uint64_t animationFrameCount() const { return animationFrames_; }
  bool reveal();                // true the first time (§8.4 step 2)
  bool takeViewportResized();   // true once after the viewport size changed (§8.4 step 4)
  bool takeEnvironmentChanged();  // true once after the viewport or device scale factor changed (image sources, §8.4 step 4)
  // Anything painted changed outside style and layout (an image, a caret, a repaint request): the next Paint repaints. The
  // property trees stay ("only paint is stale"): they are rebuilt only when style or layout changed, and a scroll updates
  // their offsets in place.
  void invalidatePaint();
  // A scroll offset moved (ScrollManager): a frame is wanted and pre-paint brings the trees to the new offset, but nothing
  // painted is stale by that alone (a composited paint does not depend on the offset; an ordinary one is repainted because
  // pre-paint saw the offset move). The hover state follows the content that moved under the mouse once scrolling pauses.
  void scrollOffsetChanged();
  // paint::HitTestTreeSource (installed by Page): this frame's PaintLayerTree and PropertyTrees at PrePaint with current scroll
  // offsets, so hit tests do not build their own. False while the frame is inside its lifecycle or cannot reach PrePaint.
  bool treesForHitTest(const paint::PaintLayerTree*& layers, const paint::PropertyTrees*& trees);
  // Full-page capture: the next Paint covers this rectangle (root space CSS px) instead of the viewport; empty = no capture.
  void setCaptureRect(const gfx::Rect& rect) { captureRect_ = rect; }
  // Compositing (docs/design/compositor.md §3), main frame only. While on, Paint records for the compositor
  // (paint::paintDocumentForCompositing: layers, the viewport scroll at zero) for an interest rect chosen after layout as
  // Blink's CullRectUpdater does: the viewport expanded by `expansion` CSS px each way within the scrollable extent, on whole
  // cells of `grid` (the tiles), chosen again only when the viewport comes within `reRecordMargin` of its edge.
  // displayList() is the layers composed at the scroll offset; when only scroll offsets changed since, Paint re-records the
  // scrollbar alone and composes again. A frame the compositor cannot take paints the ordinary way and says why in
  // compositingReason() until its style or layout changes.
  struct CompositingPolicy {
    float expansion = 4000, reRecordMargin = 1000;
    gfx::Size grid;
  };
  void setCompositing(std::optional<CompositingPolicy>);
  const gfx::Rect& interestRect() const { return interestRect_; }
  const paint::CompositedPaint* compositedPaint() const { return composited_.get(); }   // null: the last paint was ordinary
  const paint::PropertyTrees& propertyTrees() const { return *trees_; }
  const std::string& compositingReason() const { return compositingReason_; }
  uint64_t paintCount() const { return paintCount_; }   // full paints so far (html_view --bench: a scroll paints nothing)
  // Rendering updates the document asked for and style or layout changes reaching pre-paint so far (a scroll asks for neither).
  uint64_t pageChanges() const { return pageChanges_; }
  // Where this child frame's document origin lies in its parent's document (the owner's content box); (0, 0) without one.
  gfx::Point ownerContentOrigin() const;
  // HTML §7.3 the browsing context's target name; survives navigations (from the owner's `name` when created).
  const String& browsingContextName() const { return name_; }
  void setBrowsingContextName(const String& name) { name_ = name; }
  // HTML §7.3.5 "the rules for choosing a navigable" over this page's frames: _self, _parent, _top and existing
  // names; null for _blank and for a name nothing has.
  Frame* findFrameForTarget(const String& target);
  // HTML §7.1.1 "same origin" of the two active documents. Opaque origins serialize alike, so identity is decided by
  // where the document's origin came from: an about:blank or about:srcdoc child inherits its parent's.
  bool isSameOrigin(Frame& other);

  // dom::DocumentHost
  EventLoop& eventLoop() override;
  loader::ResourceFetcher& fetcher() override;
  dom::EventTarget* windowEventTarget() override;
  gfx::IntSize viewportSize() const override { return frameViewportSize(); }
  float deviceScaleFactor() const override;
  bool isTopLevel() const override { return parent_ == nullptr; }
  bool hasFocus() const override;
  void scheduleRenderingUpdate() override;
  // A rendering opportunity for requestAnimationFrame callbacks: asking for one changes nothing that is painted.
  void scheduleAnimationFrame();
  // Page::updateRendering around "update animations" (steps 7 and 11): the rendering updates animations ask for then are
  // restyles, and a restyle that changes nothing paints nothing (paint invalidation comes from the style changes).
  void setUpdatingAnimations(bool on) { updatingAnimations_ = on; }
  void updateStyleAndLayout() override;
  void navigate(const url::URL&, const String& target, bool replace) override;
  String userAgent() const override;
  void didChangeTitle(const String&) override;
  void didFinishParsing() override;
  void didFireLoadEvent() override;
  void setCursor(const String&) override;
  void requestFocusChange(dom::Element*) override;
  void requestFocusWithOptions(dom::Element*, bool preventScroll, std::optional<bool> focusVisible) override;

  // html::FrameOwnerHost (child navigables, HTML §7.3.1)
  void frameOwnerInserted(html::HTMLFrameOwnerElement& owner) override;
  void frameOwnerRemoved(html::HTMLFrameOwnerElement& owner) override;
  void navigateFrameOwner(html::HTMLFrameOwnerElement& owner, const html::FrameNavigation& navigation) override;
  dom::Document* contentDocument(const html::HTMLFrameOwnerElement& owner) override;
  dom::EventTarget* contentWindow(const html::HTMLFrameOwnerElement& owner) override;
  unsigned frameDepth(const html::HTMLFrameOwnerElement& owner) override;
  bool ancestorHasURL(const html::HTMLFrameOwnerElement& owner, const url::URL& url) override;
  Frame* childFor(const html::HTMLFrameOwnerElement& owner) const;

  // html::FormSubmitHost (HTML §4.10.21.3 "plan to navigate"): the frame loader takes the finished submission.
  void submitForm(dom::Document& document, html::FormSubmission submission) override;

  // Called when a child frame was added (src/bindings/custom/browser defines window[i], which needs QuickJS: HTML §7.2.2.3
  // "document-tree child navigables" are indexed properties of the WindowProxy).
  using ChildFrameHook = void (*)(Frame& parent);
  static void setChildFrameHook(ChildFrameHook hook);

  // The Window and realm of the current and earlier documents of a frame being destroyed (Page::retireFrame).
  using WindowAndRealm = std::pair<RefPtr<Window>, std::unique_ptr<js::Realm>>;
  // A frame whose window or document a script asked for (contentWindow, frames[i], contentDocument) may be held by that script
  // after the frame is gone: its windows go to `kept` (a detached window the script can still call), the others to `released`.
  void takeWindows(std::vector<WindowAndRealm>& released, std::vector<WindowAndRealm>& kept);
  void markWindowExposed() { windowExposed_ = true; }

 private:
  void teardownDocument();  // the current document's hosts and rendering objects (navigation or detach)
  void runStyle();
  void runLayoutTree();
  void runLayout();
  void runPrePaint(LifecycleTarget target);
  void runPaint();
  bool styleIsDirty() const;
  void updateChildFrameSizes();  // after layout: each child's viewport is its owner's content box
  // HTML §7.4: a retired document's Window and realm, for one navigation (see the deviation note above).
  void retireWindow();

  Page& page_;
  Frame* parent_;
  html::HTMLFrameOwnerElement* owner_;
  std::vector<std::unique_ptr<Frame>> children_;
  RefPtr<dom::Document> document_;
  std::unique_ptr<style::StyleEngine> styleEngine_;
  std::unique_ptr<layout::LayoutView> layoutView_;
  RefPtr<Window> window_;
  std::unique_ptr<js::Realm> realm_;
  std::vector<std::pair<RefPtr<Window>, std::unique_ptr<js::Realm>>> retired_;  // see the deviation note
  bool windowExposed_ = false;  // a script in another document may hold this frame's window or document
  std::unique_ptr<FrameLoader> loader_;
  std::unique_ptr<EventHandler> eventHandler_;
  std::unique_ptr<Editor> editor_;
  std::unique_ptr<paint::PaintLayerTree> layers_;
  std::unique_ptr<paint::PropertyTrees> trees_;
  bool prePaintValid_ = false;  // layers_ and trees_ match style and layout (scroll offsets are synced in place)
  bool paintInvalidated_ = true;  // something besides scroll offsets changed since the last full paint
  bool updatingAnimations_ = false;
  bool paintComposited(paint::PaintOptions&);
  void chooseInterestRect();
  std::optional<CompositingPolicy> compositing_;
  gfx::Rect interestRect_, compositedInterest_;
  std::unique_ptr<paint::CompositedPaint> composited_;
  std::string compositingReason_;
  bool compositingBlocked_ = false;  // the reason holds until style or layout changes
  uint64_t paintCount_ = 0;
  uint64_t pageChanges_ = 0;
  RefPtr<const paint::DisplayList> displayList_;
  DocumentLifecycle lifecycle_ = DocumentLifecycle::Inactive;
  bool layoutTreeBuilt_ = false, sheetsNeedUpdate_ = true, inLifecycle_ = false, detached_ = false;
  bool delayingParentLoad_ = false, revealed_ = false, viewportResized_ = false, environmentChanged_ = false;
  gfx::IntSize reportedViewportSize_{0, 0};  // the size the page last knew (a `resize` fires when it differs)
  uint64_t animationFrames_ = 0;
  double timeOriginSeconds_ = 0;  // loop time when the document was installed
  String name_ = String::emptyString();
  gfx::IntSize ownerContentSize_{300, 150};  // the replaced-element default until the parent has laid out
  bool sizedByOwner_ = false;                // the owner has been laid out at least once
  gfx::Rect captureRect_;
};

}  // namespace web::browser
