# layout module design

Namespace `web::layout`, library `web_layout`, depends on base, style, fonts, gfx, dom, html (css through style).
Implements CSS 2.1 visual formatting (§9-§10), CSS Display 3/4, Box/Sizing 3/4, Writing Modes 4, Logical, Inline 3,
Text 3/4 (line breaking and alignment), Floats via CSS 2.1 and Shapes 1, Flexbox 1, Grid 2 (subgrid), Tables 3,
Multicol 1, Fragmentation 3/4 (no paged media), Position 3 (+ sticky offsets), Anchor Positioning 1, Ruby 1, Lists 3
counters and markers, Containment 2/3, Overflow 3/4 (scrollable overflow, `line-clamp`, `text-overflow`), CSSOM View
geometry, MathML Core layout, and the layout JSON writer. Model: LayoutNG (mutable box tree, immutable physical
fragments, constraint spaces and layout results). Main thread only; never runs script.

## 1. Files and ownership areas

```
src/layout/
  layout_object.h/.cpp        LayoutObject, LayoutBoxModelObject, LayoutBox, LayoutInline, LayoutText,
                              LayoutReplaced, LayoutListMarker, LayoutView declarations; tree ops; dirty bits
  layout_view.h/.cpp          LayoutView: root, ICB, document layout entry
  layout_tree_builder.h       LayoutTreeBuilder API
  tree/*.cpp                  tree building (anonymous boxes, pseudo-elements, display:contents, top layer)
  counters/*.h/.cpp           counters, quotes, list marker text, counter styles (CSS Counter Styles 3)
  foreign_layout.h            registerLayoutObjectFactory (SVG, MathML), ForeignGeometryProvider (§13)
  geometry/*.h                logical/physical geometry, writing-mode conversion (header-only)
  geometry/geometry_mapper.h/.cpp  the one geometry-mapping API (§16): transformForBox, mapLocalQuadsToViewport
  constraint_space.h/.cpp     ConstraintSpace, ConstraintSpaceBuilder
  layout_result.h/.cpp        LayoutResult
  layout_input_node.h/.cpp    LayoutInputNode, BlockNode, InlineNode handle; layout() dispatch and caching
  layout_algorithm.h          entry points of every formatting context (stubbed per directory in wave 0)
  length_utils.h/.cpp         sizing helpers shared by all algorithms
  fragment/*.h/.cpp           PhysicalFragment, PhysicalBoxFragment, PhysicalLineBoxFragment,
                              PhysicalTextFragment, BoxFragmentBuilder, LineBoxFragmentBuilder, break tokens
  fragment/fragment_data.h    per-algorithm fragment extension data (§6.2): GridLayoutData, TableFragmentData,
                              ColumnRuleData, StickyConstraints, MathData, AnchorQuery
  exclusions/*.h/.cpp         ExclusionSpace, LayoutOpportunity, shapes for shape-outside
  block/*                     block flow algorithm, margin collapsing, float placement, clearance
  inline/*.h                  shared inline interfaces (items, offset mapping, breaker, algorithm); inline/line_info.h
                              (LineInfo, InlineItemResult) belongs to the inline-lines package
  inline/items/*              InlineNode item collection, white-space, offset mapping, shaping, LineBreaker
  inline/lines/*              InlineLayoutAlgorithm, line box construction, vertical-align, alignment, bidi
  flex/  grid/  table/  positioned/  replaced/  forms/  multicol/  fragmentation/  mathml/  ruby/  container/
  positioned/out_of_flow_layout_part.h   OutOfFlowLayoutPart (§11), AnchorEvaluator, AnchorScrollData
  container/container_hook.h             ContainerLayoutHook (§11, style.md §9)
  scroll/scrollable_area.h/.cpp   per-box scroll state
  cssom_view.h/.cpp           CSSOM View geometry functions + ResolvedValueProvider implementation
  layout_json.h/.cpp          dumpLayoutJson (ARCHITECTURE.md §14)
  manifests/*.json            bindings for CSSOM View members on Element/HTMLElement/Range/Window
```

## 2. Box tree

```cpp
enum class LayoutObjectKind : uint8_t { Text, Inline, Box, Replaced, ListMarker, View, Foreign };
enum class FormattingContextKind : uint8_t { Block, Flex, Grid, Table, TableRowGroup, TableRow, TableCell,
  TableColumn, Replaced, Fieldset, Frameset, MathML, Ruby, Foreign };

class LayoutObject {
 public:
  virtual ~LayoutObject();
  LayoutObjectKind kind() const;
  dom::Node* node() const;                        // null for anonymous objects; holds a RefPtr internally
  bool isAnonymous() const;
  const dom::PseudoKey& pseudoKey() const;        // for ::before/::after/::marker/... generated objects (id + argument)
  const style::ComputedStyle& style() const;
  const std::shared_ptr<const style::ComputedStyle>& styleRef() const;
  void setStyle(std::shared_ptr<const style::ComputedStyle>, const style::StyleDifference&);  // maps diff to dirty bits
  // tree (parent owns children; intrusive doubly linked list)
  LayoutObject* parent() const; LayoutObject* firstChild() const; LayoutObject* lastChild() const;
  LayoutObject* previousSibling() const; LayoutObject* nextSibling() const;
  void insertChild(std::unique_ptr<LayoutObject> child, LayoutObject* before);   // before == null appends
  std::unique_ptr<LayoutObject> removeChild(LayoutObject& child);
  // dirty bits
  void setNeedsLayout(); void setChildNeedsLayout(); bool needsLayout() const; bool childNeedsLayout() const;
  void clearNeedsLayout(); void setIntrinsicSizesDirty(); bool intrinsicSizesDirty() const;
  void setNeedsPaint(); bool needsPaint() const; void clearNeedsPaint();
  // containing blocks (CSS 2.1 §10.1, Position 3 §2.1)
  class LayoutBox* containingBlock() const;
  class LayoutBox* containingBlockForAbsolutePosition() const;   // may be an anonymous wrapper of a LayoutInline
  class LayoutBox* containingBlockForFixedPosition() const;      // LayoutView unless transform/filter/contain/...
  bool isText() const; bool isInline() const; bool isBox() const; bool isReplaced() const; bool isView() const;
  bool isFloating() const; bool isOutOfFlowPositioned() const; bool isInlineLevel() const;
  class LayoutView& view() const;
};
class LayoutBoxModelObject : public LayoutObject { /* margins, borders, padding helpers from style */ };
struct InlineFragmentRef {          // where a LayoutInline/LayoutText fragment lives (recorded by InlineLayoutAlgorithm)
  const LayoutBox* containingBox;  // the block container whose fragment holds the line box
  uint32_t fragmentIndex;          // which fragment of that box (fragmentation)
  uint32_t lineIndex;              // index of the PhysicalLineBoxFragment among the box fragment's children
  uint32_t childIndex;             // index of the text fragment / inline box fragment inside the line box
};
class LayoutInline final : public LayoutBoxModelObject {
 public:
  // geometry lives in the line box fragments of the containing block, located through fragmentRefs()
  std::span<const InlineFragmentRef> fragmentRefs() const;   // InlineBox fragments, one or more per line
  bool isFirstLineAnonymous() const;
};
class LayoutText : public LayoutObject {
 public:
  dom::Text* textNode() const;                    // null for generated text (content: "x", markers)
  const String& text() const;                     // after text-transform and -webkit-text-security
  void setText(String transformed, bool forceRelayout);
  bool isWhitespaceOnly() const;
  // inline item range in the containing block's InlineItemsData (set by InlineNode)
  uint32_t firstItemIndex() const; uint32_t itemCount() const;
  std::span<const InlineFragmentRef> fragmentRefs() const;   // its PhysicalTextFragments in visual line order
};
class LayoutBox : public LayoutBoxModelObject {
 public:
  FormattingContextKind formattingContextKind() const;
  bool establishesNewFormattingContext() const;  // BFC roots: floats, abspos, inline-block, overflow != visible,
                                                 // flow-root, flex/grid items, table cells/captions, contain, columns...
  bool isBlockContainer() const; bool hasInlineChildren() const;   // all children inline-level (inline FC)
  // layout results and fragments (one per fragmentainer)
  const std::vector<RefPtr<const LayoutResult>>& layoutResults() const;
  const PhysicalBoxFragment* firstFragment() const;
  void setLayoutResult(RefPtr<const LayoutResult>, size_t fragmentIndex);
  // offset of fragment `fragmentIndex` inside its container's fragment, set by the parent algorithm when it adds the
  // child (BoxFragmentBuilder::addResult); with containerFragmentIndex this locates every box fragment in O(depth)
  PhysicalOffset offsetInContainerFragment(size_t fragmentIndex) const;
  size_t containerFragmentIndex(size_t fragmentIndex) const;
  const LayoutBox* fragmentContainer() const;     // the box whose fragment contains ours (the containing block for
                                                  // out-of-flow boxes, the parent box otherwise)
  const LayoutResult* cachedLayoutResult(const ConstraintSpace&, const BlockBreakToken*) const;
  void clearLayoutResults();
  // intrinsic sizes cache
  const std::optional<MinMaxSizesResult>& cachedMinMaxSizes(MinMaxSizesType) const;
  void setCachedMinMaxSizes(MinMaxSizesType, MinMaxSizesResult);
  // per-formatting-context data owned by the algorithm package (grid placement, table structure, flex cache)
  class LayoutAlgorithmData* algorithmData() const; void setAlgorithmData(std::unique_ptr<LayoutAlgorithmData>);
  ScrollableArea* scrollableArea() const;        // non-null for scroll containers
  // static position recorded by the parent algorithm for out-of-flow boxes
  const StaticPosition& staticPosition() const;
  // anchor positioning: scroll adjustment snapshotted for an anchored box whose anchor is inside a scroller
  const AnchorScrollData* anchorScrollData() const;
};
class LayoutAlgorithmData { public: virtual ~LayoutAlgorithmData() = default; };
class LayoutReplaced : public LayoutBox {
 public:
  enum class ReplacedKind : uint8_t { Image, Canvas, Video, IFrame, Embed, Object, Frame, FormControl, Other };
  ReplacedKind replacedKind() const;
  virtual gfx::IntrinsicSize intrinsicSize() const;   // natural size and ratio (CSS Images 3 §4); image density applied
  virtual bool hasIntrinsicContent() const;
};
class LayoutListMarker final : public LayoutBox {     // outside markers; inside markers are inline LayoutText
 public: String markerText() const; RefPtr<style::StyleImage> markerImage() const; };
class LayoutView final : public LayoutBox {
 public:
  LayoutView(dom::Document&, style::StyleEngine&);
  dom::Document& document() const;
  void setViewportSize(gfx::LayoutSize sizeCssPx);   // the ICB
  gfx::LayoutSize viewportSize() const;
  void layout();                                     // lays out the whole document (dirty parts only)
  const PhysicalBoxFragment* rootFragment() const;   // ICB-sized fragment containing the root box
  gfx::LayoutRect documentRect() const;              // scrollable overflow of the root (scrollWidth/Height)
  ScrollableArea& viewportScroller();
  const std::vector<LayoutBox*>& topLayerBoxes() const;
};
using ForeignLayoutFactory = std::unique_ptr<LayoutObject> (*)(dom::Element&, const style::ComputedStyle&);
void registerLayoutObjectFactory(const AtomicString& namespaceURI, ForeignLayoutFactory);   // foreign_layout.h
```

