// The grid layout algorithm's working state (CSS Grid 2 §12, after Blink's GridLayoutAlgorithm). One GridNode per grid
// container; a subgrid has a node in the tree of the grid whose tracks it shares (§9), so that its items take part in
// sizing those tracks. Used only inside src/layout/grid. Owned by layout-grid.
#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "layout/fragment/box_fragment_builder.h"
#include "layout/fragment/break_token.h"
#include "layout/grid/grid_placement.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"

namespace web::layout {

class GridNode;
struct GridAxisState;
struct GridBoxData;

// §12.4: what a track's sizing functions say, and the state of the algorithm on it.
struct GridTrack {
  using Kind = style::GridTrackBreadth::Kind;
  Kind minKind = Kind::Auto, maxKind = Kind::Auto;
  bool isFitContent = false, isCollapsed = false, infinitelyGrowable = false;
  float flexFactor = 0;
  LayoutUnit baseSize;
  LayoutUnit growthLimit = kIndefiniteSize;      // infinity until something limits it
  LayoutUnit fitContentLimit = kIndefiniteSize;  // the argument of fit-content()
  LayoutUnit plannedIncrease = kIndefiniteSize, itemIncurredIncrease;
  bool hasFlexMax() const { return maxKind == Kind::Flex; }
  bool hasFixedMax() const { return maxKind == Kind::Length; }
  bool hasIntrinsicMin() const { return minKind != Kind::Length; }
  bool hasAutoMin() const { return minKind == Kind::Auto; }
  bool hasMinOrMaxContentMin() const { return minKind == Kind::MinContent || minKind == Kind::MaxContent; }
  bool hasMaxContentMin() const { return minKind == Kind::MaxContent; }
  bool hasIntrinsicMax() const { return maxKind == Kind::Auto || maxKind == Kind::MinContent || maxKind == Kind::MaxContent; }
  bool hasMaxContentOrAutoMax() const { return maxKind == Kind::MaxContent || maxKind == Kind::Auto; }
  bool hasAutoMax() const { return maxKind == Kind::Auto; }
  void increaseBaseSize(LayoutUnit v) {
    baseSize = v;
    if (growthLimit != kIndefiniteSize && growthLimit < baseSize) growthLimit = baseSize;
  }
};

// §11: alignment of an item in its area in one axis.
enum class GridAxisEdge : uint8_t { Start, Center, End, Baseline };
enum class GridSizingConstraint : uint8_t { Layout, MinContent, MaxContent };
// §12.5: the kinds of contribution, in the order the steps use them, and free space for §12.6 and §12.8.
enum class GridContribution : uint8_t { IntrinsicMinimums, ContentBasedMinimums, MaxContentMinimums, IntrinsicMaximums, MaxContentMaximums, FreeSpace };

struct GridItem {
  LayoutBox* box = nullptr;
  const style::ComputedStyle* style = nullptr;
  WritingDirectionMode wd;
  GridArea area;
  bool parallel = true;           // its inline axis runs along the grid's inline axis
  bool hasRatio = false;
  GridAxisEdge edge[2] = {GridAxisEdge::Start, GridAxisEdge::Start};
  bool safe[2] = {false, false};  // §11: overflow alignment; auto margins are safe
  AutoSizeBehavior autoBehavior[2] = {AutoSizeBehavior::FitContent, AutoSizeBehavior::FitContent};
  bool lastBaseline[2] = {false, false};
  bool majorBaseline[2] = {true, true};
  // What it measured in its inline axis, and with which size of its area in the other axis: it does not change while the grid is
  // being laid out. With min- and max-content sizes that go by the block size a box cannot cache them itself, and each pass of
  // each level of nesting would ask again.
  std::optional<MinMaxSizesResult> inlineSizes;
  LayoutUnit inlineSizesCrossArea = kIndefiniteSize;
  GridNode* subgrid = nullptr;    // set when subgridded in an axis
  bool subgridded[2] = {false, false};  // in the axes of this grid
  const GridSpan& span(GridAxis a) const { return area.span(a); }
  bool isSubgriddedIn(GridAxis a) const { return subgridded[axisIndex(a)]; }
  bool isBaselineAligned(GridAxis a) const { return edge[axisIndex(a)] == GridAxisEdge::Baseline; }
};

// An item taking part in sizing the tracks of an axis: of the grid itself, or of a subgrid sharing that axis (§9). No item is the
// edge of a subgrid.
struct GridSizingItem {
  GridNode* owner = nullptr;
  GridItem* item = nullptr;
  GridAxis ownerAxis = GridAxis::Columns;  // the axis in the owner's terms
  GridSpan span;                           // in the sizing grid's tracks
  LayoutUnit extraStart, extraEnd;         // §9: subgrid margin, border, padding and half gap differences
  bool isReversed = false;                 // the owner's axis runs against the sizing grid's
  bool spansAutoMin = false, spansFlex = false, spansIntrinsic = false;
  bool dependsOnRows = false;              // what it measured along the inline axis went by the rows
  const GridAxisState* sizing = nullptr;
  // What this pass has measured already.
  std::optional<MinMaxSizes> inlineSizes;
  std::optional<LayoutUnit> blockSize;
  LayoutUnit extraSum() const { return extraStart + extraEnd; }
};

struct GridAxisState {
  GridAxisDefinition definition;
  int startOffset = 0, trackCount = 0;
  LayoutUnit gutter;                 // the used gap
  std::vector<GridTrack> tracks;     // empty for a subgridded axis
  std::vector<char> occupied;        // auto-fit: whether an item is in the track (§7.2.3.2)
  // Geometry: track starts in the border box of the grid and track sizes, indefinite until known. Includes gaps, content
  // alignment and, for a subgridded axis, what §9 makes of the parent's tracks.
  std::vector<LayoutUnit> offsets, sizes;
  LayoutUnit endOffset;              // the end of the last track that takes room
  LayoutUnit fullGutter;             // the gap with what content alignment adds
  std::vector<int> lastIndefinite;   // the last indefinite track at or before each track, -1 when none
  // Baselines of the tracks (Box Alignment 3 §9): the first-baseline group at the start, the last-baseline group at the end.
  std::vector<FontHeight> majorBaselines, minorBaselines;
  bool hasBaselineItems = false;
  bool isSubgridded() const { return definition.subgridded; }
  bool hasGeometry() const { return static_cast<int>(sizes.size()) == trackCount; }
};

// CSS Grid 2 §13 and CSS Fragmentation 3: the part of a grid one fragment holds. Offsets "in the flow" run through the
// fragmentainers one after another (fragment n begins at `flowStart`); a row is in the flow at its offset in the unfragmented
// grid plus `adjust`, which breaks change: a row pushed to the next fragmentainer, a gap cut off at a break. The flow and the
// block size of the box (`consumed` of it before this fragment) part ways once content overflows a box that has ended.
struct GridFragmentPlan {
  unsigned index = 0;
  LayoutUnit consumed, flowStart, adjust;
  LayoutUnit end;                 // the end of the fragmentainer, in the flow
  int firstRow = 0, endRow = 0;   // the rows that start in this fragment
  LayoutUnit nextAdjust;          // `adjust` for the rows from endRow on
  bool forcedBreak = false;
  std::vector<std::pair<GridItem*, RefPtr<const BlockBreakToken>>> resumed;  // items going on from the fragment before
  std::vector<RefPtr<const RefCountedBase>> itemTokens;                       // items going on in the next one
  LayoutUnit toLocal(LayoutUnit unfragmented) const { return unfragmented + adjust - flowStart; }
  bool holdsRow(int row) const { return row >= firstRow && row < endRow; }
};

class GridNode {
 public:
  GridNode(const BlockNode&, GridNode* parent, GridItem* parentItem);
  ~GridNode();
  GridNode(const GridNode&) = delete;
  GridNode& operator=(const GridNode&) = delete;

