// Per-algorithm fragment extension data and the anchor query (docs/design/layout.md §6.1-§6.2). Every field is
// declared in wave 0 so same-wave algorithm packages agree; each fills its own struct through
// BoxFragmentBuilder::setExtensionData. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "base/atomic_string.h"
#include "generated/css/keyword_ids.h"
#include "gfx/color.h"
#include "gfx/geometry.h"
#include "layout/geometry/physical.h"

namespace web::style {
struct AnchorScope;  // anchor-scope computed value (props-layout); only compared by pointer here
}

namespace web::layout {

class LayoutBox;
class LayoutObject;

struct FragmentExtensionData {
  virtual ~FragmentExtensionData() = default;
};

struct GridLayoutData final : FragmentExtensionData {  // layout-grid: resolved values + devtools-like data
  std::vector<LayoutUnit> columnSizes, rowSizes, columnPositions, rowPositions;  // used track sizes
  LayoutUnit columnGap, rowGap;
  std::vector<std::pair<int, int>> itemAreas;
};

struct TableFragmentData final : FragmentExtensionData {  // layout-table: paint and resolved values
  struct CollapsedEdge {
    gfx::Color color;
    css::Keyword style = css::Keyword::None;
    LayoutUnit width;
    uint8_t source = 0;
  };
  std::vector<CollapsedEdge> collapsedInlineEdges, collapsedBlockEdges;  // row-major grid of edges
  std::vector<LayoutUnit> columnOffsets, columnWidths;
  std::vector<LayoutUnit> rowOffsets;
  bool hasCollapsedBorders = false;
};

struct ColumnRuleData final : FragmentExtensionData {  // layout-multicol-fragmentation, painted by BoxPainter
  std::vector<PhysicalRect> ruleRects;
  gfx::Color color;
  css::Keyword style = css::Keyword::None;
  LayoutUnit width;
};

// CSS Position 3 §3.4 sticky positioning, computed by layout-positioned and consumed by the geometry mapper/paint.
struct StickyConstraints {
  const LayoutBox* scrollContainer = nullptr;
  PhysicalRect constrainingRect;                   // the scrollport minus scroll-padding
  PhysicalRect stickyBoxRect, containingBlockRect;  // in the scroll container's space
  std::optional<LayoutUnit> left, right, top, bottom;  // resolved insets
  PhysicalOffset computeOffset(gfx::Point scrollOffset) const;
};
struct StickyData final : FragmentExtensionData {  // layout-positioned
  StickyConstraints constraints;
};

struct MathData final : FragmentExtensionData {  // layout-mathml
  LayoutUnit italicCorrection, topAccentAttachment;
  bool isStretchyOperator = false;
};

struct AnchorReference {
  const LayoutObject* anchor = nullptr;
  PhysicalRect rect;
  uint32_t treeOrder = 0;
  bool isOutOfFlow = false;
};

// Blink's PhysicalAnchorQuery: anchor-name -> nearest valid anchor (tree order, anchor-scope), propagated by every
// algorithm (BoxFragmentBuilder::propagateAnchorQuery). An in-flow anchor hides what comes before it in tree order, an
// out-of-flow one may not be acceptable to the box that asks (CSS Anchor Positioning 1 §2.4), so earlier entries stay
// behind it: candidates() lists them in tree order and find() answers with the last.
class AnchorQuery {
 public:
  const AnchorReference* find(const AtomicString& anchorName) const;
  const std::vector<AnchorReference>* candidates(const AtomicString& anchorName) const;
  const AnchorReference* findImplicit(const LayoutObject& anchor) const;  // popover, position-anchor: auto
  // The pieces of one anchor (a split inline) unite. `scope` is what an anchor-scope on the anchor itself said: it is
  // applied by the caller, entries here are past it.
  void set(const AtomicString& name, AnchorReference, const style::AnchorScope*);
  void setImplicit(AnchorReference);
  bool isEmpty() const { return named_.empty() && implicit_.empty(); }
  // Copies every entry of `child` translated by `offset`. With a scope (CSS Anchor Positioning 1 §2.3 anchor-scope on the
  // box the child query belongs to) the names it covers stay behind.
  void merge(const AnchorQuery& child, PhysicalOffset offset, const style::AnchorScope* scope = nullptr);

 private:
  std::map<AtomicString, std::vector<AnchorReference>> named_;
  std::vector<AnchorReference> implicit_;
};

}  // namespace web::layout