Every LayoutObject keeps a strong `RefPtr` to its node and sets `node.setLayoutObject(this)`; destruction clears it.
Removal from the DOM detaches synchronously (`LayoutTreeDetacher` implements `style::LayoutDetachClient`).
**Destruction invariant**: destroying or detaching a LayoutObject calls `setNeedsLayout` on its container chain and
clears their LayoutResult caches, so no fragment reachable from `LayoutView::rootFragment()` ever points to a
destroyed object (fragments keep raw `LayoutObject*`). Pseudo-element layout objects are keyed by `dom::PseudoKey`
(element.h), so `::view-transition-group(name)` trees, `::scroll-button(up)` and nested pseudos such as
`::after::marker` each get their own object.

## 3. Tree builder (`layout_tree_builder.h`, `tree/`)

```cpp
class LayoutTreeBuilder {
 public:
  explicit LayoutTreeBuilder(LayoutView&);
  // After style recalc: attach new boxes, detach removed ones, reattach on display/content changes, update styles.
  void update(dom::Document&, const std::vector<style::StyleRecalcChange>& changes);
  void rebuildAll(dom::Document&);                    // first layout and full reattach
  void detachSubtree(dom::Node&);                     // synchronous detach (LayoutDetachClient)
};
```

Rules: elements with `display: none` get no box; `display: contents` contributes children only (except for elements
where contents behaves as none: replaced elements, form controls, `<legend>`...); text nodes become LayoutText unless
collapsible white space between block-level boxes or at block start/end (CSS Text 3 §4.1 phase-1 rules decided with the
neighbouring inline content); `::before`/`::after` boxes from `content`; `::marker` for list items (outside ->
LayoutListMarker as an in-flow child positioned by the block algorithm; inside -> inline); `::first-letter` splits the
first text into a LayoutTextFragment pair; `::first-line` styles are applied by inline layout to the first line;
anonymous block wrappers keep a block container's children all-block or all-inline (block-in-inline is laid out as a
block-level item of the inline formatting context, LayoutNG style); `display: table*` fixup creates anonymous table,
row group, row and cell boxes (CSS Tables 3 §3.1; implemented by `layout/table/table_fixup.cpp` behind
`void fixupTableChildren(LayoutTreeBuilder&, LayoutBox& parent)`); ruby fixup (`layout/ruby/ruby_fixup.cpp`);
top-layer elements (dialog, popover, fullscreen) and their `::backdrop` are children of the LayoutView in top-layer
order; form controls with UA shadow trees lay out the shadow tree. Counters and quotes are recomputed in tree order
after building (`counters/counters.h`: `CounterTree::update(LayoutView&)`, `String counterText(...)`,
`markerTextFor(listItem)`, predefined and `@counter-style` styles with fallback and range rules).

## 4. Geometry (`geometry/`)

```cpp
using gfx::WritingMode;     // { HorizontalTb, VerticalRl, VerticalLr, SidewaysRl, SidewaysLr } from gfx/writing_mode.h
using gfx::TextDirection;   // { Ltr, Rtl }: one enum shared by fonts, dom, style and layout
using gfx::TextOrientation; // { Mixed, Upright, Sideways }
struct WritingDirectionMode { WritingMode mode; TextDirection direction; bool isHorizontal() const;
  bool isFlippedBlocks() const; bool isFlippedLines() const; bool isLtr() const; };
struct LogicalSize { LayoutUnit inlineSize, blockSize; };
struct LogicalOffset { LayoutUnit inlineOffset, blockOffset; };
struct LogicalRect { LogicalOffset offset; LogicalSize size; };
struct BoxStrut { LayoutUnit inlineStart, inlineEnd, blockStart, blockEnd; LayoutUnit inlineSum() const; ... };
struct PhysicalSize { LayoutUnit width, height; };
struct PhysicalOffset { LayoutUnit left, top; };
struct PhysicalRect { PhysicalOffset offset; PhysicalSize size; };
struct PhysicalBoxStrut { LayoutUnit top, right, bottom, left; BoxStrut toLogical(WritingDirectionMode) const; };
class WritingModeConverter {   // logical <-> physical within an outer box of physical size `outerSize`
 public:
  WritingModeConverter(WritingDirectionMode, PhysicalSize outerSize);
  PhysicalOffset toPhysical(LogicalOffset, PhysicalSize innerSize) const;
  LogicalOffset toLogical(PhysicalOffset, PhysicalSize innerSize) const;
  PhysicalRect toPhysical(const LogicalRect&) const; LogicalRect toLogical(const PhysicalRect&) const;
};
struct BfcOffset { LayoutUnit lineOffset, blockOffset; };          // relative to the BFC root's content box
struct MarginStrut { LayoutUnit positiveMargin, negativeMargin, quirkyPositiveMargin; bool discardMargins = false;
  void append(LayoutUnit margin, bool isQuirky); LayoutUnit sum() const; };
struct MinMaxSizes { LayoutUnit minSize, maxSize; };
struct MinMaxSizesResult { MinMaxSizes sizes; bool dependsOnBlockConstraints = false; };
enum class MinMaxSizesType : uint8_t { Content, Intrinsic };
inline constexpr LayoutUnit kIndefiniteSize = LayoutUnit(-1);
```

