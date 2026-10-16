// Sizing helpers shared by every algorithm (docs/design/layout.md §8): CSS 2.1 §10.2-§10.7, CSS Box Sizing 3/4,
// CSS Sizing 3 §5 intrinsic keywords. Sizes returned are border-box sizes in the box's own writing mode.
// Created by w0-layout (box-sizing, percentages, min/max, shrink-to-fit, simple replaced sizing); owned afterwards
// by layout-block-sizing.
#pragma once

#include <functional>
#include <optional>

#include "layout/constraint_space.h"
#include "layout/geometry/logical.h"
#include "layout/layout_input_node.h"
#include "layout/layout_types.h"
#include "style/computed_style.h"

namespace web::layout {

// A <length-percentage> against `percentBase` (an indefinite base resolves percentages against 0); non-specified
// lengths (auto, keywords) resolve to 0.
LayoutUnit resolveLengthOrZero(const style::Length&, LayoutUnit percentBase);
PhysicalBoxStrut computePhysicalMargins(const style::ComputedStyle&, LayoutUnit percentBase);
PhysicalBoxStrut computePhysicalPadding(const style::ComputedStyle&, LayoutUnit percentBase);
// The logical width/height properties of a style in its own writing mode (CSS Writing Modes 4 §6.2).
const style::Length& logicalWidthLength(const style::ComputedStyle&, LengthKind);
const style::Length& logicalHeightLength(const style::ComputedStyle&, LengthKind);

LayoutUnit resolveInlineLength(const ConstraintSpace&, const style::ComputedStyle&, const BoxStrut& borderPadding,
                               std::function<MinMaxSizesResult()> intrinsic, const style::Length&, LengthKind);
LayoutUnit resolveBlockLength(const ConstraintSpace&, const style::ComputedStyle&, const BoxStrut& borderPadding,
                              const style::Length&, LayoutUnit intrinsicBlockSize, LengthKind);
LayoutUnit computeInlineSizeForFragment(const ConstraintSpace&, const BlockNode&, const BoxStrut& borderPadding,
                                        const MinMaxSizes* overrideIntrinsic = nullptr);
LayoutUnit computeBlockSizeForFragment(const ConstraintSpace&, const BlockNode&, const BoxStrut& borderPadding,
                                       LayoutUnit intrinsicBlockSize, std::optional<LayoutUnit> inlineSize);
LogicalSize computeReplacedSize(const BlockNode&, const ConstraintSpace&, const BoxStrut& borderPadding);
MinMaxSizes computeMinMaxInlineSizes(const ConstraintSpace&, const BlockNode&, const BoxStrut&);
BoxStrut computeBorders(const ConstraintSpace&, const BlockNode&);
BoxStrut computePadding(const ConstraintSpace&, const style::ComputedStyle&);
// Margins of a box whose own space is `space`, percentages against `parent`'s inline percentage resolution size.
BoxStrut computeMarginsFor(const ConstraintSpace& space, const style::ComputedStyle&, const ConstraintSpace& parent);
BoxStrut computeScrollbars(const ConstraintSpace&, const BlockNode&);  // zero in headless (ARCHITECTURE.md §15)
LayoutUnit inlineOffsetForTextAlign(const style::ComputedStyle&, LayoutUnit spaceLeft);
bool isBlockSizeIndefinite(const ConstraintSpace&);
// CSS 2.1 §10.8.1: used line-height, and the inline box height (ascent/descent with half-leading) of a style.
LayoutUnit computedLineHeight(const style::ComputedStyle&);
FontHeight inlineBoxHeight(const style::ComputedStyle&);

}  // namespace web::layout
