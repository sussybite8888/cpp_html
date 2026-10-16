// BlockNode: formatting-context dispatch, result caching and intrinsic-size caching (docs/design/layout.md §7).
// Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/layout_input_node.h"

#include "layout/container/container_hook.h"
#include "layout/inline/inline_node.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"
#include "layout/layout_result.h"
#include "layout/length_utils.h"

namespace web::layout {

const style::ComputedStyle& LayoutInputNode::style() const { return box_->style(); }

namespace {

bool hasColumns(const style::ComputedStyle& s) {
  for (css::PropertyId id : {css::PropertyId::ColumnCount, css::PropertyId::ColumnWidth}) {
    const css::CSSValue* v = s.genericValue(id);
    if (v && !v->isKeyword(css::Keyword::Auto)) return true;
  }
  return false;
}

}  // namespace

RefPtr<const LayoutResult> BlockNode::layout(const ConstraintSpace& space, const BlockBreakToken* token) const {
  LayoutBox* box = box_;
  if (const LayoutResult* cached = box->cachedLayoutResult(space, token)) return RefPtr<const LayoutResult>(cached);
  // Container queries: the hook may restyle and rebuild the subtree before any child is laid out (layout.md §7).
  if (isSizeContainer(box->style())) ContainerLayoutHook::run(*this, space);

  RefPtr<const LayoutResult> result;
  switch (box->formattingContextKind()) {
    case FormattingContextKind::Flex: result = layoutFlex(*this, space, token); break;
    case FormattingContextKind::Grid: result = layoutGrid(*this, space, token); break;
    case FormattingContextKind::Table: result = layoutTable(*this, space, token); break;
    case FormattingContextKind::TableRowGroup: result = layoutTableRowGroup(*this, space, token); break;
    case FormattingContextKind::TableRow: result = layoutTableRow(*this, space, token); break;
    case FormattingContextKind::TableCell: result = layoutTableCell(*this, space, token); break;
    case FormattingContextKind::Replaced: result = layoutReplaced(*this, space, token); break;
    case FormattingContextKind::Fieldset: result = layoutFieldset(*this, space, token); break;
    case FormattingContextKind::Frameset: result = layoutFrameset(*this, space, token); break;
    case FormattingContextKind::MathML: result = layoutMathML(*this, space, token); break;
    case FormattingContextKind::Ruby: result = layoutRuby(*this, space, token); break;
    case FormattingContextKind::Foreign: result = layoutForeign(*this, space, token); break;
    default:
      result = hasColumns(box->style()) ? layoutMulticol(*this, space, token) : layoutBlockFlow(*this, space, token);
      break;
  }
  if (space.cacheSlot() == CacheSlot::Measure) {
    box->setCachedMeasureResult(result);
  } else {
    box->setLayoutResult(result, 0);
    box->clearNeedsLayout();
  }
  return result;
}

MinMaxSizesResult BlockNode::computeMinMaxSizes(WritingMode, MinMaxSizesType type,
                                                const ConstraintSpace& space) const {
  LayoutBox* box = box_;
  if (const auto& cached = box->cachedMinMaxSizes(type)) return *cached;
  const style::ComputedStyle& s = box->style();
  // CSS Sizing 3 §5.2: a definite specified inline size is the box's min- and max-content contribution.
  const style::Length& w = logicalWidthLength(s, LengthKind::Main);
  MinMaxSizesResult result;
  if (w.isFixed()) {
    const BoxStrut bp = computeBorders(space, *this) + computePadding(space, s);
    LayoutUnit v = resolveInlineLength(space, s, bp, nullptr, w, LengthKind::Main);
    result.sizes = {v, v};
  } else {
    switch (box->formattingContextKind()) {
      case FormattingContextKind::Flex: result = computeMinMaxSizesFlex(*this, space, type); break;
      case FormattingContextKind::Grid: result = computeMinMaxSizesGrid(*this, space, type); break;
      case FormattingContextKind::Table: result = computeMinMaxSizesTable(*this, space, type); break;
      case FormattingContextKind::TableCell: result = computeMinMaxSizesTableCell(*this, space, type); break;
      case FormattingContextKind::Replaced: result = computeMinMaxSizesReplaced(*this, space, type); break;
      case FormattingContextKind::Fieldset: result = computeMinMaxSizesFieldset(*this, space, type); break;
      case FormattingContextKind::MathML: result = computeMinMaxSizesMathML(*this, space, type); break;
      case FormattingContextKind::Ruby: result = computeMinMaxSizesRuby(*this, space, type); break;
      case FormattingContextKind::Foreign: result = computeMinMaxSizesForeign(*this, space, type); break;
      default: result = computeMinMaxSizesBlockFlow(*this, space, type); break;
    }
  }
  box->setCachedMinMaxSizes(type, result);
  box->clearIntrinsicSizesDirty();
  return result;
}

RefPtr<const LayoutResult> BlockNode::simplifiedLayout(const LayoutResult&, const ConstraintSpace& space) const {
  // Wave 0 has no simplified path: a full layout of the box is always correct.
  box_->clearLayoutResults();
  return layout(space);
}

bool BlockNode::isFloating() const { return box_->isFloating(); }
bool BlockNode::isOutOfFlowPositioned() const { return box_->isOutOfFlowPositioned(); }
bool BlockNode::isReplaced() const { return box_->isReplaced(); }

bool BlockNode::hasAspectRatio() const {
  const css::CSSValue* v = box_->style().genericValue(css::PropertyId::AspectRatio);
  return (v && !v->isKeyword(css::Keyword::Auto)) ||
         (isReplaced() && static_cast<const LayoutReplaced*>(box_)->intrinsicSize().aspectRatio);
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