## 5. ConstraintSpace

```cpp
enum class AutoSizeBehavior : uint8_t { FitContent, StretchImplicit, StretchExplicit };
enum class FragmentationType : uint8_t { None, Columns, Pages };
enum class CacheSlot : uint8_t { Layout, Measure };
class ConstraintSpace {
 public:
  LogicalSize availableSize() const;                         // in the parent's writing mode, converted to ours
  LogicalSize percentageResolutionSize() const;
  LayoutUnit replacedPercentageResolutionBlockSize() const;
  WritingDirectionMode writingDirection() const;             // of this box
  bool isOrthogonalWritingModeRoot() const;
  bool isFixedInlineSize() const; bool isFixedBlockSize() const;   // stretched/forced by flex/grid/table
  bool isInitialBlockSizeIndefinite() const;
  AutoSizeBehavior inlineAutoBehavior() const; AutoSizeBehavior blockAutoBehavior() const;
  bool isNewFormattingContext() const; bool isAnonymous() const; bool isPaintedAtomically() const;
  bool isTableCell() const; const PhysicalBoxStrut& tableCellBorders() const; bool hideTableCellIfEmpty() const;
  BfcOffset bfcOffset() const; std::optional<LayoutUnit> forcedBfcBlockOffset() const;
  std::optional<LayoutUnit> optimisticBfcBlockOffset() const; LayoutUnit clearanceOffset() const;
  const MarginStrut& marginStrut() const; const ExclusionSpace& exclusionSpace() const;
  bool ancestorHasClearancePastAdjoiningFloats() const;
  FragmentationType fragmentationType() const; LayoutUnit fragmentainerBlockSize() const;
  LayoutUnit fragmentainerOffset() const; bool isInsideBalancedColumns() const;
  bool shouldPropagateChildBreakValues() const;
  BaselineAlgorithmType baselineAlgorithmType() const;       // Default | InlineBlock
  CacheSlot cacheSlot() const;
  std::optional<int> lineClampCount() const;
  bool operator==(const ConstraintSpace&) const;             // cache key
};
class ConstraintSpaceBuilder {
 public:
  ConstraintSpaceBuilder(WritingMode parentWritingMode, WritingDirectionMode own, bool isNewFormattingContext);
  explicit ConstraintSpaceBuilder(const ConstraintSpace& parentSpace, WritingDirectionMode own, bool isNewFormattingContext);
  void setAvailableSize(LogicalSize); void setPercentageResolutionSize(LogicalSize);
  void setReplacedPercentageResolutionBlockSize(LayoutUnit);
  void setIsFixedInlineSize(bool); void setIsFixedBlockSize(bool); void setIsInitialBlockSizeIndefinite(bool);
  void setInlineAutoBehavior(AutoSizeBehavior); void setBlockAutoBehavior(AutoSizeBehavior);
  void setIsAnonymous(bool); void setIsPaintedAtomically(bool);
  void setIsTableCell(bool, const PhysicalBoxStrut& cellBorders, bool hideIfEmpty);
  void setBfcOffset(BfcOffset); void setForcedBfcBlockOffset(std::optional<LayoutUnit>);
  void setOptimisticBfcBlockOffset(std::optional<LayoutUnit>); void setClearanceOffset(LayoutUnit);
  void setMarginStrut(const MarginStrut&); void setExclusionSpace(const ExclusionSpace&);
  void setAncestorHasClearancePastAdjoiningFloats(bool);
  void setFragmentationType(FragmentationType); void setFragmentainerBlockSize(LayoutUnit);
  void setFragmentainerOffset(LayoutUnit); void setIsInsideBalancedColumns(bool);
  void setShouldPropagateChildBreakValues(bool);
  void setBaselineAlgorithmType(BaselineAlgorithmType); void setCacheSlot(CacheSlot);
  void setLineClampCount(std::optional<int>);
  void setAnchorQueryForChildren(const AnchorQuery*);   // anchors available to out-of-flow descendants
  ConstraintSpace toConstraintSpace() const;
};
```

## 6. Results, fragments, break tokens

