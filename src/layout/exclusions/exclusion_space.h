// Float exclusions and layout opportunities (CSS 2.1 §9.5, CSS Shapes 1; docs/design/layout.md §6.1), copy-on-write
// so it is cheap to carry in spaces and results. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "base/ref_counted.h"
#include "layout/geometry/logical.h"
#include "style/computed_style.h"

namespace web::layout {

// A float's margin box in BFC coordinates.
struct BfcRect {
  BfcOffset start, end;
  constexpr bool operator==(const BfcRect&) const = default;
};

// shape-outside geometry of one float (CSS Shapes 1 §3), exclusions/shape_outside.h makes it.
class ShapeExclusion : public RefCounted<ShapeExclusion> {
 public:
  ~ShapeExclusion() override = default;
  // Line-left/right edges of the shape inside the band [blockStart, blockEnd) in BFC coordinates; right < left when the
  // shape has nothing in that band.
  virtual std::pair<LayoutUnit, LayoutUnit> lineEdges(LayoutUnit blockStart, LayoutUnit blockEnd) const = 0;
};

struct ExclusionArea {
  BfcRect rect;
  style::EFloat type = style::EFloat::Left;  // Left or Right after resolving inline-start/end
  RefPtr<ShapeExclusion> shape;
  LayoutUnit shapeBlockDelta;  // how far the area moved in the BFC since the shape was made
  bool operator==(const ExclusionArea& o) const { return rect == o.rect && type == o.type && shape == o.shape; }
};

struct LayoutOpportunity {
  BfcOffset start;
  LayoutUnit inlineSize;
  LayoutUnit blockEndOffset = LayoutUnit::max();  // indefinite = max
  LayoutUnit shapesBlockEnd = LayoutUnit::min();  // how far down shape-outside floats reach; min without any
  LayoutUnit lineEndOffset() const { return start.lineOffset + inlineSize; }
  bool isBlockSizeIndefinite() const { return blockEndOffset == LayoutUnit::max(); }
  LayoutUnit blockSize() const { return isBlockSizeIndefinite() ? LayoutUnit::max() : blockEndOffset - start.blockOffset; }
  // Without shape-outside every band is rectangular, so any delta is below the shapes.
  bool isBlockDeltaBelowShapes(LayoutUnit blockDelta) const { return start.blockOffset + blockDelta >= shapesBlockEnd; }
};

struct LineLayoutOpportunity {
  LayoutUnit lineLeftOffset, lineRightOffset, floatLineLeftOffset, floatLineRightOffset;
  LayoutUnit availableInlineSize() const { return lineRightOffset - lineLeftOffset; }
  LayoutUnit availableFloatInlineSize() const { return floatLineRightOffset - floatLineLeftOffset; }
};

// The geometry is kept as bands of the block axis, each with the free inline range the floats leave. A left float takes
// everything on its line-left, a right float everything on its line-right (CSS 2.1 §9.5.1 rules 2 and 3: no float goes
// beside another on the wrong side, so the free space of a band is one range), which is the shape Blink's shelves
// describe. A query reads that list from its offset down.
class ExclusionSpace {
 public:
  void add(const ExclusionArea&);
  // Every opportunity at or below `offset`, top to bottom (CSS 2.1 §9.5.1 rules 1-8): the largest free rectangles, the
  // wide closed-off ones first at the same offset. The last one is unbounded downwards.
  std::vector<LayoutOpportunity> allLayoutOpportunities(BfcOffset, LayoutUnit availableInlineSize) const;
  // The same, one at a time, until `visit` answers true (a page with many floats rarely needs more than the first).
  void forEachLayoutOpportunity(BfcOffset, LayoutUnit availableInlineSize,
                                const std::function<bool(const LayoutOpportunity&)>& visit) const;
  // The first opportunity with room for the given size; the last one when none has.
  LayoutOpportunity findLayoutOpportunity(BfcOffset, LayoutUnit availableInlineSize, LayoutUnit minimumInlineSize,
                                          LayoutUnit minimumBlockSize = LayoutUnit()) const;
  // The unbounded one at the end of what forEachLayoutOpportunity would go through, directly.
  LayoutOpportunity lastLayoutOpportunity(BfcOffset, LayoutUnit availableInlineSize) const;
  // CSS 2.1 §9.5.2: the block offset below the floats a `clear` value clears; LayoutUnit::min() when none.
  LayoutUnit clearanceOffset(style::EClear) const;
  LayoutUnit lastFloatBlockStart() const;  // CSS 2.1 §9.5.1 rule 5; LayoutUnit::min() without floats
  // CSS Inline 3 §5: where an initial letter of the last paragraph ends, for the block after it; min when none.
  void addInitialLetterClearance(LayoutUnit blockEnd);
  void clearInitialLetterClearance();
  LayoutUnit initialLetterClearance() const { return data_ ? data_->initialLetterClearance : LayoutUnit::min(); }
  bool hasFloats() const { return data_ && !data_->areas.empty(); }
  bool hasShapes() const { return data_ && data_->hasShapes; }
  const std::vector<ExclusionArea>& areas() const;
  // The line-left and line-right edges a line in [blockStart, blockEnd) gets inside `rect`, with shape-outside: a
  // shape cuts less than the float's margin box (CSS Shapes 1 §2). `containerLeft` and `containerRight` are the edges
  // without floats.
  std::pair<LayoutUnit, LayoutUnit> lineEdgesWithShapes(const LayoutOpportunity& rect, LayoutUnit containerLeft,
                                                        LayoutUnit containerRight, LayoutUnit blockStart,
                                                        LayoutUnit blockEnd) const;
  ExclusionSpace movedBy(LayoutUnit blockDelta) const;  // everything down by the delta
  bool operator==(const ExclusionSpace&) const;

 private:
  struct Band {
    LayoutUnit blockStart;  // it lasts until the next band
    LayoutUnit left = LayoutUnit::min(), right = LayoutUnit::max();
  };
  struct Data {
    std::vector<ExclusionArea> areas;
    std::vector<Band> bands;
    LayoutUnit leftClearance = LayoutUnit::min(), rightClearance = LayoutUnit::min(),
               lastFloatBlockStart = LayoutUnit::min(), shapesBlockEnd = LayoutUnit::min(),
               initialLetterClearance = LayoutUnit::min();
    bool hasShapes = false;
  };
  Data& mutableData();
  size_t splitBandAt(Data&, LayoutUnit blockOffset);
  std::shared_ptr<Data> data_;
};

}  // namespace web::layout
