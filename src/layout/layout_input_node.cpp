// BlockNode: formatting-context dispatch, result caching and intrinsic-size caching (docs/design/layout.md §7).
// Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/layout_input_node.h"

#include <algorithm>

#include "dom/document.h"
#include "layout/container/container_hook.h"
#include "layout/fragment/box_fragment_builder.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/inline/inline_node.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/layout_view.h"
#include "layout/length_utils.h"
#include "style/types/box.h"

namespace web::layout {

const style::ComputedStyle& LayoutInputNode::style() const { return box_->style(); }

namespace {

// CSS Multicol 1 §2: a multicol container.
bool hasColumns(const style::ComputedStyle& s) { return s.columnCount().has_value() || !s.columnWidth().isAuto(); }

// CSS Overflow 4 §5 legacy line clamping: `display: -webkit-box; -webkit-box-orient: vertical; -webkit-line-clamp: N` is
// a block container that truncates, as in Blink (LayoutObject::CreateObject makes a block flow of it).
bool isWebkitBoxWithVerticalLineClamp(const style::ComputedStyle& s) {
  const style::EDisplay d = s.display();
  return (d == style::EDisplay::WebkitBox || d == style::EDisplay::WebkitInlineBox) && s.lineClamp() > 0 &&
         s.boxOrient() == style::EBoxOrient::Vertical;
}

// CSS Writing Modes 4 §8: the principal writing mode (of <body>, else of the root) is the viewport's. The view's own
// style does not say, so its space is made from the one LayoutView gives, which is horizontal.
ConstraintSpace spaceForView(const LayoutBox& view, const ConstraintSpace& given) {
  const dom::Document& document = static_cast<const LayoutView&>(view).document();
  const LayoutObject* principal = nullptr;
  if (const dom::Element* body = const_cast<dom::Document&>(document).body()) principal = body->layoutObject();
  if (!principal) {
    if (const dom::Element* root = document.documentElement()) principal = root->layoutObject();
  }
  if (!principal) return given;
  const WritingDirectionMode wd(principal->style().writingDirection());
  if (wd == given.writingDirection()) return given;
  ConstraintSpaceBuilder b(wd.mode, wd, true);
  const LogicalSize available = toLogicalSize({given.availableSize().inlineSize, given.availableSize().blockSize}, wd.mode);
  b.setAvailableSize(available);
  b.setPercentageResolutionSize(available);
  b.setIsFixedInlineSize(true);
  b.setIsFixedBlockSize(true);
  return b.toConstraintSpace();
}

ConstraintSpace ownSpaceFrom(const LayoutBox& box, const ConstraintSpace& given) {
  const WritingDirectionMode own(box.style().writingDirection());
  ConstraintSpaceBuilder b(given, own, establishesNewFormattingContextAfterPropagation(box));
  // In the giver's writing mode, as setAvailableSize takes them.
  b.setAvailableSize(given.availableSize());
  b.setPercentageResolutionSize(given.percentageResolutionSize());
  b.setReplacedPercentageResolutionBlockSize(given.replacedPercentageResolutionBlockSize());
  b.setInlineAutoBehavior(AutoSizeBehavior::FitContent);
  return b.toConstraintSpace();
}

RefPtr<const LayoutResult> runAlgorithm(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  const LayoutBox* box = node.box();
  if (isWebkitBoxWithVerticalLineClamp(box->style())) return layoutBlockFlow(node, space, token);
  switch (box->formattingContextKind()) {
    case FormattingContextKind::Flex: return layoutFlex(node, space, token);
    case FormattingContextKind::Grid: return layoutGrid(node, space, token);
    case FormattingContextKind::Table: return layoutTable(node, space, token);
    case FormattingContextKind::TableRowGroup: return layoutTableRowGroup(node, space, token);
    case FormattingContextKind::TableRow: return layoutTableRow(node, space, token);
    case FormattingContextKind::TableCell: return layoutTableCell(node, space, token);
    case FormattingContextKind::Replaced: return layoutReplaced(node, space, token);
    case FormattingContextKind::Fieldset: return layoutFieldset(node, space, token);
    case FormattingContextKind::Frameset: return layoutFrameset(node, space, token);
    case FormattingContextKind::MathML: return layoutMathML(node, space, token);
    case FormattingContextKind::Ruby: return layoutRuby(node, space, token);
    case FormattingContextKind::Foreign: return layoutForeign(node, space, token);
    default: break;
  }
  return hasColumns(box->style()) ? layoutMulticol(node, space, token) : layoutBlockFlow(node, space, token);
}

// layout.md §7: a clean box whose result does not depend on what changed in its space keeps that result.
// - A new formatting context does not care where it is.
// - In a shared BFC the box and all it placed move with it, as long as no float is around to make that matter and no
//   clearance or margin collapsing would come out differently (CSS 2.1 §8.3.1, §9.5.2).
// - A block size around the box matters only to percentages and `stretch`, which the result knows about.
RefPtr<const LayoutResult> reusedResult(const LayoutBox& box, const ConstraintSpace& space) {
  if (space.cacheSlot() != CacheSlot::Layout || box.layoutResults().size() != 1 || !box.layoutResults()[0]) return nullptr;
  const LayoutResult& previous = *box.layoutResults()[0];
  if (previous.status() != LayoutResult::Status::Success) return nullptr;
  const ConstraintSpace& old = previous.constraintSpace();
  bool same = old.equalsIgnoringBfcPosition(space, false);
  if (!same) {
    if (space.isOrthogonalWritingModeRoot() || previous.hasDescendantThatDependsOnPercentageBlockSize() ||
        space.isFixedBlockSize() || space.isBlockAutoBehaviorStretch() ||
        !old.equalsIgnoringBfcPosition(space, true)) {
      return nullptr;
    }
  }
  if (!space.isNewFormattingContext()) {
    if (old.hasFloats() || space.hasFloats() || previous.isPushedByFloats() || previous.hasClearanceOrFloatDependency() ||
        previous.isSelfCollapsing() || previous.adjoiningObjectTypes()) {
      return nullptr;
    }
    if (!(old.marginStrut() == space.marginStrut()) || old.bfcOffset().lineOffset != space.bfcOffset().lineOffset ||
        old.clearanceOffset() != space.clearanceOffset() || old.forcedBfcBlockOffset() != space.forcedBfcBlockOffset()) {
      return nullptr;
    }
  }
  return LayoutResult::cloneWithSpace(previous, space);
}

// CSS Position 3 §4: whether all that is out of date in the box is out of flow, so that nothing in flow can change. A box
// that was not out of flow in its last layout, or has not had one, is a change to the flow whatever it is now.
bool onlyOutOfFlowIsDirty(const LayoutBox& box, bool& foundOutOfFlow) {
  if (box.formattingContextKind() != FormattingContextKind::Block || isScrollContainerAfterPropagation(box) || box.isView())
    return false;
  for (const LayoutObject* c = box.firstChild(); c; c = c->nextSibling()) {
    if (!c->selfOrDescendantNeedsLayout()) continue;
    if (!c->isBox()) return false;
    const auto& child = static_cast<const LayoutBox&>(*c);
    const PhysicalBoxFragment* last = child.firstFragment();
    if (child.isOutOfFlowPositioned() && !child.isListMarker()) {
      const RefPtr<const LayoutResult>& own = box.layoutResults()[0];
      // With another containing block than at the last layout it goes to another fragment, and what it passes on itself to
      // one further up may have changed: only a full pass sees to all of that.
      if (!last || last->boxType() != PhysicalBoxFragment::BoxType::OutOfFlowPositioned || !own->outOfFlowChildPosition(child) ||
          child.containingBlock() != child.fragmentContainer() || !child.layoutResults()[0]->outOfFlowDescendants().empty()) {
        return false;
      }
      foundOutOfFlow = true;
      continue;
    }
    // An atomic inline is in a line box: simplified layout does not go through those.
    if (child.isInlineLevel() || child.needsLayout() || child.layoutResults().size() != 1 || !last || last->extensionData() ||
        !onlyOutOfFlowIsDirty(child, foundOutOfFlow)) {
      return false;
    }
  }
  return true;
}

}  // namespace

RefPtr<const LayoutResult> BlockNode::layout(const ConstraintSpace& given, const BlockBreakToken* token) const {
  LayoutBox* box = box_;
  ConstraintSpace derived;
  if (box->isView()) derived = spaceForView(*box, given);
  const ConstraintSpace& space = box->isView() ? derived : given;
  if (const LayoutResult* cached = box->cachedLayoutResult(space, token)) return RefPtr<const LayoutResult>(cached);
  if (!token && !box->selfOrDescendantNeedsLayout()) {
    if (RefPtr<const LayoutResult> reused = reusedResult(*box, space)) {
      box->setLayoutResult(reused, 0);
      return reused;
    }
  }
  if (!token && !box->needsLayout() && box->childNeedsLayout() && space.cacheSlot() == CacheSlot::Layout &&
      box->layoutResults().size() == 1 && box->layoutResults()[0] &&
      box->layoutResults()[0]->status() == LayoutResult::Status::Success &&
      box->layoutResults()[0]->constraintSpace() == space && !box->layoutResults()[0]->fragment().extensionData()) {
    bool foundOutOfFlow = false;
    if (onlyOutOfFlowIsDirty(*box, foundOutOfFlow) && foundOutOfFlow) return simplifiedLayout(*box->layoutResults()[0], space);
  }
  // Container queries: the hook may restyle and rebuild the subtree before any child is laid out (layout.md §7). The
  // algorithms enumerate children after this, so what it replaced is not seen.
  if (isSizeContainer(box->style())) ContainerLayoutHook::run(*this, space);

  const bool wasDirty = box->selfOrDescendantNeedsLayout();
  RefPtr<const LayoutResult> result = runAlgorithm(*this, space, token);
  if (result->status() != LayoutResult::Status::Success) {
    if (result->status() == LayoutResult::Status::BfcBlockOffsetResolved && !space.allowsBfcAbort()) {
      // The caller is not a block flow: it does not know, so the BFC block offset the box found goes in now.
      for (int pass = 0; result->status() == LayoutResult::Status::BfcBlockOffsetResolved; ++pass) {
        ConstraintSpace forced = space.withForcedBfcBlockOffset(result->bfcBlockOffset().value_or(LayoutUnit()));
        if (pass >= 2) forced = forced.withBfcAbortForbidden();
        result = runAlgorithm(*this, forced, token);
      }
    }
    if (result->status() != LayoutResult::Status::Success) {
      // The pass took the dirty bits off the children it got to and left them with results of its own, while this box still
      // has the result from before: the next pass has to know, or it would find nothing to do. That goes for a box that was
      // clean as well, which an ancestor's new size or position made run again.
      if (!box->needsLayout()) box->setNeedsLayout();
      return result;
    }
  }
  if (space.cacheSlot() == CacheSlot::Measure) {
    // A box measured while dirty: what it had from the last real layout is out of date, and the flags are gone now.
    if (wasDirty) box->clearLayoutResults();
    box->setCachedMeasureResult(result);
  } else {
    const size_t index = token ? token->sequenceNumber() : 0;
    box->setLayoutResult(result, index);
  }
  box->clearNeedsLayout();
  return result;
}

MinMaxSizesResult BlockNode::computeMinMaxSizes(WritingMode containerWritingMode, MinMaxSizesType type,
                                                const ConstraintSpace& given) const {
  LayoutBox* box = box_;
  const WritingDirectionMode own(box->style().writingDirection());
  if (gfx::isHorizontal(containerWritingMode) != own.isHorizontal()) {
    // CSS Writing Modes 4 §7.3: the container's inline axis is this box's block axis, whose size takes layout.
    ConstraintSpaceBuilder b(containerWritingMode, own, true);
    b.setAvailableSize({kIndefiniteSize, kIndefiniteSize});
    b.setPercentageResolutionSize({kIndefiniteSize, kIndefiniteSize});
    if (LayoutBox* parent = box->parentBox()) b.setOrthogonalFallbackInlineSize(orthogonalFallbackInlineSize(parent->style(), *box));
    else b.setOrthogonalFallbackInlineSize(LayoutUnit());
    b.setCacheSlot(CacheSlot::Measure);
    const RefPtr<const LayoutResult> result = layout(b.toConstraintSpace());
    const LayoutUnit size = toLogicalSize(result->fragment().size(), containerWritingMode).inlineSize;
    return {{size, size}, false};
  }
  const ConstraintSpace space = given.writingDirection() == own ? given : ownSpaceFrom(*box, given);
  return computeMinAndMaxContentContribution(containerWritingMode, *this, space, type);
}

MinMaxSizesResult BlockNode::computeIntrinsicSizes(MinMaxSizesType type, const ConstraintSpace& given) const {
  LayoutBox* box = box_;
  const WritingDirectionMode own(box->style().writingDirection());
  const ConstraintSpace space = given.writingDirection() == own ? given : ownSpaceFrom(*box, given);
  const BoxStrut bp = computeBorders(space, *this) + computePadding(space, box->style());
  // The cache has the contents only: percentages of padding come out differently depending on who asks.
  const std::optional<MinMaxSizesResult>& cached = box->cachedMinMaxSizes(type);
  if (cached && !cached->dependsOnBlockConstraints) {
    MinMaxSizesResult result = *cached;
    result.sizes += bp.inlineSum();
    return result;
  }
  MinMaxSizesResult result;
  if (shouldApplyInlineSizeContainment(*box)) {
    // CSS Containment 2 §3.1: as if empty, CSS Sizing 4 §5.2: with contain-intrinsic-size in place of the content.
    const LayoutUnit overriding = overrideIntrinsicContentInlineSize(*box);
    result.sizes = {bp.inlineSum(), bp.inlineSum()};
    if (overriding != kIndefiniteSize) result.sizes += overriding;
  } else if (const std::optional<LayoutUnit> fromRatio = inlineSizeFromAspectRatio(*this, space, bp)) {
    // CSS Sizing 4 §4.1: a preferred aspect ratio with a definite block size says what the inline size is, intrinsically.
    result.sizes = {*fromRatio, *fromRatio};
    result.dependsOnBlockConstraints = true;
  } else if (isWebkitBoxWithVerticalLineClamp(box->style())) {
    result = computeMinMaxSizesBlockFlow(*this, space, type);
  } else {
    switch (box->formattingContextKind()) {
      case FormattingContextKind::Flex: result = computeMinMaxSizesFlex(*this, space, type); break;
      case FormattingContextKind::Grid: result = computeMinMaxSizesGrid(*this, space, type); break;
      case FormattingContextKind::Table: result = computeMinMaxSizesTable(*this, space, type); break;
      case FormattingContextKind::TableCell: result = computeMinMaxSizesTableCell(*this, space, type); break;
      case FormattingContextKind::Replaced: result = computeMinMaxSizesReplaced(*this, space, type); break;
      case FormattingContextKind::Fieldset: result = computeMinMaxSizesFieldset(*this, space, type); break;
      case FormattingContextKind::Frameset: result = computeMinMaxSizesFrameset(*this, space, type); break;
      case FormattingContextKind::MathML: result = computeMinMaxSizesMathML(*this, space, type); break;
      case FormattingContextKind::Ruby: result = computeMinMaxSizesRuby(*this, space, type); break;
      case FormattingContextKind::Foreign: result = computeMinMaxSizesForeign(*this, space, type); break;
      default:
        result = hasColumns(box->style()) ? computeMinMaxSizesMulticol(*this, space, type)
                                          : computeMinMaxSizesBlockFlow(*this, space, type);
        break;
    }
  }
  MinMaxSizesResult contents = result;
  contents.sizes += -bp.inlineSum();
  box->setCachedMinMaxSizes(type, contents);
  box->clearIntrinsicSizesDirty();
  return result;
}

// layout.md §7, Blink's SimplifiedLayoutAlgorithm: the in-flow fragments stay. A child with something dirty below it gets
// a new fragment the same way, and what is dirty goes back in as a candidate at the static position its parent knew,
// up to its containing block. The rest of the result is the old one, also the candidates that have nothing new: when this
// box moves later, on a result that is still good, they have to move with it.
RefPtr<const LayoutResult> BlockNode::simplifiedLayout(const LayoutResult& previous, const ConstraintSpace& space) const {
  LayoutBox* box = box_;
  const PhysicalBoxFragment& old = previous.fragment();
  const WritingDirectionMode wd = space.writingDirection();
  BoxFragmentBuilder builder(*this, space, wd);
  const LogicalSize size = toLogicalSize(old.size(), wd.mode);
  builder.setInlineSize(size.inlineSize);
  builder.setFragmentBlockSize(size.blockSize);
  builder.setIntrinsicBlockSize(previous.intrinsicBlockSize());
  builder.setBorders(old.borders().toLogical(wd));
  builder.setPadding(old.padding().toLogical(wd));
  builder.setBaselines(old.firstBaseline(), old.lastBaseline());
  builder.setExclusionSpace(previous.exclusionSpace());
  builder.setIsMonolithic(old.isMonolithic());
  builder.setIsHiddenForPaint(old.isHiddenForPaint());
  builder.setBoxType(old.boxType());
  const WritingModeConverter converter(wd, old.size());
  const auto logical = [&](const PhysicalFragmentLink& link) { return converter.toLogical(link.offset, link.fragment->size()); };
  const auto boxOf = [](const PhysicalFragmentLink& link) -> LayoutBox* {
    const LayoutObject* object = link.fragment->isBox() ? link.fragment->layoutObject() : nullptr;
    return object && object->isBox() ? const_cast<LayoutBox*>(static_cast<const LayoutBox*>(object)) : nullptr;
  };
  const auto isOutOfFlow = [](const LayoutBox* b) { return b && b->isOutOfFlowPositioned() && !b->isListMarker(); };
  for (const PhysicalFragmentLink& link : old.children()) {
    LayoutBox* child = boxOf(link);
    if (isOutOfFlow(child)) continue;  // below, when it has not come back as a candidate
    if (!child || !child->selfOrDescendantNeedsLayout()) {
      builder.addChild(link.fragment, logical(link));
      continue;
    }
    const LayoutResult& last = *child->layoutResults()[0];
    RefPtr<const LayoutResult> fresh = BlockNode(child).simplifiedLayout(last, last.constraintSpace());
    builder.addResult(*fresh, logical(link));
  }
  for (LayoutObject* c = box->firstChild(); c; c = c->nextSibling()) {
    if (!c->isBox() || !isOutOfFlow(static_cast<LayoutBox*>(c)) || !c->selfOrDescendantNeedsLayout()) continue;
    auto* child = static_cast<LayoutBox*>(c);
    const StaticPosition* position = previous.outOfFlowChildPosition(*child);
    builder.addOutOfFlowChildCandidate(BlockNode(child), position->offset, position->edges);
  }
  std::vector<const LayoutBox*> candidates;
  for (const OutOfFlowCandidate& c : builder.outOfFlowCandidates()) candidates.push_back(c.node.box());
  std::sort(candidates.begin(), candidates.end());
  const auto isCandidate = [&](const LayoutBox* b) { return std::binary_search(candidates.begin(), candidates.end(), b); };
  for (const PhysicalFragmentLink& link : old.children()) {
    if (const LayoutBox* child = boxOf(link); isOutOfFlow(child) && !isCandidate(child)) builder.addChild(link.fragment, logical(link));
  }
  const RefPtr<const LayoutResult> fresh = builder.toBoxFragment();
  std::vector<OutOfFlowCandidate> passedOn = fresh->outOfFlowDescendants();
  for (const OutOfFlowCandidate& c : passedOn) candidates.push_back(c.node.box());
  std::sort(candidates.begin(), candidates.end());
  for (const OutOfFlowCandidate& c : previous.outOfFlowDescendants())
    if (!isCandidate(c.node.box())) passedOn.push_back(c);
  RefPtr<const LayoutResult> result = LayoutResult::cloneWithFragment(previous, *fresh, std::move(passedOn));
  box->setLayoutResult(result, 0);
  box->clearNeedsLayout();
  return result;
}

bool BlockNode::isFloating() const { return box_->isFloating(); }
bool BlockNode::isOutOfFlowPositioned() const { return box_->isOutOfFlowPositioned(); }
bool BlockNode::isReplaced() const { return box_->isReplaced(); }

bool BlockNode::hasAspectRatio() const {
  const style::AspectRatio ratio = style::aspectRatioOf(box_->style());
  if (ratio.hasRatio) return true;
  if (!isReplaced()) return false;
  const gfx::IntrinsicSize natural = static_cast<const LayoutReplaced*>(box_)->intrinsicSize();
  return natural.aspectRatio.has_value() || (natural.width && natural.height);
}

LayoutInputNode BlockNode::firstChild() const {
  if (box_->hasInlineChildren()) return InlineNode(box_);
  for (LayoutObject* c = box_->firstChild(); c; c = c->nextSibling())
    if (c->isBox()) return BlockNode(static_cast<LayoutBox*>(c));
  return LayoutInputNode();
}

LayoutInputNode BlockNode::nextSibling() const {
  for (LayoutObject* c = box_->nextSibling(); c; c = c->nextSibling())
    if (c->isBox()) return BlockNode(static_cast<LayoutBox*>(c));
  return LayoutInputNode();
}

}  // namespace web::layout