```cpp
class LayoutResult final : public RefCounted<LayoutResult> {
 public:
  enum class Status : uint8_t { Success, BfcBlockOffsetResolved, NeedsEarlierBreak, OutOfFragmentainerSpace,
                                NeedsRelayoutWithNoForcedTruncateAtLineClamp };
  Status status() const;
  const PhysicalBoxFragment& fragment() const; RefPtr<const PhysicalBoxFragment> fragmentRef() const;
  const ExclusionSpace& exclusionSpace() const;
  std::optional<LayoutUnit> bfcLineOffset() const; std::optional<LayoutUnit> bfcBlockOffset() const;
  const MarginStrut& endMarginStrut() const; LayoutUnit intrinsicBlockSize() const;
  bool isSelfCollapsing() const; bool hasDescendantThatDependsOnPercentageBlockSize() const;
  LayoutUnit annotationOverflow() const; BreakAppeal breakAppeal() const;
};
class PhysicalFragment : public RefCounted<PhysicalFragment> {
 public:
  enum class Type : uint8_t { Box, LineBox, Text };
  Type type() const; PhysicalSize size() const;
  // Always layoutObject()->style() (the first-line style for first-line fragments). Fragments never store a style:
  // a paint-only style change that reuses a cached LayoutResult must paint the new style.
  const style::ComputedStyle& style() const;
  const LayoutObject* layoutObject() const;  // null for line boxes (raw; see the destruction invariant in §2)
  bool isFirstLineStyle() const;
};
struct PhysicalFragmentLink { RefPtr<const PhysicalFragment> fragment; PhysicalOffset offset; };
class PhysicalBoxFragment final : public PhysicalFragment {
 public:
  enum class BoxType : uint8_t { Normal, InlineBox /* span-like, per line */, AtomicInline, Floating,
                                 OutOfFlowPositioned, BlockFlowRoot, ColumnBox, PageBox, RenderedLegend };
  BoxType boxType() const;
  const std::vector<PhysicalFragmentLink>& children() const;
  const PhysicalBoxStrut& borders() const; const PhysicalBoxStrut& padding() const;
  std::optional<LayoutUnit> firstBaseline() const; std::optional<LayoutUnit> lastBaseline() const;
  PhysicalRect scrollableOverflow() const;   // in this fragment's coordinate space
  PhysicalRect inkOverflow() const;
  const BlockBreakToken* breakToken() const; bool isFirstForNode() const; bool isLastForNode() const;
  bool hasLayer() const; bool isFormattingContextRoot() const; bool isMonolithic() const;
  const AnchorQuery* anchorQuery() const;     // anchors in this subtree, propagated by every algorithm (§6.2)
  const FragmentExtensionData* extensionData() const;   // per-algorithm data (§6.2), null when none
};
class PhysicalLineBoxFragment final : public PhysicalFragment {
 public:
  const std::vector<PhysicalFragmentLink>& children() const;  // text fragments, inline boxes, atomic inlines
  FontHeight metrics() const;                                   // ascent/descent of the line box
  TextDirection baseDirection() const; bool hasPropagatedDescendants() const;
};
class PhysicalTextFragment final : public PhysicalFragment {
 public:
  const LayoutText& layoutText() const;
  uint32_t startOffset() const; uint32_t endOffset() const;   // in InlineItemsData::textContent
  const ShapeResultView& shape() const;                        // glyph sub-range of a shared fonts::ShapeResult
  enum class TextType : uint8_t { Normal, Symbol /* list marker */, Generated, FlowControl /* <br>, tab */ };
  TextType textType() const; bool isHyphenated() const; bool isEllipsis() const;
  FontHeight metrics() const;                                  // primary font ascent/descent
  // Valid for the fragment's lifetime: the fragment holds RefPtr<const InlineItemsData> (InlineItemsData is never
  // rebuilt in place; a rebuild creates a new object).
  StringView text() const;
  const RefPtr<const InlineItemsData>& itemsData() const;
};
class BlockBreakToken final : public RefCounted<BlockBreakToken> {
 public: const LayoutBox& box() const; LayoutUnit consumedBlockSize() const; unsigned sequenceNumber() const;
  const std::vector<RefPtr<const RefCountedBase>>& childBreakTokens() const; bool isBreakBefore() const;
  bool isForcedBreak() const; bool isAtBlockEnd() const; };
class InlineBreakToken final : public RefCounted<InlineBreakToken> {
 public: unsigned itemIndex() const; unsigned textOffset() const; bool isForcedBreak() const; };
class BoxFragmentBuilder {   // accumulates logical children and converts to physical in toBoxFragment()
 public:
  // No style parameter: the builder reads node.style() while building and never stores it (see PhysicalFragment).
  BoxFragmentBuilder(const LayoutInputNode&, const ConstraintSpace&, WritingDirectionMode);
  void setInlineSize(LayoutUnit); void setFragmentBlockSize(LayoutUnit); void setIntrinsicBlockSize(LayoutUnit);
  void setBorders(const BoxStrut&); void setPadding(const BoxStrut&); void setScrollbars(const BoxStrut&);
  // addResult also records child.box()->offsetInContainerFragment() once the physical offset is known
  void addResult(const LayoutResult&, LogicalOffset); void addChild(RefPtr<const PhysicalFragment>, LogicalOffset);
  void addOutOfFlowChildCandidate(BlockNode, LogicalOffset staticPosition, StaticPositionEdges);
  void addOutOfFlowDescendant(const OutOfFlowCandidate&);          // propagated from a child result
  void addOutOfFlowInlineContainerCandidate(const LayoutInline&, LogicalRect containingRect);
  void setBaselines(std::optional<LayoutUnit> first, std::optional<LayoutUnit> last);
  void setExclusionSpace(ExclusionSpace); void setBfcLineOffset(LayoutUnit); void setBfcBlockOffset(LayoutUnit);
  void setEndMarginStrut(MarginStrut); void setIsSelfCollapsing(); void setHasClearanceOrFloatDependency();
  void setBreakToken(RefPtr<const BlockBreakToken>); void setBreakAppeal(BreakAppeal);
  void setConsumedBlockSize(LayoutUnit); void setIsMonolithic(bool);
  void propagateAnchorQuery(const PhysicalBoxFragment& child, PhysicalOffset childOffset);  // every algorithm calls it
  void setExtensionData(std::unique_ptr<FragmentExtensionData>);   // grid/table/multicol/sticky/math data (§6.2)
  void setScrollableOverflow(PhysicalRect); void setInkOverflow(PhysicalRect);
  void setStatus(LayoutResult::Status);
  RefPtr<const LayoutResult> toBoxFragment();   // runs OutOfFlowLayoutPart if this box is a containing block
};
```

### 6.1 Shared types used across packages (declared in wave 0)

```cpp
enum class LengthKind : uint8_t { Main, Min, Max };
enum class BaselineAlgorithmType : uint8_t { Default, InlineBlock };
enum class BreakAppeal : uint8_t { LastResort, ViolatingOrphansAndWidows, ViolatingBreakAvoid, Perfect };
enum class ScrollType : uint8_t { User, Programmatic, Clamping, Anchoring, Sequenced };
struct FontHeight { LayoutUnit ascent, descent; LayoutUnit lineHeight() const; void unite(const FontHeight&); };
struct StaticPositionEdges { enum class Inline : uint8_t { Start, Center, End } inlineEdge = Inline::Start;
                             enum class Block : uint8_t { Start, Center, End } blockEdge = Block::Start; };
struct StaticPosition { LogicalOffset offset; StaticPositionEdges edges; PhysicalOffset physicalOffset; };
struct LayoutOpportunity { BfcOffset start; LayoutUnit inlineSize; LayoutUnit blockEndOffset;  // indefinite = max
  std::vector<LayoutUnit> shapeLineLeft, shapeLineRight;   // shape-outside per line band (empty without shapes)
  bool isBlockDeltaBelowShapes(LayoutUnit) const; };
struct LineLayoutOpportunity { LayoutUnit lineLeftOffset, lineRightOffset, floatLineLeftOffset, floatLineRightOffset;
  LayoutUnit availableInlineSize() const; LayoutUnit availableFloatInlineSize() const; };
class ExclusionSpace {      // CSS 2.1 §9.5 floats + shape-outside, copy-on-write (cheap to carry in spaces/results)
 public:
  void add(const ExclusionArea&);                        // {BfcRect rect; EFloat type; RefPtr<ShapeExclusion> shape}
  std::vector<LayoutOpportunity> allLayoutOpportunities(BfcOffset, LayoutUnit availableInlineSize) const;
  LayoutOpportunity findLayoutOpportunity(BfcOffset, LayoutUnit availableInlineSize, LayoutUnit minimumInlineSize) const;
  LayoutUnit clearanceOffset(style::EClear) const; LayoutUnit lastFloatBlockStart() const;
  bool hasFloats() const; bool operator==(const ExclusionSpace&) const;
};
struct SnapAreaData { PhysicalRect rect; style::ScrollSnapAlign align; bool mustSnap; };
struct SnapContainerData { style::ScrollSnapType type; PhysicalRect snapport; std::vector<SnapAreaData> areas;
                           PhysicalBoxStrut scrollPadding; };
struct StickyConstraints {  // computed by layout-positioned, consumed by the geometry mapper and paint
  const LayoutBox* scrollContainer; PhysicalRect constrainingRect;  // the scrollport minus scroll-padding
  PhysicalRect stickyBoxRect, containingBlockRect;                   // in the scroll container's space
  std::optional<LayoutUnit> left, right, top, bottom;                // resolved insets
  PhysicalOffset computeOffset(gfx::Point scrollOffset) const;
};
struct ScrollToOptions { std::optional<double> left, top; enum class Behavior : uint8_t { Auto, Instant, Smooth } behavior{}; };
struct ScrollIntoViewOptions { enum class Align : uint8_t { Start, Center, End, Nearest } block = Align::Start,
  inlineAlign = Align::Nearest; ScrollToOptions::Behavior behavior{}; enum class Container : uint8_t { All, Nearest } container{}; };
struct CheckVisibilityOptions { bool checkOpacity = false, checkVisibilityCSS = false, contentVisibilityAuto = false,
                                opacityProperty = false, visibilityProperty = false; };
struct BoxQuadOptions { enum class Box : uint8_t { Margin, Border, Padding, Content } box = Box::Border;
                        const dom::Node* relativeTo = nullptr; };
```

### 6.2 Fragment extension data (`fragment/fragment_data.h`, owned by layout-block-sizing)

Algorithms in the same wave need fields on fragments that `fragment/` (layout-block-sizing) owns, so every field is
declared in wave 0; each algorithm package fills its own struct through `BoxFragmentBuilder::setExtensionData`:

