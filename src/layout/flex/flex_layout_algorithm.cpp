// Flexbox (CSS Flexbox 1 §9, CSS Box Alignment 3) and the legacy -webkit-box, after Blink's FlexLayoutAlgorithm. Items are
// sized in the order §9.2 to §9.7 give, each with at most one layout that decides its cross size and one final layout.
//
// A nested stretched flex item would double the work per level if every pass ran both. So passes that only measure go
// to the Measure slot and through a small memo per container (FlexMeasureMemo), and a single-line container with a
// definite cross size knows the stretched size up front and skips the measure.
//
// Deliberate deviations from the plain spec, all measured in Chrome 156 (tests/probes/layout-flex):
//   * Intrinsic main sizes (§9.9.1) are the sum of the items' contributions, not the flex-fraction algorithm. With a flex basis
//     that is a length, an item that cannot grow contributes at most its hypothetical main size and one that cannot shrink at
//     least that; flex factors scale nothing. A wrapping container's min-content size ignores the factors altogether.
//   * Baseline alignment in a column uses the rules of CSS Align 3 §9 with a synthesized baseline of the item's border box.
//   * `visibility: collapse` on an item acts as `hidden`: it keeps its place and its size (§4.4 is not implemented).
//   * -webkit-box: never wraps, min-width: auto is 0, an auto main size fits the available size rather than max-content,
//     `flex-basis` still applies, and `-webkit-box-flex` is both the grow and the shrink factor.
// Owned by layout-flex.
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "layout/fragment/box_fragment_builder.h"
#include "layout/fragmentation/fragmentation_utils.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/inline/lines/line_metrics.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"
#include "style/types/box.h"
#include "style/types/flex.h"

namespace web::layout {

namespace {

using style::ComputedStyle;
using style::ContentDistribution;
using style::ContentPosition;
using style::ItemPosition;
using style::Length;
using style::OverflowAlignment;

bool isWebkitBox(const ComputedStyle& s) {
  return s.display() == style::EDisplay::WebkitBox || s.display() == style::EDisplay::WebkitInlineBox;
}

bool isColumnFlow(const ComputedStyle& s) {
  if (isWebkitBox(s)) return s.boxOrient() == style::EBoxOrient::Vertical;
  return s.flexDirection() == style::EFlexDirection::Column || s.flexDirection() == style::EFlexDirection::ColumnReverse;
}

bool isReverseFlow(const ComputedStyle& s) {
  if (isWebkitBox(s)) return s.boxDirection() == style::EBoxDirection::Reverse;
  return s.flexDirection() == style::EFlexDirection::RowReverse || s.flexDirection() == style::EFlexDirection::ColumnReverse;
}

// `calc-size()` has no expression in style::Length; like length_utils, its basis counts as auto.
bool isAutoLike(const Length& l) { return l.isAuto() || l.type() == Length::Type::CalcSize; }

bool hasPercentOrStretch(const Length& l) { return l.hasPercent() || l.type() == Length::Type::Stretch; }

bool isBlockAxisKeyword(const Length& l) {
  switch (l.type()) {
    case Length::Type::MinContent: case Length::Type::MaxContent: case Length::Type::MinIntrinsic: case Length::Type::FitContent:
      return true;
    default:
      return false;
  }
}

LayoutUnit clampTo(const MinMaxSizes& limits, LayoutUnit v) { return gfx::layoutMax(limits.minSize, gfx::layoutMin(v, limits.maxSize)); }

enum class Side : uint8_t { Top, Right, Bottom, Left };

Side blockStartSide(WritingMode mode) {
  switch (mode) {
    case WritingMode::HorizontalTb: return Side::Top;
    case WritingMode::VerticalRl: case WritingMode::SidewaysRl: return Side::Right;
    case WritingMode::VerticalLr: case WritingMode::SidewaysLr: return Side::Left;
  }
  return Side::Top;
}

Side inlineStartSide(WritingDirectionMode wd) {
  if (wd.isHorizontal()) return wd.isLtr() ? Side::Left : Side::Right;
  return wd.isInlineReversedPhysically() ? Side::Bottom : Side::Top;
}

// --- CSS Box Alignment 3 as it applies to flex containers ----------------------------------------------------------------

struct ContentAlign {
  ContentPosition position = ContentPosition::FlexStart;
  ContentDistribution distribution = ContentDistribution::Default;
  bool safe = false;
};

// CSS Align 3 §5.1, §8: `justify-content`. `stretch` behaves as flex-start in the main axis. left and right are physical
// where the main axis is horizontal in a column; a row goes by the direction whatever its writing mode (as measured).
ContentAlign resolvedJustifyContent(const ComputedStyle& s, WritingDirectionMode wd, bool column) {
  ContentAlign result;
  if (isWebkitBox(s)) {
    switch (s.boxPack()) {
      case style::EBoxPack::Center: result.position = ContentPosition::Center; break;
      case style::EBoxPack::End: result.position = ContentPosition::FlexEnd; break;
      case style::EBoxPack::Justify: result.distribution = ContentDistribution::SpaceBetween; break;
      default: break;
    }
    return result;
  }
  const style::ContentAlignment& a = s.justifyContent();
  result.safe = a.overflow == OverflowAlignment::Safe;
  result.position = a.position;
  result.distribution = a.distribution == ContentDistribution::Stretch ? ContentDistribution::Default : a.distribution;
  switch (a.position) {
    case ContentPosition::Normal: case ContentPosition::Baseline: case ContentPosition::LastBaseline:
      result.position = ContentPosition::FlexStart;
      break;
    case ContentPosition::Left: case ContentPosition::Right: {
      const bool left = a.position == ContentPosition::Left;
      if (!column) {
        result.position = left == wd.isLtr() ? ContentPosition::Start : ContentPosition::End;
      } else if (wd.isHorizontal()) {
        result.position = ContentPosition::Start;
      } else {
        const bool startIsLeft = blockStartSide(wd.mode) == Side::Left;
        result.position = left == startIsLeft ? ContentPosition::Start : ContentPosition::End;
      }
      break;
    }
    default:
      break;
  }
  return result;
}

// CSS Align 3 §5.1, §8: `align-content`, whose normal behaves as stretch.
ContentAlign resolvedAlignContent(const ComputedStyle& s) {
  ContentAlign result;
  const style::ContentAlignment& a = s.alignContent();
  result.safe = a.overflow == OverflowAlignment::Safe;
  result.position = a.position;
  result.distribution = a.distribution;
  if (a.isNormal()) {
    result.position = ContentPosition::FlexStart;
    result.distribution = ContentDistribution::Stretch;
  } else if (a.position == ContentPosition::Normal) {
    result.position = ContentPosition::FlexStart;
  } else if (a.position == ContentPosition::Baseline || a.position == ContentPosition::LastBaseline) {
    result.position = ContentPosition::Start;
  }
  return result;
}

// Where the first of `count` subjects in the logical direction goes in `free` space, in a flow that runs either way. Safe
// alignment and the fallback of space-around and space-evenly (CSS Align 3 §4.3, §6.1: safe center) fall back to `start`. As
// measured, space-between (also with a single subject) and stretch fall back to plain flex-start, safe or not, which is the
// far end of a reversed flow.
LayoutUnit initialContentOffset(LayoutUnit free, const ContentAlign& a, size_t count, bool reversed) {
  const bool overflowing = free < LayoutUnit();
  const LayoutUnit flexStart = reversed ? free : LayoutUnit();
  switch (a.distribution) {
    case ContentDistribution::SpaceBetween:
      return overflowing || count <= 1 ? flexStart : LayoutUnit();
    case ContentDistribution::Stretch:
      return overflowing ? flexStart : LayoutUnit();
    case ContentDistribution::SpaceAround:
      return count && !overflowing ? free / static_cast<int>(2 * count) : LayoutUnit();
    case ContentDistribution::SpaceEvenly:
      return count && !overflowing ? free / static_cast<int>(count + 1) : LayoutUnit();
    default:
      break;
  }
  if (overflowing && a.safe) return LayoutUnit();
  switch (a.position) {
    case ContentPosition::FlexEnd: return reversed ? LayoutUnit() : free;
    case ContentPosition::Center: return free / 2;
    case ContentPosition::Start: return LayoutUnit();
    case ContentPosition::End: return free;
    default: return flexStart;
  }
}

// What the distributed values put between subjects, unrounded in 1/64 px: Chrome rounds where a subject ends up, not the step,
// so that they stay evenly spread and the last one ends where it should (as measured).
double distributedStep(LayoutUnit free, const ContentAlign& a, size_t count) {
  if (free <= LayoutUnit() || !count) return 0;
  const double raw = free.rawValue();
  switch (a.distribution) {
    case ContentDistribution::SpaceBetween: return count > 1 ? raw / static_cast<double>(count - 1) : 0;
    case ContentDistribution::SpaceAround: case ContentDistribution::Stretch: return raw / static_cast<double>(count);
    case ContentDistribution::SpaceEvenly: return raw / static_cast<double>(count + 1);
    default: return 0;
  }
}

LayoutUnit distributedOffset(double step, size_t index) {
  return LayoutUnit::fromRawValue(static_cast<int32_t>(std::llround(step * static_cast<double>(index))));
}

struct ItemAlignment {
  ItemPosition position = ItemPosition::Stretch;
  bool safe = false;
};

// CSS Flexbox 1 §8.3 and CSS Align 3 §6.1: `align-self`, with `auto` from the container's `align-items`. FlexStart and FlexEnd
// come back as the logical start and end of the cross axis: wrap-reverse has swapped them where the name is flow-relative.
ItemAlignment alignmentForItem(const ComputedStyle& box, const ComputedStyle& item, WritingDirectionMode wd, bool column,
                               bool wrapReverse) {
  ItemAlignment result;
  if (isWebkitBox(box)) {
    switch (box.boxAlign()) {
      case style::EBoxAlign::Start: result.position = ItemPosition::FlexStart; break;
      case style::EBoxAlign::Center: result.position = ItemPosition::Center; break;
      case style::EBoxAlign::End: result.position = ItemPosition::FlexEnd; break;
      case style::EBoxAlign::Baseline: result.position = ItemPosition::Baseline; break;
      default: result.position = ItemPosition::Stretch; break;
    }
    return result;
  }
  style::SelfAlignment a = item.alignSelf();
  if (a.isAuto()) a = box.alignItems();
  result.safe = a.overflow == OverflowAlignment::Safe;
  switch (a.position) {
    case ItemPosition::Auto: case ItemPosition::Normal: case ItemPosition::Legacy:
      result.position = ItemPosition::Stretch;
      break;
    case ItemPosition::Start: case ItemPosition::Left:
      result.position = ItemPosition::FlexStart;
      break;
    case ItemPosition::End: case ItemPosition::Right:
      result.position = ItemPosition::FlexEnd;
      break;
    case ItemPosition::AnchorCenter:
      result.position = ItemPosition::Center;
      break;
    case ItemPosition::SelfStart: case ItemPosition::SelfEnd: {
      const WritingDirectionMode own(item.writingDirection());
      const Side crossStart = column ? inlineStartSide(wd) : blockStartSide(wd.mode);
      const bool startSideIsOurs = crossStart == inlineStartSide(own) || crossStart == blockStartSide(own.mode);
      const bool start = (a.position == ItemPosition::SelfStart) == startSideIsOurs;
      result.position = start ? ItemPosition::FlexStart : ItemPosition::FlexEnd;
      break;
    }
    case ItemPosition::FlexStart:
      result.position = wrapReverse ? ItemPosition::FlexEnd : ItemPosition::FlexStart;
      break;
    case ItemPosition::FlexEnd:
      result.position = wrapReverse ? ItemPosition::FlexStart : ItemPosition::FlexEnd;
      break;
    default:
      result.position = a.position;
      break;
  }
  return result;
}

// The min-content and max-content sizes of the content of a box whose ratio would otherwise decide them (CSS Sizing 4 §4.1).
MinMaxSizes contentSizesIgnoringRatio(const BlockNode& node, const ConstraintSpace& space) {
  switch (node.box()->formattingContextKind()) {
    case FormattingContextKind::Flex: return computeMinMaxSizesFlex(node, space, MinMaxSizesType::Content).sizes;
    case FormattingContextKind::Grid: return computeMinMaxSizesGrid(node, space, MinMaxSizesType::Content).sizes;
    case FormattingContextKind::Table: return computeMinMaxSizesTable(node, space, MinMaxSizesType::Content).sizes;
    default: return computeMinMaxSizesBlockFlow(node, space, MinMaxSizesType::Content).sizes;
  }
}

// --- Measure memo ---------------------------------------------------------------------------------------------------------

// What the passes that only measure gave for the items of one container. Kept on the container between its passes: a clean
// item gives the same answer for the same space, however often its container is asked, which is what keeps nested stretched
// containers polynomial. Goes when an item gets dirty, and all of it after a real layout of the container.
// Also the container's own intrinsic sizes for each space they were asked for: a result that depends on the block size is not
// in the box's cache, and asking again at every level of a nested tree would be exponential. Those go with the box's cache.
class FlexMeasureMemo final : public LayoutAlgorithmData {
 public:
  static constexpr size_t kEntriesPerItem = 8;
  struct Entry {
    ConstraintSpace space;
    RefPtr<const LayoutResult> result;
  };
  struct IntrinsicEntry {
    MinMaxSizesType type;
    ConstraintSpace space;
    MinMaxSizesResult result;
  };
  std::unordered_map<const LayoutBox*, std::vector<Entry>> items;
  std::vector<IntrinsicEntry> intrinsic;
};

FlexMeasureMemo* measureMemoOf(LayoutBox& box) {
  if (auto* memo = dynamic_cast<FlexMeasureMemo*>(box.algorithmData())) return memo;
  auto memo = std::make_unique<FlexMeasureMemo>();
  FlexMeasureMemo* raw = memo.get();
  box.setAlgorithmData(std::move(memo));
  return raw;
}

// --- The algorithm --------------------------------------------------------------------------------------------------------

class FlexLayoutAlgorithm {
 public:
  enum class Mode : uint8_t { Layout, Intrinsic };
  FlexLayoutAlgorithm(const BlockNode&, const ConstraintSpace&, const BlockBreakToken*, Mode);
  RefPtr<const LayoutResult> layout();
  MinMaxSizesResult computeMinMaxSizes(MinMaxSizesType);

