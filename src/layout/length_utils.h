// Sizing helpers shared by every algorithm (docs/design/layout.md §8): CSS 2.1 §10.2-§10.7, CSS Box Sizing 3/4,
// CSS Sizing 3 §5 intrinsic keywords, CSS Sizing 4 §4-§5 aspect-ratio and contain-intrinsic-size, Blink's rounding.
// Sizes returned are border-box sizes in the box's own writing mode, unless a comment says otherwise.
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

// `intrinsic` is called for the keywords that need it, and gets asked at most once per call.
LayoutUnit resolveInlineLength(const ConstraintSpace&, const style::ComputedStyle&, const BoxStrut& borderPadding,
                               std::function<MinMaxSizesResult()> intrinsic, const style::Length&, LengthKind);
// A length that cannot resolve (auto, a percentage of an indefinite size, a keyword with an indefinite intrinsic size)
// gives `intrinsicBlockSize` for Main, the borders and padding for Min, LayoutUnit::max() for Max.
LayoutUnit resolveBlockLength(const ConstraintSpace&, const style::ComputedStyle&, const BoxStrut& borderPadding,
                              const style::Length&, LayoutUnit intrinsicBlockSize, LengthKind);
// CSS 2.1 §10.2: a percentage of an indefinite size, or anything else block layout cannot know up front, behaves as auto.
bool blockLengthUnresolvable(const ConstraintSpace&, const style::Length&);
// CSS 2.1 §10.3 with min/max clamping (§10.4), aspect-ratio (CSS Sizing 4 §4.1) and box-sizing.
LayoutUnit computeInlineSizeForFragment(const ConstraintSpace&, const BlockNode&, const BoxStrut& borderPadding,
                                        const MinMaxSizes* overrideIntrinsic = nullptr);
// CSS 2.1 §10.6 with min/max clamping (§10.7) and aspect-ratio. `intrinsicBlockSize` is the border-box size of the
// content, kIndefiniteSize before layout: the result is then kIndefiniteSize unless the size does not depend on content.
LayoutUnit computeBlockSizeForFragment(const ConstraintSpace&, const BlockNode&, const BoxStrut& borderPadding,
                                       LayoutUnit intrinsicBlockSize, std::optional<LayoutUnit> inlineSize);
// Layout sizes the box; Intrinsic answers for its min-content and max-content sizes (computeMinMaxSizesReplaced). They differ
// only for a box with a ratio but no natural width or height whose width and height behave as auto: it fills the available
// inline size, and contributes 0 (300px for a percentage width).
enum class ReplacedSizeMode : uint8_t { Layout, Intrinsic };
LogicalSize computeReplacedSize(const BlockNode&, const ConstraintSpace&, const BoxStrut& borderPadding,
                                ReplacedSizeMode = ReplacedSizeMode::Layout);
// CSS Images 3 §4: a replaced box with a natural aspect ratio and neither a natural width nor a natural height (an <svg>
// with a viewBox and no width or height, an <img> of one).
bool isRatioOnlyReplaced(const BlockNode&);
// The used min-inline-size and max-inline-size of the box (max is never below min).
MinMaxSizes computeMinMaxInlineSizes(const ConstraintSpace&, const BlockNode&, const BoxStrut&);
MinMaxSizes computeMinMaxBlockSizes(const ConstraintSpace&, const BlockNode&, const BoxStrut&, LayoutUnit intrinsicBlockSize);
BoxStrut computeBorders(const ConstraintSpace&, const BlockNode&);
BoxStrut computePadding(const ConstraintSpace&, const style::ComputedStyle&);
// Margins of a box whose own space is `space`, percentages against `parent`'s inline percentage resolution size.
BoxStrut computeMarginsFor(const ConstraintSpace& space, const style::ComputedStyle&, const ConstraintSpace& parent);
// Margins in the writing mode of the container, percentages of the given inline size; auto margins are 0.
BoxStrut computeMarginsInContainer(const style::ComputedStyle&, LayoutUnit percentBase, WritingDirectionMode container);
BoxStrut computeScrollbars(const ConstraintSpace&, const BlockNode&);  // zero in headless (ARCHITECTURE.md §15)
// CSS 2.1 §10.3.3: what auto inline margins take of the free space, and -webkit-center and friends without any. The
// margin on the far side comes out as whatever is left, which an RTL line-left calculation needs.
void resolveInlineAutoMargins(const style::ComputedStyle&, const style::ComputedStyle& containerStyle,
                              WritingDirectionMode container, LayoutUnit availableInlineSize, LayoutUnit inlineSize,
                              BoxStrut& margins);