```cpp
struct FragmentExtensionData { virtual ~FragmentExtensionData() = default; };
struct GridLayoutData final : FragmentExtensionData {        // layout-grid: resolved values + devtools-like data
  std::vector<LayoutUnit> columnSizes, rowSizes, columnPositions, rowPositions;   // used track sizes (getComputedStyle)
  LayoutUnit columnGap, rowGap; std::vector<std::pair<int, int>> itemAreas; };
struct TableFragmentData final : FragmentExtensionData {     // layout-table: paint and resolved values
  struct CollapsedEdge { gfx::Color color; css::Keyword style; LayoutUnit width; uint8_t source; };
  std::vector<CollapsedEdge> collapsedInlineEdges, collapsedBlockEdges;            // row-major grid of edges
  std::vector<LayoutUnit> columnOffsets, columnWidths; std::vector<LayoutUnit> rowOffsets;
  bool hasCollapsedBorders = false; };
struct ColumnRuleData final : FragmentExtensionData {        // layout-multicol-fragmentation, painted by BoxPainter
  std::vector<PhysicalRect> ruleRects; gfx::Color color; css::Keyword style; LayoutUnit width; };
struct StickyData final : FragmentExtensionData { StickyConstraints constraints; };   // layout-positioned
struct MathData final : FragmentExtensionData {              // layout-mathml
  LayoutUnit italicCorrection, topAccentAttachment; bool isStretchyOperator = false; };
struct AnchorReference { const LayoutObject* anchor; PhysicalRect rect; uint32_t treeOrder; bool isOutOfFlow; };
class AnchorQuery {   // Blink's PhysicalAnchorQuery: anchor-name -> nearest valid anchor (tree order, anchor-scope)
 public:
  const AnchorReference* find(const AtomicString& anchorName) const;
  const AnchorReference* findImplicit(const LayoutObject& anchor) const;   // implicit anchors (popover, position-anchor auto)
  void set(const AtomicString& name, AnchorReference, const style::AnchorScope*);
  bool isEmpty() const;
};
```

`AnchorQuery` lives on the fragment directly (`PhysicalBoxFragment::anchorQuery()`), not in extension data, because
every algorithm propagates it (`propagateAnchorQuery`).

`ShapeResultView { std::shared_ptr<const fonts::ShapeResult> result; uint32_t startGlyph, endGlyph; float width;
float startOffsetX; }` is defined in `inline/shape_result_view.h`.

## 7. Input nodes, dispatch, caching, intrinsic sizes

```cpp
class LayoutInputNode { public: LayoutBox* box() const; bool isInline() const; bool isBlock() const;
  const style::ComputedStyle& style() const; };
class BlockNode final : public LayoutInputNode {
 public:
  RefPtr<const LayoutResult> layout(const ConstraintSpace&, const BlockBreakToken* = nullptr);
  MinMaxSizesResult computeMinMaxSizes(WritingMode containerWritingMode, MinMaxSizesType, const ConstraintSpace&);
  // only out-of-flow descendants or overflow changed: re-run OutOfFlowLayoutPart and overflow on the cached result
  RefPtr<const LayoutResult> simplifiedLayout(const LayoutResult& previous, const ConstraintSpace&);
  bool isFloating() const; bool isOutOfFlowPositioned() const; bool isReplaced() const;
  bool hasAspectRatio() const; LayoutInputNode firstChild() const; LayoutInputNode nextSibling() const;
};
// layout_algorithm.h: one pair per formatting context (stub per directory in wave 0)
RefPtr<const LayoutResult> layoutBlockFlow(const BlockNode&, const ConstraintSpace&, const BlockBreakToken*);
MinMaxSizesResult computeMinMaxSizesBlockFlow(const BlockNode&, const ConstraintSpace&, MinMaxSizesType);
// ... Flex, Grid, Table, TableRowGroup, TableRow, TableCell (block flow with cell constraints), Replaced, Fieldset,
//     Frameset, MathML, Ruby, Multicol (block flow with columns), Foreign (dispatches to the registered factory's
//     ForeignLayoutAlgorithm interface)
```

Container hook: when `style.isSizeContainer()`, `BlockNode::layout` calls `ContainerLayoutHook::run(*this, space)`
(declared in `container/container_hook.h`, call site and stub in wave 0, body by style-layout-container-queries)
**before** any child is laid out; after the hook returns, the algorithm re-enumerates its children (the hook may
have replaced descendant boxes, so `BlockNode`/`LayoutInputNode` handles fetched earlier are invalid) and the
subtree's cached results are already cleared.

Caching: `BlockNode::layout` returns the cached result when the box is clean and the space equals the cached space
(per cache slot), or when only the BFC offset changed and the result does not depend on floats/clearance (re-offset),
or performs simplified layout when only out-of-flow descendants or overflow are dirty. Results are stored per
fragmentainer index. Intrinsic sizes are cached per type with `dependsOnBlockConstraints`; containers query children
with `computeMinMaxSizes`, never by running layout, except where the spec requires layout (orthogonal flows, items
with aspect ratio and definite block size, flex column/grid intrinsic contributions), which uses the Measure slot.

## 8. Sizing helpers (`length_utils.h`)

```cpp
LayoutUnit resolveInlineLength(const ConstraintSpace&, const style::ComputedStyle&, const BoxStrut& borderPadding,
    std::function<MinMaxSizesResult()> intrinsic, const style::Length&, LengthKind /* Main, Min, Max */);
LayoutUnit resolveBlockLength(const ConstraintSpace&, const style::ComputedStyle&, const BoxStrut& borderPadding,
    const style::Length&, LayoutUnit intrinsicBlockSize, LengthKind);
LayoutUnit computeInlineSizeForFragment(const ConstraintSpace&, const BlockNode&, const BoxStrut& borderPadding,
                                        const MinMaxSizes* overrideIntrinsic = nullptr);
LayoutUnit computeBlockSizeForFragment(const ConstraintSpace&, const BlockNode&, const BoxStrut& borderPadding,
                                       LayoutUnit intrinsicBlockSize, std::optional<LayoutUnit> inlineSize);
LogicalSize computeReplacedSize(const BlockNode&, const ConstraintSpace&, const BoxStrut& borderPadding);
MinMaxSizes computeMinMaxInlineSizes(const ConstraintSpace&, const BlockNode&, const BoxStrut&);
BoxStrut computeBorders(const ConstraintSpace&, const BlockNode&); BoxStrut computePadding(...);
BoxStrut computeMarginsFor(const ConstraintSpace&, const style::ComputedStyle&, const ConstraintSpace& parent);
BoxStrut computeScrollbars(...);   // zero in headless (ARCHITECTURE.md §15)
LayoutUnit inlineOffsetForTextAlign(...); bool isBlockSizeIndefinite(...);
```

They implement box-sizing, aspect-ratio (CSS Sizing 4 §5, automatic minimum size), `min-width: auto` for flex/grid
items, percentages against the percentage resolution size (indefinite => auto behaviour, with the quirks-mode
percentage height rules), `fit-content`/`stretch`/`min-content`/`max-content`/`calc-size()`, `contain-intrinsic-size`,
and Chrome's rounding: results in LayoutUnit with Blink's `LayoutUnit(float)` truncation for float inputs.

## 9. Block flow (`block/`)

`BlockLayoutAlgorithm` handles block-level children and delegates inline content to `InlineLayoutAlgorithm` (the block
is the inline formatting context root). Responsibilities: margin collapsing per CSS 2.1 §8.3.1 with `MarginStrut`
(through-collapsing, self-collapsing boxes, quirky body/td margins in quirks mode, `margin-trim`), BFC block offset
resolution (optimistic offsets with relayout when the offset changes float placement), float placement and clearance
(CSS 2.1 §9.5 with `ExclusionSpace`: `addExclusion`, `findLayoutOpportunities(bfcOffset, availableInlineSize,
minimumBlockSize)`, `clearanceOffset(EClear)`; `shape-outside` with `shape-margin`/`shape-image-threshold`),
`display: flow-root`, list item markers (outside marker positioning against the first line box or the first child),
`text-box-trim`, `line-clamp`/`-webkit-line-clamp` truncation, `column-span: all` interplay with multicol,
`fieldset`/`legend` (the separate Fieldset algorithm in `forms/`, owned by layout-replaced-forms), `<body>`/`<html>` quirks (body fills the viewport in quirks mode),
`content-visibility` skipping, `contain: size` sizing as empty, baseline propagation (first/last), scrollable overflow
accumulation.

