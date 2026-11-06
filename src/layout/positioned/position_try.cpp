// See position_try.h. CSS Anchor Positioning 1 §5.
#include "layout/positioned/position_try.h"

#include "css/om/css_rule.h"
#include "dom/element.h"
#include "layout/layout_object.h"
#include "layout/fragment/physical_fragment.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "layout/scroll/scrollable_area.h"
#include "style/style_engine.h"

namespace web::layout {

namespace {

TryTransform swapped(PhysicalSide a, PhysicalSide b) {
  TryTransform t;
  t.to[static_cast<int>(a)] = b;
  t.to[static_cast<int>(b)] = a;
  return t;
}

// §5.1 in terms of the sides: flip-block and flip-inline mirror along an axis of the writing mode, flip-start swaps block-start
// with inline-start and block-end with inline-end.
TryTransform transformOf(css::Keyword tactic, WritingDirectionMode wd) {
  const PhysicalSide blockStart = wd.isHorizontal() ? PhysicalSide::Top : wd.isFlippedBlocks() ? PhysicalSide::Right : PhysicalSide::Left;
  const PhysicalSide inlineStart = wd.isHorizontal() ? (wd.isLtr() ? PhysicalSide::Left : PhysicalSide::Right)
                                                     : (wd.isInlineReversedPhysically() ? PhysicalSide::Bottom : PhysicalSide::Top);
  switch (tactic) {
    case css::Keyword::FlipBlock: return swapped(blockStart, oppositeSide(blockStart));
    case css::Keyword::FlipInline: return swapped(inlineStart, oppositeSide(inlineStart));
    case css::Keyword::FlipStart: {
      TryTransform t;
      t.to[static_cast<int>(blockStart)] = inlineStart;
      t.to[static_cast<int>(inlineStart)] = blockStart;
      t.to[static_cast<int>(oppositeSide(blockStart))] = oppositeSide(inlineStart);
      t.to[static_cast<int>(oppositeSide(inlineStart))] = oppositeSide(blockStart);
      return t;
    }
    default: return {};
  }
}

bool isAnchorLength(const style::Length& l) {
  return l.isCalculated() && l.calculation().hasExpression() && l.calculation().hasAnchor();
}

}  // namespace

bool hasAnchorFunctions(const style::ComputedStyle& s) {
  return isAnchorLength(s.left()) || isAnchorLength(s.right()) || isAnchorLength(s.top()) || isAnchorLength(s.bottom()) ||
         isAnchorLength(s.width()) || isAnchorLength(s.height()) || isAnchorLength(s.minWidth()) ||
         isAnchorLength(s.minHeight()) || isAnchorLength(s.maxWidth()) || isAnchorLength(s.maxHeight()) ||
         isAnchorLength(s.marginLeft()) || isAnchorLength(s.marginRight()) || isAnchorLength(s.marginTop()) ||
         isAnchorLength(s.marginBottom());
}

std::vector<TryOption> positionTryOptions(const LayoutBox& box, const std::shared_ptr<const style::ComputedStyle>& base,
                                          WritingDirectionMode containing, bool baseOnly) {
  std::vector<TryOption> options(1);
  if (baseOnly) return options;
  // A hostile list stays bounded: every option is a layout of the box.
  constexpr size_t kMaxOptions = 64;
  style::StyleEngine* engine = box.view().styleEngine();
  dom::Node* node = box.node();
  const bool isElement = node && node->isElementNode() && !box.isPseudoElement();
  const WritingDirectionMode wd(base->writingDirection());
  for (const style::PositionTryFallback& f : base->positionTryFallbacks()) {
    if (options.size() >= kMaxOptions) break;
    TryOption option;
    option.area = f.area;
    if (!f.ruleName.isNull() && !f.ruleName.isEmpty()) {
      // §5.1: a name without a rule is no option at all. @position-try needs an element to cascade for.
      if (!engine || !isElement) continue;
      option.rule = engine->positionTryRule(f.ruleName, static_cast<dom::Element*>(node)->treeScope());
      if (!option.rule) continue;
    }
    for (css::Keyword tactic : f.tactics) {
      // As measured: flip-x and flip-y are the logical flips they are for the containing block, whatever they do to the box.
      if (tactic == css::Keyword::FlipX) tactic = containing.isHorizontal() ? css::Keyword::FlipInline : css::Keyword::FlipBlock;
      else if (tactic == css::Keyword::FlipY) tactic = containing.isHorizontal() ? css::Keyword::FlipBlock : css::Keyword::FlipInline;
      option.transform = option.transform.then(transformOf(tactic, wd));
      option.anchorTransform = option.anchorTransform.then(transformOf(tactic, containing));
    }
    options.push_back(option);
  }
  return options;
}

std::shared_ptr<const style::ComputedStyle> positionTryStyle(const LayoutBox& box, const std::shared_ptr<const style::ComputedStyle>& base,
                                                             const TryOption& option) {
  std::shared_ptr<const style::ComputedStyle> s = base;
  if (option.rule) {
    style::StyleEngine* engine = box.view().styleEngine();
    if (!engine || !box.node() || !box.node()->isElementNode()) return nullptr;
    s = engine->styleForPositionTry(*static_cast<dom::Element*>(box.node()), option.rule, style::TryTactics{});
    if (!s) return nullptr;
  }
  if (option.transform.isIdentity()) return s;
  const TryTransform& t = option.transform;
  style::ComputedStyleBuilder b(*s);
  // New value on each side from the side it maps from.
  const auto inset = [&](PhysicalSide side) -> const style::Length& {
    switch (t.inverse(side)) {
      case PhysicalSide::Left: return s->left();
      case PhysicalSide::Right: return s->right();
      case PhysicalSide::Top: return s->top();
      case PhysicalSide::Bottom: return s->bottom();
    }
    return s->left();
  };
  const auto margin = [&](PhysicalSide side) -> const style::Length& {
    switch (t.inverse(side)) {
      case PhysicalSide::Left: return s->marginLeft();
      case PhysicalSide::Right: return s->marginRight();
      case PhysicalSide::Top: return s->marginTop();
      case PhysicalSide::Bottom: return s->marginBottom();
    }
    return s->marginLeft();
  };
  b.setLeft(inset(PhysicalSide::Left));
  b.setRight(inset(PhysicalSide::Right));
  b.setTop(inset(PhysicalSide::Top));
  b.setBottom(inset(PhysicalSide::Bottom));
  b.setMarginLeft(margin(PhysicalSide::Left));
  b.setMarginRight(margin(PhysicalSide::Right));
  b.setMarginTop(margin(PhysicalSide::Top));
  b.setMarginBottom(margin(PhysicalSide::Bottom));
  if (t.swapsAxes()) {
    b.setWidth(s->height());
    b.setHeight(s->width());
    b.setMinWidth(s->minHeight());
    b.setMinHeight(s->minWidth());
    b.setMaxWidth(s->maxHeight());
    b.setMaxHeight(s->maxWidth());
  }
  return b.build();
}

bool isAnchorClippedAway(const LayoutBox& anchor, const LayoutBox& container) {
  PhysicalRect rect{{}, anchor.size()};
  const LayoutBox* b = &anchor;
  for (int depth = 0; depth < 100000 && b && b != &container; ++depth) {
    rect = rect.moved(b->offsetInContainerFragment(0));
    const LayoutBox* next = b->fragmentContainer();
    if (!next || next == &container) break;
    if (next->scrollableArea() && isScrollContainerAfterPropagation(*next)) {
      const gfx::Point scroll = next->scrollableArea()->scrollOffset();
      rect = rect.moved({LayoutUnit(-scroll.x), LayoutUnit(-scroll.y)});
      if (const PhysicalBoxFragment* f = next->firstFragment()) {
        const PhysicalRect padding = f->paddingBoxRect();
        if (rect.right() <= padding.x() || rect.x() >= padding.right() || rect.bottom() <= padding.y() || rect.y() >= padding.bottom())
          return true;
      }
    }
    b = next;
  }
  return false;
}

PhysicalOffset accumulatedAnchorScroll(const AnchorScrollData& data, bool fixedInViewport) {
  PhysicalOffset total;
  if (!data.anchor) return total;
  const LayoutBox* b = data.anchor;
  for (int depth = 0; depth < 100000 && b; ++depth) {
    const LayoutBox* next = b->isView() ? nullptr : b->fragmentContainer();
    if (!next) break;
    const bool last = next == data.container;
    if (last && !(next->isView() && fixedInViewport)) break;
    if (next->scrollableArea() && (next->isView() ? fixedInViewport : isScrollContainerAfterPropagation(*next))) {
      const gfx::Point scroll = next->scrollableArea()->scrollOffset();
      total.left += LayoutUnit(scroll.x);
      total.top += LayoutUnit(scroll.y);
    }
    if (last) break;
    b = next;
  }
  if (!data.needsScrollAdjustmentX) total.left = LayoutUnit();
  if (!data.needsScrollAdjustmentY) total.top = LayoutUnit();
  return total;
}

}  // namespace web::layout
