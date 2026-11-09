// LayoutView (docs/design/layout.md §2) and the layout-side implementations of style's hooks: the synchronous
// detach client and the scroll timeline source (style.md §10). Created by w0-layout; owned afterwards by layout-tree.
#include "layout/layout_view.h"

#include <algorithm>

#include "layout/constraint_space.h"
#include "layout/cssom_view.h"
#include "layout/layout_input_node.h"
#include "layout/layout_result.h"
#include "layout/layout_tree_builder.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "layout/scroll/scrollable_area.h"
#include "style/animation/scroll_timeline_source.h"
#include "style/style_engine.h"

namespace web::layout {

// Scroll and view timelines read layout's scroll state through this interface (style never depends on layout).
class LayoutScrollTimelineSource final : public style::ScrollTimelineSource {
 public:
  // Wave-0 stub: no timeline is active; style-animations fills both from ScrollableArea and the mapper.
  std::optional<style::ScrollTimelineData> scrollData(const dom::Element&, style::Axis) override {
    return std::nullopt;
  }
  std::optional<style::ViewTimelineData> viewData(const dom::Element&, const dom::Element&, style::Axis) override {
    return std::nullopt;
  }
};

static std::shared_ptr<const style::ComputedStyle> viewStyle() {
  style::ComputedStyleBuilder b(*style::ComputedStyle::initialStyle());
  b.setDisplay(style::EDisplay::Block);
  return b.build();
}

LayoutView::LayoutView(dom::Document& document)
    : LayoutBox(LayoutObjectKind::View, &document, viewStyle()), document_(document),
      treeBuilder_(std::make_unique<LayoutTreeBuilder>(*this)) {
  installResolvedValueProvider();
}

LayoutView::LayoutView(dom::Document& document, style::StyleEngine& engine) : LayoutView(document) {
  engine_ = &engine;
  installHooks();
}

LayoutView::~LayoutView() {
  if (engine_) {
    if (engine_->scrollTimelineSource() == timelineSource_.get()) engine_->setScrollTimelineSource(nullptr);
    engine_->setLayoutDetachClient(nullptr);
  }
}

void LayoutView::installHooks() {
  detacher_ = std::make_unique<LayoutTreeDetacher>(*treeBuilder_);
  timelineSource_ = std::make_unique<LayoutScrollTimelineSource>();
  engine_->setLayoutDetachClient(detacher_.get());
  engine_->setScrollTimelineSource(timelineSource_.get());
}

void LayoutView::removeTopLayerBox(LayoutBox* box) {
  topLayer_.erase(std::remove(topLayer_.begin(), topLayer_.end(), box), topLayer_.end());
}

void LayoutView::setViewportSize(gfx::LayoutSize size) {
  if (size == viewport_) return;
  viewport_ = size;
  setNeedsLayout();
}

// CSS 2.1 §10.1: the initial containing block has the dimensions of the viewport.
void LayoutView::layout() {
  treeBuilder_->syncIfDomChanged();
  if (!needsLayout() && !childNeedsLayout() && rootFragment()) return;
  ConstraintSpaceBuilder b(WritingMode::HorizontalTb, WritingDirectionMode(), true);
  b.setAvailableSize({viewport_.width, viewport_.height});
  b.setPercentageResolutionSize({viewport_.width, viewport_.height});
  b.setIsFixedInlineSize(true);
  b.setIsFixedBlockSize(true);
  ConstraintSpace space = b.toConstraintSpace();
  BlockNode(this).layout(space);
  // Keep the viewport scroll offset valid for the new document size (CSSOM View §6 "clamped" scroll position).
  viewportScroller().setScrollOffset(viewportScroller().scrollOffset(), ScrollType::Clamping);
  // Sticky constraints and anchor scroll snapshots need the whole fragment tree (CSS Position 3 §3.4, CSS Anchor
  // Positioning 1 §3.5); the snapshot also needs the clamped scroll offset.
  updatePositionedBoxesAfterLayout(*this);
}

// CSSOM View §6.1 scrolling area of the viewport: the ICB united with the root's scrollable overflow, clipped at the
// scroll origin (negative overflow is unreachable).
PhysicalRect LayoutView::documentRectPhysical() const {
  PhysicalRect r{{}, {viewport_.width, viewport_.height}};
  if (const PhysicalBoxFragment* f = rootFragment()) r.uniteEvenIfEmpty(f->scrollableOverflow());
  LayoutUnit right = r.right(), bottom = r.bottom();
  return {{}, {gfx::layoutMax(right, viewport_.width), gfx::layoutMax(bottom, viewport_.height)}};
}

gfx::LayoutRect LayoutView::documentRect() const { return documentRectPhysical().toLayoutRect(); }

}  // namespace web::layout
