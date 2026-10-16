// Float exclusions and layout opportunities (CSS 2.1 §9.5, CSS Shapes 1; docs/design/layout.md §6.1), copy-on-write
// so it is cheap to carry in spaces and results. Created by w0-layout; owned afterwards by layout-block-sizing.
#pragma once

#include <memory>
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

// shape-outside geometry of one float (CSS Shapes 1 §3); implemented by the shapes package.
class ShapeExclusion : public RefCounted<ShapeExclusion> {
 public:
  ~ShapeExclusion() override = default;
  // Line-left/right edges of the shape inside the band [blockStart, blockEnd) in BFC coordinates.
  virtual std::pair<LayoutUnit, LayoutUnit> lineEdges(LayoutUnit blockStart, LayoutUnit blockEnd) const = 0;
};

struct ExclusionArea {
  BfcRect rect;
  style::EFloat type = style::EFloat::Left;  // Left or Right after resolving inline-start/end
  RefPtr<ShapeExclusion> shape;
  bool operator==(const ExclusionArea& o) const { return rect == o.rect && type == o.type && shape == o.shape; }
};

struct LayoutOpportunity {
  BfcOffset start;
  LayoutUnit inlineSize;
  LayoutUnit blockEndOffset = LayoutUnit::max();  // indefinite = max
  std::vector<LayoutUnit> shapeLineLeft, shapeLineRight;  // shape-outside per line band (empty without shapes)
  bool isBlockDeltaBelowShapes(LayoutUnit blockDelta) const;
};

struct LineLayoutOpportunity {
  LayoutUnit lineLeftOffset, lineRightOffset, floatLineLeftOffset, floatLineRightOffset;
  LayoutUnit availableInlineSize() const { return lineRightOffset - lineLeftOffset; }
  LayoutUnit availableFloatInlineSize() const { return floatLineRightOffset - floatLineLeftOffset; }
};

class ExclusionSpace {
 public:
  void add(const ExclusionArea&);
  // Every opportunity at or below `offset`, top to bottom (CSS 2.1 §9.5.1 rules 1-8).
  std::vector<LayoutOpportunity> allLayoutOpportunities(BfcOffset, LayoutUnit availableInlineSize) const;
  LayoutOpportunity findLayoutOpportunity(BfcOffset, LayoutUnit availableInlineSize,
                                          LayoutUnit minimumInlineSize) const;
  // CSS 2.1 §9.5.2: the block offset below the floats a `clear` value clears; LayoutUnit::min() when none.
  LayoutUnit clearanceOffset(style::EClear) const;
  LayoutUnit lastFloatBlockStart() const;  // CSS 2.1 §9.5.1 rule 5; LayoutUnit::min() without floats
  bool hasFloats() const { return areas_ && !areas_->empty(); }
  const std::vector<ExclusionArea>& areas() const;
  bool operator==(const ExclusionSpace&) const;

 private:
  std::shared_ptr<std::vector<ExclusionArea>> areas_;
};

}  // namespace web::layout
