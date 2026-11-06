// shape-outside (CSS Shapes 1 §3-§6): the geometry lines wrap around next to a float, in BFC coordinates.
// Owned by layout-block-sizing.
#pragma once

#include "layout/exclusions/exclusion_space.h"
#include "layout/geometry/logical.h"

namespace web::layout {

class LayoutBox;

// The float's shape, or null without one (`shape-outside: none`, an image without pixels yet, which Chrome also treats
// as no shape). `borderBox`: the float's border box size; `borderBoxOffset`: where it goes in the BFC, as line-left and
// block-start; `container`: the writing mode of the float's containing block, which is what `line-left` follows;
// `percentageBase`: the inline size margins resolve against.
RefPtr<ShapeExclusion> createShapeExclusion(const LayoutBox&, PhysicalSize borderBox, BfcOffset borderBoxOffset,
                                            WritingDirectionMode container, LayoutUnit percentageBase);

}  // namespace web::layout
