// The line-by-line interface of inline layout, for the block flow (docs/design/layout.md §9-§10). InlineLayoutAlgorithm
// is the simple loop over it; a block flow that collapses margins, resolves its BFC offset and places floats calls
// layoutNextLine() itself and answers through InlineLayoutClient:
//
//   * Coordinates: block offsets are logical in the box fragment being built (the same space as
//     BoxFragmentBuilder::addChild); line-left and line-right offsets of opportunities are from the line-left edge of
//     the content box.
//   * An empty line (CSS 2.1 §9.4.2) takes no room: the margin strut is not consumed and isEmptyLine says so. Its
//     floats and out-of-flow boxes have been handled at the given block offset. Inline boxes on it have a rectangle
//     without size there, in a line fragment of no size. (InlineLayoutAlgorithm, without a client, keeps those for the
//     next line that has content: its caller takes any fragment for content.)
//   * A line with a block in an inline (layout.md §3) places nothing: blockInInline is the box, for the caller to lay
//     out as a block-level child like any other. Then it goes on with layoutNextLine(). Afterwards tell
//     placedBlockInInline() where it went: the inline boxes around it report its rectangle.
//   * Children of a line box may stick out of it (vertical-align, padding of inline boxes, atomic inlines with negative
//     margins, `line-height` smaller than the font), and scrollable overflow accumulation needs to look inside.
//   * Text of a clamped or truncated line: LayoutText::fragmentRefs() keeps the whole text, hidden for paint as a
//     fragment with an empty shape; the visible part and the ellipsis are further children of the line (isEllipsis)
//     without a ref. See the comment at the top of inline_layout_algorithm.cpp for what lines past the clamp point do.
//
// Owned by layout-inline-lines.
#pragma once

#include <memory>
#include <optional>
#include <vector>

#include "layout/fragment/box_fragment_builder.h"
#include "layout/inline/inline_node.h"
#include "layout/inline/line_breaker.h"

namespace web::layout {

// A layout opportunity for lines (CSS 2.1 §9.5, as ExclusionSpace::allLayoutOpportunities gives them: the largest free
// rectangles): a line fits in it when it lies inside the block range [blockStart, blockEnd).
struct LineOpportunityBand {
  LineLayoutOpportunity edges;
  LayoutUnit blockStart;
  LayoutUnit blockEnd = LayoutUnit::max();
};

// What inline layout asks of the block flow (Blink's exclusion space and float placement, behind one interface).
class InlineLayoutClient : public LineFloatHandler {
 public:
  // The opportunities at or below `blockOffset`, top to bottom. The last one must be unbounded downwards.
  virtual std::vector<LineOpportunityBand> lineOpportunities(LayoutUnit blockOffset,
      LayoutUnit availableInlineSize) = 0;
  // CSS Shapes 1 §3: the edges of a band for a line of this block size `blockDelta` below its top. Without
  // shapes-outside these are the band's edges.
  virtual LineLayoutOpportunity lineOpportunityIn(const LineOpportunityBand& band, LayoutUnit /*lineBlockSize*/,
                                                  LayoutUnit /*blockDelta*/) {
    return band.edges;
  }
  // CSS Shapes 1: whether lines moved down inside the band could still get wider (Blink's IsBlockDeltaBelowShapes).
  virtual bool isBlockDeltaBelowShapes(const LineOpportunityBand&, LayoutUnit /*blockDelta*/) { return false; }
  // A float of this line that did not go on the line: CSS 2.1 §9.5.1 places it no higher than the next line.
  virtual void placeFloatAfterLine(LayoutBox&, LayoutUnit nextLineBlockOffset) = 0;
};

struct InlineLineResult {
  bool isEmptyLine = false;
  LayoutBox* blockInInline = nullptr;
  bool isHiddenByLineClamp = false;  // past the clamp point: it is in the scrollable overflow only, and takes no room
  LayoutUnit blockOffset;            // of the line's top: lower than asked for when it had to move past floats
  LayoutUnit blockSize;
  FontHeight metrics;
  std::optional<LayoutUnit> baseline;                // in the block's logical space; none on an empty line
  style::EClear clearAfter = style::EClear::None;    // a <br clear> ended the line (CSS 2.1 §9.5.2)
  LayoutUnit blockEnd() const { return blockOffset + blockSize; }
};

class InlineLinesLayouter {
 public:
  // `client` may be null: no exclusions, and floats of this formatting context go next to the line at the block offset
  // it ends at. `fragmentIndex`: which fragment of the box this is (fragmentation).
  InlineLinesLayouter(InlineNode, const ConstraintSpace&, const InlineBreakToken*, BoxFragmentBuilder&,
                      InlineLayoutClient* client = nullptr, uint32_t fragmentIndex = 0);
  ~InlineLinesLayouter();
  bool isFinished() const;
  InlineLineResult layoutNextLine(LayoutUnit blockOffset);
  // The block in an inline of the last line was placed there, in the block's logical coordinates.
  void placedBlockInInline(const LayoutBox&, const LogicalRect&);
  // Where the next line starts in the text, null at the start.
  const RefPtr<const InlineBreakToken>& breakToken() const;
  // CSS Inline 3 §5: an initial letter box of the formatting context sinks below its lines up to here. Block containers
  // extend to contain it (null when there is none).
  std::optional<LayoutUnit> initialLetterBlockEnd() const;
  // Lines made so far that were not empty, for `-webkit-line-clamp` across nested blocks.
  unsigned linesPlaced() const;

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace web::layout
