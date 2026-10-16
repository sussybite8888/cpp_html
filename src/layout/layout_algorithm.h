// Entry points of every formatting context (docs/design/layout.md §7, §11; ARCHITECTURE.md §9 "Algorithm
// interface"), dispatched by BlockNode::layout from LayoutBox::formattingContextKind(). Wave 0 stubs every
// non-block context in its own directory by falling back to block flow; the owning packages replace those files.
#pragma once

#include "base/ref_counted.h"
#include "layout/geometry/logical.h"
#include "layout/layout_result.h"

namespace web::layout {

class BlockBreakToken;
class BlockNode;
class ConstraintSpace;
class LayoutResult;

#define WEB_LAYOUT_DECLARE_ALGORITHM(Name)                                                                \
  RefPtr<const LayoutResult> layout##Name(const BlockNode&, const ConstraintSpace&, const BlockBreakToken*); \
  MinMaxSizesResult computeMinMaxSizes##Name(const BlockNode&, const ConstraintSpace&, MinMaxSizesType);

WEB_LAYOUT_DECLARE_ALGORITHM(BlockFlow)      // block/ (layout-block-sizing): block flow + inline formatting contexts
WEB_LAYOUT_DECLARE_ALGORITHM(Flex)           // flex/ (layout-flex), including -webkit-box
WEB_LAYOUT_DECLARE_ALGORITHM(Grid)           // grid/ (layout-grid)
WEB_LAYOUT_DECLARE_ALGORITHM(Table)          // table/ (layout-table)
WEB_LAYOUT_DECLARE_ALGORITHM(TableRowGroup)
WEB_LAYOUT_DECLARE_ALGORITHM(TableRow)
WEB_LAYOUT_DECLARE_ALGORITHM(TableCell)      // block flow with cell constraints
WEB_LAYOUT_DECLARE_ALGORITHM(Replaced)       // replaced/ (layout-replaced-forms)
WEB_LAYOUT_DECLARE_ALGORITHM(Fieldset)       // forms/ (layout-replaced-forms)
WEB_LAYOUT_DECLARE_ALGORITHM(Frameset)       // forms/ (layout-replaced-forms)
WEB_LAYOUT_DECLARE_ALGORITHM(MathML)         // mathml/ (layout-mathml)
WEB_LAYOUT_DECLARE_ALGORITHM(Ruby)           // ruby/ (layout-ruby)
WEB_LAYOUT_DECLARE_ALGORITHM(Multicol)       // multicol/ (layout-multicol-fragmentation): block flow with columns
WEB_LAYOUT_DECLARE_ALGORITHM(Foreign)        // dispatches to the box's ForeignLayoutAlgorithm (foreign_layout.h)

#undef WEB_LAYOUT_DECLARE_ALGORITHM

// Wave-0 stub body (docs/design/layout.md §15): a formatting context that is not implemented yet lays out as block
// flow. Each owning package replaces the use in its directory with the real algorithm.
#define WEB_LAYOUT_BLOCK_FLOW_FALLBACK(Name)                                                                  \
  RefPtr<const LayoutResult> layout##Name(const BlockNode& n, const ConstraintSpace& s, const BlockBreakToken* t) { \
    return layoutBlockFlow(n, s, t);                                                                          \
  }                                                                                                           \
  MinMaxSizesResult computeMinMaxSizes##Name(const BlockNode& n, const ConstraintSpace& s, MinMaxSizesType t) {   \
    return computeMinMaxSizesBlockFlow(n, s, t);                                                              \
  }

}  // namespace web::layout
