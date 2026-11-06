// LayoutView: the root of the box tree, the initial containing block and the document layout entry point
// (docs/design/layout.md §2). Constructing it installs layout's style hooks (LayoutDetachClient,
// ScrollTimelineSource, ResolvedValueProvider). Created by w0-layout; owned afterwards by layout-tree.
#pragma once

#include <memory>
#include <vector>

#include "dom/document.h"
#include "layout/layout_object.h"

namespace web::style {
class StyleEngine;
}

namespace web::layout {

class LayoutTreeBuilder;
class LayoutTreeDetacher;
class LayoutScrollTimelineSource;

class LayoutView final : public LayoutBox {
 public:
  LayoutView(dom::Document&, style::StyleEngine&);
  explicit LayoutView(dom::Document&);  // without a style engine (tests, inert documents): no hooks installed
  ~LayoutView() override;

  dom::Document& document() const { return document_; }
  style::StyleEngine* styleEngine() const { return engine_; }
  void setViewportSize(gfx::LayoutSize sizeCssPx);  // the ICB
  gfx::LayoutSize viewportSize() const { return viewport_; }
  void layout();                                    // lays out the whole document (dirty parts only)
  const PhysicalBoxFragment* rootFragment() const { return firstFragment(); }  // ICB-sized, contains the root box
  gfx::LayoutRect documentRect() const;             // scrollable overflow of the root (scrollWidth/Height)
  PhysicalRect documentRectPhysical() const;
  ScrollableArea& viewportScroller() { return *scrollableArea(); }
  const std::vector<LayoutBox*>& topLayerBoxes() const { return topLayer_; }  // CSS Position 4 §2, top-layer order
  void setTopLayerBoxes(std::vector<LayoutBox*> boxes) { topLayer_ = std::move(boxes); }
  void removeTopLayerBox(LayoutBox*);
  // Whether anything in the tree shows a counter, a quote or a marker (CounterTree::update is a no-op otherwise).
  bool hasCounterUsers() const { return hasCounterUsers_; }
  void setHasCounterUsers(bool v) { hasCounterUsers_ = v; }
  LayoutTreeBuilder& treeBuilder() { return *treeBuilder_; }

 private:
  void installHooks();
  dom::Document& document_;
  style::StyleEngine* engine_ = nullptr;
  gfx::LayoutSize viewport_;
  bool hasCounterUsers_ = false;
  std::vector<LayoutBox*> topLayer_;
  std::unique_ptr<LayoutTreeBuilder> treeBuilder_;
  std::unique_ptr<LayoutTreeDetacher> detacher_;
  std::unique_ptr<LayoutScrollTimelineSource> timelineSource_;
};

}  // namespace web::layout
