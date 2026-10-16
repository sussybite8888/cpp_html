// Frame: a browsing context / navigable (docs/design/browser.md §2). Implements dom::DocumentHost for its current
// Document and html::FrameOwnerHost for its child frames. Per document it creates the style::StyleEngine (installed
// as the document's RenderingHost and SelectorEngine), the layout::LayoutView, the Window and the window's
// js::Realm; it runs the rendering lifecycle (ARCHITECTURE.md §8.1):
//   VisualUpdatePending -> InStyleRecalc -> StyleClean -> InLayoutTree -> LayoutTreeClean -> InLayout -> LayoutClean
//   -> InPrePaint -> PrePaintClean -> InPaint -> PaintClean.
// Owner after wave 0: browser-core.
//
// Deviation (ARCHITECTURE.md §6.9): every document gets a new Window and realm, including the replacement of the
// initial about:blank document (HTML §7.4 reuses that Window); the retired Windows stay alive until the Frame is
// destroyed so that stale references behave as detached windows.
#pragma once

#include <memory>
#include <vector>

#include "base/ref_counted.h"
#include "browser/page.h"
#include "css/conditional/media_query.h"
#include "dom/document.h"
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

class Frame final : public dom::DocumentHost, public html::FrameOwnerHost {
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
  gfx::IntSize frameViewportSize() const;  // CSS px (a child frame: its owner's content box; 300x150 by default)
  bool needsRendering() const;  // dirty style/layout, pending rAF callbacks or running animations
  double timeOriginMs() const { return timeOriginSeconds_ * 1000.0; }  // loop time of the document's time origin
  double timelineTimeMs() const;  // ms since the document's time origin (rAF timestamps, animations)
  void didRunAnimationFrame() { ++animationFrames_; }
  uint64_t animationFrameCount() const { return animationFrames_; }
  bool reveal();                // true the first time (§8.4 step 2)
  bool takeViewportResized();   // true once after the viewport size changed (§8.4 step 4)

  // dom::DocumentHost
  EventLoop& eventLoop() override;
  loader::ResourceFetcher& fetcher() override;
  dom::EventTarget* windowEventTarget() override;
  gfx::IntSize viewportSize() const override { return frameViewportSize(); }
  float deviceScaleFactor() const override;
  bool isTopLevel() const override { return parent_ == nullptr; }
  bool hasFocus() const override;
  void scheduleRenderingUpdate() override;
  void updateStyleAndLayout() override { updateLifecycle(LifecycleTarget::Layout); }
  void navigate(const url::URL&, const String& target, bool replace) override;
  String userAgent() const override;
  void didChangeTitle(const String&) override;
  void didFinishParsing() override;
  void didFireLoadEvent() override;
  void setCursor(const String&) override;
  void requestFocusChange(dom::Element*) override;

  // html::FrameOwnerHost (child navigables, HTML §7.3.1)
  void frameOwnerInserted(html::HTMLFrameOwnerElement& owner) override;
  void frameOwnerRemoved(html::HTMLFrameOwnerElement& owner) override;
  void navigateFrameOwner(html::HTMLFrameOwnerElement& owner, const html::FrameNavigation& navigation) override;
  dom::Document* contentDocument(const html::HTMLFrameOwnerElement& owner) override;
  dom::EventTarget* contentWindow(const html::HTMLFrameOwnerElement& owner) override;
  Frame* childFor(const html::HTMLFrameOwnerElement& owner) const;

 private:
  void teardownDocument();  // the current document's hosts and rendering objects (navigation or detach)
  void runStyle();
  void runLayoutTree();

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
  std::unique_ptr<FrameLoader> loader_;
  std::unique_ptr<EventHandler> eventHandler_;
  std::unique_ptr<Editor> editor_;
  std::unique_ptr<paint::PaintLayerTree> layers_;
  std::unique_ptr<paint::PropertyTrees> trees_;
  RefPtr<const paint::DisplayList> displayList_;
  DocumentLifecycle lifecycle_ = DocumentLifecycle::Inactive;
  bool layoutTreeBuilt_ = false, sheetsNeedUpdate_ = true, inLifecycle_ = false, detached_ = false;
  bool delayingParentLoad_ = false, revealed_ = false, viewportResized_ = false;
  uint64_t animationFrames_ = 0;
  double timeOriginSeconds_ = 0;  // loop time when the document was installed
};

}  // namespace web::browser
