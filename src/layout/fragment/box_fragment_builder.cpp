// BoxFragmentBuilder (docs/design/layout.md §6). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/fragment/box_fragment_builder.h"

#include <algorithm>

#include "layout/geometry/geometry_mapper.h"
#include "layout/geometry/writing_mode_converter.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"
#include "style/types/transforms.h"

namespace web::layout {

namespace {

// CSS Overflow 3 §3 per axis: what a box cuts off of its content along that axis (scroll containers and `clip`).
struct ClipAxes {
  bool x = false, y = false;
};

ClipAxes clipAxesOf(const LayoutObject& o) {
  if (!o.isBox() || o.isView() || overflowPropagatesToViewport(static_cast<const LayoutBox&>(o))) return {};
  const style::ComputedStyle& s = o.style();
  return {s.overflowX() != style::EOverflow::Visible, s.overflowY() != style::EOverflow::Visible};
}

PhysicalRect boundingRect(const gfx::Transform& t, const PhysicalRect& r) {
  gfx::DoubleQuad q = gfx::DoubleQuad::fromRect(r.toDoubleRect());
  for (gfx::DoublePoint* p : {&q.p1, &q.p2, &q.p3, &q.p4})
    if (auto mapped = t.mapPoint(*p)) *p = *mapped;
  const gfx::DoubleRect b = q.boundingBox();
  const LayoutUnit left = LayoutUnit::fromFloatFloor(static_cast<float>(b.x));
  const LayoutUnit top = LayoutUnit::fromFloatFloor(static_cast<float>(b.y));
  const LayoutUnit right = LayoutUnit::fromFloatCeil(static_cast<float>(b.x + b.width));
  const LayoutUnit bottom = LayoutUnit::fromFloatCeil(static_cast<float>(b.y + b.height));
  return {{left, top}, {right - left, bottom - top}};
}

// CSS Overflow 3 §2.2: what a child box adds to its container's scrollable overflow, in its own coordinates: its border
// box and, along the axes it does not clip, what it has of its own; transforms count.
PhysicalRect scrollableOverflowForPropagation(const PhysicalBoxFragment& child, const OffsetPathContainer& container) {
  PhysicalRect overflow{{}, child.size()};
  const LayoutObject* o = child.layoutObject();
  PhysicalRect own = child.scrollableOverflow();
  const ClipAxes clip = o ? clipAxesOf(*o) : ClipAxes{};
  if (clip.x) { own.offset.left = LayoutUnit(); own.size.width = child.size().width; }
  if (clip.y) { own.offset.top = LayoutUnit(); own.size.height = child.size().height; }
  overflow.uniteEvenIfEmpty(own);
  if (o && o->isBox()) {
    const gfx::Transform t = transformForBoxOfSize(static_cast<const LayoutBox&>(*o), child.size(), &container);
    if (!t.isIdentity()) overflow = boundingRect(t, overflow);
  }
  return overflow;
}

// The line goes on after the end margin of what is last on it (as measured; Blink's line box has that inline size).
PhysicalRect withInlineEndMargin(PhysicalRect r, const PhysicalBoxFragment& child, WritingDirectionMode wd,
                                 LayoutUnit percentBase) {
  const LayoutObject* o = child.layoutObject();
  if (!o || !child.isLastForNode()) return r;
  const PhysicalBoxStrut margins = computePhysicalMargins(o->style(), percentBase);
  if (wd.isHorizontal()) {
    if (wd.isLtr()) r.size.width += margins.right.clampNegativeToZero();
    else { r.offset.left -= margins.left.clampNegativeToZero(); r.size.width += margins.left.clampNegativeToZero(); }
  } else if (!wd.isInlineReversedPhysically()) {
    r.size.height += margins.bottom.clampNegativeToZero();
  } else {
    r.offset.top -= margins.top.clampNegativeToZero();
    r.size.height += margins.top.clampNegativeToZero();
  }
  return r;
}

// What decorations reach outside the border box (CSS Backgrounds 3 §7.1 shadows, CSS UI 4 §4 outlines). An estimate on
// the safe side: it is what paint culls by.
PhysicalBoxStrut decorationOutsets(const style::ComputedStyle& s) {
  LayoutUnit top, right, bottom, left;
  const auto grow = [&](float t, float r, float b, float l) {
    top = gfx::layoutMax(top, LayoutUnit::fromFloatCeil(t));
    right = gfx::layoutMax(right, LayoutUnit::fromFloatCeil(r));
    bottom = gfx::layoutMax(bottom, LayoutUnit::fromFloatCeil(b));
    left = gfx::layoutMax(left, LayoutUnit::fromFloatCeil(l));
  };
  if (s.outlineStyle() != style::EOutlineStyle::None && s.outlineWidth() > 0) {
    const float o = s.outlineWidth() + s.outlineOffset();
    grow(o, o, o, o);
  }
  for (const style::ShadowData& shadow : s.boxShadow()) {
    if (shadow.inset) continue;
    const float e = shadow.spread + shadow.blur * 2;
    grow(e - shadow.y, e + shadow.x, e + shadow.y, e - shadow.x);
  }
  return {top, right, bottom, left};
}

}  // namespace

BoxFragmentBuilder::BoxFragmentBuilder(const LayoutInputNode& node, const ConstraintSpace& space,
                                       WritingDirectionMode wd)
    : node_(node), space_(space), writingDirection_(wd), exclusionSpace_(space.exclusionSpace()),
      isHiddenForPaint_(space.isHiddenForPaint()) {}

BoxFragmentBuilder::~BoxFragmentBuilder() = default;

PhysicalSize BoxFragmentBuilder::physicalSize() const {
  return toPhysicalSize({inlineSize_, blockSize_}, writingDirection_.mode);
}

void BoxFragmentBuilder::addResult(const LayoutResult& result, LogicalOffset offset, const BoxStrut* margins,
                                   LogicalOffset relativeOffset) {
  addChild(result.fragmentRef(), offset);
  // Out-of-flow descendants of the child: their static positions become relative to this box.
  const PhysicalSize childSize = result.fragment().size();
  for (OutOfFlowCandidate c : result.outOfFlowDescendants()) {
    WritingModeConverter conv(writingDirection_, childSize);
    LogicalOffset inChild = conv.toLogical(c.staticPosition.physicalOffset, {});
    c.staticPosition.offset = offset + inChild;
    oofCandidates_.push_back(c);
  }
  if (result.hasClearanceOrFloatDependency()) hasClearanceOrFloatDependency_ = true;
  if (margins) {
    // CSS Overflow 3 §2.2: the end padding of a scroll container goes after the margin boxes of its in-flow content.
    const LogicalSize size = toLogicalSize(childSize, writingDirection_.mode);
    const LogicalRect bounds{{offset.inlineOffset - relativeOffset.inlineOffset - margins->inlineStart,
                              offset.blockOffset - relativeOffset.blockOffset - margins->blockStart},
                             {size.inlineSize + margins->inlineSum(), size.blockSize + margins->blockSum()}};
    if (!inflowBounds_) {
      inflowBounds_ = bounds;
    } else {
      const LayoutUnit left = gfx::layoutMin(inflowBounds_->offset.inlineOffset, bounds.offset.inlineOffset);
      const LayoutUnit top = gfx::layoutMin(inflowBounds_->offset.blockOffset, bounds.offset.blockOffset);
      const LayoutUnit right = gfx::layoutMax(inflowBounds_->inlineEndOffset(), bounds.inlineEndOffset());
      const LayoutUnit bottom = gfx::layoutMax(inflowBounds_->blockEndOffset(), bounds.blockEndOffset());
      inflowBounds_ = LogicalRect{{left, top}, {right - left, bottom - top}};
    }
  }
}

void BoxFragmentBuilder::addChild(RefPtr<const PhysicalFragment> fragment, LogicalOffset offset) {
  if (fragment) children_.push_back({std::move(fragment), offset});
}

void BoxFragmentBuilder::addOutOfFlowChildCandidate(BlockNode node, LogicalOffset staticPosition,
                                                    StaticPositionEdges edges) {
  OutOfFlowCandidate c;
  c.node = node;
  c.staticPosition.offset = staticPosition;
  c.staticPosition.edges = edges;
  // Simplified layout finds it in the result when only this box changed: what its parent knew of the flow has not.
  outOfFlowChildren_.emplace_back(node.box(), c.staticPosition);
  oofCandidates_.push_back(c);
}

void BoxFragmentBuilder::addOutOfFlowDescendant(const OutOfFlowCandidate& c) { oofCandidates_.push_back(c); }

void BoxFragmentBuilder::addOutOfFlowInlineContainerCandidate(const LayoutInline& container, LogicalRect) {
  // CSS Position 3 §2.1: candidates whose containing block is this inline remember it; the split-inline rect is
  // computed by layout-positioned from the inline's fragments.
  for (OutOfFlowCandidate& c : oofCandidates_) {
    if (c.inlineContainer || c.node.box()->isFixedPositioned()) continue;
    const LayoutObject* p = c.node.box()->parent();
    while (p && !p->canContainAbsolutePositionObjects()) p = p->parent();
    if (p == &container) c.inlineContainer = &container;
  }
}

// CSS Anchor Positioning 1 §2: anchors of a box's subtree, in tree order, up to the anchor-scope that encloses them.
void BoxFragmentBuilder::propagateAnchorQuery(const PhysicalBoxFragment& child, PhysicalOffset childOffset) {
  const LayoutObject* object = child.layoutObject();
  const style::AnchorScope* scope = object ? &object->style().anchorScope() : nullptr;
  if (child.anchorQuery() && !child.anchorQuery()->isEmpty()) {
    if (!anchorQuery_) anchorQuery_ = std::make_unique<AnchorQuery>();
    anchorQuery_->merge(*child.anchorQuery(), childOffset, scope);
  }
  if (!object) return;
  const std::vector<AtomicString>& names = object->style().anchorName();
  if (names.empty()) return;
  const bool isOutOfFlow = object->isOutOfFlowPositioned() && !object->isListMarker();
  for (const AtomicString& name : names) {
    const bool scoped = scope->mode == style::AnchorScope::Mode::All ||
                        (scope->mode == style::AnchorScope::Mode::Names &&
                         std::find(scope->names.begin(), scope->names.end(), name) != scope->names.end());
    if (scoped) continue;
    if (!anchorQuery_) anchorQuery_ = std::make_unique<AnchorQuery>();
    anchorQuery_->set(name, {object, {childOffset, child.size()}, 0, isOutOfFlow}, nullptr);
  }
}

// The box fragment's children are stored relative to its border box; boxes inside line boxes are located relative
// to this (the containing block's) fragment, which is what the geometry mapper walks. A measuring pass makes a fragment
// no one will ever walk, while the box may keep one from a real pass: it leaves locations alone.
void BoxFragmentBuilder::recordChildLocations(const PhysicalFragment& child, PhysicalOffset offset) {
  const LayoutBox* self = node_.box();
  if (child.isBox()) {
    const LayoutObject* o = child.layoutObject();
    if (o && o->isBox() && space_.cacheSlot() != CacheSlot::Measure &&
        static_cast<const PhysicalBoxFragment&>(child).boxType() != PhysicalBoxFragment::BoxType::InlineBox) {
      // Layout owns the box tree: the location is cached state of the child box, written while its parent builds.
      const_cast<LayoutBox*>(static_cast<const LayoutBox*>(o))->setOffsetInContainerFragment(0, offset, fragmentIndex_,
                                                                                            self);
    }
    propagateAnchorQuery(static_cast<const PhysicalBoxFragment&>(child), offset);
    return;
  }
  if (child.isLineBox()) {
    for (const PhysicalFragmentLink& link : static_cast<const PhysicalLineBoxFragment&>(child).children())
      recordChildLocations(*link.fragment, offset + link.offset);
  }
}

PhysicalBoxFragment::BoxType BoxFragmentBuilder::computeBoxType() const {
  using BT = PhysicalBoxFragment::BoxType;
  if (boxType_) return *boxType_;
  const LayoutBox* box = node_.box();
  if (!box) return BT::Normal;
  if (box->isListMarker()) return BT::BlockFlowRoot;  // isOutOfFlowPositioned() says yes, but it is no such thing
  if (box->isOutOfFlowPositioned()) return BT::OutOfFlowPositioned;
  if (box->isFloating()) return BT::Floating;
  if (box->isInlineLevel()) return BT::AtomicInline;
  if (!box->isView() && establishesNewFormattingContextAfterPropagation(*box)) return BT::BlockFlowRoot;
  return BT::Normal;
}

// CSS Overflow 3 §2.2 scrollable overflow, as Blink's ScrollableOverflowCalculator: the padding box, the boxes inside
// and what they add, cut at the scroll origin on a box that scrolls (nothing can be scrolled to before it, which side
// that is depends on the writing direction). A scroll container also makes room for its end padding after the margin
// boxes of its in-flow content. The ink overflow takes what paint can reach instead, with decorations.
void BoxFragmentBuilder::computeOverflow(const std::vector<PhysicalFragmentLink>& children, PhysicalSize size,
                                         const PhysicalBoxStrut& borders, const PhysicalBoxStrut& padding,
                                         PhysicalRect* scrollable, PhysicalRect* ink) const {
  const LayoutBox* box = node_.box();
  const PhysicalRect paddingBox{{borders.left, borders.top},
                                {(size.width - borders.horizontalSum()).clampNegativeToZero(),
                                 (size.height - borders.verticalSum()).clampNegativeToZero()}};
  const OffsetPathContainer self{size, borders, padding};
  const ClipAxes clip = box ? clipAxesOf(*box) : ClipAxes{};
  const bool isScroller = box && (box->isView() || isScrollContainerAfterPropagation(*box));
  const bool cutsAtOrigin = isScroller || clip.x || clip.y;
  const WritingDirectionMode wd = writingDirection_;
  const bool hasLeftOverflow = wd.isHorizontal() ? !wd.isLtr() : wd.isFlippedBlocks();
  const bool hasTopOverflow = !wd.isHorizontal() && wd.isInlineReversedPhysically();
  const auto adjust = [&](const PhysicalRect& r) {
    if (!cutsAtOrigin) return r;
    LayoutUnit left = r.x(), top = r.y(), right = r.right(), bottom = r.bottom();
    if (hasLeftOverflow) right = gfx::layoutMin(right, paddingBox.right());
    else left = gfx::layoutMax(left, paddingBox.x());
    if (hasTopOverflow) bottom = gfx::layoutMin(bottom, paddingBox.bottom());
    else top = gfx::layoutMax(top, paddingBox.y());
    return PhysicalRect{{left, top}, {gfx::layoutMax(right - left, LayoutUnit()), gfx::layoutMax(bottom - top, LayoutUnit())}};
  };
  PhysicalRect overflow = paddingBox;
  PhysicalRect inkRect{{}, size};
  std::optional<PhysicalRect> lineBounds;
  for (const PhysicalFragmentLink& link : children) {
    if (link.fragment->isBox()) {
      const auto& child = static_cast<const PhysicalBoxFragment&>(*link.fragment);
      const PhysicalRect r = scrollableOverflowForPropagation(child, self).moved(link.offset);
      overflow.uniteEvenIfEmpty(adjust(r));
      inkRect.unite(r);
      inkRect.unite(child.inkOverflow().moved(link.offset));
      continue;
    }
    if (!link.fragment->isLineBox()) continue;
    // Children of a line box may stick out of it, and its inline size is not what they take. What counts is what is in
    // the line, with the block size of the line.
    const auto& line = static_cast<const PhysicalLineBoxFragment&>(*link.fragment);
    std::optional<PhysicalRect> lineRect;
    for (const PhysicalFragmentLink& inLine : line.children()) {
      PhysicalRect r{link.offset + inLine.offset, inLine.fragment->size()};
      if (inLine.fragment->isBox()) {
        const auto& child = static_cast<const PhysicalBoxFragment&>(*inLine.fragment);
        inkRect.unite(child.inkOverflow().moved(r.offset));
        const LayoutUnit percentBase = wd.isHorizontal() ? paddingBox.width() - padding.horizontalSum()
                                                         : paddingBox.height() - padding.verticalSum();
        const PhysicalRect marginEnd = withInlineEndMargin(r, child, wd, percentBase);
        r = scrollableOverflowForPropagation(child, self).moved(r.offset);
        r.uniteEvenIfEmpty(marginEnd);
      } else {
        inkRect.unite(r);
      }
      if (lineRect) lineRect->uniteEvenIfEmpty(r);
      else lineRect = r;
    }
    if (!lineRect) continue;
    PhysicalRect lineBox{link.offset, line.size()};
    if (wd.isHorizontal()) {
      lineBox.offset.left = lineRect->x();
      lineBox.size.width = LayoutUnit();
    } else {
      lineBox.offset.top = lineRect->y();
      lineBox.size.height = LayoutUnit();
    }
    lineRect->uniteEvenIfEmpty(lineBox);
    overflow.uniteEvenIfEmpty(adjust(*lineRect));
    if (lineBounds) lineBounds->uniteEvenIfEmpty(*lineRect);
    else lineBounds = lineRect;
  }
  if (isScroller && (inflowBounds_ || lineBounds)) {
    std::optional<PhysicalRect> bounds = lineBounds;
    if (inflowBounds_) {
      const WritingModeConverter converter(writingDirection_, size);
      const PhysicalRect b = converter.toPhysical(*inflowBounds_);
      if (bounds) bounds->uniteEvenIfEmpty(b);
      else bounds = b;
    }
    const LayoutUnit left = bounds->x() - padding.left, top = bounds->y() - padding.top;
    const LayoutUnit right = bounds->right() + padding.right, bottom = bounds->bottom() + padding.bottom;
    overflow.uniteEvenIfEmpty(adjust({{left, top}, {right - left, bottom - top}}));
  }
  if (isScroller && untrimmedLinesBlockEnd_) {
    const WritingModeConverter converter(writingDirection_, size);
    const LogicalRect lines{{LayoutUnit(), LayoutUnit()}, {LayoutUnit(), *untrimmedLinesBlockEnd_}};
    overflow.uniteEvenIfEmpty(converter.toPhysical(lines));
  }
  if (box) {
    const PhysicalBoxStrut outsets = decorationOutsets(box->style());
    inkRect.unite({{-outsets.left, -outsets.top},
                   {size.width + outsets.horizontalSum(), size.height + outsets.verticalSum()}});
  }
  *scrollable = overflow;
  *ink = inkRect;
}

RefPtr<const LayoutResult> BoxFragmentBuilder::abort(LayoutResult::Status status) {
  LayoutResult::Init result;
  result.status = status;
  result.space = space_;
  result.bfcLineOffset = bfcLineOffset_;
  result.bfcBlockOffset = bfcBlockOffset_;
  result.isPushedByFloats = isPushedByFloats_;
  return LayoutResult::create(std::move(result));
}

RefPtr<const LayoutResult> BoxFragmentBuilder::toBoxFragment() {
  LayoutBox* box = node_.box();
  if (!oofCandidates_.empty()) OutOfFlowLayoutPart(*this, space_).run();

  const PhysicalSize size = physicalSize();
  WritingModeConverter converter(writingDirection_, size);
  PhysicalBoxFragment::Init init;
  init.object = box;
  init.size = size;
  init.boxType = computeBoxType();
  init.borders = borders_.toPhysical(writingDirection_);
  init.padding = padding_.toPhysical(writingDirection_);
  init.firstBaseline = firstBaseline_;
  init.lastBaseline = lastBaseline_;
  init.breakToken = breakToken_;
  init.isMonolithic = isMonolithic_;
  init.isHiddenForPaint = isHiddenForPaint_;
  init.isFirstForNode = isFirstForNode_;
  init.isLastForNode = isLastForNode_;
  init.isFormattingContextRoot =
      space_.isNewFormattingContext() || (box && establishesNewFormattingContextAfterPropagation(*box));
  if (box) {
    const style::ComputedStyle& s = box->style();
    init.hasLayer = box->isView() || box->isDocumentElement() || s.position() != style::EPosition::Static ||
                    isScrollContainerAfterPropagation(*box) || s.opacity() < 1 || !s.transform().empty() || s.translate() ||
                    s.rotate() || s.scale() || s.establishesStackingContext();
  }
  init.children.reserve(children_.size());
  for (Child& c : children_) {
    PhysicalOffset offset = converter.toPhysical(c.offset, c.fragment->size());
    recordChildLocations(*c.fragment, offset);
    init.children.push_back({std::move(c.fragment), offset});
  }
  PhysicalRect scrollable, ink;
  computeOverflow(init.children, size, init.borders, init.padding, &scrollable, &ink);
  init.scrollableOverflow = scrollableOverflow_ ? *scrollableOverflow_ : scrollable;
  init.inkOverflow = inkOverflow_ ? *inkOverflow_ : ink;
  init.anchorQuery = std::move(anchorQuery_);
  init.extensionData = std::move(extensionData_);

  LayoutResult::Init result;
  result.status = status_;
  result.fragment = PhysicalBoxFragment::create(std::move(init));
  result.space = space_;
  result.exclusionSpace = std::move(exclusionSpace_);
  result.bfcLineOffset = bfcLineOffset_;
  result.bfcBlockOffset = bfcBlockOffset_;
  result.endMarginStrut = endMarginStrut_;
  result.intrinsicBlockSize = intrinsicBlockSize_;
  result.isSelfCollapsing = isSelfCollapsing_;
  result.hasClearanceOrFloatDependency = hasClearanceOrFloatDependency_;
  result.isPushedByFloats = isPushedByFloats_;
  result.adjoiningObjectTypes = adjoiningObjectTypes_;
  result.hasDescendantThatDependsOnPercentageBlockSize = hasPercentageBlockSizeDescendant_;
  result.linesUntilClamp = linesUntilClamp_;
  result.endsAtLineClamp = endsAtLineClamp_;
  std::sort(outOfFlowChildren_.begin(), outOfFlowChildren_.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  result.outOfFlowChildren = std::move(outOfFlowChildren_);
  result.annotationOverflow = annotationOverflow_;
  result.breakAppeal = breakAppeal_;
  // Candidates OutOfFlowLayoutPart did not take propagate to the parent with physical static positions.
  for (OutOfFlowCandidate& c : oofCandidates_) {
    c.staticPosition.physicalOffset = converter.toPhysical(c.staticPosition.offset, {});
    result.outOfFlowDescendants.push_back(std::move(c));
  }
  oofCandidates_.clear();
  children_.clear();
  return LayoutResult::create(std::move(result));
}

}  // namespace web::layout