 private:
  struct Item {
    BlockNode node;
    LayoutBox* box = nullptr;
    const ComputedStyle* style = nullptr;
    BoxStrut margins;                  // in the container's writing direction; auto margins are 0 until resolved
    bool autoInlineStart = false, autoInlineEnd = false, autoBlockStart = false, autoBlockEnd = false;
    bool mainIsInline = true;
    LayoutUnit mainBorderPadding, crossBorderPadding;
    LayoutUnit baseContent, hypotheticalContent, flexedContent;  // content-box main sizes
    MinMaxSizes mainLimits;   // content box
    MinMaxSizes crossLimits;  // border box
    double grow = 0, shrink = 0;
    bool frozen = false;
    ItemPosition alignment = ItemPosition::Stretch;
    bool safeAlignment = false;
    bool stretches = false;
    bool initialBlockSizeIndefinite = false;
    RefPtr<const LayoutResult> measured;  // the intrinsic block size pass
    RefPtr<const LayoutResult> result;
    bool resultIsMeasure = false;
    LayoutUnit crossSize;  // of the border box
    LayoutUnit mainOffset, crossOffset;
    LayoutUnit marginAscent, marginDescent;  // to the baseline from the margin box edges, in the cross axis
    bool minorBaselineGroup = false;
    bool baselineParticipant = false;
  };
  struct Line {
    size_t first = 0, count = 0;
    LayoutUnit sumBase, sumHypothetical;
    double totalGrow = 0, totalShrink = 0, totalWeightedShrink = 0;
    LayoutUnit containerMain, initialFree, remainingFree;
    LayoutUnit crossSize, intrinsicCrossSize, crossOffset;
    LayoutUnit majorAscent, majorDescent, minorAscent, minorDescent;  // may be negative: margins pull baselines out of the line
    bool hasMajor = false, hasMinor = false;
  };
  struct Ratio {
    bool has = false;
    double mainPerCross = 0;
    bool borderBox = false;
  };

  // Spaces.
  ConstraintSpaceBuilder itemBuilder(const LayoutBox&) const;
  ConstraintSpace spaceForFlexBasis(const LayoutBox&) const;
  ConstraintSpace spaceForIntrinsicInlineSize(const Item&) const;
  ConstraintSpace spaceForIntrinsicBlockSize(const Item&) const;
  ConstraintSpace spaceForLayout(const Item&, LayoutUnit mainBorderBox, std::optional<LayoutUnit> stretchedCross,
                                 bool measure) const;
  RefPtr<const LayoutResult> layoutItem(const Item&, const ConstraintSpace&);
  FlexMeasureMemo* measureMemo();
  void forgetDirtyItems();

  // Items and lines.
  bool mainAxisIsInlineAxis(const ComputedStyle& s) const { return s.isHorizontalWritingMode() == isHorizontalFlow_; }
  bool isCrossSizeDefinite() const { return isColumn_ ? childAvailable_.inlineSize != kIndefiniteSize : childAvailable_.blockSize != kIndefiniteSize; }
  bool willCrossSizeBeContainerCrossSize(const Item& item) const { return item.stretches && !isMultiline_ && isCrossSizeDefinite(); }
  LayoutUnit containerCrossInner() const { return isColumn_ ? childAvailable_.inlineSize : childAvailable_.blockSize; }
  LayoutUnit marginMainSum(const Item& item) const { return isColumn_ ? item.margins.blockSum() : item.margins.inlineSum(); }
  LayoutUnit marginCrossSum(const Item& item) const { return isColumn_ ? item.margins.inlineSum() : item.margins.blockSum(); }
  LayoutUnit marginCrossStart(const Item& item) const { return isColumn_ ? item.margins.inlineStart : item.margins.blockStart; }
  LayoutUnit marginCrossEnd(const Item& item) const { return isColumn_ ? item.margins.inlineEnd : item.margins.blockEnd; }
  LayoutUnit marginMainFlowStart(const Item& item) const {
    if (isColumn_) return isReverse_ ? item.margins.blockEnd : item.margins.blockStart;
    return isReverse_ ? item.margins.inlineEnd : item.margins.inlineStart;
  }
  bool hasAutoCrossMargin(const Item& item) const {
    return isColumn_ ? item.autoInlineStart || item.autoInlineEnd : item.autoBlockStart || item.autoBlockEnd;
  }
  Ratio ratioOf(const Item&) const;
  LayoutUnit mainFromCross(const Item&, const Ratio&, LayoutUnit cross) const;
  LayoutUnit crossFromMain(const Item&, const Ratio&, LayoutUnit main) const;
  std::vector<LayoutBox*> orderedChildren(std::vector<LayoutBox*>* outOfFlow) const;
  Item makeItem(LayoutBox&);
  void computeFlexBaseAndLimits(Item&);
  LayoutUnit intrinsicBlockSizeOf(Item&);
  void breakIntoLines(LayoutUnit lineBreakLength);
  LayoutUnit mainAxisContentExtent(LayoutUnit sumHypothetical) const;

  // §9.7 Resolving flexible lengths.
  void resolveFlexibleLengths(Line&);
  void freezeViolations(Line&, const std::vector<Item*>&);
  bool distributeFreeSpace(Line&);

  // Cross sizes and alignment.
  void layoutItemForCrossSize(Item&);
  void computeLineCrossSize(Line&);
  void computeBaselineMetrics(Item&);
  std::optional<LayoutUnit> baselineOf(const Item&, bool last) const;
  std::optional<LayoutUnit> clampedBaseline(const Item&, bool last) const;
  LayoutUnit synthesizedBaseline(LayoutUnit blockSize, WritingMode baselineMode) const;
  void alignLines(LayoutUnit finalCross);
  void positionItemsInMainAxis(Line&, LayoutUnit finalMain);
  void finishItemCross(Line&, Item&);
  LogicalOffset logicalOffsetOf(const Item&) const;

  LayoutUnit clampIntrinsicBlockSize(LayoutUnit intrinsic) const;
  LayoutUnit defaultBlockSize() const;
  void placeItems(LayoutUnit totalBlockSize);
  void addOutOfFlowCandidates(const std::vector<LayoutBox*>&, LayoutUnit totalBlockSize);
  void computeReversedScrollableOverflow(LayoutUnit totalBlockSize);
  void computeContainerBaselines();
  MinMaxSizesResult computeMinMaxOfMultilineColumn(MinMaxSizesType);
  RefPtr<const LayoutResult> finish(LayoutUnit totalBlockSize, const std::vector<LayoutBox*>& outOfFlow);