  // Metrics that come from a space; a subgrid changes spaces while its parent works, see ScopedSpace.
  enum class SpaceMode : uint8_t { Layout, Intrinsic, Provisional };
  void setSpace(const ConstraintSpace&, SpaceMode);
  void build();
  RefPtr<const LayoutResult> layout(const BlockBreakToken* = nullptr);
  MinMaxSizesResult computeIntrinsicSizes();

  // Where an item's baseline is in the axis of its sizing grid, margins and the extra of subgrids in.
  struct ItemBaseline {
    LayoutUnit ascent, descent;
    bool major = true;
  };
  ItemBaseline measuredBaseline(GridSizingItem&, bool isFinal = false);
  LayoutUnit contribution(GridSizingItem&, GridContribution, GridSizingConstraint, const GridAxisState& sizing);

  struct Metrics {
    const ConstraintSpace* space = nullptr;
    BoxStrut borders, padding, scrollbars, bp, bsp;
    LayoutUnit inlineSize = kIndefiniteSize;
    LogicalSize available, minAvailable, maxAvailable;  // of the content box; indefinite when not known
  };
  Metrics& metrics() { return m_; }
  LayoutBox* box() const { return node_.box(); }

 private:
  // grid_layout_algorithm.cpp
  const style::ComputedStyle& style() const { return node_.style(); }
  LayoutUnit available(GridAxis a) const { return a == GridAxis::Columns ? m_.available.inlineSize : m_.available.blockSize; }
  LayoutUnit minAvailable(GridAxis a) const { return a == GridAxis::Columns ? m_.minAvailable.inlineSize : m_.minAvailable.blockSize; }
  LayoutUnit maxAvailable(GridAxis a) const { return a == GridAxis::Columns ? m_.maxAvailable.inlineSize : m_.maxAvailable.blockSize; }
  GridAxisState& axis(GridAxis a) { return axes_[axisIndex(a)]; }
  const GridAxisState& axis(GridAxis a) const { return axes_[axisIndex(a)]; }
  LayoutUnit bspStart(GridAxis a) const { return a == GridAxis::Columns ? m_.bsp.inlineStart : m_.bsp.blockStart; }
  void collectChildren();
  void initExplicitGrid(GridAxis);
  int computeAutoRepetitions(GridAxis, const style::GridTrackList&) const;
  void runPlacement();
  void initItem(GridItem&);
  void buildSubgrids();
  void computeGeometry(LayoutUnit* intrinsicBlockSize);
  LayoutUnit computeBlockSize(LayoutUnit intrinsicBlockSize) const;
  LayoutUnit computeGutter(GridAxis) const;
  void initAxis(GridAxis);
  void completeAxis(GridAxis, GridSizingConstraint, bool* needsAdditionalPass);
  void prepareSubgrid(GridItem&);
  void placeItems(BoxFragmentBuilder&);
  void measureContainerBaselines(BoxFragmentBuilder&);
  LayoutUnit itemOffsetInArea(const GridItem&, GridAxis, LogicalSize area, const PhysicalBoxFragment&, const BoxStrut& margins) const;
  LayoutUnit containerBaseline(const GridItem&, const PhysicalBoxFragment&, bool isLast) const;
  LayoutUnit synthesizedBaseline(WritingDirectionMode, LayoutUnit size) const;
  void setContainerBaselines(BoxFragmentBuilder&, std::optional<LayoutUnit> first, std::optional<LayoutUnit> last) const;
  void placeOutOfFlow(BoxFragmentBuilder&);
  LogicalRect outOfFlowArea(const LayoutBox&, LogicalSize borderBoxSize) const;
  void layoutInArea(BoxFragmentBuilder&, const OutOfFlowCandidate&, const LogicalRect& area);
  RefPtr<const LayoutResult> finishResult(BoxFragmentBuilder&, const std::function<void(BoxFragmentBuilder&)>& fill);
  std::unique_ptr<GridLayoutData> makeLayoutData() const;