LayoutUnit inlineOffsetForTextAlign(const style::ComputedStyle&, LayoutUnit spaceLeft);
bool isBlockSizeIndefinite(const ConstraintSpace&);
// CSS 2.1 §10.8.1: used line-height, and the inline box height (ascent/descent with half-leading) of a style.
LayoutUnit computedLineHeight(const style::ComputedStyle&);
FontHeight inlineBoxHeight(const style::ComputedStyle&);

// CSS Sizing 3 §5.2: what a box contributes to its container's intrinsic sizes: its size when the preferred size does
// not depend on the content, clamped by min and max. Borders and padding are in, margins are the caller's.
// BlockNode::computeMinMaxSizes answers with this.
MinMaxSizesResult computeMinAndMaxContentContribution(WritingMode containerWritingMode, const BlockNode&,
                                                      const ConstraintSpace& childSpace, MinMaxSizesType);
// CSS Flexbox 1 §4.5, CSS Grid 2 §6.6: `min-width: auto` of an item, its content-based minimum size in its inline axis:
// the smaller of its specified size and its min-content size, capped by its max size; 0 for a scroll container.
LayoutUnit contentBasedMinimumInlineSize(const ConstraintSpace&, const BlockNode&, const BoxStrut& borderPadding);
// CSS Sizing 4 §4.1: the inline size a non-replaced box has from its aspect ratio and a definite block size.
std::optional<LayoutUnit> inlineSizeFromAspectRatio(const BlockNode&, const ConstraintSpace&, const BoxStrut& borderPadding);
// CSS Position 3 §3.2 relative offset of a box: left over right, top over bottom, in the container's writing mode;
// percentages of `available`, whose indefinite block size makes them auto.
LogicalOffset computeRelativeOffset(const style::ComputedStyle&, WritingDirectionMode container, LogicalSize available);
// CSS Containment 2 §3.1 and CSS Sizing 4 §5.2: size containment per axis and the contain-intrinsic-size that stands in
// for the content (as a content-box size), kIndefiniteSize when there is none.
bool shouldApplyInlineSizeContainment(const LayoutBox&);
bool shouldApplyBlockSizeContainment(const LayoutBox&);
LayoutUnit overrideIntrinsicContentInlineSize(const LayoutBox&);
LayoutUnit overrideIntrinsicContentBlockSize(const LayoutBox&);
// Whether the percentage block size of a box's children passes through it (HTML quirks "percentage height calculation",
// and a box with an indefinite height is transparent to it then).
bool usesParentPercentageResolutionBlockSizeForChildren(const LayoutBox&);
// What the atomic inlines, floats and blocks of a block container's lines resolve a percentage block size against (CSS 2.1
// §10.5): the container's content-box block size when that does not depend on its content, else the quirk's pass-through or
// indefinite. `space` is the container's own space; `inlineSize`, when known, serves a block size from an aspect-ratio.
LayoutUnit percentageBlockSizeOfChildren(const ConstraintSpace& space, const BlockNode& container, std::optional<LayoutUnit> inlineSize = std::nullopt);
// CSS Sizing 3 §3: `width: auto` of these fits the content even as block-level boxes (Blink's AutoWidthShouldFitContent).
bool autoInlineSizeShouldFitContent(const LayoutBox&);
// HTML quirks: the root and <body> fill the viewport; <body> and table cells ignore quirky margins at their edges.
bool isQuirkyAndFillsViewport(const LayoutBox&);
bool isQuirkyContainer(const LayoutBox&);
// CSS Overflow 3 §3.3: the viewport has the overflow of the root or, when that is visible, of the first <body> child of the
// root (unless either has containment, as in Blink's Document::ViewportDefiningElement). The box does not clip or scroll.
bool overflowPropagatesToViewport(const LayoutBox&);
bool isScrollContainerAfterPropagation(const LayoutBox&);
bool establishesNewFormattingContextAfterPropagation(const LayoutBox&);
// CSS 2.1 §10.3 in the other direction (CSS Writing Modes 4 §7.3): what an orthogonal flow root gets for its inline axis
// when its containing block's block size is indefinite. Takes the parent's definite limits and the initial containing block.
LayoutUnit orthogonalFallbackInlineSize(const style::ComputedStyle& parent, const LayoutBox& child);
// A float's or clear's logical value by the direction of its containing block (CSS Logical 1 §3.2).
style::EFloat resolvedFloat(const style::ComputedStyle&, TextDirection containerDirection);
style::EClear resolvedClear(const style::ComputedStyle&, TextDirection containerDirection);

}  // namespace web::layout