## 10. Inline layout (`inline/`)

```cpp
struct InlineItem {
  enum class Type : uint8_t { Text, Control, AtomicInline, OpenTag, CloseTag, Floating, OutOfFlowPositioned,
    ListMarker, BidiControl, InitialLetterBox, BlockInInline, OpenRubyColumn, CloseRubyColumn, RubyLinePlaceholder };
  Type type; LayoutObject* object; uint32_t startOffset, endOffset;   // in InlineItemsData::textContent
  uint8_t bidiLevel; unicode::Script script; const style::ComputedStyle* style;
  std::shared_ptr<const fonts::ShapeResult> shapeResult;              // Text items
  bool isEmptyItem, isBlockLevel, shouldCreateBoxFragment, isSymbolMarker; uint8_t endCollapseType;
};
struct InlineItemsData final : RefCounted<InlineItemsData> {   // immutable once built; held as RefPtr<const ...>
  String textContent;                          // white space processed (CSS Text 3 §4), text-transformed
  std::vector<InlineItem> items;
  std::unique_ptr<OffsetMapping> offsetMapping;
};
class OffsetMapping {   // DOM <-> text content offsets (identity, collapsed, variable-length units)
 public:
  std::optional<uint32_t> textContentOffset(const dom::Node&, uint32_t domOffset) const;
  struct DomPosition { const dom::Node* node; uint32_t offset; };
  DomPosition domPosition(uint32_t textContentOffset, bool preferAfter) const;
  std::pair<uint32_t, uint32_t> textContentRange(const LayoutObject&) const;
};
class InlineNode final : public LayoutInputNode {
 public:
  const RefPtr<const InlineItemsData>& itemsData(bool firstLine = false);  // builds lazily; ::first-line variant;
                                  // a rebuild creates a new object (text fragments keep the old one alive)
  void prepareLayoutIfNeeded();   // collect items, process white space, bidi levels (unicode::resolveLevels with
                                  // unicode-bidi/direction/isolation), segment by script/font (fonts::itemize), shape
  MinMaxSizesResult computeMinMaxSizes(WritingMode, const ConstraintSpace&, MinMaxSizesType);
};
// inline/line_info.h (owned by layout-inline-lines; field lists follow Blink's NGInlineItemResult / NGLineInfo)
struct InlineItemResult {
  const InlineItem* item; uint32_t itemIndex; uint32_t startOffset, endOffset;   // text-content offsets
  LayoutUnit inlineSize; LayoutUnit marginInlineStart, marginInlineEnd;          // inline boxes
  BoxStrut borders, padding;                                                      // open/close tags
  ShapeResultView shape;                                                          // text items
  std::shared_ptr<const fonts::ShapeResult> hyphenShape; LayoutUnit hyphenInlineSize;   // when isHyphenated
  RefPtr<const LayoutResult> layoutResult;                                        // atomic inlines, block-in-inline
  LayoutUnit trailingSpaceWidth;                 // hangable/collapsible trailing space (text-align, overflow)
  unsigned expansionOpportunityCount = 0;        // CSS Text 3 §7 justification
  uint8_t bidiLevel = 0;                         // per-result level for L2 reordering
  std::shared_ptr<const struct RubyColumn> rubyColumn;   // ruby base/annotation pairing (layout-ruby)
  bool canBreakAfter = false, hasOnlyTrailingSpaces = false, isHyphenated = false, shouldCreateLineBox = false,
       hasEdge = false, mayBreakInside = false, isTextCombine = false, isEllipsis = false,
       hasHangingTrailingSpace = false, isForcedBreak = false;
};
struct LineInfo {
  std::vector<InlineItemResult> results;
  LayoutUnit availableWidth, width, textIndent, hangWidth /* hanging punctuation + spaces */;
  LayoutUnit annotationBlockStartAdjustment, annotationBlockEndOverflow;   // ruby annotations
  bool isFirstLine = false, isLastLine = false, hasForcedBreak = false, isEmptyLine = false, hasOverflow = false,
       isBlockInInline = false, hasTrailingSpaces = false, needsAccurateEndPosition = false,
       hasEllipsis = false, hasTextCombine = false, isRubyBase = false, isRubyText = false;
  unsigned expansionOpportunityCount = 0;
  RefPtr<const InlineBreakToken> breakToken;
  TextDirection baseDirection = TextDirection::Ltr; style::ETextAlign textAlign{};
  const style::ComputedStyle* lineStyle = nullptr;   // ::first-line or the block's style
  uint32_t startOffset = 0, endOffset = 0;            // text-content range of the line
};
class LineBreaker {   // inline/items
 public:
  enum class Mode : uint8_t { Content, MinContent, MaxContent };
  LineBreaker(InlineNode, Mode, const ConstraintSpace&, const LineLayoutOpportunity&, const InlineBreakToken*,
              ExclusionSpace*);
  void nextLine(LineInfo* out);
  bool isFinished() const;
};
class InlineLayoutAlgorithm {   // inline/lines
 public:
  InlineLayoutAlgorithm(InlineNode, const ConstraintSpace&, const InlineBreakToken*, BoxFragmentBuilder& container);
  RefPtr<const LayoutResult> layout();   // places one line box per LineInfo, floats between lines
};
```