  // grid_fragmentation.cpp (§13)
  bool fragments() const;
  void planFragment(const BlockBreakToken*);
  LayoutUnit monolithicEnd(GridItem&, LayoutUnit rowStart);
  bool outOfFlowInThisFragment(const LayoutBox&) const;
  std::optional<LayoutUnit> itemFragmentainerOffset(const GridItem&, LayoutUnit localBlockOffset) const;
  void finishFragment(BoxFragmentBuilder&, LayoutUnit intrinsicBlockSize);
  bool restoreFragmentGeometry(const BlockBreakToken*, LayoutUnit* intrinsicBlockSize);
  void storeFragmentGeometry(LayoutUnit intrinsicBlockSize);

  // grid_track_sizing.cpp (§12)
  void initTracks(GridAxis);
  void cacheInitialGeometry(GridAxis);
  void cacheFinalGeometry(GridAxis, GridSizingConstraint);
  void deriveGeometryFromParent(GridAxis);
  void sizeTracks(GridAxis, GridSizingConstraint, bool* needsAdditionalPass);
  LayoutUnit totalTrackSize(const GridAxisState&) const;
  int nonCollapsedTrackCount(const GridAxisState&) const;
  LayoutUnit determineFreeSpace(GridAxis, GridSizingConstraint) const;
  void resolveIntrinsicTrackSizes(GridAxis, GridSizingConstraint, std::vector<GridSizingItem>&);
  void accommodateItems(GridAxis, GridContribution, GridSizingItem**, GridSizingItem**, bool spanningFlex, GridSizingConstraint);
  void maximizeTracks(GridAxis, GridSizingConstraint);
  void expandFlexibleTracks(GridAxis, GridSizingConstraint, std::vector<GridSizingItem>&);
  void stretchAutoTracks(GridAxis, GridSizingConstraint);
  void computeBaselines(GridAxis, std::vector<GridSizingItem>&, bool isFinal);
  void finalizeBaselines(GridAxis);

