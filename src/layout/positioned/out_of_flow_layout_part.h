// Out-of-flow layout (CSS Position 3 §4, CSS Anchor Positioning 1, docs/design/layout.md §11): candidates propagate up
// the builder chain to their containing block, where OutOfFlowLayoutPart lays them out. Declared in wave 0 so
// layout-block-sizing (caller) and layout-positioned (implementer) agree. Created by w0-layout; owned afterwards by
// layout-positioned.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "base/atomic_string.h"
#include "css/values/calc.h"
#include "layout/geometry/logical.h"
#include "layout/layout_input_node.h"
#include "layout/layout_types.h"
#include "style/types/anchor.h"

namespace web::style {
class ComputedStyle;
}

namespace web::layout {

class AnchorQuery;
struct AnchorReference;
class BoxFragmentBuilder;
class LayoutInline;
class LayoutObject;
class LayoutView;

struct OutOfFlowCandidate {
  BlockNode node;
  StaticPosition staticPosition;                 // physicalOffset: relative to the builder holding the candidate
  const LayoutInline* inlineContainer = nullptr;  // containing block is an inline (split-inline rect)
  const LayoutBox* fixedContainer = nullptr;      // for position: fixed when not the viewport
  PhysicalOffset containingBlockOffset;
};

class OutOfFlowLayoutPart {
 public:
  OutOfFlowLayoutPart(BoxFragmentBuilder& containerBuilder, const ConstraintSpace& containerSpace);
  // Lays out every candidate whose containing block is this box, adds their fragments, propagates the rest.
  void run();

 private:
  BoxFragmentBuilder& builder_;
  const ConstraintSpace& space_;
};

// The sides and axes of a box, which is what try tactics permute (CSS Anchor Positioning 1 §5.1).
enum class PhysicalSide : uint8_t { Left, Right, Top, Bottom };
constexpr bool isHorizontalSide(PhysicalSide s) { return s == PhysicalSide::Left || s == PhysicalSide::Right; }
constexpr PhysicalSide oppositeSide(PhysicalSide s) {
  switch (s) {
    case PhysicalSide::Left: return PhysicalSide::Right;
    case PhysicalSide::Right: return PhysicalSide::Left;
    case PhysicalSide::Top: return PhysicalSide::Bottom;
    case PhysicalSide::Bottom: return PhysicalSide::Top;
  }
  return s;
}

// Where each side's values go under a list of try tactics (the identity without one). A permutation of the sides that
// keeps opposite sides opposite.
struct TryTransform {
  PhysicalSide to[4] = {PhysicalSide::Left, PhysicalSide::Right, PhysicalSide::Top, PhysicalSide::Bottom};
  PhysicalSide apply(PhysicalSide s) const { return to[static_cast<int>(s)]; }
  PhysicalSide inverse(PhysicalSide s) const {
    for (int i = 0; i < 4; ++i)
      if (to[i] == s) return static_cast<PhysicalSide>(i);
    return s;
  }
  bool swapsAxes() const { return !isHorizontalSide(to[0]); }
  bool isIdentity() const {
    return to[0] == PhysicalSide::Left && to[1] == PhysicalSide::Right && to[2] == PhysicalSide::Top;
  }
  // This transform followed by `next`.
  TryTransform then(const TryTransform& next) const {
    TryTransform r;
    for (int i = 0; i < 4; ++i) r.to[i] = next.apply(to[i]);
    return r;
  }
};

// What a lookup of an anchor needs beyond the AnchorQuery of the containing block; the part being run answers.
class AnchorLookupHost {
 public:
  // The anchors of that name the query cannot have: a query stops at the scope a name is scoped to (CSS Anchor Positioning 1 §2.3),
  // and its in-flow entries hide what comes before them whatever scope or tree that was in. `queryRejected`: the query's entries
  // included some of another scope, which may have hidden others. Null for nothing to add; the list lives as long as the host.
  virtual const std::vector<AnchorReference>* anchorsBeyondQuery(const LayoutObject* scope, const AtomicString& name, bool queryRejected) = 0;
  // The reference with its rectangle under the transforms between the anchor and the containing block (§2.4 "its border box, with
  // transforms"), as measured. Lives as long as the host.
  virtual const AnchorReference* withTransforms(const AnchorReference&) = 0;

 protected:
  ~AnchorLookupHost() = default;
};

// anchor() / anchor-size() for one out-of-flow box (CSS Anchor Positioning 1 §3-§4).
class AnchorEvaluator final : public css::CalcResolver {
 public:
  // The property a value is computed for: anchor() is defined by the inset it is on, anchor-size() by the axis.
  enum class PropertyKind : uint8_t { Inset, Margin, Size };