Items: `InlineNode::prepareLayoutIfNeeded` splits items exactly where Blink's InlineItemsBuilder and RunSegmenter
split: bidi level changes, script runs (RunSegmenter's script rules), font orientation (vertical text), emoji
presentation, and open/close tags. Font fallback inside an item does **not** split it (one ShapeResult with several
runs). One `PhysicalTextFragment` is produced per (item, line) piece, which corresponds one to one to Chrome's
LayoutNG text fragment items (the layout JSON compares them directly, ARCHITECTURE.md §14.2). `InlineLayoutAlgorithm`
records `fragmentRefs()` on every LayoutText and LayoutInline it places.

Breaking: opportunities from `unicode::LineBreaker` (UAX #14 + CSS tailoring), `white-space-collapse`/`text-wrap-mode`
/`white-space` values, `word-break` (incl. `auto-phrase` falls back to normal), `overflow-wrap`/`word-wrap`,
`line-break`, soft hyphens and `hyphenate-character`, `text-wrap: balance` (binary search over widths) and `pretty`
(Chrome's last-4-lines heuristic), trailing white-space hanging and `pre-wrap`/`break-spaces` rules, `tab-size`,
`letter-spacing` and `word-spacing` application after shaping, reshaping at line edges when the break is not
`safeToBreakBefore`, floats interrupting lines (LayoutOpportunity per line), atomic inline min/max sizes.
Line boxes: CSS Inline 3 + CSS 2.1 §10.8: strut from the block's first available font, `line-height` (normal = font
metrics sum of the primary font **and, per text item, of every font its shape result used** (`ShapeResult::usedFonts()`,
each rounded like the primary font), as LayoutNG's `InlineBoxState::ComputeTextMetrics`; quirks mode line-height
quirk: inline boxes without text do not contribute), `vertical-align` (baseline,
sub, super, text-top, text-bottom, middle, top, bottom, lengths, percentages) with `top`/`bottom` aligned after the rest,
`dominant-baseline`/`alignment-baseline`/`baseline-shift` for SVG text compatibility, `text-align` incl.
`justify` (expansion opportunities per CSS Text 3 §7, `text-justify`), `text-align-last`, `text-indent` (`hanging`,
`each-line`), bidi reordering of the line's items (UAX #9 L1-L2 via `unicode::resetTrailingWhitespaceLevels` and
`reorderLine`), inline box fragments per line with `box-decoration-break`, `text-overflow: ellipsis`, `initial-letter`,
ruby annotations (with the ruby package), `text-combine-upright`, vertical text (`text-orientation`), and
`::first-line` styles.

## 11. Other formatting contexts (entry points in layout_algorithm.h)

- **Flex** (`flex/`): CSS Flexbox 1 §9 complete: flex base size, hypothetical main size, min-size `auto`, line
  breaking, resolving flexible lengths (freeze loop), cross sizes, stretch, `align-content`, `justify-content`,
  `align-self`/`align-items` incl. `baseline`/`last baseline`/`safe`/`unsafe`, `gap`, `order`, `flex-direction`
  reverse with writing modes, intrinsic sizes (Chrome's algorithm: sum/max of item contributions with flex factors),
  definite-size rules for percentages in items, `aspect-ratio` items, column flex with `flex-wrap`, absolute children
  static position, `-webkit-box` / `-webkit-inline-box` legacy behaviour (`-webkit-box-orient/-pack/-align/-flex`,
  `-webkit-line-clamp` interplay).
- **Grid** (`grid/`): CSS Grid 2: explicit/implicit grid, named lines and areas, placement algorithm incl.
  `grid-auto-flow: dense`, track sizing algorithm (§11 including intrinsic contributions in spanning order,
  `fr` resolution, `minmax`, `fit-content()`, `auto-fill`/`auto-fit` repeat with collapse), `subgrid` in both axes,
  alignment and gaps, baseline alignment, abspos children with grid-area containing blocks, intrinsic sizes,
  fragmentation across columns. Masonry is out of scope until Chrome ships it unflagged.
- **Table** (`table/`): CSS Tables 3 with Chrome's behaviours: anonymous fixup, `table-layout: auto|fixed` column
  width distribution, percentage columns, colspan/rowspan distribution, `border-collapse: collapse` conflict
  resolution (CSS 2.1 §17.6.2.1) and collapsed border painting data, `border-spacing`, captions (`caption-side`), row
  group order (thead/tfoot), row heights and cell `vertical-align`, baselines, `empty-cells`, `visibility: collapse`,
  table wrapper box, quirks.
- **Positioned** (`positioned/`): `OutOfFlowLayoutPart` (static positions, containing block rects including split
  inlines, insets/auto margins/over-constrained resolution, alignment in abspos (CSS Align), replaced abspos sizing,
  fixed-position against the viewport, anchor positioning (`anchor-name`, `position-anchor`, `anchor()`,
  `anchor-size()`, `position-area`, `position-try-fallbacks`/`@position-try`, `position-try-order`,
  `position-visibility`, `anchor-scope`)), relative offsets, sticky constraint computation (`StickyConstraints` for
  paint/scroll). Declared in wave 0 so layout-block-sizing (caller) and layout-positioned (implementer) agree:

```cpp
// positioned/out_of_flow_layout_part.h
struct OutOfFlowCandidate { BlockNode node; StaticPosition staticPosition;
  const LayoutInline* inlineContainer = nullptr;      // containing block is an inline (split-inline rect)
  const LayoutBox* fixedContainer = nullptr;          // for position: fixed when not the viewport
  PhysicalOffset containingBlockOffset; };
class OutOfFlowLayoutPart {
 public:
  OutOfFlowLayoutPart(BoxFragmentBuilder& containerBuilder, const ConstraintSpace& containerSpace);
  void run();   // lays out every candidate whose containing block is this box, adds their fragments, propagates the rest
};
class AnchorEvaluator final : public css::CalcResolver {   // anchor() / anchor-size() for one out-of-flow box
 public:
  AnchorEvaluator(const AnchorQuery&, const LayoutBox& outOfFlowBox, const LayoutBox& containingBlock,
                  PhysicalRect containingBlockRect, WritingDirectionMode);
  std::optional<double> anchor(const css::CalcNode&) const override;
  double lengthToPx(double, css::Unit) const override; std::optional<double> percentageBase() const override;
};
struct AnchorScrollData {   // anchored box whose default anchor is inside scrollers: snapshotted adjustment
  const LayoutBox* anchor; PhysicalOffset accumulatedScrollOffset; bool needsScrollAdjustmentX, needsScrollAdjustmentY; };
```

  For each `@position-try` attempt the part asks style for the try style
  (`style::StyleEngine::styleForPositionTry(element, rule, tactics)`, cascaded as the try origin) and lays out with
  it; `position-visibility: anchors-visible|no-overflow` hides the box through a paint flag on its fragment.
- **Replaced** (`replaced/`): CSS 2.1 §10.3.2/§10.6.2 and CSS Images 3 sizing (natural size, ratio, `object-fit`
  concrete object size helpers for paint, image density), defaults (300x150 for iframe, canvas, video, embed),
  `<img>` alt text and broken-image rendering (inline box with alt text and icon as Chrome).
- **Forms** (`forms/`): intrinsic sizes and inner layout of form controls over their UA shadow trees with Chrome macOS
  metrics recorded in `forms/metrics.h` (text fields from `size`/`cols`/`rows` and Blink's rule: `size x avgCharWidth`
  plus `maxCharWidth - avgCharWidth` unless the family fails `hasValidAvgCharWidth`, buttons,
  checkbox/radio, select (menulist and listbox), range, progress, meter, color, date/time fields, file input),
  `<fieldset>`/`<legend>` (Fieldset algorithm).
- **Multicol / fragmentation** (`multicol/`, `fragmentation/`): column count/width resolution, balancing, spanners,
  `column-fill`, nested fragmentation, break appeal and avoidance, orphans/widows, out-of-flow in fragmentation.
- **MathML** (`mathml/`): MathML Core layout for `mrow`, `mi/mn/mo` (operator dictionary, stretchy operators),
  `mfrac`, `msqrt/mroot`, `msub/msup/msubsup/munder/mover/munderover/mmultiscripts`, `mspace`, `mpadded`,
  `mtable`; uses the OpenType MATH table.
- **Ruby** (`ruby/`): ruby fixup, base/annotation pairing, annotation placement over/under, `ruby-align`,
  `ruby-position`, line-height overflow handling.
- **Container queries** (`container/`): the layout side of style's interleaving (docs/design/style.md §9):

```cpp
// container/container_hook.h (wave 0: declaration, call site in BlockNode::layout, stub body)
struct ContainerLayoutHook {
  // Called by BlockNode::layout for size containers before child layout. Computes the container's size from the
  // space (inline size always; block size for container-type: size), calls
  // style::StyleEngine::recalcStyleForContainer(element, ContainerSize), runs LayoutTreeBuilder::update on the
  // returned changes and clears the subtree's layout caches. Invariant: the caller re-enumerates children afterwards.
  static void run(const BlockNode& container, const ConstraintSpace&);
};
```

  Intrinsic sizes of `inline-size` containers ignore their contents (size containment in the inline axis), so the
  hook never runs during min/max measurement.

## 12. Scroll containers

```cpp
class ScrollableArea {
 public:
  explicit ScrollableArea(LayoutBox&);
  gfx::Point scrollOffset() const; void setScrollOffset(gfx::Point, ScrollType);   // clamps; notifies paint/events
  gfx::Point minimumScrollOffset() const; gfx::Point maximumScrollOffset() const;   // RTL / flipped blocks: negative
  PhysicalRect scrollableOverflowRect() const;  PhysicalSize visibleSize() const;
  bool hasHorizontalScrollbar() const; bool hasVerticalScrollbar() const;           // false in headless
  LayoutUnit scrollbarThickness() const;                                            // 0 in headless
  const SnapContainerData* snapData() const;
};
```

## 13. CSSOM View and resolved values (`cssom_view.h`)

Free functions mapped by `src/layout/manifests/cssom_view.json` onto `Element`, `HTMLElement`, `Range`, `Document`
(scrollingElement), `Window` (scroll APIs delegate to the viewport scroller through browser):

```cpp
RefPtr<dom::DOMRect> getBoundingClientRect(dom::Element&);
RefPtr<dom::DOMRectList> getClientRects(dom::Element&);
RefPtr<dom::DOMRect> rangeGetBoundingClientRect(dom::Range&);
RefPtr<dom::DOMRectList> rangeGetClientRects(dom::Range&);
dom::Element* offsetParent(dom::Element&); double offsetTop(dom::Element&); double offsetLeft(dom::Element&);
double offsetWidth(dom::Element&); double offsetHeight(dom::Element&);
double clientTop(dom::Element&); double clientLeft(dom::Element&); double clientWidth(dom::Element&); double clientHeight(dom::Element&);
double scrollTop(dom::Element&); void setScrollTop(dom::Element&, double); double scrollLeft(dom::Element&);
void setScrollLeft(dom::Element&, double); double scrollWidth(dom::Element&); double scrollHeight(dom::Element&);
void scrollTo(dom::Element&, const ScrollToOptions&); void scrollBy(dom::Element&, const ScrollToOptions&);
void scrollIntoView(dom::Element&, const ScrollIntoViewOptions&);
bool checkVisibility(dom::Element&, const CheckVisibilityOptions&);
std::vector<RefPtr<dom::DOMQuad>> getBoxQuads(dom::Node&, const BoxQuadOptions&);   // optional
```

Every function first calls `document.updateStyleAndLayoutIfNeeded()`; disconnected or box-less elements return zero
rects / 0. Rect values come only from the geometry mapper (§16): the fragment geometry in CSS px, unsnapped, mapped
through ancestors' transforms (bounding box of the transformed quad), scroll offsets, sticky offsets and anchor
scroll adjustments, relative to the viewport. `offset*` and `client*` round as Chrome does (offsetWidth uses snapped
border-box sizes, clientWidth integer-truncated, scroll sizes snapped). The same file implements
`style::ResolvedValueProvider` (grid track sizes from `GridLayoutData`).

Foreign objects (SVG internals produce no CSS fragments) answer through a provider registered by svg:

```cpp
// foreign_layout.h (layout-tree owns; svg-layout-paint and svg-text implement)
class ForeignGeometryProvider {
 public:
  virtual ~ForeignGeometryProvider() = default;
  // Quads in the foreign root's local space (the caller maps them through the geometry mapper). SVG uses the
  // stroke-free object bounding box mapped through the CTM, as Chrome does for getBoundingClientRect.
  virtual std::vector<gfx::DoubleQuad> absoluteQuads(const LayoutObject&) const = 0;
  virtual std::vector<gfx::DoubleQuad> textQuads(const LayoutObject&, const dom::Text&, uint32_t start, uint32_t end) const = 0;
};
void registerForeignGeometryProvider(const AtomicString& namespaceURI, ForeignGeometryProvider*);
```

`getClientRects`, `getBoundingClientRect`, Range rects and the layout JSON call it for every LayoutObject of kind
`Foreign` (and its descendants), so `svg:*` nodes have real boxes and SVG text has real fragments.

## 14. Layout JSON writer (`layout_json.h`)

```cpp
struct LayoutJsonPageInfo { String url; int viewportWidth, viewportHeight; float deviceScaleFactor; String generator; };
struct LayoutJsonOptions { bool includeStyle = true; bool includeText = true; bool includeShadow = false;
                           bool includeFonts = false;
                           std::vector<css::PropertyId> styleProperties;   // empty = ARCHITECTURE.md §14.2 default list
                           std::function<JsonValue(const dom::Element& frameOwner)> dumpChildFrame;   // browser fills
};
JsonValue dumpLayoutJson(dom::Document&, LayoutView&, const LayoutJsonPageInfo&, const LayoutJsonOptions&);
std::string serializeLayoutJson(const JsonValue&);   // compact, one node per line
```

It uses only the public CSSOM View functions (hence the geometry mapper) and `style::ComputedStyleDeclaration` so
its numbers equal what scripts observe, one entry per `PhysicalTextFragment` (located through
`LayoutText::fragmentRefs()`, offsets mapped with OffsetMapping), `pseudo` entries from the PseudoKey layout objects,
`frames` from child Frames (through a callback in `LayoutJsonPageInfo`), and the `--shadow` / `--fonts` options
(ARCHITECTURE.md §14).

## 15. Wave-0 behaviour of the stubs

Wave 0 makes the pipeline produce something end to end: the tree builder creates one LayoutBox per element whose
display is not none (LayoutText per text node, no anonymous boxes); `layoutBlockFlow` stacks children vertically at
the available inline size (specified `width`/`height` honoured when fixed), lays inline content as single lines with
widths from `fonts::shape` and line height from the primary font; every other formatting context falls back to the
block stub; fragments, ConstraintSpace, LayoutResult, BoxFragmentBuilder, `offsetInContainerFragment`,
`fragmentRefs`, the geometry mapper (transforms of 2D `transform`, scroll offsets, fixed positioning; sticky and
anchor adjustments are zero until their packages land) and the JSON writer are real. Later packages replace the stub
bodies in their own directories.

## 16. Geometry mapper (`geometry/geometry_mapper.h`)

The single geometry-mapping API. Real in wave 0 (w0-layout), owned afterwards by layout-block-sizing. CSSOM View, the
layout JSON writer, paint's property-tree builder, hit testing, IntersectionObserver, ResizeObserver and
`scrollIntoView` use only this API; no other code walks fragments to compute positions.

```cpp
namespace web::layout {
// Transform of a box's fragment in its container fragment's space: transform, translate, rotate, scale,
// offset-path/offset-*, transform-box, transform-origin, the containing block's perspective/perspective-origin,
// and zoom. Identity when none apply.
gfx::Transform transformForBox(const LayoutBox&, size_t fragmentIndex = 0);
enum MapFlags : uint32_t { kIncludeScroll = 1, kIncludeSticky = 2, kIncludeAnchorScroll = 4, kApplyClips = 8,
  kStopAtFrameRoot = 16, kIncludeChildFrameOffset = 32, kUseBorderBox = 0, kUseContentBox = 64, kUsePaddingBox = 128 };
// Quads of the object (one per fragment / line piece) in viewport (client) coordinates of its frame, or of the top
// frame with kIncludeChildFrameOffset. Applies ancestor transforms, scroll offsets, sticky offsets (StickyConstraints),
// anchor scroll adjustments (AnchorScrollData), fixed positioning and, with kApplyClips, overflow clips along the
// containing-block chain (IntersectionObserver).
std::vector<gfx::DoubleQuad> mapLocalQuadsToViewport(const LayoutObject&, uint32_t flags = kIncludeScroll |
                                                     kIncludeSticky | kIncludeAnchorScroll);
gfx::DoubleQuad mapLocalRectToAncestor(const LayoutObject&, const PhysicalRect& local, const LayoutBox* ancestor,
                                       uint32_t flags);   // ancestor == null: viewport
PhysicalOffset fragmentOffsetInRoot(const LayoutBox&, size_t fragmentIndex);   // untransformed, for paint offsets
// Text pieces: one quad per PhysicalTextFragment overlapping [start, end) of the node's DOM offsets
std::vector<gfx::DoubleQuad> textQuads(const LayoutText&, uint32_t domStart, uint32_t domEnd, uint32_t flags);
}
```

Location uses `LayoutBox::offsetInContainerFragment`, `containerFragmentIndex`, `fragmentContainer` and
`LayoutInline/LayoutText::fragmentRefs()` (§2), so every query is O(depth) rather than a walk from the root
(the layout JSON queries every node). Sticky offsets come from layout-positioned's `StickyData`, anchor adjustments
from `LayoutBox::anchorScrollData()`, scroll offsets from `ScrollableArea`, child-frame offsets from the frame owner's
content box. Foreign objects delegate to `ForeignGeometryProvider` (§13) for their local quads.

## As built (w3-followups)

`BlockNode::layout`, `computeMinMaxSizes` and `simplifiedLayout` are `const`. `LayoutView` has a `LayoutView(dom::Document&)`
constructor, `documentRectPhysical()` and `treeBuilder()`. `layout::WritingDirectionMode` (mode, direction) is separate
from `style::WritingDirectionMode` with an implicit bridge. `layout::ScrollSnapAlign` and `ScrollSnapType` are stand-ins
until style declares them.