  // grid_items.cpp
  std::vector<GridSizingItem> collectSizingItems(GridAxis);
  void appendSizingItems(GridAxis, const GridAxisState& sizing, int offset, bool reversed, LayoutUnit startExtra, LayoutUnit endExtra,
                         std::vector<GridSizingItem>&);
  MinMaxSizes itemInlineSizes(GridSizingItem&);
  LayoutUnit itemBlockSize(GridSizingItem&);
  RefPtr<const LayoutResult> measureItem(GridSizingItem&);
  ItemBaseline baselineOf(const GridItem&, GridAxis, const PhysicalBoxFragment&, const BoxStrut& margins) const;
  // Without a fragmentainer offset the item is laid out as one piece; with one, in the fragmentation context of the grid.
  ConstraintSpace itemSpace(const GridItem&, CacheSlot, LogicalSize area, LogicalSize fixed,
                            std::optional<LayoutUnit> fragmentainerOffset = std::nullopt) const;
  ConstraintSpace measureSpace(const GridItem&, GridAxis, std::optional<LayoutUnit> fixedInline) const;
  ConstraintSpace layoutSpace(const GridItem&, LogicalSize area) const;
  LayoutUnit spanSize(GridAxis, const GridSpan&) const;
  LogicalSize areaSize(const GridItem&) const;
  LogicalSize finalAreaSize(const GridItem&) const;
  BoxStrut itemMargins(const GridItem&, LayoutUnit inlineBase) const;
  void syncSubgridCache(GridItem&, CacheSlot);
  WritingMode baselineModeOf(const GridItem&, GridAxis) const;
  // The axis of this (sub)grid along an axis of its parent, and whether it runs the other way.
  GridAxis axisForParentAxis(GridAxis parentAxis) const;
  GridAxis parentAxisFor(GridAxis own) const;
  bool isReversedAgainstParent(GridAxis own) const;
  LayoutUnit subgridStartEdge(GridAxis) const;
  LayoutUnit subgridEndEdge(GridAxis) const;

  BlockNode node_;
  GridNode* parent_;
  GridItem* parentItem_;
  WritingDirectionMode wd_;
  Metrics m_;
  ConstraintSpace spaceStorage_;       // a subgrid's space while its parent works
  std::vector<GridItem> items_;
  std::vector<LayoutBox*> outOfFlow_;
  std::vector<std::unique_ptr<GridNode>> subgrids_;
  GridAxisState axes_[2];
  GridBoxData* boxData_ = nullptr;
  bool built_ = false;
  bool dependsOnBlockConstraints_ = false;
  LayoutUnit blockSize_ = kIndefiniteSize;
  std::optional<GridFragmentPlan> plan_;  // laid out in pieces (§13)
  unsigned geometryGeneration_ = 0;       // which stored geometry this layout goes by, 0 for its own
};

// What a grid keeps on its box between layouts. `subgridNode` is what its parent passes to a subgrid while it lays it out (§9);
// the rest says what was made of the track lists, for resolved values (§7.2.6).
//
// It also holds what a box cannot: min- and max-content sizes that go by the block size, per block size, and more than one result of
// measuring. Nested grids ask for each with two different spaces at every level (§12.1 runs twice, once with the rows unknown): with
// one entry that is a miss each time, and the work doubles per level.
struct GridBoxData final : LayoutAlgorithmData {
  GridNode* subgridNode = nullptr;
  std::vector<LayoutUnit> lastGeometry, lastMeasureGeometry;
  int startOffset[2] = {0, 0};
  int autoRepetitions[2] = {0, 0};
  struct IntrinsicEntry {
    bool valid = false;
    LayoutUnit availableBlock, percentBlock;
    bool isFixedBlock = false;
    AutoSizeBehavior blockAuto = AutoSizeBehavior::FitContent;
    MinMaxSizesResult contents;  // without borders and padding, as on the box
  };
  IntrinsicEntry intrinsic[2];  // with no block size known, and with the last one known
  RefPtr<const LayoutResult> measures[2];
  int nextMeasure = 0;
  // §13: where the fragment after each of the last few break tokens of the grid begins. A BlockBreakToken has no room for
  // what an algorithm needs to go on (Blink's BlockBreakTokenData); its own child tokens are the items that broke.
  struct Resume {
    RefPtr<const BlockBreakToken> token;
    int row = 0;
    LayoutUnit adjust, flowStart;
    unsigned generation = 0;  // of the geometry the fragment went by
  };
  std::vector<Resume> resumes;
  // The tracks as the first fragment sized them, for the fragments after it (Blink keeps its sizing tree in the break token):
  // sizing them again for each fragment would take time in proportion to items times fragments.
  struct FragmentGeometry {
    unsigned generation = 0;
    LogicalSize available, percentage;  // of the space
    GridAxisState axes[2];
    LogicalSize contentAvailable, minAvailable, maxAvailable;
    LayoutUnit intrinsicBlockSize, blockSize;
  };
  std::optional<FragmentGeometry> fragmentGeometry;
  unsigned fragmentGeneration = 0;
};

// Grid 2 §9: whether a grid item is a subgrid at all (no independent formatting context forced on it).
bool canBeSubgrid(const LayoutBox&);
GridBoxData* gridBoxData(LayoutBox&);
struct GridAxisDirection {
  bool horizontal, reversed;
};
GridAxisDirection gridAxisDirection(WritingDirectionMode, GridAxis);

}  // namespace web::layout