  // `containingBlockRect` and every anchor rectangle are in the coordinates of the fragment that holds `query`.
  AnchorEvaluator(const AnchorQuery&, const LayoutBox& outOfFlowBox, const LayoutBox& containingBlock,
                  PhysicalRect containingBlockRect, WritingDirectionMode, AnchorLookupHost&);
  std::optional<double> anchor(const css::CalcNode&) const override;
  double lengthToPx(double, css::Unit) const override;
  std::optional<double> percentageBase() const override;

  // The value that comes next is for this side of this kind of property. `percentBase` is what its percentages mean.
  void setProperty(PropertyKind, PhysicalSide, LayoutUnit percentBase);
  // How the properties and the sides that anchor() names moved under a try tactic.
  void setTransforms(const TryTransform& properties, const TryTransform& sides) {
    transform_ = properties;
    sideTransform_ = sides;
  }
  // position-anchor: an anchor() or anchor-size() with no name asks for this one.
  void setDefaultAnchor(const AnchorReference* r) { defaultAnchor_ = r; }
  void setSelfWritingDirection(WritingDirectionMode wd) { selfWritingDirection_ = wd; }
  // position-area makes the grid area the containing block.
  void setContainingBlockRect(const PhysicalRect& r) { containingBlockRect_ = r; }
  // The anchor that goes by this name for the box (§2.4 acceptable anchors), or null.
  const AnchorReference* findAnchor(const AtomicString& name) const;
  // A function had neither an anchor nor a fallback: the declaration is invalid at computed-value time (§3.2).
  bool sawInvalidFunction() const { return invalid_; }
  void clearInvalidFunction() { invalid_ = false; }
  // Whether something asked for the position of the default or a named anchor since the last clear.
  bool usedAnchor() const { return usedAnchor_; }
  void clearUsedAnchor() { usedAnchor_ = false; }

 private:
  const AnchorReference* referenceFor(const css::CalcNode&) const;
  std::optional<double> anchorPosition(const css::CalcNode&) const;
  std::optional<double> anchorSize(const css::CalcNode&) const;

  const AnchorQuery& query_;
  AnchorLookupHost& host_;
  const LayoutBox& box_;
  const LayoutBox& containingBlock_;
  PhysicalRect containingBlockRect_;
  WritingDirectionMode writingDirection_;
  WritingDirectionMode selfWritingDirection_;
  PropertyKind kind_ = PropertyKind::Inset;
  PhysicalSide side_ = PhysicalSide::Left;
  LayoutUnit percentBase_;
  TryTransform transform_, sideTransform_;
  const AnchorReference* defaultAnchor_ = nullptr;
  mutable bool invalid_ = false, usedAnchor_ = false;
};

// An anchored box whose default anchor is inside scrollers: the snapshotted scroll adjustment.
struct AnchorScrollData {
  const LayoutBox* anchor = nullptr;
  PhysicalOffset accumulatedScrollOffset;
  bool needsScrollAdjustmentX = false, needsScrollAdjustmentY = false;
  // The scrollers around the anchor stop at this box, which contains the anchored box as well.
  const LayoutBox* container = nullptr;
  // position-visibility: why the box is hidden, to find out again after a scroll.
  bool hiddenByOverflow = false, watchesAnchorVisibility = false;
  // The style of the box's last layout when a fallback or an anchor function changed it: a cached result of the box is
  // only as good as the sizes that went into it.
  std::shared_ptr<const style::ComputedStyle> lastLayoutStyle;
  // §5: the option of the last layout (0 is the base style), and the one a frame ended with, which goes first while the box's
  // position-try-fallbacks stay what they were then (as measured, no other property makes Chrome forget it).
  int chosenOption = 0, rememberedOption = 0;
  std::vector<style::PositionTryFallback> rememberedFallbacks;
};

// Runs once the document's fragment tree is complete (and needs to run only then): the sticky constraints of every sticky
// box (CSS Position 3 §3.4; they need the containing block chain up to the scroller, which no pass over one box has) and
// the scroll snapshots of anchored boxes. LayoutView::layout() is to call it (a contract change request of
// layout-positioned, see WORKPLAN §0 rule 2).
void updatePositionedBoxesAfterLayout(LayoutView&);
// A scroll without layout: the snapshot follows (CSS Anchor Positioning 1 §3.5). Called with the scroll by the owner of
// scrolling (a contract change request as well).
void updateAnchorScrollOffsets(LayoutView&);
// CSS Anchor Positioning 1 §5: a rendering update remembers the option each box ended up with. A forced layout does not, so this
// is not part of layout: the owner of the frame's lifecycle is to call it after layout, where ResizeObservers go (a contract change
// request as well). Without the call a box starts from its base style every time.
void recordLastSuccessfulPositionOptions(LayoutView&);

}  // namespace web::layout
