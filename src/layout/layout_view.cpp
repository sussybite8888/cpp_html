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
// Owned by style-animations (Scroll-driven Animations 1 §2-§3): the scroll offset and range come from the scroller's
// ScrollableArea (the viewport for the root and the scrolling element), the subject's position from the geometry
// mapper (getBoundingClientRect), in the scroller's axis.
class LayoutScrollTimelineSource final : public style::ScrollTimelineSource {
 public:
  std::optional<style::ScrollTimelineData> scrollData(const dom::Element& scroller, style::Axis axis) override {
    auto& e = const_cast<dom::Element&>(scroller);
    ScrollableArea* area = areaFor(e);
    if (!area) return std::nullopt;
    const bool horizontal = physicalHorizontal(e, axis);
    style::ScrollTimelineData d;
    const gfx::Point offset = area->scrollOffset(), min = area->minimumScrollOffset(), max = area->maximumScrollOffset();
    d.scrollOffset = horizontal ? offset.x - min.x : offset.y - min.y;
    d.scrollRange = horizontal ? max.x - min.x : max.y - min.y;
    d.isActive = true;
    if (const auto& s = e.computedStyle()) d.writingMode = s->writingMode();
    return d;
  }
  std::optional<style::ViewTimelineData> viewData(const dom::Element& subject, const dom::Element& scroller,
                                                  style::Axis axis) override {
    auto& se = const_cast<dom::Element&>(scroller);
    auto& sub = const_cast<dom::Element&>(subject);
    ScrollableArea* area = areaFor(se);
    if (!area || !sub.layoutObject()) return std::nullopt;
    RefPtr<dom::DOMRect> rect = getBoundingClientRect(sub);
    if (!rect) return std::nullopt;
    const bool horizontal = physicalHorizontal(se, axis);
    const bool viewport = isViewportScroller(se);
    double portX = 0, portY = 0;
    if (!viewport) {
      RefPtr<dom::DOMRect> sr = getBoundingClientRect(se);
      if (!sr) return std::nullopt;
      portX = sr->x() + clientLeft(se);
      portY = sr->y() + clientTop(se);
    }
    const gfx::Point offset = area->scrollOffset(), min = area->minimumScrollOffset();
    const double scroll = horizontal ? offset.x - min.x : offset.y - min.y;
    const PhysicalSize visible = area->visibleSize();
    const double size = (horizontal ? visible.width : visible.height).toDouble();
    style::ViewTimelineData d;
    // The subject's border box in the scroller's content coordinates (independent of the scroll offset).
    const double start = horizontal ? rect->x() - portX : rect->y() - portY;
    const double length = horizontal ? rect->width() : rect->height();
    d.subjectStart = start + scroll;
    d.subjectEnd = d.subjectStart + length;
    d.viewportStart = scroll;
    d.viewportEnd = scroll + size;
    // Auto insets (Scroll-driven Animations 1 §3.3 view-timeline-inset: auto) are the scroller's scroll-padding in
    // the axis (the root element's for the viewport; auto padding is 0), start at the top / left edge.
    const dom::Element* padding = viewport ? se.document().documentElement() : &se;
    if (const auto& ps = padding ? padding->computedStyle() : nullptr) {
      auto resolve = [&](const style::Length& l) { return l.isSpecified() ? static_cast<double>(l.resolveFloat(static_cast<float>(size))) : 0.0; };
      d.startInset = resolve(horizontal ? ps->scrollPaddingLeft() : ps->scrollPaddingTop());
      d.endInset = resolve(horizontal ? ps->scrollPaddingRight() : ps->scrollPaddingBottom());
    }
    d.isActive = true;
    return d;
  }

 private:
  static bool isViewportScroller(dom::Element& e) {
    return &e == e.document().documentElement() || &e == scrollingElement(e.document());
  }
  static ScrollableArea* areaFor(dom::Element& e) {
    if (isViewportScroller(e)) {
      if (dom::Element* se = scrollingElement(e.document())) {
        if (ScrollableArea* a = scrollingAreaFor(*se)) return a;
      }
    }
    return e.layoutObject() ? scrollingAreaFor(e) : nullptr;
  }
  // block / inline follow the scroller's writing mode (Scroll-driven Animations 1 §2.1 <axis>).
  static bool physicalHorizontal(dom::Element& e, style::Axis axis) {
    switch (axis) {
      case style::Axis::X: return true;
      case style::Axis::Y: return false;
      default: break;
    }
    bool horizontalWritingMode = true;
    if (const auto& s = e.computedStyle()) horizontalWritingMode = s->isHorizontalWritingMode();
    const bool block = axis == style::Axis::Block;
    return horizontalWritingMode ? !block : block;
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
