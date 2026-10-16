// BoxFragmentBuilder (docs/design/layout.md §6). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/fragment/box_fragment_builder.h"

#include "layout/geometry/writing_mode_converter.h"
#include "layout/layout_object.h"

namespace web::layout {

BoxFragmentBuilder::BoxFragmentBuilder(const LayoutInputNode& node, const ConstraintSpace& space,
                                       WritingDirectionMode wd)
    : node_(node), space_(space), writingDirection_(wd), exclusionSpace_(space.exclusionSpace()) {}

BoxFragmentBuilder::~BoxFragmentBuilder() = default;

PhysicalSize BoxFragmentBuilder::physicalSize() const {
  return toPhysicalSize({inlineSize_, blockSize_}, writingDirection_.mode);
}

void BoxFragmentBuilder::addResult(const LayoutResult& result, LogicalOffset offset) {
  addChild(result.fragmentRef(), offset);
  // Out-of-flow descendants of the child: their static positions become relative to this box.
  const PhysicalSize childSize = result.fragment().size();
  for (OutOfFlowCandidate c : result.outOfFlowDescendants()) {
    WritingModeConverter conv(writingDirection_, childSize);
    LogicalOffset inChild = conv.toLogical(c.staticPosition.physicalOffset, {});
    c.staticPosition.offset = offset + inChild;
    oofCandidates_.push_back(c);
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

void BoxFragmentBuilder::propagateAnchorQuery(const PhysicalBoxFragment& child, PhysicalOffset childOffset) {
  if (!child.anchorQuery() || child.anchorQuery()->isEmpty()) return;
  if (!anchorQuery_) anchorQuery_ = std::make_unique<AnchorQuery>();
  anchorQuery_->merge(*child.anchorQuery(), childOffset);
}

// The box fragment's children are stored relative to its border box; boxes inside line boxes are located relative
// to this (the containing block's) fragment, which is what the geometry mapper walks.
void BoxFragmentBuilder::recordChildLocations(const PhysicalFragment& child, PhysicalOffset offset) {
  const LayoutBox* self = node_.box();
  if (child.isBox()) {
    const LayoutObject* o = child.layoutObject();
    if (o && o->isBox() && static_cast<const PhysicalBoxFragment&>(child).boxType() !=
                               PhysicalBoxFragment::BoxType::InlineBox) {
      // Layout owns the box tree: the location is cached state of the child box, written while its parent builds.
      const_cast<LayoutBox*>(static_cast<const LayoutBox*>(o))->setOffsetInContainerFragment(0, offset, 0, self);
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
  if (box->isOutOfFlowPositioned()) return BT::OutOfFlowPositioned;
  if (box->isFloating()) return BT::Floating;
  if (box->isInlineLevel()) return BT::AtomicInline;
  if (!box->isView() && box->establishesNewFormattingContext()) return BT::BlockFlowRoot;
  return BT::Normal;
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
  init.isFormattingContextRoot = space_.isNewFormattingContext() || (box && box->establishesNewFormattingContext());
  if (box) {
    const style::ComputedStyle& s = box->style();
    init.hasLayer = box->isView() || box->isDocumentElement() || box->style().position() != style::EPosition::Static ||
                    box->isScrollContainer() || s.opacity() < 1 ||
                    (s.transform().get() && !s.transform().isKeyword(css::Keyword::None));
  }
  // CSS Overflow 3 §2.2: scrollable overflow = the border box plus the margin boxes / overflow of in-flow children
  // that do not clip (approximated by their border boxes and scrollable overflow).
  PhysicalRect overflow{{}, size};
  init.children.reserve(children_.size());
  for (Child& c : children_) {
    PhysicalOffset offset = converter.toPhysical(c.offset, c.fragment->size());
    recordChildLocations(*c.fragment, offset);
    PhysicalRect childRect{offset, c.fragment->size()};
    overflow.unite(childRect);
    if (c.fragment->isBox()) {
      const auto& bf = static_cast<const PhysicalBoxFragment&>(*c.fragment);
      const LayoutObject* o = bf.layoutObject();
      if (!(o && o->isBox() && static_cast<const LayoutBox*>(o)->isScrollContainer()))
        overflow.unite(bf.scrollableOverflow().moved(offset));
    }
    init.children.push_back({std::move(c.fragment), offset});
  }
  init.scrollableOverflow = scrollableOverflow_ ? *scrollableOverflow_ : overflow;
  init.inkOverflow = inkOverflow_ ? *inkOverflow_ : overflow;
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
