// Sticky constraints (CSS Position 3 §3.4) and the walk over the box tree once the fragment tree is complete. The rectangles
// need all of the containing block chain up to the scroller, so they cannot come out of the layout of the box itself; the
// fragment of a sticky box is replaced by an equal one with its StickyData (the geometry mapper and paint read it from
// LayoutBox::firstFragment()).
#include <memory>

#include "layout/fragment/fragment_data.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/positioned/out_of_flow_layout_part.h"
#include "layout/positioned/position_try.h"
#include "layout/scroll/scrollable_area.h"
#include "style/computed_style.h"

namespace web::layout {

namespace {

// The nearest scroller along the containing block chain, the viewport if there is none.
const LayoutBox* stickyScrollContainer(const LayoutBox& box) {
  for (const LayoutBox* b = box.fragmentContainer(); b; b = b->fragmentContainer()) {
    if (b->isView() || isScrollContainerAfterPropagation(*b)) return b;
    if (!b->fragmentContainer()) return b;
  }
  return nullptr;
}

// Offset of the box relative to the border box of `ancestor`, in the fragments' own terms (no scrolling, no sticking).
std::optional<PhysicalOffset> offsetFrom(const LayoutBox& box, const LayoutBox& ancestor) {
  PhysicalOffset offset;
  const LayoutBox* b = &box;
  for (int depth = 0; depth < 100000 && b != &ancestor; ++depth) {
    if (!b) return std::nullopt;
    offset += b->offsetInContainerFragment(0);
    b = b->fragmentContainer();
  }
  return offset;
}

bool isInternalTableBox(const LayoutBox& b) {
  switch (b.style().display()) {
    case style::EDisplay::TableRow: case style::EDisplay::TableRowGroup: case style::EDisplay::TableHeaderGroup:
    case style::EDisplay::TableFooterGroup: return true;
    default: return false;
  }
}

bool sameConstraints(const StickyConstraints& a, const StickyConstraints& b) {
  return a.scrollContainer == b.scrollContainer && a.constrainingRect == b.constrainingRect && a.stickyBoxRect == b.stickyBoxRect &&
         a.containingBlockRect == b.containingBlockRect && a.left == b.left && a.right == b.right && a.top == b.top && a.bottom == b.bottom;
}

// The same fragment with something else that paint reads from it. Nothing else of a fragment can change once it is made.
RefPtr<const PhysicalBoxFragment> copyOfFragment(const PhysicalBoxFragment& f, std::unique_ptr<FragmentExtensionData> data, bool hidden) {
  PhysicalBoxFragment::Init init;
  init.object = f.layoutObject();
  init.size = f.size();
  init.boxType = f.boxType();
  init.children = f.children();
  init.borders = f.borders();
  init.padding = f.padding();
  init.firstBaseline = f.firstBaseline();
  init.lastBaseline = f.lastBaseline();
  init.scrollableOverflow = f.scrollableOverflow();
  init.inkOverflow = f.inkOverflow();
  init.breakToken = RefPtr<const BlockBreakToken>(f.breakToken());
  init.isFirstForNode = f.isFirstForNode();
  init.isLastForNode = f.isLastForNode();
  init.hasLayer = f.hasLayer();
  init.isFormattingContextRoot = f.isFormattingContextRoot();
  init.isMonolithic = f.isMonolithic();
  init.isFirstLineStyle = f.isFirstLineStyle();
  init.isHiddenForPaint = hidden;
  if (f.anchorQuery()) init.anchorQuery = std::make_unique<AnchorQuery>(*f.anchorQuery());
  init.extensionData = std::move(data);
  return PhysicalBoxFragment::create(std::move(init));
}

void replaceFragment(LayoutBox& box, RefPtr<const PhysicalBoxFragment> fragment) {
  const LayoutResult& previous = *box.layoutResults()[0];
  LayoutResult::Init init;
  init.space = previous.constraintSpace();
  init.fragment = std::move(fragment);
  const RefPtr<const LayoutResult> fresh = LayoutResult::create(std::move(init));
  box.setLayoutResult(LayoutResult::cloneWithFragment(previous, *fresh, previous.outOfFlowDescendants()), 0);
}

void updateStickyConstraints(LayoutBox& box) {
  const PhysicalBoxFragment* fragment = box.firstFragment();
  // A fragment that holds what paint needs cannot give it up, and a box in several fragments has no single rectangle.
  if (!fragment || box.layoutResults().size() != 1 || !box.layoutResults()[0]) return;
  const FragmentExtensionData* existing = fragment->extensionData();
  if (dynamic_cast<const TableFragmentData*>(existing) || dynamic_cast<const ColumnRuleData*>(existing)) return;
  const LayoutBox* scroller = stickyScrollContainer(box);
  if (!scroller || !scroller->scrollableArea()) return;
  const std::optional<PhysicalOffset> inScroller = offsetFrom(box, *scroller);
  if (!inScroller) return;
  const PhysicalBoxFragment* scrollerFragment = scroller->firstFragment();
  const PhysicalBoxStrut scrollerBorders = scrollerFragment && !scroller->isView() ? scrollerFragment->borders() : PhysicalBoxStrut();
  const PhysicalOffset toScrollport{-scrollerBorders.left, -scrollerBorders.top};

  StickyConstraints c;
  c.scrollContainer = scroller;
  // §3.4: the scrollport of the nearest scroller (at scroll offset zero: computeOffset moves it), less its padding (as
  // measured). Percentages of the insets go by what is left of it.
  const PhysicalBoxStrut scrollerPadding = scrollerFragment && !scroller->isView() ? scrollerFragment->padding() : PhysicalBoxStrut();
  const PhysicalSize scrollportSize = scroller->scrollableArea()->visibleSize();
  const PhysicalSize scrollport{(scrollportSize.width - scrollerPadding.horizontalSum()).clampNegativeToZero(),
                                (scrollportSize.height - scrollerPadding.verticalSum()).clampNegativeToZero()};
  c.constrainingRect = {{scrollerPadding.left, scrollerPadding.top}, scrollport};
  c.stickyBoxRect = {*inScroller + toScrollport, fragment->size()};

  // The containing block's content box, without the box's margins (it does not leave with a margin sticking out). Internal
  // table boxes and anonymous blocks are no bounds of it: the table is, as the header cells of a long table need, and the block
  // around the anonymous one (as measured).
  const LayoutBox* container = box.fragmentContainer();
  while (container && (isInternalTableBox(*container) || container->isAnonymousBox())) container = container->fragmentContainer();
  if (!container) return;
  const PhysicalBoxFragment* containerFragment = container->firstFragment();
  const std::optional<PhysicalOffset> containerInScroller = offsetFrom(*container, *scroller);
  if (!containerFragment) return;
  const LayoutUnit marginBase = container->style().isHorizontalWritingMode() ? containerFragment->contentBoxRect().width()
                                                                              : containerFragment->contentBoxRect().height();
  const PhysicalBoxStrut margins = computePhysicalMargins(box.style(), marginBase);
  PhysicalRect limit;
  if (container == scroller) {
    // The content of a scroller runs for its whole scrollable overflow.
    const PhysicalRect overflow = scroller->scrollableArea()->scrollableOverflowRect();
    limit = overflow;
    const PhysicalBoxStrut padding = scroller->isView() ? PhysicalBoxStrut() : containerFragment->padding();
    limit.offset.left += padding.left;
    limit.offset.top += padding.top;
    limit.size.width -= padding.horizontalSum();
    limit.size.height -= padding.verticalSum();
  } else {
    if (!containerInScroller) return;
    limit = containerFragment->contentBoxRect().moved(*containerInScroller + toScrollport);
  }
  limit.offset.left += margins.left;
  limit.offset.top += margins.top;
  limit.size.width -= margins.horizontalSum();
  limit.size.height -= margins.verticalSum();
  c.containingBlockRect = limit;

  const style::ComputedStyle& s = box.style();
  const auto inset = [](const style::Length& l, LayoutUnit base) -> std::optional<LayoutUnit> {
    if (!l.isSpecified()) return std::nullopt;
    return l.resolve(base);
  };
  c.left = inset(s.left(), scrollport.width);
  c.right = inset(s.right(), scrollport.width);
  c.top = inset(s.top(), scrollport.height);
  c.bottom = inset(s.bottom(), scrollport.height);

  if (const auto* sticky = dynamic_cast<const StickyData*>(existing)) {
    if (sameConstraints(sticky->constraints, c)) return;
  }
  auto data = std::make_unique<StickyData>();
  data->constraints = c;
  replaceFragment(box, copyOfFragment(*fragment, std::move(data), fragment->isHiddenForPaint()));
}

template <class Visit>
void forEachBox(LayoutView& view, Visit visit) {
  for (LayoutObject* o = &view; o; o = o->nextInPreOrder()) {
    if (o->isBox()) visit(static_cast<LayoutBox&>(*o));
  }
}

void updateAnchorScroll(LayoutBox& box) {
  const AnchorScrollData* data = box.anchorScrollData();
  if (!data || !data->anchor) return;
  const PhysicalOffset now = accumulatedAnchorScroll(*data, box.isFixedPositioned());
  if (now != data->accumulatedScrollOffset) {
    auto updated = std::make_unique<AnchorScrollData>(*data);
    updated->accumulatedScrollOffset = now;
    box.setAnchorScrollData(std::move(updated));
    data = box.anchorScrollData();
  }
  // CSS Anchor Positioning 1 §6: position-visibility goes with the scroll too.
  const PhysicalBoxFragment* fragment = box.firstFragment();
  if (!fragment || box.layoutResults().size() != 1 || !box.layoutResults()[0] || !data->container) return;
  const bool hidden = data->hiddenByOverflow || (data->watchesAnchorVisibility && isAnchorClippedAway(*data->anchor, *data->container));
  if (hidden == fragment->isHiddenForPaint()) return;
  const FragmentExtensionData* extension = fragment->extensionData();
  std::unique_ptr<FragmentExtensionData> copy;
  if (const auto* sticky = dynamic_cast<const StickyData*>(extension)) {
    auto s = std::make_unique<StickyData>();
    s->constraints = sticky->constraints;
    copy = std::move(s);
  } else if (extension) {
    return;  // Nothing this package can copy: it waits for the next layout.
  }
  replaceFragment(box, copyOfFragment(*fragment, std::move(copy), hidden));
}

}  // namespace

void updatePositionedBoxesAfterLayout(LayoutView& view) {
  forEachBox(view, [](LayoutBox& box) {
    if (box.isStickyPositioned() && !box.isView()) updateStickyConstraints(box);
    updateAnchorScroll(box);
  });
}

void recordLastSuccessfulPositionOptions(LayoutView& view) {
  forEachBox(view, [](LayoutBox& box) {
    const AnchorScrollData* data = box.anchorScrollData();
    if (!data || (data->chosenOption == data->rememberedOption && data->rememberedFallbacks == box.style().positionTryFallbacks())) return;
    auto updated = std::make_unique<AnchorScrollData>(*data);
    updated->rememberedOption = data->chosenOption;
    updated->rememberedFallbacks = box.style().positionTryFallbacks();
    box.setAnchorScrollData(std::move(updated));
  });
}

void updateAnchorScrollOffsets(LayoutView& view) {
  // Anchors may be gone until the next layout, which does all of this anyway.
  if (view.selfOrDescendantNeedsLayout()) return;
  forEachBox(view, [](LayoutBox& box) { updateAnchorScroll(box); });
}

}  // namespace web::layout