  BlockNode node_;
  LayoutBox* box_;
  const ConstraintSpace& space_;
  const BlockBreakToken* token_;
  const ComputedStyle& style_;
  WritingDirectionMode wd_;
  BoxFragmentBuilder builder_;
  Mode mode_;
  bool isWebkitBox_, isColumn_, isReverse_, isMultiline_, isWrapReverse_, isHorizontalFlow_;
  BoxStrut borders_, padding_, bp_, bsp_;
  LayoutUnit inlineSize_;
  LogicalSize childAvailable_, childPercent_;
  LayoutUnit gapBetweenItems_, gapBetweenLines_;
  LayoutUnit longestLine_;  // the largest outer hypothetical main size of a line
  bool measureEverything_ = false;
  std::vector<Item> items_;
  std::vector<Line> lines_;
};

FlexLayoutAlgorithm::FlexLayoutAlgorithm(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token, Mode mode)
    : node_(node), box_(node.box()), space_(space), token_(token), style_(node.style()), wd_(space.writingDirection()),
      builder_(node, space, space.writingDirection()), mode_(mode) {
  isWebkitBox_ = isWebkitBox(style_);
  isColumn_ = isColumnFlow(style_);
  isReverse_ = isReverseFlow(style_);
  // As measured, -webkit-box ignores flex-wrap and -webkit-box-lines alike.
  isMultiline_ = !isWebkitBox_ && style_.flexWrap() != style::EFlexWrap::Nowrap;
  isWrapReverse_ = !isWebkitBox_ && style_.flexWrap() == style::EFlexWrap::WrapReverse;
  isHorizontalFlow_ = wd_.isHorizontal() != isColumn_;
  borders_ = computeBorders(space_, node_);
  padding_ = computePadding(space_, style_);
  bp_ = borders_ + padding_;
  const BoxStrut scrollbars = computeScrollbars(space_, node_);
  bsp_ = bp_ + scrollbars;
  std::optional<LayoutUnit> knownInlineSize;
  if (mode_ == Mode::Layout) {
    inlineSize_ = computeInlineSizeForFragment(space_, node_, bp_);
    knownInlineSize = inlineSize_;
    childAvailable_.inlineSize = (inlineSize_ - bsp_.inlineSum()).clampNegativeToZero();
    builder_.setBorders(borders_);
    builder_.setPadding(padding_);
    builder_.setScrollbars(scrollbars);
    builder_.setInlineSize(inlineSize_);
    builder_.setBfcLineOffset(space_.bfcOffset().lineOffset);
    builder_.setBfcBlockOffset(space_.expectedBfcBlockOffset());
  } else {
    inlineSize_ = kIndefiniteSize;
    childAvailable_.inlineSize = kIndefiniteSize;
  }
  const LayoutUnit initialBlockSize = space_.isInitialBlockSizeIndefinite()
                                          ? kIndefiniteSize
                                          : computeBlockSizeForFragment(space_, node_, bp_, defaultBlockSize(), knownInlineSize);
  childAvailable_.blockSize =
      initialBlockSize == kIndefiniteSize ? kIndefiniteSize : (initialBlockSize - bsp_.blockSum()).clampNegativeToZero();
  childPercent_ = childAvailable_;
  // CSS Align 3 §8: gaps, `normal` being 0 here. A percentage of an indefinite size counts as 0.
  const auto gap = [](const Length& l, LayoutUnit base) {
    return l.isSpecified() ? l.resolve(base.clampNegativeToZero()).clampNegativeToZero() : LayoutUnit();
  };
  const LayoutUnit columnGap = gap(style_.columnGap(), childPercent_.inlineSize);
  const LayoutUnit rowGap = gap(style_.rowGap(), childPercent_.blockSize);
  gapBetweenItems_ = isColumn_ ? rowGap : columnGap;
  gapBetweenLines_ = isColumn_ ? columnGap : rowGap;
}

// --- Spaces ---------------------------------------------------------------------------------------------------------------

ConstraintSpaceBuilder FlexLayoutAlgorithm::itemBuilder(const LayoutBox& child) const {
  const WritingDirectionMode own(child.style().writingDirection());
  ConstraintSpaceBuilder b(space_, own, true);
  if (own.isHorizontal() != wd_.isHorizontal()) b.setOrthogonalFallbackInlineSize(orthogonalFallbackInlineSize(style_, child));
  // Items are monolithic: this container breaks between them.
  b.setFragmentationType(FragmentationType::None);
  b.setFragmentainerBlockSize(kIndefiniteSize);
  b.setFragmentainerOffset(LayoutUnit());
  b.setIsInsideBalancedColumns(false);
  b.setIsPaintedAtomically(true);
  if (measureEverything_) b.setCacheSlot(CacheSlot::Measure);
  return b;
}

// Only for resolving lengths, not for layout: the available and percentage sizes.
ConstraintSpace FlexLayoutAlgorithm::spaceForFlexBasis(const LayoutBox& child) const {
  ConstraintSpaceBuilder b = itemBuilder(child);
  b.setAvailableSize(childAvailable_);
  b.setPercentageResolutionSize(childPercent_);
  const bool orthogonal = child.style().isHorizontalWritingMode() != wd_.isHorizontal();
  b.setReplacedPercentageResolutionBlockSize(orthogonal ? childPercent_.inlineSize : childPercent_.blockSize);
  return b.toConstraintSpace();
}

ConstraintSpace FlexLayoutAlgorithm::spaceForIntrinsicInlineSize(const Item& item) const {
  ConstraintSpaceBuilder b = itemBuilder(*item.box);
  b.setAvailableSize({kIndefiniteSize, childAvailable_.blockSize});
  b.setPercentageResolutionSize({kIndefiniteSize, childPercent_.blockSize});
  b.setReplacedPercentageResolutionBlockSize(childPercent_.blockSize);
  if (!isColumn_ && willCrossSizeBeContainerCrossSize(item)) b.setBlockAutoBehavior(AutoSizeBehavior::StretchExplicit);
  return b.toConstraintSpace();
}

// What the item's block size is when nothing fixes it: percentage block sizes along the main axis of a column resolve
// against an indefinite size here (§9.2).
ConstraintSpace FlexLayoutAlgorithm::spaceForIntrinsicBlockSize(const Item& item) const {
  ConstraintSpaceBuilder b = itemBuilder(*item.box);
  const bool orthogonal = item.style->isHorizontalWritingMode() != wd_.isHorizontal();
  b.setCacheSlot(CacheSlot::Measure);
  if (willCrossSizeBeContainerCrossSize(item)) {
    if (isColumn_ && !orthogonal) b.setInlineAutoBehavior(AutoSizeBehavior::StretchExplicit);
    else if (!isColumn_ && !orthogonal) b.setBlockAutoBehavior(AutoSizeBehavior::StretchExplicit);
    else if (isColumn_) b.setBlockAutoBehavior(AutoSizeBehavior::StretchExplicit);
    else b.setInlineAutoBehavior(AutoSizeBehavior::StretchExplicit);
  }
  LogicalSize percent = childPercent_;
  if (isColumn_) {
    percent.blockSize = kIndefiniteSize;
    if (!orthogonal) b.setIsInitialBlockSizeIndefinite(true);
  }
  b.setAvailableSize(childAvailable_);
  b.setPercentageResolutionSize(percent);
  b.setReplacedPercentageResolutionBlockSize(orthogonal ? percent.inlineSize : percent.blockSize);
  return b.toConstraintSpace();
}

// §9.4 and §9.8: the item with its flexed main size, and with the cross size of its line if it is stretched, which then is
// definite for what is inside it. A replaced box or a box with an `aspect-ratio` takes its cross size through the ratio.
ConstraintSpace FlexLayoutAlgorithm::spaceForLayout(const Item& item, LayoutUnit mainBorderBox, std::optional<LayoutUnit> stretchedCross,
                                                    bool measure) const {
  ConstraintSpaceBuilder b = itemBuilder(*item.box);
  if (measure) b.setCacheSlot(CacheSlot::Measure);
  std::optional<LayoutUnit> fixedCross = stretchedCross;
  if (!fixedCross) {
    const Length& crossLength = isHorizontalFlow_ ? item.style->height() : item.style->width();
    // A percentage of an indefinite size behaves as auto (CSS Sizing 3 §5.2.1c).
    const bool percentAsAuto = crossLength.hasPercent() && (isColumn_ ? childPercent_.inlineSize : childPercent_.blockSize) == kIndefiniteSize;
    if (isAutoLike(crossLength) || percentAsAuto) {
      const Ratio ratio = ratioOf(item);
      // Along its block axis a box that is not replaced does this itself with an auto size: it takes more when its content needs
      // it (CSS Sizing 4 §5.1). Its own sizing does not see a percentage as auto, though.
      if (ratio.has && (item.box->isReplaced() || !item.mainIsInline || percentAsAuto))
        fixedCross = clampTo(item.crossLimits, crossFromMain(item, ratio, mainBorderBox));
    }
  }
  LogicalSize available;
  if (isColumn_) {
    available.inlineSize = fixedCross ? *fixedCross : childAvailable_.inlineSize;
    available.blockSize = mainBorderBox;
    b.setIsFixedBlockSize(true);
    if (fixedCross) b.setIsFixedInlineSize(true);
    // §9.8: with an indefinite main size and an indefinite flex basis the flexed size is not definite for what is inside.
    if (item.initialBlockSizeIndefinite && item.style->isHorizontalWritingMode() == wd_.isHorizontal())
      b.setIsInitialBlockSizeIndefinite(true);
  } else {
    available.inlineSize = mainBorderBox;
    available.blockSize = fixedCross ? *fixedCross : childAvailable_.blockSize;
    b.setIsFixedInlineSize(true);
    if (fixedCross) b.setIsFixedBlockSize(true);
  }
  b.setAvailableSize(available);
  b.setPercentageResolutionSize(childPercent_);
  const bool orthogonal = item.style->isHorizontalWritingMode() != wd_.isHorizontal();
  b.setReplacedPercentageResolutionBlockSize(orthogonal ? childPercent_.inlineSize : childPercent_.blockSize);
  return b.toConstraintSpace();
}

FlexMeasureMemo* FlexLayoutAlgorithm::measureMemo() { return measureMemoOf(*box_); }

// Whatever may have changed below an item since it was measured. A box that was destroyed took its container's dirty bits
// with it, so only what is still a child stays, and that is the end of the entries with dangling keys.
void FlexLayoutAlgorithm::forgetDirtyItems() {
  auto* memo = dynamic_cast<FlexMeasureMemo*>(box_->algorithmData());
  if (!memo || !box_->selfOrDescendantNeedsLayout()) return;
  std::unordered_map<const LayoutBox*, std::vector<FlexMeasureMemo::Entry>> kept;
  for (LayoutObject* c = box_->firstChild(); c; c = c->nextSibling()) {
    if (!c->isBox() || c->selfOrDescendantNeedsLayout()) continue;
    const auto it = memo->items.find(static_cast<LayoutBox*>(c));
    if (it != memo->items.end()) kept.emplace(it->first, std::move(it->second));
  }
  memo->items = std::move(kept);
}

RefPtr<const LayoutResult> FlexLayoutAlgorithm::layoutItem(const Item& item, const ConstraintSpace& space) {
  if (space.cacheSlot() != CacheSlot::Measure) return item.node.layout(space);
  FlexMeasureMemo* memo = measureMemo();
  std::vector<FlexMeasureMemo::Entry>& entries = memo->items[item.box];
  if (!item.box->selfOrDescendantNeedsLayout()) {
    for (const FlexMeasureMemo::Entry& e : entries) {
      if (e.space == space) return e.result;
      // layout.md §7: a block size around the box matters only to what depends on it.
      if (!space.isOrthogonalWritingModeRoot() && !e.result->hasDescendantThatDependsOnPercentageBlockSize() &&
          !space.isFixedBlockSize() && !space.isBlockAutoBehaviorStretch() && e.space.equalsIgnoringBfcPosition(space, true)) {
        return e.result;
      }
    }
  } else {
    entries.clear();
  }
  RefPtr<const LayoutResult> result = item.node.layout(space);
  // The call may have put a new memo in place (never for this box, but the map may have grown): look the entry up again.
  std::vector<FlexMeasureMemo::Entry>& slot = measureMemo()->items[item.box];
  if (slot.size() >= FlexMeasureMemo::kEntriesPerItem) slot.erase(slot.begin());
  slot.push_back({space, result});
  return result;
}

// --- §9.2: flex base sizes and hypothetical main sizes -----------------------------------------------------------------------

FlexLayoutAlgorithm::Ratio FlexLayoutAlgorithm::ratioOf(const Item& item) const {
  const style::AspectRatio a = style::aspectRatioOf(*item.style);
  double physical = 0;  // width over height
  bool explicitRatio = false;
  if ((a.hasAuto || !a.hasRatio) && item.box->isReplaced()) {
    const gfx::IntrinsicSize natural = static_cast<const LayoutReplaced*>(item.box)->intrinsicSize();
    if (natural.aspectRatio && *natural.aspectRatio > 0) physical = *natural.aspectRatio;
    else if (natural.width && natural.height && *natural.width > 0 && *natural.height > 0) physical = double(*natural.width) / *natural.height;
  }
  if (physical <= 0 && a.hasRatio && a.ratio() > 0) {
    physical = a.ratio();
    explicitRatio = true;
  }
  if (physical <= 0) return {};
  return {true, isHorizontalFlow_ ? physical : 1 / physical, explicitRatio && item.style->boxSizing() == style::EBoxSizing::BorderBox};
}

namespace {
LayoutUnit scaled(LayoutUnit v, double factor) {
  const double r = v.toDouble() * factor;
  if (!(r < LayoutUnit::max().toDouble())) return LayoutUnit::nearlyMax();
  return LayoutUnit::fromFloatRound(static_cast<float>(r));
}
}  // namespace

// CSS Sizing 4 §4.1, border boxes in and out: an explicit ratio goes by box-sizing, a natural one is for the content box.
LayoutUnit FlexLayoutAlgorithm::mainFromCross(const Item& item, const Ratio& ratio, LayoutUnit cross) const {
  if (ratio.borderBox) return gfx::layoutMax(scaled(cross, ratio.mainPerCross), item.mainBorderPadding);
  return scaled((cross - item.crossBorderPadding).clampNegativeToZero(), ratio.mainPerCross) + item.mainBorderPadding;
}

LayoutUnit FlexLayoutAlgorithm::crossFromMain(const Item& item, const Ratio& ratio, LayoutUnit main) const {
  if (ratio.borderBox) return gfx::layoutMax(scaled(main, 1 / ratio.mainPerCross), item.crossBorderPadding);
  return scaled((main - item.mainBorderPadding).clampNegativeToZero(), 1 / ratio.mainPerCross) + item.crossBorderPadding;
}

// §5.4: order-modified document order, -webkit-box-ordinal-group for -webkit-box. Out-of-flow boxes are not items (§4.1), a
// marker is nothing here.
std::vector<LayoutBox*> FlexLayoutAlgorithm::orderedChildren(std::vector<LayoutBox*>* outOfFlow) const {
  std::vector<std::pair<int, LayoutBox*>> ordered;
  bool needsSort = false;
  const int initial = isWebkitBox_ ? 1 : 0;
  if (style_.contentVisibility() != style::EContentVisibility::Hidden) {
    for (LayoutObject* c = box_->firstChild(); c; c = c->nextSibling()) {
      if (!c->isBox() || c->isListMarker()) continue;
      auto* child = static_cast<LayoutBox*>(c);
      if (child->isOutOfFlowPositioned()) {
        if (outOfFlow) outOfFlow->push_back(child);
        continue;
      }
      const int order = isWebkitBox_ ? child->style().boxOrdinalGroup() : child->style().order();
      needsSort = needsSort || order != initial;
      ordered.emplace_back(order, child);
    }
  }
  if (needsSort) std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<LayoutBox*> result;
  result.reserve(ordered.size());
  for (const auto& o : ordered) result.push_back(o.second);
  return result;
}

FlexLayoutAlgorithm::Item FlexLayoutAlgorithm::makeItem(LayoutBox& child) {
  Item item;
  item.box = &child;
  item.node = BlockNode(&child);
  item.style = &child.style();
  const ComputedStyle& s = child.style();
  item.margins = computeMarginsInContainer(s, childPercent_.inlineSize.clampNegativeToZero(), wd_);
  const LayoutUnit one(1);
  const BoxStrut autos = PhysicalBoxStrut{s.marginTop().isAuto() ? one : LayoutUnit(), s.marginRight().isAuto() ? one : LayoutUnit(),
                                          s.marginBottom().isAuto() ? one : LayoutUnit(), s.marginLeft().isAuto() ? one : LayoutUnit()}
                             .toLogical(wd_);
  item.autoInlineStart = autos.inlineStart == one;
  item.autoInlineEnd = autos.inlineEnd == one;
  item.autoBlockStart = autos.blockStart == one;
  item.autoBlockEnd = autos.blockEnd == one;
  item.mainIsInline = mainAxisIsInlineAxis(s);
  // An infinite factor (calc(infinity), 1e308) takes all the space it can, as measured: as the largest float it still adds up.
  const auto factor = [](double f) { return f > 0 ? std::min(f, static_cast<double>(std::numeric_limits<float>::max())) : 0.0; };
  item.grow = factor(isWebkitBox_ ? s.boxFlex() : s.flexGrow());
  item.shrink = factor(isWebkitBox_ ? s.boxFlex() : s.flexShrink());
  const ItemAlignment alignment = alignmentForItem(style_, s, wd_, isColumn_, isWrapReverse_);
  item.alignment = alignment.position;
  item.safeAlignment = alignment.safe;
  const Length& crossLength = isHorizontalFlow_ ? s.height() : s.width();
  // §8.3: an auto cross size and no auto margins in the cross axis. A percentage that resolves against nothing is not auto.
  item.stretches = isAutoLike(crossLength) && !hasAutoCrossMargin(item) && item.alignment == ItemPosition::Stretch;
  computeFlexBaseAndLimits(item);
  return item;
}

// The block size from layout. A box with a ratio has it from that ratio instead of the content, as measured: its block size
// stands in for the content's (§9.2 part E, §4.5 content size suggestion).
LayoutUnit FlexLayoutAlgorithm::intrinsicBlockSizeOf(Item& item) {
  if (!item.measured) item.measured = layoutItem(item, spaceForIntrinsicBlockSize(item));
  if (!ratioOf(item).has) return item.measured->intrinsicBlockSize();
  return toLogicalSize(item.measured->fragment().size(), item.style->writingMode()).blockSize;
}

void FlexLayoutAlgorithm::computeFlexBaseAndLimits(Item& item) {
  const ComputedStyle& s = *item.style;
  const BlockNode& node = item.node;
  const ConstraintSpace basis = spaceForFlexBasis(*item.box);
  const BoxStrut bp = computeBorders(basis, node) + computePadding(basis, s);
  item.mainBorderPadding = item.mainIsInline ? bp.inlineSum() : bp.blockSum();
  item.crossBorderPadding = item.mainIsInline ? bp.blockSum() : bp.inlineSum();
  const Length& mainLength = isHorizontalFlow_ ? s.width() : s.height();
  const Length& crossLength = isHorizontalFlow_ ? s.height() : s.width();
  const Length& minMain = isHorizontalFlow_ ? s.minWidth() : s.minHeight();
  const Length& maxMain = isHorizontalFlow_ ? s.maxWidth() : s.maxHeight();
  const Length& minCross = isHorizontalFlow_ ? s.minHeight() : s.minWidth();
  const Length& maxCross = isHorizontalFlow_ ? s.maxHeight() : s.maxWidth();

  std::optional<MinMaxSizesResult> intrinsicCache;
  const auto intrinsic = [&]() -> MinMaxSizesResult {
    if (!intrinsicCache) {
      // In the item's own inline axis: a percentage of an indefinite size is 0 in padding, against the real base here.
      intrinsicCache = node.computeIntrinsicSizes(MinMaxSizesType::Content, basis);
    }
    return *intrinsicCache;
  };
  const bool percentInlineIndefinite = basis.percentageResolutionSize().inlineSize == kIndefiniteSize;
  const bool availableInlineIndefinite = basis.availableSize().inlineSize == kIndefiniteSize;
  const auto inlineDefinite = [&](const Length& l) {
    if (isAutoLike(l) || l.isNone() || l.isNormal() || l.type() == Length::Type::Content) return false;
    if (l.hasPercent() && percentInlineIndefinite) return false;
    return !(l.type() == Length::Type::Stretch && availableInlineIndefinite);
  };
  const auto resolveInline = [&](const Length& l, LengthKind kind) {
    if ((kind != LengthKind::Main) && !inlineDefinite(l)) return kind == LengthKind::Max ? LayoutUnit::max() : bp.inlineSum();
    return resolveInlineLength(basis, s, bp, intrinsic, l, kind);
  };

  // The cross-axis limits (§9.4 clamps with them, the ratio transfers them).
  if (item.mainIsInline) {
    item.crossLimits.minSize = resolveBlockLength(basis, s, bp, minCross, kIndefiniteSize, LengthKind::Min);
    item.crossLimits.maxSize = resolveBlockLength(basis, s, bp, maxCross, kIndefiniteSize, LengthKind::Max);
  } else {
    item.crossLimits.minSize = resolveInline(minCross, LengthKind::Min);
    item.crossLimits.maxSize = resolveInline(maxCross, LengthKind::Max);
  }

  // §9.8: what the item's flexed main size is treated as for the percentages inside it.
  const auto blockDefinite = [&](const Length& l) { return !blockLengthUnresolvable(basis, l); };
  const auto mainDefinite = [&](const Length& l) { return item.mainIsInline ? inlineDefinite(l) : blockDefinite(l); };

  // §9.2.3: which is the used flex basis? `auto` looks at the main size property, content at the content.
  const Length& flexBasis = s.flexBasis();
  const Length* toResolve = nullptr;
  if (flexBasis.isAuto()) {
    if (mainDefinite(mainLength)) toResolve = &mainLength;
  } else if (flexBasis.type() != Length::Type::Content && mainDefinite(flexBasis)) {
    toResolve = &flexBasis;
  }
  if (isColumn_) item.initialBlockSizeIndefinite = childAvailable_.blockSize == kIndefiniteSize && !toResolve;

  const Ratio ratio = ratioOf(item);
  const auto crossIsDefinite = [&]() { return item.mainIsInline ? blockDefinite(crossLength) : !isAutoLike(crossLength) && inlineDefinite(crossLength); };
  const auto definiteCross = [&]() {
    const LayoutUnit cross = item.mainIsInline ? resolveBlockLength(basis, s, bp, crossLength, kIndefiniteSize, LengthKind::Main)
                                               : resolveInlineLength(basis, s, bp, intrinsic, crossLength, LengthKind::Main);
    return clampTo(item.crossLimits, cross);
  };
  const bool stretchedForRatio = ratio.has && willCrossSizeBeContainerCrossSize(item);
  const auto stretchedCross = [&]() {
    return clampTo(item.crossLimits, gfx::layoutMax(containerCrossInner() - marginCrossSum(item), item.crossBorderPadding));
  };
  // The cross-axis limits apply to a main size through the ratio.
  const auto transferLimits = [&](LayoutUnit v) {
    if (!ratio.has) return v;
    if (item.crossLimits.maxSize != LayoutUnit::max()) v = gfx::layoutMin(v, mainFromCross(item, ratio, item.crossLimits.maxSize));
    if (item.crossLimits.minSize > item.crossBorderPadding) v = gfx::layoutMax(v, mainFromCross(item, ratio, item.crossLimits.minSize));
    return v;
  };

  LayoutUnit baseBorderBox;
  if (toResolve) {
    // Part A.
    if (item.mainIsInline) {
      baseBorderBox = resolveInlineLength(basis, s, bp, intrinsic, *toResolve, LengthKind::Main);
    } else {
      baseBorderBox = resolveBlockLength(basis, s, bp, *toResolve, kIndefiniteSize, LengthKind::Main);
      if (baseBorderBox == kIndefiniteSize) baseBorderBox = intrinsicBlockSizeOf(item);
    }
  } else if (stretchedForRatio || (ratio.has && crossIsDefinite())) {
    // Part B: a ratio and a definite cross size, which a stretched item of a single-line container has (§9.8).
    baseBorderBox = mainFromCross(item, ratio, stretchedForRatio ? stretchedCross() : definiteCross());
  } else if (item.mainIsInline) {
    // Parts C, D and E, along the item's inline axis.
    if (ratio.has && item.box->isReplaced()) {
      baseBorderBox = computeReplacedSize(node, basis, bp).inlineSize;
    } else if (ratio.has && !availableInlineIndefinite) {
      baseBorderBox = computeInlineSizeForFragment(basis, node, bp);
    } else {
      baseBorderBox = intrinsic().sizes.maxSize;
      // -webkit-box: an item with an auto size fits the available size (as measured, whatever its siblings take), unless its
      // flex basis is `content`.
      if (isWebkitBox_ && !availableInlineIndefinite && flexBasis.isAuto()) {
        baseBorderBox = intrinsic().sizes.shrinkToFit((basis.availableSize().inlineSize - marginMainSum(item)).clampNegativeToZero());
      }
    }
    if (!item.box->isReplaced()) baseBorderBox = transferLimits(baseBorderBox);
  } else {
    // Parts C, D and E, along the item's block axis: that takes layout.
    baseBorderBox = intrinsicBlockSizeOf(item);
  }

  // §4.5 and CSS Sizing 3 §5: min and max main sizes, with the automatic minimum size.
  const bool minIsAuto = isAutoLike(minMain);
  LayoutUnit minBorderBox = item.mainBorderPadding;
  LayoutUnit maxBorderBox = LayoutUnit::max();
  if (item.mainIsInline) {
    maxBorderBox = resolveInline(maxMain, LengthKind::Max);
  } else {
    const LayoutUnit forKeyword = isBlockAxisKeyword(maxMain) ? intrinsicBlockSizeOf(item) : kIndefiniteSize;
    maxBorderBox = resolveBlockLength(basis, s, bp, maxMain, forKeyword, LengthKind::Max);
  }
  const auto overflowsVisibly = [&]() {
    const style::EOverflow o = isHorizontalFlow_ ? s.overflowX() : s.overflowY();
    return o == style::EOverflow::Visible || o == style::EOverflow::Clip;
  };
  if (minIsAuto) {
    if (!isWebkitBox_ && !shouldApplyBlockSizeContainment(*item.box) && overflowsVisibly()) {
      LayoutUnit contentSuggestion;
      if (item.box->formattingContextKind() == FormattingContextKind::Table && !isColumn_) {
        contentSuggestion = node.computeMinMaxSizes(wd_.mode, MinMaxSizesType::Content, spaceForIntrinsicInlineSize(item)).sizes.minSize;
      } else if (item.mainIsInline) {
        // What the ratio makes of a definite or stretched cross size, but at least the content's min-content size (as measured).
        const bool ratioDecides = ratio.has && !item.box->isReplaced() && !shouldApplyInlineSizeContainment(*item.box) &&
                                  !blockLengthUnresolvable(basis, logicalHeightLength(s, LengthKind::Main));
        contentSuggestion = intrinsic().sizes.minSize;
        if (ratioDecides) contentSuggestion = gfx::layoutMax(contentSuggestion, contentSizesIgnoringRatio(node, basis).minSize);
        // A replaced box with a ratio and no natural size contributes 0 to its container's intrinsic sizes, but here Chrome
        // 157 takes its stretch-fit size, the size of its flex basis (Blink's ReplacedLayoutAlgorithm::ComputeMinMaxSizes
        // in the item's space; tests/probes/replaced-ratio flex-two, flex-fixed-sib, a-inline-flex). An inline <svg> still
        // shrinks: the UA sheet's overflow:hidden leaves it no automatic minimum (overflowsVisibly).
        if (isRatioOnlyReplaced(node))
          contentSuggestion = gfx::layoutMax(contentSuggestion, computeReplacedSize(node, basis, bp).inlineSize);
        if (stretchedForRatio) contentSuggestion = gfx::layoutMax(contentSuggestion, mainFromCross(item, ratio, stretchedCross()));
        contentSuggestion = transferLimits(contentSuggestion);
      } else if (stretchedForRatio) {
        contentSuggestion = mainFromCross(item, ratio, stretchedCross());
      } else {
        contentSuggestion = transferLimits(intrinsicBlockSizeOf(item));
      }
      LayoutUnit specifiedSuggestion = LayoutUnit::max();
      if (item.mainIsInline) {
        if (inlineDefinite(mainLength)) specifiedSuggestion = resolveInlineLength(basis, s, bp, intrinsic, mainLength, LengthKind::Main);
      } else {
        const LayoutUnit resolved = resolveBlockLength(basis, s, bp, mainLength, kIndefiniteSize, LengthKind::Main);
        if (resolved != kIndefiniteSize) specifiedSuggestion = resolved;
      }
      LayoutUnit transferredSuggestion = LayoutUnit::max();
      if (specifiedSuggestion == LayoutUnit::max() && item.box->isReplaced() && ratio.has && (stretchedForRatio || crossIsDefinite()))
        transferredSuggestion = mainFromCross(item, ratio, stretchedForRatio ? stretchedCross() : definiteCross());
      minBorderBox = gfx::layoutMin(gfx::layoutMin(specifiedSuggestion, contentSuggestion), gfx::layoutMin(transferredSuggestion, maxBorderBox));
    }
  } else if (item.mainIsInline) {
    minBorderBox = resolveInline(minMain, LengthKind::Min);
  } else {
    const LayoutUnit forKeyword = isBlockAxisKeyword(minMain) ? intrinsicBlockSizeOf(item) : kIndefiniteSize;
    minBorderBox = resolveBlockLength(basis, s, bp, minMain, forKeyword, LengthKind::Min);
  }

  item.mainLimits.minSize = (minBorderBox - item.mainBorderPadding).clampNegativeToZero();
  item.mainLimits.maxSize = maxBorderBox == LayoutUnit::max() ? maxBorderBox : (maxBorderBox - item.mainBorderPadding).clampNegativeToZero();
  item.baseContent = (baseBorderBox - item.mainBorderPadding).clampNegativeToZero();
  item.hypotheticalContent = clampTo(item.mainLimits, item.baseContent);
  item.flexedContent = item.hypotheticalContent;
}

// --- §9.3: main size determination -------------------------------------------------------------------------------------------

LayoutUnit FlexLayoutAlgorithm::mainAxisContentExtent(LayoutUnit sumHypothetical) const {
  if (!isColumn_) return childAvailable_.inlineSize;
  const std::optional<LayoutUnit> known = inlineSize_ == kIndefiniteSize ? std::nullopt : std::optional<LayoutUnit>(inlineSize_);
  return computeBlockSizeForFragment(space_, node_, bp_, sumHypothetical.clampNegativeToZero() + bsp_.blockSum(), known) - bsp_.blockSum();
}

// §9.3 steps 5: collect items into lines; what counts is the outer hypothetical main size. A line takes at least one item.
void FlexLayoutAlgorithm::breakIntoLines(LayoutUnit lineBreakLength) {
  size_t next = 0;
  while (next < items_.size()) {
    Line line;
    line.first = next;
    for (; next < items_.size(); ++next) {
      const Item& item = items_[next];
      const LayoutUnit hypotheticalMarginBox = item.hypotheticalContent + item.mainBorderPadding + marginMainSum(item);
      if (isMultiline_ && line.count && line.sumHypothetical + hypotheticalMarginBox > lineBreakLength) break;
      line.sumBase += item.baseContent + item.mainBorderPadding + marginMainSum(item) + gapBetweenItems_;
      line.sumHypothetical += hypotheticalMarginBox + gapBetweenItems_;
      line.totalGrow += item.grow;
      line.totalShrink += item.shrink;
      line.totalWeightedShrink += item.shrink * item.baseContent.toDouble();
      ++line.count;
    }
    line.sumBase -= gapBetweenItems_;
    line.sumHypothetical -= gapBetweenItems_;
    longestLine_ = gfx::layoutMax(longestLine_, line.sumHypothetical);
    lines_.push_back(line);
  }
}

// --- §9.7: resolving flexible lengths -----------------------------------------------------------------------------------------

void FlexLayoutAlgorithm::freezeViolations(Line& line, const std::vector<Item*>& violations) {
  for (Item* item : violations) {
    line.remainingFree -= item->flexedContent - item->baseContent;
    line.totalGrow -= item->grow;
    line.totalShrink -= item->shrink;
    line.totalWeightedShrink -= item->shrink * item->baseContent.toDouble();
    // A weighted sum that exceeded the precision of a double can come out below 0.
    line.totalWeightedShrink = std::max(line.totalWeightedShrink, 0.0);
    item->frozen = true;
  }
}

// Steps 4c to 4f of §9.7. As measured, the sizes add up exactly: going from the last item to the first, each takes its share of
// what the items after it have left, rounded to the nearest 1/64 px.
bool FlexLayoutAlgorithm::distributeFreeSpace(Line& line) {
  const bool growing = line.sumHypothetical < line.containerMain;
  const double sumFactors = growing ? line.totalGrow : line.totalShrink;
  if (sumFactors > 0 && sumFactors < 1) {
    const LayoutUnit fractional(line.initialFree.toDouble() * sumFactors);
    if (fractional.abs() < line.remainingFree.abs()) line.remainingFree = fractional;
  }
  double remaining = line.remainingFree.rawValue();
  double total = growing ? line.totalGrow : line.totalWeightedShrink;
  const bool distributes = growing ? remaining > 0 && total > 0 : remaining < 0 && total > 0;
  LayoutUnit totalViolation, usedFreeSpace;
  std::vector<Item*> minViolations, maxViolations;
  for (size_t i = line.first + line.count; i-- > line.first;) {
    Item& item = items_[i];
    if (item.frozen) continue;
    LayoutUnit size = item.baseContent;
    const double weight = growing ? item.grow : item.shrink * item.baseContent.toDouble();
    if (distributes && std::isfinite(total) && weight > 0) {
      const double extra = std::round(total > weight ? remaining * (weight / total) : remaining);
      total -= weight;
      remaining -= extra;
      if (std::isfinite(extra)) {
        const double limited = std::clamp(extra, static_cast<double>(LayoutUnit::kRawMin), static_cast<double>(LayoutUnit::kRawMax));
        size += LayoutUnit::fromRawValue(static_cast<int32_t>(limited));
      }
    }
    const LayoutUnit adjusted = clampTo(item.mainLimits, size);
    item.flexedContent = adjusted;
    usedFreeSpace += adjusted - item.baseContent;
    const LayoutUnit violation = adjusted - size;
    if (violation > LayoutUnit()) minViolations.push_back(&item);
    else if (violation < LayoutUnit()) maxViolations.push_back(&item);
    totalViolation += violation;
  }
  if (totalViolation != LayoutUnit()) {
    freezeViolations(line, totalViolation < LayoutUnit() ? maxViolations : minViolations);
    return false;
  }
  line.remainingFree -= usedFreeSpace;
  return true;
}

// A column without a definite height is as long as its longest line, and every line flexes in that (as measured).
void FlexLayoutAlgorithm::resolveFlexibleLengths(Line& line) {
  line.containerMain = mainAxisContentExtent(longestLine_);
  const bool growing = line.sumHypothetical < line.containerMain;
  // Step 2: size inflexible items.
  line.remainingFree = line.containerMain - line.sumBase;
  std::vector<Item*> inflexible;
  for (size_t i = line.first; i < line.first + line.count; ++i) {
    Item& item = items_[i];
    const double factor = growing ? item.grow : item.shrink;
    if (factor == 0 || (growing && item.baseContent > item.hypotheticalContent) ||
        (!growing && item.baseContent < item.hypotheticalContent)) {
      item.flexedContent = item.hypotheticalContent;
      inflexible.push_back(&item);
    }
  }
  freezeViolations(line, inflexible);
  // Step 3: the initial free space.
  line.initialFree = line.remainingFree;
  // Step 4: every round freezes at least one item.
  size_t rounds = line.count + 1;
  while (rounds-- && !distributeFreeSpace(line)) {
  }
}

// --- §9.4: cross size determination --------------------------------------------------------------------------------------------

namespace {
// A percentage below a box with an auto block size is auto, as long as nothing says how tall the box is: with a definite size
// it is something else, and that goes for its baselines too.
bool childrenDependOnBlockSize(const LayoutBox& box) {
  for (const LayoutObject* c = box.firstChild(); c; c = c->nextSibling()) {
    if (c->isText() || !c->isBox()) continue;
    if (hasPercentOrStretch(logicalHeightLength(c->style(), LengthKind::Main)) || hasPercentOrStretch(logicalHeightLength(c->style(), LengthKind::Min)) ||
        hasPercentOrStretch(logicalHeightLength(c->style(), LengthKind::Max)) || (c->isAnonymousBox() && childrenDependOnBlockSize(static_cast<const LayoutBox&>(*c)))) {
      return true;
    }
  }
  return false;
}
}  // namespace

// §9.4 step 7: the hypothetical cross size: layout with the used main size. A single-line container with a definite cross size
// has already decided on the size of a stretched item, which is the one layout it gets.
void FlexLayoutAlgorithm::layoutItemForCrossSize(Item& item) {
  const LayoutUnit mainBorderBox = item.flexedContent + item.mainBorderPadding;
  // min-height: min-content and friends along the item's block axis: only layout says what they are.
  const auto applyKeywordLimits = [&]() {
    if (!item.mainIsInline) return;
    const ComputedStyle& s = *item.style;
    const Length& minCross = isHorizontalFlow_ ? s.minHeight() : s.minWidth();
    const Length& maxCross = isHorizontalFlow_ ? s.maxHeight() : s.maxWidth();
    if (isBlockAxisKeyword(minCross)) item.crossLimits.minSize = item.result->intrinsicBlockSize();
    if (isBlockAxisKeyword(maxCross)) item.crossLimits.maxSize = item.result->intrinsicBlockSize();
  };
  if (willCrossSizeBeContainerCrossSize(item)) {
    const LayoutUnit stretched = clampTo(item.crossLimits, gfx::layoutMax(containerCrossInner() - marginCrossSum(item), item.crossBorderPadding));
    item.crossSize = stretched;
    const bool measuring = measureEverything_ || space_.cacheSlot() == CacheSlot::Measure;
    // In a measuring pass the pass that found the base size is as good, if it has the same sizes.
    if (measuring && item.measured && !item.measured->hasDescendantThatDependsOnPercentageBlockSize() && !childrenDependOnBlockSize(*item.box)) {
      const LogicalSize size = toLogicalSize(item.measured->fragment().size(), wd_.mode);
      if ((isColumn_ ? size.blockSize == mainBorderBox && size.inlineSize == stretched
                     : size.inlineSize == mainBorderBox && size.blockSize == stretched)) {
        item.result = item.measured;
        item.resultIsMeasure = true;
        applyKeywordLimits();
        return;
      }
    }
    item.result = layoutItem(item, spaceForLayout(item, mainBorderBox, stretched, false));
    item.resultIsMeasure = measuring;
    applyKeywordLimits();
    return;
  }
  // What gets stretched afterwards gets a final layout as well: this one is out of the box's layout results.
  const ConstraintSpace space = spaceForLayout(item, mainBorderBox, std::nullopt, item.stretches);
  item.result = layoutItem(item, space);
  item.resultIsMeasure = space.cacheSlot() == CacheSlot::Measure;
  applyKeywordLimits();
  const LogicalSize size = toLogicalSize(item.result->fragment().size(), wd_.mode);
  // The limits hold also where the box's own automatic minimum size (with a ratio) went past its maximum.
  item.crossSize = clampTo(item.crossLimits, isColumn_ ? size.inlineSize : size.blockSize);
}

// The item's own baseline. A scroll container keeps it inside its border box, as measured (what is scrolled away is not there).
std::optional<LayoutUnit> FlexLayoutAlgorithm::clampedBaseline(const Item& item, bool last) const {
  const PhysicalBoxFragment& fragment = item.result->fragment();
  std::optional<LayoutUnit> b = last ? fragment.lastBaseline() : fragment.firstBaseline();
  if (b && isScrollContainerAfterPropagation(*item.box)) {
    const LayoutUnit blockSize = toLogicalSize(fragment.size(), item.style->writingMode()).blockSize;
    b = gfx::layoutMax(LayoutUnit(), gfx::layoutMin(*b, blockSize));
  }
  return b;
}

// §8.5 synthesized baseline: the under edge of the border box for the alphabetic baseline, the middle for the central one. Lines
// over the block-end side (vertical-lr with the sideways baseline) have their under edge at the block start.
LayoutUnit FlexLayoutAlgorithm::synthesizedBaseline(LayoutUnit blockSize, WritingMode baselineMode) const {
  if (fontBaselineOf(style_) == FontBaseline::Central) return blockSize / 2;
  return isFlippedLines(baselineMode) ? LayoutUnit() : blockSize;
}

// CSS Align 3 §9: which baseline-sharing group an item is in, and where its alignment baseline is in the cross axis. Boxes whose
// block flow runs against the cross axis share the other group, at the other end of the line. A column's cross axis is the
// inline axis, along which an item of the container's orientation has no baseline to give: it gets a synthesized one.
void FlexLayoutAlgorithm::computeBaselineMetrics(Item& item) {
  item.baselineParticipant = false;
  const bool isLast = item.alignment == ItemPosition::LastBaseline;
  if ((item.alignment != ItemPosition::Baseline && !isLast) || hasAutoCrossMargin(item)) return;
  item.baselineParticipant = true;
  const WritingMode itemMode = item.style->writingMode();
  const bool parallel = gfx::isHorizontal(itemMode) == wd_.isHorizontal();
  WritingMode baselineMode;
  if (!isColumn_) {
    baselineMode = parallel ? itemMode : wd_.mode;
  } else if (!parallel) {
    baselineMode = itemMode;
  } else if (wd_.isHorizontal()) {
    baselineMode = wd_.isLtr() ? WritingMode::VerticalLr : WritingMode::VerticalRl;
  } else {
    baselineMode = WritingMode::HorizontalTb;
  }
  const Side crossStart = isColumn_ ? inlineStartSide(wd_) : blockStartSide(wd_.mode);
  const bool blockStartIsCrossStart = blockStartSide(baselineMode) == crossStart;
  const PhysicalSize physical = item.result->fragment().size();
  const LayoutUnit crossSize = gfx::isHorizontal(baselineMode) ? physical.height : physical.width;
  std::optional<LayoutUnit> baseline;
  if (baselineMode == itemMode) baseline = clampedBaseline(item, isLast);
  const LayoutUnit b = baseline ? *baseline : synthesizedBaseline(crossSize, baselineMode);
  const LayoutUnit fromCrossStart = blockStartIsCrossStart ? b : crossSize - b;
  item.marginAscent = fromCrossStart + marginCrossStart(item);
  item.marginDescent = crossSize - fromCrossStart + marginCrossEnd(item);
  // wrap-reverse swaps the ends of the line for the two groups.
  item.minorBaselineGroup = (isLast != !blockStartIsCrossStart) != isWrapReverse_;
}

// §9.4 step 8: the line's cross size.
void FlexLayoutAlgorithm::computeLineCrossSize(Line& line) {
  LayoutUnit largest, largestIntrinsic;
  for (size_t i = line.first; i < line.first + line.count; ++i) {
    Item& item = items_[i];
    computeBaselineMetrics(item);
    if (item.baselineParticipant) {
      bool& has = item.minorBaselineGroup ? line.hasMinor : line.hasMajor;
      LayoutUnit& ascent = item.minorBaselineGroup ? line.minorAscent : line.majorAscent;
      LayoutUnit& descent = item.minorBaselineGroup ? line.minorDescent : line.majorDescent;
      ascent = has ? gfx::layoutMax(ascent, item.marginAscent) : item.marginAscent;
      descent = has ? gfx::layoutMax(descent, item.marginDescent) : item.marginDescent;
      has = true;
      continue;
    }
    const LayoutUnit outer = item.crossSize + marginCrossSum(item);
    largest = gfx::layoutMax(largest, outer);
    // A stretched item of a single-line container did not get to say what it needs: its intrinsic size is what it would have.
    LayoutUnit intrinsicOuter = outer;
    if (!isColumn_ && item.stretches && willCrossSizeBeContainerCrossSize(item) && item.mainIsInline)
      intrinsicOuter = clampTo(item.crossLimits, item.result->intrinsicBlockSize()) + marginCrossSum(item);
    largestIntrinsic = gfx::layoutMax(largestIntrinsic, intrinsicOuter);
  }
  // What is below 0 counts as nothing (largest starts there).
  const LayoutUnit baselines = gfx::layoutMax(line.hasMajor ? line.majorAscent + line.majorDescent : LayoutUnit(),
                                              line.hasMinor ? line.minorAscent + line.minorDescent : LayoutUnit());
  line.crossSize = gfx::layoutMax(largest, baselines);
  line.intrinsicCrossSize = gfx::layoutMax(largestIntrinsic, baselines);
}

// §9.4 step 9 and 16: `align-content`, wrap-reverse. A single line takes the container's cross size whatever `align-content` says.
void FlexLayoutAlgorithm::alignLines(LayoutUnit finalCross) {
  if (lines_.empty()) return;
  if (!isMultiline_) {
    lines_[0].crossSize = finalCross;
    lines_[0].crossOffset = LayoutUnit();
    return;
  }
  LayoutUnit free = finalCross;
  for (const Line& line : lines_) free -= line.crossSize;
  free -= gapBetweenLines_ * static_cast<int>(lines_.size() - 1);
  const ContentAlign align = resolvedAlignContent(style_);
  LayoutUnit offset = initialContentOffset(free, align, lines_.size(), isWrapReverse_);
  const double step = distributedStep(free, align, lines_.size());
  // In the order of their offsets: wrap-reverse has the last line first.
  for (size_t i = 0; i < lines_.size(); ++i) {
    Line& line = lines_[isWrapReverse_ ? lines_.size() - 1 - i : i];
    line.crossOffset = offset + distributedOffset(step, i);
    offset += line.crossSize + gapBetweenLines_;
    if (align.distribution == ContentDistribution::Stretch) line.crossSize += distributedOffset(step, i + 1) - distributedOffset(step, i);
  }
}

// §9.5: main-axis alignment. Auto margins take the free space first; then `justify-content`. Positions are worked out in the
// logical direction, also in a reversed flow: that decides how fractions round (as measured).
void FlexLayoutAlgorithm::positionItemsInMainAxis(Line& line, LayoutUnit finalMain) {
  LayoutUnit used;
  size_t autoMargins = 0;
  for (size_t i = line.first; i < line.first + line.count; ++i) {
    const Item& item = items_[i];
    used += item.flexedContent + item.mainBorderPadding + marginMainSum(item);
    autoMargins += isColumn_ ? size_t(item.autoBlockStart) + size_t(item.autoBlockEnd) : size_t(item.autoInlineStart) + size_t(item.autoInlineEnd);
  }
  LayoutUnit free = finalMain - used - gapBetweenItems_ * static_cast<int>(line.count - 1);
  const auto itemAt = [&](size_t i) -> Item& { return items_[isReverse_ ? line.first + line.count - 1 - i : line.first + i]; };
  if (free > LayoutUnit() && autoMargins) {
    const double each = static_cast<double>(free.rawValue()) / static_cast<double>(autoMargins);
    size_t k = 0;
    const auto take = [&](bool isAuto, LayoutUnit& margin) {
      if (!isAuto) return;
      margin = distributedOffset(each, k + 1) - distributedOffset(each, k);
      ++k;
    };
    for (size_t i = 0; i < line.count; ++i) {
      Item& item = itemAt(i);
      take(isColumn_ ? item.autoBlockStart : item.autoInlineStart, isColumn_ ? item.margins.blockStart : item.margins.inlineStart);
      take(isColumn_ ? item.autoBlockEnd : item.autoInlineEnd, isColumn_ ? item.margins.blockEnd : item.margins.inlineEnd);
    }
    free = LayoutUnit();
  }
  const ContentAlign justify = resolvedJustifyContent(style_, wd_, isColumn_);
  LayoutUnit position = initialContentOffset(free, justify, line.count, isReverse_);
  const double step = distributedStep(free, justify, line.count);
  for (size_t i = 0; i < line.count; ++i) {
    Item& item = itemAt(i);
    position += isColumn_ ? item.margins.blockStart : item.margins.inlineStart;
    item.mainOffset = position + distributedOffset(step, i);
    position += item.flexedContent + item.mainBorderPadding + (isColumn_ ? item.margins.blockEnd : item.margins.inlineEnd) + gapBetweenItems_;
  }
}

// §9.4 step 11 and §9.6: the final cross size, then where the item goes in its line.
void FlexLayoutAlgorithm::finishItemCross(Line& line, Item& item) {
  const LayoutUnit mainBorderBox = item.flexedContent + item.mainBorderPadding;
  if (item.stretches) {
    const LayoutUnit stretched = clampTo(item.crossLimits, gfx::layoutMax(line.crossSize - marginCrossSum(item), item.crossBorderPadding));
    const bool measuring = measureEverything_ || space_.cacheSlot() == CacheSlot::Measure;
    if (!item.result || item.crossSize != stretched || (item.resultIsMeasure && !measuring) ||
        (measuring && item.resultIsMeasure && childrenDependOnBlockSize(*item.box))) {
      item.result = layoutItem(item, spaceForLayout(item, mainBorderBox, stretched, false));
      item.resultIsMeasure = measuring;
    }
    const LogicalSize size = toLogicalSize(item.result->fragment().size(), wd_.mode);
    item.crossSize = isColumn_ ? size.inlineSize : size.blockSize;
  }
  const LayoutUnit free = line.crossSize - item.crossSize - marginCrossSum(item);
  LayoutUnit offset;
  if (hasAutoCrossMargin(item)) {
    // §8.1: auto margins take what is left, before alignment. Negative space does not go into them.
    const LayoutUnit space = free.clampNegativeToZero();
    bool& startAuto = isColumn_ ? item.autoInlineStart : item.autoBlockStart;
    bool& endAuto = isColumn_ ? item.autoInlineEnd : item.autoBlockEnd;
    LayoutUnit& marginStart = isColumn_ ? item.margins.inlineStart : item.margins.blockStart;
    LayoutUnit& marginEnd = isColumn_ ? item.margins.inlineEnd : item.margins.blockEnd;
    if (startAuto && endAuto) {
      marginStart = space / 2;
      marginEnd = space / 2;
    } else if (startAuto) {
      marginStart = space;
    } else {
      marginEnd = space;
    }
  } else if (item.safeAlignment && free < LayoutUnit()) {
    offset = LayoutUnit();
  } else {
    switch (item.alignment) {
      case ItemPosition::Stretch: offset = isWrapReverse_ ? free : LayoutUnit(); break;
      case ItemPosition::FlexEnd: offset = free; break;
      case ItemPosition::Center: offset = free / 2; break;
      case ItemPosition::Baseline: case ItemPosition::LastBaseline:
        computeBaselineMetrics(item);
        offset = item.minorBaselineGroup ? line.crossSize - line.minorDescent - item.marginAscent : line.majorAscent - item.marginAscent;
        break;
      default: break;
    }
  }
  item.crossOffset = line.crossOffset + offset + marginCrossStart(item);
}

LogicalOffset FlexLayoutAlgorithm::logicalOffsetOf(const Item& item) const {
  const LogicalOffset start = bsp_.startOffset();
  return isColumn_ ? LogicalOffset{start.inlineOffset + item.crossOffset, start.blockOffset + item.mainOffset}
                   : LogicalOffset{start.inlineOffset + item.mainOffset, start.blockOffset + item.crossOffset};
}

// --- The container ---------------------------------------------------------------------------------------------------------

// HTML quirks "the html element fills the viewport", "the body element fills the html element".
LayoutUnit FlexLayoutAlgorithm::defaultBlockSize() const {
  if (!isQuirkyAndFillsViewport(*box_) || space_.availableSize().blockSize == kIndefiniteSize) return kIndefiniteSize;
  const LayoutUnit margins = computePhysicalMargins(style_, space_.marginPaddingPercentageBase()).toLogical(wd_).blockSum();
  return gfx::layoutMax((space_.availableSize().blockSize - margins).clampNegativeToZero(), bsp_.blockSum());
}

LayoutUnit FlexLayoutAlgorithm::clampIntrinsicBlockSize(LayoutUnit intrinsic) const {
  if (shouldApplyBlockSizeContainment(*box_)) {
    const LayoutUnit overriding = overrideIntrinsicContentBlockSize(*box_);
    return bsp_.blockSum() + (overriding != kIndefiniteSize ? overriding : LayoutUnit());
  }
  if (isQuirkyAndFillsViewport(*box_) && logicalHeightLength(style_, LengthKind::Main).isAuto() &&
      space_.availableSize().blockSize != kIndefiniteSize) {
    const LayoutUnit margins = computePhysicalMargins(style_, space_.marginPaddingPercentageBase()).toLogical(wd_).blockSum();
    return gfx::layoutMax(intrinsic, space_.availableSize().blockSize - margins);
  }
  return intrinsic;
}

// §9.5 with `order`, and the alignment baseline a container offers (§8.5): of the items taking part in baseline alignment on its
// startmost line, else of its startmost item. A column looks at the startmost item anyway. Lines and items are in order of their
// offsets but for wrap-reverse and the reverse directions.
std::optional<LayoutUnit> FlexLayoutAlgorithm::baselineOf(const Item& item, bool last) const {
  const PhysicalBoxFragment& fragment = item.result->fragment();
  const LayoutUnit blockOffset = logicalOffsetOf(item).blockOffset;
  if (item.style->writingMode() == wd_.mode) {
    if (const std::optional<LayoutUnit> b = clampedBaseline(item, last)) return blockOffset + *b;
  }
  return blockOffset + synthesizedBaseline(toLogicalSize(fragment.size(), wd_.mode).blockSize, wd_.mode);
}

void FlexLayoutAlgorithm::computeContainerBaselines() {
  if (lines_.empty() || style::containFlags(style_).layout) return;
  const auto baselineOfLine = [&](const Line& line, bool last) -> std::optional<LayoutUnit> {
    if (!isColumn_) {
      // A shared baseline: first the group this kind of baseline belongs to, then the other.
      for (const bool wantMinor : {last, !last}) {
        for (size_t i = line.first; i < line.first + line.count; ++i) {
          const Item& item = items_[i];
          if (!item.baselineParticipant || item.minorBaselineGroup != wantMinor) continue;
          return baselineOf(item, item.alignment == ItemPosition::LastBaseline);
        }
      }
    }
    const bool firstInOrder = last == isReverse_;
    return baselineOf(items_[firstInOrder ? line.first : line.first + line.count - 1], last);
  };
  const Line& startmost = isWrapReverse_ ? lines_.back() : lines_.front();
  const Line& endmost = isWrapReverse_ ? lines_.front() : lines_.back();
  builder_.setBaselines(baselineOfLine(startmost, false), baselineOfLine(endmost, true));
}

void FlexLayoutAlgorithm::addOutOfFlowCandidates(const std::vector<LayoutBox*>& boxes, LayoutUnit totalBlockSize) {
  if (boxes.empty()) return;
  // CSS Flexbox 1 §4.1: as the sole flex item of a container of this size, with its margin box at the alignment edge: which
  // edge is what the static position says, the rest is out-of-flow layout.
  using Edge = StaticPositionEdges;
  const ContentAlign justify = resolvedJustifyContent(style_, wd_, isColumn_);
  enum class Axis : uint8_t { Start, Center, End };
  Axis mainEdge = isReverse_ ? Axis::End : Axis::Start;
  if (justify.distribution == ContentDistribution::SpaceAround || justify.distribution == ContentDistribution::SpaceEvenly ||
      justify.position == ContentPosition::Center) {
    mainEdge = Axis::Center;
  } else if (justify.distribution == ContentDistribution::Default) {
    switch (justify.position) {
      case ContentPosition::FlexEnd: mainEdge = isReverse_ ? Axis::Start : Axis::End; break;
      case ContentPosition::Start: mainEdge = Axis::Start; break;
      case ContentPosition::End: mainEdge = Axis::End; break;
      default: break;
    }
  }
  const LayoutUnit innerInline = (inlineSize_ - bsp_.inlineSum()).clampNegativeToZero();
  const LayoutUnit innerBlock = (totalBlockSize - bsp_.blockSum()).clampNegativeToZero();
  for (LayoutBox* box : boxes) {
    const ItemAlignment alignment = alignmentForItem(style_, box->style(), wd_, isColumn_, isWrapReverse_);
    Axis crossEdge = Axis::Start;
    // wrap-reverse has swapped the named ones already; stretch acts as flex-start.
    if ((alignment.position == ItemPosition::Stretch && isWrapReverse_) || alignment.position == ItemPosition::FlexEnd ||
        alignment.position == ItemPosition::LastBaseline) {
      crossEdge = Axis::End;
    } else if (alignment.position == ItemPosition::Center) {
      crossEdge = Axis::Center;
    }
    const Axis inlineEdge = isColumn_ ? crossEdge : mainEdge;
    const Axis blockEdge = isColumn_ ? mainEdge : crossEdge;
    Edge edges;
    LogicalOffset offset = bsp_.startOffset();
    switch (inlineEdge) {
      case Axis::Start: edges.inlineEdge = Edge::Inline::Start; break;
      case Axis::Center: edges.inlineEdge = Edge::Inline::Center; offset.inlineOffset += innerInline / 2; break;
      case Axis::End: edges.inlineEdge = Edge::Inline::End; offset.inlineOffset += innerInline; break;
    }
    switch (blockEdge) {
      case Axis::Start: edges.blockEdge = Edge::Block::Start; break;
      case Axis::Center: edges.blockEdge = Edge::Block::Center; offset.blockOffset += innerBlock / 2; break;
      case Axis::End: edges.blockEdge = Edge::Block::End; offset.blockOffset += innerBlock; break;
    }
    builder_.addOutOfFlowChildCandidate(BlockNode(box), offset, edges);
  }
}

// CSS Overflow 3 §2.2 and §3: a box that cuts its overflow does so where nothing can be scrolled to, which for a flex container
// depends on its flow: the content of `row-reverse`, `column-reverse` and wrap-reverse grows towards the other side, with
// negative scroll offsets (as in Blink's LayoutFlexibleBox::HasLeftOverflow and HasTopOverflow). BoxFragmentBuilder only knows of
// the writing direction, so in these cases the overflow comes from here, for the in-flow items.
void FlexLayoutAlgorithm::computeReversedScrollableOverflow(LayoutUnit totalBlockSize) {
  const bool clipsX = style_.overflowX() != style::EOverflow::Visible, clipsY = style_.overflowY() != style::EOverflow::Visible;
  if ((!clipsX && !clipsY) || box_->isView() || overflowPropagatesToViewport(*box_)) return;
  const bool flipsInline = (!isColumn_ && isReverse_) || (isColumn_ && isWrapReverse_);
  const bool flipsBlock = (isColumn_ && isReverse_) || (!isColumn_ && isWrapReverse_);
  if (!flipsInline && !flipsBlock) return;
  bool hasLeft = wd_.isHorizontal() ? !wd_.isLtr() : wd_.isFlippedBlocks();
  bool hasTop = !wd_.isHorizontal() && wd_.isInlineReversedPhysically();
  if (flipsInline) (wd_.isHorizontal() ? hasLeft : hasTop) ^= true;
  if (flipsBlock) (wd_.isHorizontal() ? hasTop : hasLeft) ^= true;

  const PhysicalSize size = toPhysicalSize({inlineSize_, totalBlockSize}, wd_.mode);
  const WritingModeConverter converter(wd_, size);
  const PhysicalBoxStrut borders = borders_.toPhysical(wd_), padding = padding_.toPhysical(wd_);
  const PhysicalRect paddingBox{{borders.left, borders.top},
                                {(size.width - borders.horizontalSum()).clampNegativeToZero(),
                                 (size.height - borders.verticalSum()).clampNegativeToZero()}};
  const auto cut = [&](const PhysicalRect& r) {
    LayoutUnit left = r.x(), top = r.y(), right = r.right(), bottom = r.bottom();
    if (hasLeft) right = gfx::layoutMin(right, paddingBox.right());
    else left = gfx::layoutMax(left, paddingBox.x());
    if (hasTop) bottom = gfx::layoutMin(bottom, paddingBox.bottom());
    else top = gfx::layoutMax(top, paddingBox.y());
    return PhysicalRect{{left, top}, {(right - left).clampNegativeToZero(), (bottom - top).clampNegativeToZero()}};
  };
  PhysicalRect overflow = paddingBox;
  std::optional<PhysicalRect> inflow;
  for (const Item& item : items_) {
    const PhysicalBoxFragment& fragment = item.result->fragment();
    const LogicalOffset relative = computeRelativeOffset(*item.style, wd_, childPercent_);
    const PhysicalOffset at = converter.toPhysical(logicalOffsetOf(item) + relative, fragment.size());
    PhysicalRect own = fragment.scrollableOverflow();
    if (item.style->overflowX() != style::EOverflow::Visible) { own.offset.left = LayoutUnit(); own.size.width = fragment.size().width; }
    if (item.style->overflowY() != style::EOverflow::Visible) { own.offset.top = LayoutUnit(); own.size.height = fragment.size().height; }
    PhysicalRect rect{at, fragment.size()};
    rect.uniteEvenIfEmpty(own.moved(at));
    overflow.uniteEvenIfEmpty(cut(rect));
    const PhysicalBoxStrut margins = item.margins.toPhysical(wd_);
    const PhysicalOffset plain = converter.toPhysical(logicalOffsetOf(item), fragment.size());
    const PhysicalRect marginBox{{plain.left - margins.left, plain.top - margins.top},
                                 {fragment.size().width + margins.horizontalSum(), fragment.size().height + margins.verticalSum()}};
    if (inflow) inflow->uniteEvenIfEmpty(marginBox);
    else inflow = marginBox;
  }
  if (inflow && isScrollContainerAfterPropagation(*box_)) {
    const PhysicalRect withPadding{{inflow->x() - padding.left, inflow->y() - padding.top},
                                   {inflow->size.width + padding.horizontalSum(), inflow->size.height + padding.verticalSum()}};
    overflow.uniteEvenIfEmpty(cut(withPadding));
  }
  builder_.setScrollableOverflow(overflow);
}

// Adds what is in flow to the fragment. In a fragmentation context (CSS Fragmentation 3 §3, the basic form) a row of a row
// container or an item of a column one stays in one piece: the fragment takes as many of them as fit, and the break token says
// how far the next fragment of the container starts in the unbroken one.
RefPtr<const LayoutResult> FlexLayoutAlgorithm::finish(LayoutUnit totalBlockSize, const std::vector<LayoutBox*>& outOfFlow) {
  struct Unit {
    size_t first, count;
    LayoutUnit blockStart, blockEnd;
    bool forcedBreakBefore, forcedBreakAfter;
  };
  const auto isForced = [](style::EBreak b) {
    switch (b) {
      case style::EBreak::Column: case style::EBreak::Page: case style::EBreak::Always: case style::EBreak::All:
      case style::EBreak::Left: case style::EBreak::Right: case style::EBreak::Recto: case style::EBreak::Verso:
        return true;
      default:
        return false;
    }
  };
  const auto addItem = [&](const Item& item, LayoutUnit fragmentStart) {
    const LogicalOffset relative = computeRelativeOffset(*item.style, wd_, childPercent_);
    LogicalOffset offset = logicalOffsetOf(item) + relative;
    offset.blockOffset -= fragmentStart;
    builder_.addResult(*item.result, offset, &item.margins, relative);
  };
  const LayoutUnit consumed = token_ ? token_->consumedBlockSize() : LayoutUnit();
  if (!involvedInBlockFragmentation(space_) || space_.fragmentainerBlockSize() < LayoutUnit()) {
    for (const Item& item : items_) addItem(item, LayoutUnit());
    addOutOfFlowCandidates(outOfFlow, totalBlockSize);
    builder_.setFragmentBlockSize(totalBlockSize);
    return builder_.toBoxFragment();
  }
  std::vector<Unit> units;
  const auto unitOf = [&](size_t first, size_t count) {
    Unit u{first, count, LayoutUnit::max(), LayoutUnit::min(), false, false};
    for (size_t i = first; i < first + count; ++i) {
      const Item& item = items_[i];
      const LogicalOffset offset = logicalOffsetOf(item);
      const LayoutUnit block = toLogicalSize(item.result->fragment().size(), wd_.mode).blockSize;
      u.blockStart = gfx::layoutMin(u.blockStart, offset.blockOffset - item.margins.blockStart);
      u.blockEnd = gfx::layoutMax(u.blockEnd, offset.blockOffset + block + item.margins.blockEnd);
      u.forcedBreakBefore = u.forcedBreakBefore || isForced(item.style->breakBefore());
      u.forcedBreakAfter = u.forcedBreakAfter || isForced(item.style->breakAfter());
    }
    return u;
  };
  for (const Line& line : lines_) {
    if (isColumn_) {
      for (size_t i = line.first; i < line.first + line.count; ++i) units.push_back(unitOf(i, 1));
    } else {
      units.push_back(unitOf(line.first, line.count));
    }
  }
  std::sort(units.begin(), units.end(), [](const Unit& a, const Unit& b) { return a.blockStart < b.blockStart; });
  const LayoutUnit spaceLeft = fragmentainerSpaceLeft(space_, LayoutUnit());
  std::optional<LayoutUnit> nextStart;
  bool placedAny = false;
  for (size_t u = 0; u < units.size(); ++u) {
    const Unit& unit = units[u];
    // What an earlier fragment has shown starts before the break: no break goes between pieces that start in the same place.
    if (token_ && unit.blockStart < consumed) continue;
    if (placedAny && unit.blockStart > consumed && unit.blockStart > units[u - 1].blockStart) {
      const bool forced = unit.forcedBreakBefore || units[u - 1].forcedBreakAfter;
      if (forced || unit.blockEnd - consumed > spaceLeft) {
        nextStart = unit.blockStart;
        break;
      }
    }
    for (size_t i = unit.first; i < unit.first + unit.count; ++i) addItem(items_[i], consumed);
    placedAny = true;
  }
  const unsigned sequence = token_ ? token_->sequenceNumber() : 0;
  builder_.setFragmentIndex(sequence);
  builder_.setIsFirstForNode(!token_);
  builder_.setConsumedBlockSize(consumed);
  if (!token_) addOutOfFlowCandidates(outOfFlow, totalBlockSize);
  if (nextStart) {
    builder_.setFragmentBlockSize(*nextStart - consumed);
    builder_.setIsLastForNode(false);
    BlockBreakToken::Init init;
    init.box = box_;
    init.consumedBlockSize = *nextStart;
    init.sequenceNumber = sequence + 1;
    builder_.setBreakToken(BlockBreakToken::create(std::move(init)));
  } else {
    builder_.setFragmentBlockSize((totalBlockSize - consumed).clampNegativeToZero());
  }
  return builder_.toBoxFragment();
}

RefPtr<const LayoutResult> FlexLayoutAlgorithm::layout() {
  forgetDirtyItems();
  std::vector<LayoutBox*> outOfFlow;
  const std::vector<LayoutBox*> children = orderedChildren(&outOfFlow);
  items_.reserve(children.size());
  for (LayoutBox* child : children) items_.push_back(makeItem(*child));
  // §9.3 and the line break length: with `height: auto` a column has none, unless max-height makes one.
  breakIntoLines(mainAxisContentExtent(LayoutUnit::max()));
  LayoutUnit crossSum, columnMainExtent;
  for (Line& line : lines_) {
    resolveFlexibleLengths(line);
    for (size_t i = line.first; i < line.first + line.count; ++i) layoutItemForCrossSize(items_[i]);
    computeLineCrossSize(line);
    if (isColumn_) {
      LayoutUnit extent = gapBetweenItems_ * static_cast<int>(line.count - 1);
      for (size_t i = line.first; i < line.first + line.count; ++i) {
        const Item& item = items_[i];
        extent += item.flexedContent + item.mainBorderPadding + marginMainSum(item);
      }
      columnMainExtent = gfx::layoutMax(columnMainExtent, extent);
    } else {
      crossSum += line.intrinsicCrossSize;
    }
  }
  if (!isColumn_ && lines_.size() > 1) crossSum += gapBetweenLines_ * static_cast<int>(lines_.size() - 1);
  LayoutUnit intrinsicBlockSize = bsp_.blockStart + (isColumn_ ? columnMainExtent : crossSum) + bsp_.blockEnd;
  intrinsicBlockSize = clampIntrinsicBlockSize(intrinsicBlockSize);
  const LayoutUnit totalBlockSize = computeBlockSizeForFragment(space_, node_, bp_, intrinsicBlockSize, inlineSize_);
  builder_.setIntrinsicBlockSize(intrinsicBlockSize);

  const LayoutUnit innerBlock = (totalBlockSize - bsp_.blockSum()).clampNegativeToZero();
  const LayoutUnit finalCross = isColumn_ ? childAvailable_.inlineSize : innerBlock;
  const LayoutUnit finalMain = isColumn_ ? innerBlock : childAvailable_.inlineSize;
  alignLines(finalCross);
  for (Line& line : lines_) {
    positionItemsInMainAxis(line, finalMain);
    for (size_t i = line.first; i < line.first + line.count; ++i) finishItemCross(line, items_[i]);
  }
  computeContainerBaselines();

  // Whether another block size around this box changes the result: through its own size. Its items see this box's size only.
  const bool ownDependency = hasPercentOrStretch(logicalHeightLength(style_, LengthKind::Main)) ||
                             hasPercentOrStretch(logicalHeightLength(style_, LengthKind::Min)) ||
                             hasPercentOrStretch(logicalHeightLength(style_, LengthKind::Max)) || isQuirkyAndFillsViewport(*box_);
  if (ownDependency) builder_.setHasDescendantThatDependsOnPercentageBlockSize();
  computeReversedScrollableOverflow(totalBlockSize);
  RefPtr<const LayoutResult> result = finish(totalBlockSize, outOfFlow);
  // A real layout of this box is the last of its passes for now. The memo is for the passes around it.
  if (space_.cacheSlot() != CacheSlot::Measure) {
    if (auto* memo = dynamic_cast<FlexMeasureMemo*>(box_->algorithmData())) memo->items.clear();
  }
  return result;
}

// --- §9.9: intrinsic sizes ------------------------------------------------------------------------------------------------------

// Chrome's algorithm, where the plain spec (§9.9.1) would have flex fractions: the contributions, with an item of a definite flex
// basis that cannot grow held at its hypothetical main size from above and one that cannot shrink from below.
MinMaxSizesResult FlexLayoutAlgorithm::computeMinMaxSizes(MinMaxSizesType type) {
  forgetDirtyItems();
  if (isColumn_ && isMultiline_) return computeMinMaxOfMultilineColumn(type);
  MinMaxSizes sizes;
  bool dependsOnBlockConstraints = false;
  size_t count = 0;
  for (LayoutBox* child : orderedChildren(nullptr)) {
    ++count;
    const Item item = makeItem(*child);
    MinMaxSizesResult contribution = item.node.computeMinMaxSizes(wd_.mode, type, spaceForIntrinsicInlineSize(item));
    dependsOnBlockConstraints = dependsOnBlockConstraints || contribution.dependsOnBlockConstraints;
    // A stretched item with a ratio has its size from the cross size (§9.2 part B), which depends on this box's block size. So
    // does the answer: also when that block size is not definite this time.
    if (!isColumn_ && ratioOf(item).has && isAutoLike(isHorizontalFlow_ ? item.style->width() : item.style->height())) {
      if (willCrossSizeBeContainerCrossSize(item)) {
        const LayoutUnit fromRatio = item.hypotheticalContent + item.mainBorderPadding;
        contribution.sizes = {fromRatio, fromRatio};
      }
      if (item.stretches || (isHorizontalFlow_ ? item.style->height() : item.style->width()).hasPercent()) dependsOnBlockConstraints = true;
    }
    const LayoutUnit margins = computeMarginsInContainer(*item.style, LayoutUnit(), wd_).inlineSum();
    if (isColumn_) {
      sizes.encompass({contribution.sizes.minSize + margins, contribution.sizes.maxSize + margins});
      continue;
    }
    // Only a flex basis that is a length holds the item: one that comes from content or a keyword does not, as measured.
    const Length& flexBasis = item.style->flexBasis();
    const bool basisIsLength = flexBasis.isFixed() || (flexBasis.isCalculated() && !flexBasis.hasPercent());
    const LayoutUnit hypothetical = item.hypotheticalContent + item.mainBorderPadding;
    const auto held = [&](LayoutUnit v) {
      if (!basisIsLength) return v;
      if (item.grow == 0) v = gfx::layoutMin(v, hypothetical);
      if (item.shrink == 0) v = gfx::layoutMax(v, hypothetical);
      return v;
    };
    sizes.maxSize += held(contribution.sizes.maxSize) + margins;
    if (isMultiline_) sizes.minSize = gfx::layoutMax(sizes.minSize, contribution.sizes.minSize + margins);
    else sizes.minSize += held(contribution.sizes.minSize) + margins;
  }
  if (!isColumn_ && count > 1) {
    const LayoutUnit gaps = gapBetweenItems_ * static_cast<int>(count - 1);
    sizes.maxSize += gaps;
    if (!isMultiline_) sizes.minSize += gaps;
  }
  sizes.maxSize = gfx::layoutMax(sizes.maxSize, sizes.minSize);
  // Negative margins can make it come out below zero.
  sizes.encompass({LayoutUnit(), LayoutUnit()});
  sizes += bsp_.inlineSum();
  return {sizes, dependsOnBlockConstraints};
}

// The max-content size of a column that wraps: lay it out with the largest max-content contribution of its items as the inline
// size they have available, and add up the lines. Its min-content size is the largest min-content contribution.
MinMaxSizesResult FlexLayoutAlgorithm::computeMinMaxOfMultilineColumn(MinMaxSizesType type) {
  MinMaxSizes largest;
  const std::vector<LayoutBox*> children = orderedChildren(nullptr);
  for (LayoutBox* child : children) {
    Item probe;
    probe.box = child;
    probe.node = BlockNode(child);
    probe.style = &child->style();
    const MinMaxSizesResult contribution = probe.node.computeMinMaxSizes(wd_.mode, type, spaceForIntrinsicInlineSize(probe));
    const LayoutUnit margins = computeMarginsInContainer(*probe.style, LayoutUnit(), wd_).inlineSum();
    largest.encompass({contribution.sizes.minSize + margins, contribution.sizes.maxSize + margins});
  }
  measureEverything_ = true;
  childAvailable_.inlineSize = largest.maxSize;
  items_.reserve(children.size());
  for (LayoutBox* child : children) items_.push_back(makeItem(*child));
  breakIntoLines(mainAxisContentExtent(LayoutUnit::max()));
  LayoutUnit sumOfLines;
  for (Line& line : lines_) {
    resolveFlexibleLengths(line);
    LayoutUnit crossSize;
    for (size_t i = line.first; i < line.first + line.count; ++i) {
      Item& item = items_[i];
      const RefPtr<const LayoutResult> result = layoutItem(item, spaceForLayout(item, item.flexedContent + item.mainBorderPadding, std::nullopt, true));
      crossSize = gfx::layoutMax(crossSize, toLogicalSize(result->fragment().size(), wd_.mode).inlineSize + marginCrossSum(item));
    }
    sumOfLines += crossSize;
  }
  if (lines_.size() > 1) sumOfLines += gapBetweenLines_ * static_cast<int>(lines_.size() - 1);
  MinMaxSizes sizes{largest.minSize, gfx::layoutMax(sumOfLines, largest.minSize)};
  sizes.encompass({LayoutUnit(), LayoutUnit()});
  sizes += bsp_.inlineSum();
  // Where the lines break depends on the block size.
  return {sizes, true};
}

}  // namespace

RefPtr<const LayoutResult> layoutFlex(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken* token) {
  return FlexLayoutAlgorithm(node, space, token, FlexLayoutAlgorithm::Mode::Layout).layout();
}

MinMaxSizesResult computeMinMaxSizesFlex(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType type) {
  LayoutBox& box = *node.box();
  if (auto* memo = dynamic_cast<FlexMeasureMemo*>(box.algorithmData())) {
    // Whatever cleared the box's cache of this type (a change below it) makes these stale as well.
    std::vector<FlexMeasureMemo::IntrinsicEntry>& entries = memo->intrinsic;
    if (!box.cachedMinMaxSizes(type)) {
      std::erase_if(entries, [&](const FlexMeasureMemo::IntrinsicEntry& e) { return e.type == type; });
    }
    for (const FlexMeasureMemo::IntrinsicEntry& e : entries) {
      if (e.type == type && e.space == space) return e.result;
    }
  }
  const MinMaxSizesResult result = FlexLayoutAlgorithm(node, space, nullptr, FlexLayoutAlgorithm::Mode::Intrinsic).computeMinMaxSizes(type);
  std::vector<FlexMeasureMemo::IntrinsicEntry>& entries = measureMemoOf(box)->intrinsic;
  if (entries.size() >= 2 * FlexMeasureMemo::kEntriesPerItem) entries.erase(entries.begin());
  entries.push_back({type, space, result});
  return result;
}

}  // namespace web::layout
