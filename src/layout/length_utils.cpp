// Sizing helpers (docs/design/layout.md §8). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/length_utils.h"

#include <algorithm>

#include "dom/document.h"
#include "layout/layout_object.h"
#include "layout/layout_view.h"
#include "style/types/box.h"

namespace web::layout {

namespace {

bool isHTMLElementNamed(const LayoutBox& box, std::initializer_list<const char*> names) {
  const dom::Node* node = box.node();
  if (!node || !node->isElementNode() || box.isPseudoElement()) return false;
  const auto& e = static_cast<const dom::Element&>(*node);
  if (!e.isHTMLElement()) return false;
  for (const char* name : names)
    if (e.localName() == AtomicString(name)) return true;
  return false;
}

// CSS Box Sizing 3 §4: a specified size is the content box unless box-sizing: border-box; the border box can never
// be smaller than borders + padding.
LayoutUnit toBorderBox(const style::ComputedStyle& s, LayoutUnit v, LayoutUnit bpSum) {
  if (s.boxSizing() == style::EBoxSizing::BorderBox) return gfx::layoutMax(v, bpSum);
  return v.clampNegativeToZero() + bpSum;
}

// Margins of the box itself, for what auto sizes leave of the available size.
BoxStrut selfMargins(const ConstraintSpace& space, const style::ComputedStyle& s) {
  return computePhysicalMargins(s, space.marginPaddingPercentageBase()).toLogical(space.writingDirection());
}

// CSS Sizing 4 §4.1: the preferred aspect ratio of a box, with the natural one of a replaced box where `auto` says so.
struct RatioInfo {
  bool has = false;
  double ratio = 0;           // width / height, physical
  bool explicitRatio = false;  // from the property: it goes by box-sizing; a natural ratio is for the content box
};

RatioInfo ratioOf(const BlockNode& node) {
  RatioInfo info;
  const style::AspectRatio a = style::aspectRatioOf(node.style());
  if (a.hasAuto || !a.hasRatio) {
    if (node.box() && node.box()->isReplaced()) {
      const gfx::IntrinsicSize natural = static_cast<const LayoutReplaced*>(node.box())->intrinsicSize();
      if (natural.aspectRatio && *natural.aspectRatio > 0) {
        info.has = true;
        info.ratio = *natural.aspectRatio;
        return info;
      }
      if (natural.width && natural.height && *natural.width > 0 && *natural.height > 0) {
        info.has = true;
        info.ratio = *natural.width / *natural.height;
        return info;
      }
    }
  }
  if (a.hasRatio && a.ratio() > 0) {
    info.has = true;
    info.ratio = a.ratio();
    info.explicitRatio = true;
  }
  return info;
}

// Blink's LogicalAspectRatio: inline / block in the box's own writing mode.
double logicalRatio(const RatioInfo& info, const style::ComputedStyle& s) {
  return s.isHorizontalWritingMode() ? info.ratio : 1 / info.ratio;
}

LayoutUnit ratioSide(LayoutUnit other, double factor) {
  const double v = other.toDouble() * factor;
  if (!(v < LayoutUnit::max().toDouble())) return LayoutUnit::nearlyMax();
  return LayoutUnit::fromFloatRound(static_cast<float>(v));
}

// CSS Sizing 4 §4.1, border-box sizes in: the ratio applies to the box box-sizing names when it is explicit.
LayoutUnit blockFromRatio(const RatioInfo& info, const style::ComputedStyle& s, const BoxStrut& bp, LayoutUnit inlineSize) {
  const double r = logicalRatio(info, s);
  if (info.explicitRatio && s.boxSizing() == style::EBoxSizing::BorderBox)
    return gfx::layoutMax(ratioSide(inlineSize, 1 / r), bp.blockSum());
  return ratioSide((inlineSize - bp.inlineSum()).clampNegativeToZero(), 1 / r) + bp.blockSum();
}

LayoutUnit inlineFromRatio(const RatioInfo& info, const style::ComputedStyle& s, const BoxStrut& bp, LayoutUnit blockSize) {
  const double r = logicalRatio(info, s);
  if (info.explicitRatio && s.boxSizing() == style::EBoxSizing::BorderBox)
    return gfx::layoutMax(ratioSide(blockSize, r), bp.inlineSum());
  return ratioSide((blockSize - bp.blockSum()).clampNegativeToZero(), r) + bp.inlineSum();
}

bool isAutoLike(const style::Length& l) {
  // calc-size() has no expression in style::Length (contract change requested): its basis is usually auto.
  return l.isAuto() || l.type() == style::Length::Type::CalcSize;
}

}  // namespace

LayoutUnit resolveLengthOrZero(const style::Length& l, LayoutUnit base) {
  if (!l.isSpecified()) return LayoutUnit();
  return l.resolve(base < LayoutUnit() ? LayoutUnit() : base);
}

PhysicalBoxStrut computePhysicalMargins(const style::ComputedStyle& s, LayoutUnit base) {
  return {resolveLengthOrZero(s.marginTop(), base), resolveLengthOrZero(s.marginRight(), base),
          resolveLengthOrZero(s.marginBottom(), base), resolveLengthOrZero(s.marginLeft(), base)};
}

PhysicalBoxStrut computePhysicalPadding(const style::ComputedStyle& s, LayoutUnit base) {
  return {resolveLengthOrZero(s.paddingTop(), base), resolveLengthOrZero(s.paddingRight(), base),
          resolveLengthOrZero(s.paddingBottom(), base), resolveLengthOrZero(s.paddingLeft(), base)};
}

const style::Length& logicalWidthLength(const style::ComputedStyle& s, LengthKind k) {
  const bool h = s.isHorizontalWritingMode();
  switch (k) {
    case LengthKind::Min: return h ? s.minWidth() : s.minHeight();
    case LengthKind::Max: return h ? s.maxWidth() : s.maxHeight();
    default: return h ? s.width() : s.height();
  }
}

const style::Length& logicalHeightLength(const style::ComputedStyle& s, LengthKind k) {
  const bool h = s.isHorizontalWritingMode();
  switch (k) {
    case LengthKind::Min: return h ? s.minHeight() : s.minWidth();
    case LengthKind::Max: return h ? s.maxHeight() : s.maxWidth();
    default: return h ? s.height() : s.width();
  }
}

// CSS Sizing 3 §3.1 and §5.1: lengths, percentages against the inline percentage resolution size, the intrinsic
// keywords, `stretch`. `auto` and `none` mean no constraint here: what auto does as a preferred size is decided by
// computeInlineSizeForFragment.
LayoutUnit resolveInlineLength(const ConstraintSpace& space, const style::ComputedStyle& s, const BoxStrut& bp,
                               std::function<MinMaxSizesResult()> intrinsic, const style::Length& l, LengthKind kind) {
  using T = style::Length::Type;
  if (isAutoLike(l) || l.isNone() || l.isNormal()) return kind == LengthKind::Max ? LayoutUnit::max() : bp.inlineSum();
  if (l.isSpecified())
    return toBorderBox(s, l.resolve(space.percentageResolutionSize().inlineSize.clampNegativeToZero()), bp.inlineSum());
  const LayoutUnit available = space.availableSize().inlineSize;
  const LayoutUnit fillAvailable =
      available == kIndefiniteSize ? kIndefiniteSize : (available - selfMargins(space, s).inlineSum()).clampNegativeToZero();
  if (l.type() == T::Stretch) {
    if (fillAvailable == kIndefiniteSize) return kind == LengthKind::Max ? LayoutUnit::max() : bp.inlineSum();
    return gfx::layoutMax(fillAvailable, bp.inlineSum());
  }
  const MinMaxSizes sizes = intrinsic ? intrinsic().sizes : MinMaxSizes{bp.inlineSum(), bp.inlineSum()};
  switch (l.type()) {
    case T::MinContent: case T::MinIntrinsic: return sizes.minSize;
    case T::MaxContent: return sizes.maxSize;
    default: break;
  }
  // fit-content(<length-percentage>) clamps at its argument, fit-content and content at the available size.
  if (const style::Length* arg = l.fitContentArgument()) {
    if (arg->isSpecified())
      return sizes.shrinkToFit(
          toBorderBox(s, arg->resolve(space.percentageResolutionSize().inlineSize.clampNegativeToZero()), bp.inlineSum()));
  }
  if (fillAvailable == kIndefiniteSize) return sizes.maxSize;
  return sizes.shrinkToFit(fillAvailable);
}

bool blockLengthUnresolvable(const ConstraintSpace& space, const style::Length& l) {
  if (isAutoLike(l) || l.isNone() || l.isNormal()) return true;
  if (l.type() == style::Length::Type::Stretch) return space.availableSize().blockSize == kIndefiniteSize;
  if (l.isSpecified()) return l.hasPercent() && space.percentageResolutionSize().blockSize == kIndefiniteSize;
  return true;  // the intrinsic keywords: the content decides
}

LayoutUnit resolveBlockLength(const ConstraintSpace& space, const style::ComputedStyle& s, const BoxStrut& bp,
                              const style::Length& l, LayoutUnit intrinsicBlockSize, LengthKind kind) {
  if (!blockLengthUnresolvable(space, l)) {
    if (l.isSpecified()) return toBorderBox(s, l.resolve(space.percentageResolutionSize().blockSize), bp.blockSum());
    const BoxStrut margins = selfMargins(space, s);
    const LayoutUnit taken = (space.stretchIgnoresBlockStartMargin() ? LayoutUnit() : margins.blockStart) +
                             (space.stretchIgnoresBlockEndMargin() ? LayoutUnit() : margins.blockEnd);
    return gfx::layoutMax((space.availableSize().blockSize - taken).clampNegativeToZero(), bp.blockSum());
  }
  // CSS Sizing 3 §5.1: min-content, max-content and fit-content block sizes are the content's; min and max act on it.
  const bool isKeyword = !isAutoLike(l) && !l.isNone() && !l.isNormal() && !l.isSpecified() &&
                         l.type() != style::Length::Type::Stretch;
  if (kind == LengthKind::Max) return isKeyword && intrinsicBlockSize != kIndefiniteSize ? intrinsicBlockSize : LayoutUnit::max();
  if (kind == LengthKind::Min) return isKeyword && intrinsicBlockSize != kIndefiniteSize ? intrinsicBlockSize : bp.blockSum();
  return intrinsicBlockSize;
}

MinMaxSizes computeMinMaxInlineSizes(const ConstraintSpace& space, const BlockNode& node, const BoxStrut& bp) {
  const style::ComputedStyle& s = node.style();
  const auto intrinsic = [&]() { return node.computeIntrinsicSizes(MinMaxSizesType::Content, space); };
  MinMaxSizes sizes{resolveInlineLength(space, s, bp, intrinsic, logicalWidthLength(s, LengthKind::Min), LengthKind::Min),
                    resolveInlineLength(space, s, bp, intrinsic, logicalWidthLength(s, LengthKind::Max), LengthKind::Max)};
  sizes.maxSize = gfx::layoutMax(sizes.maxSize, sizes.minSize);
  return sizes;
}

MinMaxSizes computeMinMaxBlockSizes(const ConstraintSpace& space, const BlockNode& node, const BoxStrut& bp,
                                    LayoutUnit intrinsicBlockSize) {
  const style::ComputedStyle& s = node.style();
  MinMaxSizes sizes{resolveBlockLength(space, s, bp, logicalHeightLength(s, LengthKind::Min), intrinsicBlockSize, LengthKind::Min),
                    resolveBlockLength(space, s, bp, logicalHeightLength(s, LengthKind::Max), intrinsicBlockSize, LengthKind::Max)};
  sizes.maxSize = gfx::layoutMax(sizes.maxSize, sizes.minSize);
  return sizes;
}

// CSS 2.1 §10.3.3 (in-flow blocks stretch: available minus margins) and §10.3.5/§10.3.7/§10.3.9 (floats, abspos and
// inline-blocks shrink to fit), then min/max clamping (§10.4). CSS Sizing 4 §4.1: with a definite block size and an
// aspect ratio an auto inline size comes from the block size, §5.1 keeps it at least as wide as the content then.
LayoutUnit computeInlineSizeForFragment(const ConstraintSpace& space, const BlockNode& node, const BoxStrut& bp,
                                        const MinMaxSizes* overrideIntrinsic) {
  if (space.isFixedInlineSize()) return space.availableSize().inlineSize;
  if (node.isReplaced()) return computeReplacedSize(node, space, bp).inlineSize;
  const style::ComputedStyle& s = node.style();
  std::optional<MinMaxSizesResult> cached;
  const auto intrinsic = [&]() -> MinMaxSizesResult {
    if (!cached) {
      cached = overrideIntrinsic ? MinMaxSizesResult{*overrideIntrinsic, false}
                                 : node.computeIntrinsicSizes(MinMaxSizesType::Content, space);
    }
    return *cached;
  };
  const style::Length& main = logicalWidthLength(s, LengthKind::Main);
  const RatioInfo ratio = ratioOf(node);
  const style::Length& blockLength = logicalHeightLength(s, LengthKind::Main);
  // CSS Sizing 4 §4.1: a definite block size gives an automatic inline size through the ratio, also in block flow (the implicit
  // stretch); only an explicit stretch (alignment) wins over it.
  const bool usesRatio = ratio.has && space.inlineAutoBehavior() != AutoSizeBehavior::StretchExplicit &&
                         !blockLengthUnresolvable(space, blockLength);
  LayoutUnit available = space.availableSize().inlineSize;
  // CSS Writing Modes 4 §7.3: an orthogonal flow root in an indefinite block size (a caller that has no parent style to
  // give the builder for this).
  if (available == kIndefiniteSize && space.isOrthogonalWritingModeRoot()) {
    if (const LayoutBox* parent = node.box()->parentBox()) available = orthogonalFallbackInlineSize(parent->style(), *node.box());
  }
  const bool autoSize = isAutoLike(main);
  LayoutUnit extent;
  if (!autoSize) {
    extent = resolveInlineLength(space, s, bp, intrinsic, main, LengthKind::Main);
  } else if (usesRatio) {
    const LayoutUnit blockSize = resolveBlockLength(space, s, bp, blockLength, kIndefiniteSize, LengthKind::Main);
    extent = inlineFromRatio(ratio, s, bp, blockSize);
  } else if (available == kIndefiniteSize) {
    extent = intrinsic().sizes.minSize;  // CSS Writing Modes 4 §7.3 without a fallback: what fits at least
  } else {
    const LayoutUnit fill = (available - selfMargins(space, s).inlineSum()).clampNegativeToZero();
    extent = space.inlineAutoBehavior() == AutoSizeBehavior::FitContent ? intrinsic().sizes.shrinkToFit(fill) : fill;
  }
  LayoutUnit minSize = resolveInlineLength(space, s, bp, intrinsic, logicalWidthLength(s, LengthKind::Min), LengthKind::Min);
  const LayoutUnit maxSize = resolveInlineLength(space, s, bp, intrinsic, logicalWidthLength(s, LengthKind::Max), LengthKind::Max);
  // CSS Sizing 4 §5.1 automatic minimum size with an aspect ratio.
  if (usesRatio && autoSize && isAutoLike(logicalWidthLength(s, LengthKind::Min)) && !isScrollContainerAfterPropagation(*node.box()))
    minSize = gfx::layoutMax(minSize, gfx::layoutMin(intrinsic().sizes.minSize, maxSize));
  return gfx::layoutMax(gfx::layoutMax(minSize, gfx::layoutMin(extent, maxSize)), bp.inlineSum());
}

LayoutUnit computeBlockSizeForFragment(const ConstraintSpace& space, const BlockNode& node, const BoxStrut& bp,
                                       LayoutUnit intrinsicBlockSize, std::optional<LayoutUnit> inlineSize) {
  if (space.isFixedBlockSize()) return space.availableSize().blockSize;
  if (node.isReplaced()) return computeReplacedSize(node, space, bp).blockSize;
  const style::ComputedStyle& s = node.style();
  const style::Length& main = logicalHeightLength(s, LengthKind::Main);
  const LayoutUnit available = space.availableSize().blockSize;
  const RatioInfo ratio = ratioOf(node);
  LayoutUnit extent;
  bool fromRatio = false;
  if (!blockLengthUnresolvable(space, main)) {
    extent = resolveBlockLength(space, s, bp, main, intrinsicBlockSize, LengthKind::Main);
  } else if (isAutoLike(main) && space.isBlockAutoBehaviorStretch() && available != kIndefiniteSize) {
    extent = gfx::layoutMax((available - selfMargins(space, s).blockSum()).clampNegativeToZero(), bp.blockSum());
  } else if (isAutoLike(main) && ratio.has && inlineSize) {
    extent = blockFromRatio(ratio, s, bp, *inlineSize);
    fromRatio = true;
  } else {
    extent = intrinsicBlockSize;
    if (extent == kIndefiniteSize) return kIndefiniteSize;
  }
  MinMaxSizes limits = computeMinMaxBlockSizes(space, node, bp, intrinsicBlockSize);
  // CSS Sizing 4 §5.1: min-height auto with a ratio does not let the content overflow, unless the box scrolls.
  if (fromRatio && intrinsicBlockSize != kIndefiniteSize && isAutoLike(logicalHeightLength(s, LengthKind::Min)) &&
      !isScrollContainerAfterPropagation(*node.box())) {
    limits.minSize = gfx::layoutMax(limits.minSize, gfx::layoutMin(intrinsicBlockSize, limits.maxSize));   // §5.1: capped by the maximum
  }
  return gfx::layoutMax(gfx::layoutMax(limits.minSize, gfx::layoutMin(extent, limits.maxSize)), bp.blockSum());
}

bool isRatioOnlyReplaced(const BlockNode& node) {
  if (!node.box() || !node.box()->isReplaced()) return false;
  const gfx::IntrinsicSize natural = static_cast<const LayoutReplaced*>(node.box())->intrinsicSize();
  return !natural.width && !natural.height && natural.aspectRatio && *natural.aspectRatio > 0;
}

// CSS 2.1 §10.3.2, §10.4 and §10.6.2 with the natural size and ratio (CSS Images 3 §5.2 default sizing, CSS Sizing 4
// §4.1): 300x150 as the default object size. Sizes are computed as content boxes and returned as border boxes.
LogicalSize computeReplacedSize(const BlockNode& node, const ConstraintSpace& space, const BoxStrut& bp, ReplacedSizeMode mode) {
  const style::ComputedStyle& s = node.style();
  gfx::IntrinsicSize natural;
  if (node.box() && node.box()->isReplaced()) natural = static_cast<const LayoutReplaced*>(node.box())->intrinsicSize();
  const bool horizontal = s.isHorizontalWritingMode();
  const std::optional<float> naturalInline = horizontal ? natural.width : natural.height;
  const std::optional<float> naturalBlock = horizontal ? natural.height : natural.width;
  const RatioInfo ratioInfo = ratioOf(node);
  const std::optional<double> ratio = ratioInfo.has ? std::optional<double>(logicalRatio(ratioInfo, s)) : std::nullopt;
  const LayoutUnit percentInline = space.percentageResolutionSize().inlineSize.clampNegativeToZero();
  const LayoutUnit replacedPercentBlock = space.replacedPercentageResolutionBlockSize() != kIndefiniteSize
                                              ? space.replacedPercentageResolutionBlockSize()
                                              : space.percentageResolutionSize().blockSize;
  const LayoutUnit bpInline = bp.inlineSum(), bpBlock = bp.blockSum();
  const bool indefiniteInlineBase = space.percentageResolutionSize().inlineSize == kIndefiniteSize;
  const auto contentInline = [&](const style::Length& l) -> std::optional<LayoutUnit> {
    if (l.isSpecified() && !(l.hasPercent() && indefiniteInlineBase)) return toBorderBox(s, l.resolve(percentInline), bpInline) - bpInline;
    if (l.type() == style::Length::Type::Stretch && space.availableSize().inlineSize != kIndefiniteSize)
      return (space.availableSize().inlineSize - selfMargins(space, s).inlineSum() - bpInline).clampNegativeToZero();
    return std::nullopt;
  };
  const auto contentBlock = [&](const style::Length& l) -> std::optional<LayoutUnit> {
    if (l.isSpecified() && !(l.hasPercent() && replacedPercentBlock == kIndefiniteSize))
      return toBorderBox(s, l.resolve(replacedPercentBlock), bpBlock) - bpBlock;
    if (l.type() == style::Length::Type::Stretch && space.availableSize().blockSize != kIndefiniteSize)
      return (space.availableSize().blockSize - selfMargins(space, s).blockSum() - bpBlock).clampNegativeToZero();
    return std::nullopt;
  };
  const LayoutUnit minInline = contentInline(logicalWidthLength(s, LengthKind::Min)).value_or(LayoutUnit());
  const LayoutUnit maxInline =
      gfx::layoutMax(contentInline(logicalWidthLength(s, LengthKind::Max)).value_or(LayoutUnit::max()), minInline);
  const LayoutUnit minBlock = contentBlock(logicalHeightLength(s, LengthKind::Min)).value_or(LayoutUnit());
  const LayoutUnit maxBlock =
      gfx::layoutMax(contentBlock(logicalHeightLength(s, LengthKind::Max)).value_or(LayoutUnit::max()), minBlock);
  const auto clampInline = [&](LayoutUnit v) { return gfx::layoutMax(minInline, gfx::layoutMin(v, maxInline)); };
  const auto clampBlock = [&](LayoutUnit v) { return gfx::layoutMax(minBlock, gfx::layoutMin(v, maxBlock)); };
  const std::optional<LayoutUnit> usedInline = contentInline(logicalWidthLength(s, LengthKind::Main));
  const std::optional<LayoutUnit> usedBlock = contentBlock(logicalHeightLength(s, LengthKind::Main));
  LayoutUnit inlineSize, blockSize;
  if (usedInline && usedBlock) {
    inlineSize = clampInline(*usedInline);
    blockSize = clampBlock(*usedBlock);
  } else if (usedInline) {
    inlineSize = clampInline(*usedInline);
    blockSize = clampBlock(ratio ? ratioSide(inlineSize, 1 / *ratio)
                                 : naturalBlock ? LayoutUnit(*naturalBlock) : LayoutUnit(horizontal ? 150 : 300));
  } else if (usedBlock) {
    blockSize = clampBlock(*usedBlock);
    inlineSize = clampInline(ratio ? ratioSide(blockSize, *ratio)
                                   : naturalInline ? LayoutUnit(*naturalInline) : LayoutUnit(horizontal ? 300 : 150));
  } else {
    // CSS 2.1 §10.3.2: tentative sizes from the natural ones, or a ratio with what the containing block offers.
    LayoutUnit tentativeInline, tentativeBlock;
    if (naturalInline && naturalBlock) {
      tentativeInline = LayoutUnit(*naturalInline);
      tentativeBlock = LayoutUnit(*naturalBlock);
    } else if (naturalInline) {
      tentativeInline = LayoutUnit(*naturalInline);
      tentativeBlock = ratio ? ratioSide(tentativeInline, 1 / *ratio) : LayoutUnit(horizontal ? 150 : 300);
    } else if (naturalBlock) {
      tentativeBlock = LayoutUnit(*naturalBlock);
      tentativeInline = ratio ? ratioSide(tentativeBlock, *ratio) : LayoutUnit(horizontal ? 300 : 150);
    } else if (ratio) {
      // CSS 2.1 §10.3.2 leaves this case open and suggests the constraint equation of a block in normal flow. Blink
      // (ComputeReplacedSize's stretch-fit) takes the available inline size less margins, borders and padding in every
      // context, as measured in Chrome 157 (tests/probes/replaced-ratio): also a float, an inline-block, an abspos box, an
      // atomic inline in a line and a grid item aligned to `start`. Its min-content and max-content sizes are 0, so a
      // shrink-to-fit container around it collapses it. A percentage width that behaves as auto (CSS Sizing 3 §5.2.1)
      // still contributes the 300px default object size there, as does any box without a definite available size.
      const LayoutUnit available = space.availableSize().inlineSize;
      if (mode == ReplacedSizeMode::Intrinsic && isAutoLike(logicalWidthLength(s, LengthKind::Main)))
        tentativeInline = LayoutUnit();
      else if (mode == ReplacedSizeMode::Layout && available != kIndefiniteSize)
        tentativeInline = (available - selfMargins(space, s).inlineSum() - bpInline).clampNegativeToZero();
      else
        tentativeInline = LayoutUnit(horizontal ? 300 : 150);
      tentativeBlock = ratioSide(tentativeInline, 1 / *ratio);
    } else {
      tentativeInline = LayoutUnit(horizontal ? 300 : 150);
      tentativeBlock = LayoutUnit(horizontal ? 150 : 300);
    }
    if (ratio) {
      // CSS 2.1 §10.4 table of constraint violations: both clamps keep the ratio, as far as they can.
      const LayoutUnit w = tentativeInline, h = tentativeBlock;
      const double wd = w.toDouble(), hd = h.toDouble();
      const bool overW = w > maxInline, underW = w < minInline, overH = h > maxBlock, underH = h < minBlock;
      inlineSize = w;
      blockSize = h;
      if (overW && overH) {
        if (maxInline.toDouble() / wd <= maxBlock.toDouble() / hd) {
          inlineSize = maxInline;
          blockSize = gfx::layoutMax(minBlock, ratioSide(maxInline, 1 / *ratio));
        } else {
          inlineSize = gfx::layoutMax(minInline, ratioSide(maxBlock, *ratio));
          blockSize = maxBlock;
        }
      } else if (underW && underH) {
        if (hd > 0 && wd > 0 && minInline.toDouble() / wd <= minBlock.toDouble() / hd) {
          inlineSize = gfx::layoutMin(maxInline, ratioSide(minBlock, *ratio));
          blockSize = minBlock;
        } else {
          inlineSize = minInline;
          blockSize = gfx::layoutMin(maxBlock, ratioSide(minInline, 1 / *ratio));
        }
      } else if (underW && overH) {
        inlineSize = minInline;
        blockSize = maxBlock;
      } else if (overW && underH) {
        inlineSize = maxInline;
        blockSize = minBlock;
      } else if (overW) {
        inlineSize = maxInline;
        blockSize = gfx::layoutMax(minBlock, ratioSide(maxInline, 1 / *ratio));
      } else if (underW) {
        inlineSize = minInline;
        blockSize = gfx::layoutMin(maxBlock, ratioSide(minInline, 1 / *ratio));
      } else if (overH) {
        blockSize = maxBlock;
        inlineSize = gfx::layoutMax(minInline, ratioSide(maxBlock, *ratio));
      } else if (underH) {
        blockSize = minBlock;
        inlineSize = gfx::layoutMin(maxInline, ratioSide(minBlock, *ratio));
      }
    } else {
      inlineSize = clampInline(tentativeInline);
      blockSize = clampBlock(tentativeBlock);
    }
  }
  return {inlineSize + bpInline, blockSize + bpBlock};
}

BoxStrut computeBorders(const ConstraintSpace& space, const BlockNode& node) {
  if (space.isTableCell()) return space.tableCellBorders().toLogical(space.writingDirection());
  if (!node.box()) return {};
  return node.box()->borderWidths().toLogical(space.writingDirection());
}

BoxStrut computePadding(const ConstraintSpace& space, const style::ComputedStyle& s) {
  return computePhysicalPadding(s, space.marginPaddingPercentageBase()).toLogical(space.writingDirection());
}

BoxStrut computeMarginsFor(const ConstraintSpace& space, const style::ComputedStyle& s, const ConstraintSpace& parent) {
  return computePhysicalMargins(s, parent.marginPaddingPercentageBase()).toLogical(space.writingDirection());
}

BoxStrut computeMarginsInContainer(const style::ComputedStyle& s, LayoutUnit percentBase, WritingDirectionMode container) {
  return computePhysicalMargins(s, percentBase).toLogical(container);
}

BoxStrut computeScrollbars(const ConstraintSpace&, const BlockNode&) { return {}; }

void resolveInlineAutoMargins(const style::ComputedStyle& s, const style::ComputedStyle& containerStyle,
                              WritingDirectionMode container, LayoutUnit available, LayoutUnit inlineSize,
                              BoxStrut& margins) {
  const auto isAuto = [&](bool start) {
    const bool first = start == container.isLtr();
    if (container.isHorizontal()) return (first ? s.marginLeft() : s.marginRight()).isAuto();
    const bool reversed = container.isInlineReversedPhysically();
    return ((start != reversed) ? s.marginTop() : s.marginBottom()).isAuto();
  };
  const bool startAuto = isAuto(true), endAuto = isAuto(false);
  enum class Align : uint8_t { Start, Center, End } align = Align::Start;
  if (startAuto || endAuto) {
    align = startAuto ? (endAuto ? Align::Center : Align::End) : Align::Start;
  } else {
    // Without auto margins, the -webkit- values of text-align align blocks (the legacy `align` attribute, <center>).
    const bool ltr = container.isLtr();
    switch (containerStyle.textAlign()) {
      case style::ETextAlign::WebkitLeft: align = ltr ? Align::Start : Align::End; break;
      case style::ETextAlign::WebkitRight: align = ltr ? Align::End : Align::Start; break;
      case style::ETextAlign::WebkitCenter: align = Align::Center; break;
      default: break;
    }
  }
  const LayoutUnit used = inlineSize + margins.inlineSum();
  const LayoutUnit space = available - used;
  if (align == Align::Center) {
    margins.inlineStart += (space / 2).clampNegativeToZero();
    margins.inlineEnd = available - inlineSize - margins.inlineStart;
  } else if (align == Align::End) {
    margins.inlineStart += space.clampNegativeToZero();
    margins.inlineEnd = available - inlineSize - margins.inlineStart;
  } else {
    margins.inlineEnd = available - inlineSize - margins.inlineStart;  // CSS 2.1 §10.3.3: over-constrained
  }
}

LayoutUnit inlineOffsetForTextAlign(const style::ComputedStyle& s, LayoutUnit spaceLeft) {
  using A = style::ETextAlign;
  const bool ltr = s.direction() == TextDirection::Ltr;
  switch (s.textAlign()) {
    case A::Center: case A::WebkitCenter: return spaceLeft / 2;
    case A::Right: case A::WebkitRight: return spaceLeft;
    case A::End: return ltr ? spaceLeft : LayoutUnit();
    case A::Left: case A::WebkitLeft: return LayoutUnit();
    default: return ltr ? LayoutUnit() : spaceLeft;
  }
}

bool isBlockSizeIndefinite(const ConstraintSpace& space) {
  return space.percentageResolutionSize().blockSize < LayoutUnit();
}

MinMaxSizesResult computeMinAndMaxContentContribution(WritingMode containerWritingMode, const BlockNode& child,
                                                      const ConstraintSpace& space, MinMaxSizesType type) {
  const style::ComputedStyle& s = child.style();
  const bool horizontalContainer = gfx::isHorizontal(containerWritingMode);
  const BoxStrut bp = computeBorders(space, child) + computePadding(space, s);
  const style::Length& preferred = horizontalContainer ? s.width() : s.height();
  const style::Length& minLength = horizontalContainer ? s.minWidth() : s.minHeight();
  const style::Length& maxLength = horizontalContainer ? s.maxWidth() : s.maxHeight();
  std::optional<MinMaxSizesResult> cached;
  const auto intrinsic = [&]() -> MinMaxSizesResult {
    if (!cached) cached = child.computeIntrinsicSizes(type, space);
    return *cached;
  };
  MinMaxSizesResult result;
  const bool contentBased = isAutoLike(preferred) || preferred.isIntrinsic();
  if (contentBased && preferred.isIntrinsic() && preferred.type() != style::Length::Type::Stretch) {
    const LayoutUnit v = resolveInlineLength(space, s, bp, intrinsic, preferred, LengthKind::Main);
    result.sizes = preferred.type() == style::Length::Type::FitContent ? intrinsic().sizes : MinMaxSizes{v, v};
    result.dependsOnBlockConstraints = intrinsic().dependsOnBlockConstraints;
  } else if (contentBased) {
    result = intrinsic();
  } else if (preferred.hasPercent()) {
    // CSS Sizing 3 §5.2.1: a percentage against an indefinite size behaves as auto, compressible replaced boxes (§5.2.2)
    // contribute nothing to the min-content size.
    result = intrinsic();
    if (child.isReplaced()) result.sizes.minSize = bp.inlineSum();
  } else {
    const LayoutUnit v = resolveInlineLength(space, s, bp, intrinsic, preferred, LengthKind::Main);
    result.sizes = {v, v};
  }
  const LayoutUnit maxSize = maxLength.hasPercent() ? LayoutUnit::max() : resolveInlineLength(space, s, bp, intrinsic, maxLength, LengthKind::Max);
  if (maxLength.hasPercent() && child.isReplaced()) result.sizes.minSize = bp.inlineSum();
  result.sizes.minSize = gfx::layoutMin(result.sizes.minSize, maxSize);
  result.sizes.maxSize = gfx::layoutMin(result.sizes.maxSize, maxSize);
  const LayoutUnit minSize = minLength.hasPercent() ? bp.inlineSum() : resolveInlineLength(space, s, bp, intrinsic, minLength, LengthKind::Min);
  result.sizes.minSize = gfx::layoutMax(result.sizes.minSize, minSize);
  result.sizes.maxSize = gfx::layoutMax(result.sizes.maxSize, minSize);
  // Tables are never below their min-content size (CSS Tables 3 §5.1).
  if (child.box()->formattingContextKind() == FormattingContextKind::Table)
    result.sizes.encompass({intrinsic().sizes.minSize, intrinsic().sizes.minSize});
  return result;
}

LayoutUnit contentBasedMinimumInlineSize(const ConstraintSpace& space, const BlockNode& node, const BoxStrut& bp) {
  if (isScrollContainerAfterPropagation(*node.box())) return bp.inlineSum();
  const style::ComputedStyle& s = node.style();
  const auto intrinsic = [&]() { return node.computeIntrinsicSizes(MinMaxSizesType::Content, space); };
  LayoutUnit size = node.isReplaced() ? computeReplacedSize(node, space, bp).inlineSize : intrinsic().sizes.minSize;
  const style::Length& preferred = logicalWidthLength(s, LengthKind::Main);
  if (preferred.isSpecified() && !(preferred.hasPercent() && space.percentageResolutionSize().inlineSize == kIndefiniteSize))
    size = gfx::layoutMin(size, resolveInlineLength(space, s, bp, intrinsic, preferred, LengthKind::Main));
  const style::Length& maxLength = logicalWidthLength(s, LengthKind::Max);
  return gfx::layoutMin(size, resolveInlineLength(space, s, bp, intrinsic, maxLength, LengthKind::Max));
}

std::optional<LayoutUnit> inlineSizeFromAspectRatio(const BlockNode& node, const ConstraintSpace& space, const BoxStrut& bp) {
  if (node.isReplaced()) return std::nullopt;
  const style::ComputedStyle& s = node.style();
  const RatioInfo ratio = ratioOf(node);
  const style::Length& height = logicalHeightLength(s, LengthKind::Main);
  if (!ratio.has || blockLengthUnresolvable(space, height)) return std::nullopt;
  return inlineFromRatio(ratio, s, bp, resolveBlockLength(space, s, bp, height, kIndefiniteSize, LengthKind::Main));
}

LogicalOffset computeRelativeOffset(const style::ComputedStyle& s, WritingDirectionMode wd, LogicalSize available) {
  if (s.position() != style::EPosition::Relative) return {};
  const PhysicalSize size = toPhysicalSize(available, wd.mode);
  const auto inset = [](const style::Length& l, LayoutUnit base) -> std::optional<LayoutUnit> {
    if (!l.isSpecified() || (l.hasPercent() && base == kIndefiniteSize)) return std::nullopt;
    return resolveLengthOrZero(l, base.clampIndefiniteToZero());
  };
  std::optional<LayoutUnit> left = inset(s.left(), size.width), right = inset(s.right(), size.width);
  std::optional<LayoutUnit> top = inset(s.top(), size.height), bottom = inset(s.bottom(), size.height);
  if (!left && !right && !top && !bottom) return {};
  if (!left && !right) left = right = LayoutUnit();
  else if (!left) left = -*right;
  else if (!right) right = -*left;
  if (!top && !bottom) top = bottom = LayoutUnit();
  else if (!top) top = -*bottom;
  else if (!bottom) bottom = -*top;
  const bool ltr = wd.isLtr();
  switch (wd.mode) {
    case WritingMode::HorizontalTb: return {ltr ? *left : *right, *top};
    case WritingMode::VerticalRl: case WritingMode::SidewaysRl: return {ltr ? *top : *bottom, *right};
    case WritingMode::VerticalLr: return {ltr ? *top : *bottom, *left};
    case WritingMode::SidewaysLr: return {ltr ? *bottom : *top, *left};
  }
  return {};
}

// CSS Containment 2 §3.1: not on internal table boxes, ruby boxes or inline boxes; Blink also leaves out tables.
static bool sizeContainmentApplies(const LayoutBox& box) {
  switch (box.formattingContextKind()) {
    case FormattingContextKind::Table: case FormattingContextKind::TableRowGroup: case FormattingContextKind::TableRow:
    case FormattingContextKind::TableColumn: case FormattingContextKind::TableCell: case FormattingContextKind::Ruby:
      return false;
    default:
      return !box.isListMarker();
  }
}

bool shouldApplyInlineSizeContainment(const LayoutBox& box) {
  const style::ContainFlags c = style::containFlags(box.style());
  return (c.size || c.inlineSize) && sizeContainmentApplies(box);
}

bool shouldApplyBlockSizeContainment(const LayoutBox& box) {
  return style::containFlags(box.style()).size && sizeContainmentApplies(box);
}

LayoutUnit overrideIntrinsicContentInlineSize(const LayoutBox& box) {
  if (!shouldApplyInlineSizeContainment(box)) return kIndefiniteSize;
  const style::ComputedStyle& s = box.style();
  const style::ContainIntrinsicSize& c = s.isHorizontalWritingMode() ? s.containIntrinsicWidth() : s.containIntrinsicHeight();
  return c.length.isFixed() ? c.length.resolve(LayoutUnit()) : kIndefiniteSize;
}

LayoutUnit overrideIntrinsicContentBlockSize(const LayoutBox& box) {
  if (!shouldApplyBlockSizeContainment(box)) return kIndefiniteSize;
  const style::ComputedStyle& s = box.style();
  const style::ContainIntrinsicSize& c = s.isHorizontalWritingMode() ? s.containIntrinsicHeight() : s.containIntrinsicWidth();
  return c.length.isFixed() ? c.length.resolve(LayoutUnit()) : kIndefiniteSize;
}

// HTML "the percentage height calculation quirk": a percentage height goes up through boxes with an auto height, stopping
// at table cells, absolutely positioned boxes and anything that is not a block container.
LayoutUnit percentageBlockSizeOfChildren(const ConstraintSpace& space, const BlockNode& container, std::optional<LayoutUnit> inlineSize) {
  const LayoutBox* box = container.box();
  if (space.isAnonymous() || (box && box->isAnonymousBox())) return space.percentageResolutionSize().blockSize;
  LayoutUnit size = kIndefiniteSize;
  if (!space.isInitialBlockSizeIndefinite()) {
    const BoxStrut bp = computeBorders(space, container) + computePadding(space, container.style());
    size = computeBlockSizeForFragment(space, container, bp, kIndefiniteSize, inlineSize);
    if (size != kIndefiniteSize) size = (size - (bp + computeScrollbars(space, container)).blockSum()).clampNegativeToZero();
  }
  if (size == kIndefiniteSize && box && !space.isTableCell() && usesParentPercentageResolutionBlockSizeForChildren(*box))
    return space.percentageResolutionSize().blockSize;
  return size;
}

bool usesParentPercentageResolutionBlockSizeForChildren(const LayoutBox& box) {
  if (!box.view().document().inQuirksMode()) return false;
  if (box.isView() || box.isOutOfFlowPositioned() || !box.isBlockContainer()) return false;
  return box.formattingContextKind() == FormattingContextKind::Block;
}

bool autoInlineSizeShouldFitContent(const LayoutBox& box) {
  return isHTMLElementNamed(box, {"input", "select", "button", "textarea"});
}

bool isQuirkyAndFillsViewport(const LayoutBox& box) {
  if (box.isView() || !box.view().document().inQuirksMode()) return false;
  if (box.isDocumentElement()) return true;
  if (box.isOutOfFlowPositioned() || box.isFloating()) return false;
  const dom::Node* node = box.node();
  return node && !box.isPseudoElement() && node == box.view().document().body() && box.parent() && box.parent()->isDocumentElement();
}

bool overflowPropagatesToViewport(const LayoutBox& box) {
  if (box.isDocumentElement()) return true;
  const style::ComputedStyle& s = box.style();
  if (s.overflowX() == style::EOverflow::Visible && s.overflowY() == style::EOverflow::Visible) return false;
  const LayoutObject* parent = box.parent();
  if (!parent || !parent->isDocumentElement() || !isHTMLElementNamed(box, {"body", "frameset"})) return false;
  if (const_cast<dom::Document&>(box.node()->document()).body() != box.node()) return false;
  const style::ComputedStyle& root = parent->style();
  const auto anyContainment = [](const style::ComputedStyle& c) {
    const style::ContainFlags f = style::containFlags(c);
    return f.size || f.inlineSize || f.layout || f.style || f.paint;
  };
  return root.overflowX() == style::EOverflow::Visible && root.overflowY() == style::EOverflow::Visible &&
         isHTMLElementNamed(static_cast<const LayoutBox&>(*parent), {"html"}) && !anyContainment(root) && !anyContainment(s);
}

// LayoutBox::isScrollContainer() and establishesNewFormattingContext() already take the propagation into account; these names
// stay for the callers that spell it out.
bool isScrollContainerAfterPropagation(const LayoutBox& box) { return box.isScrollContainer(); }
bool establishesNewFormattingContextAfterPropagation(const LayoutBox& box) { return box.establishesNewFormattingContext(); }

bool isQuirkyContainer(const LayoutBox& box) {
  if (box.isView() || !box.view().document().inQuirksMode()) return false;
  if (box.formattingContextKind() == FormattingContextKind::TableCell) return true;
  const dom::Node* node = box.node();
  return node && !box.isPseudoElement() && node == box.view().document().body();
}

LayoutUnit orthogonalFallbackInlineSize(const style::ComputedStyle& parent, const LayoutBox& child) {
  const gfx::LayoutSize icb = child.view().viewportSize();
  LayoutUnit fallback = parent.isHorizontalWritingMode() ? icb.height : icb.width;
  const style::Length& height = logicalHeightLength(parent, LengthKind::Main);
  const style::Length& minHeight = logicalHeightLength(parent, LengthKind::Min);
  const style::Length& maxHeight = logicalHeightLength(parent, LengthKind::Max);
  LayoutUnit size = LayoutUnit::max();
  if (height.isFixed()) size = height.resolve(LayoutUnit());
  if (maxHeight.isFixed()) size = gfx::layoutMin(size, maxHeight.resolve(LayoutUnit()));
  if (minHeight.isFixed()) size = gfx::layoutMax(size, minHeight.resolve(LayoutUnit()));
  return gfx::layoutMin(fallback, size);
}

style::EFloat resolvedFloat(const style::ComputedStyle& s, TextDirection direction) {
  const style::EFloat f = s.floating();
  if (f == style::EFloat::InlineStart) return direction == TextDirection::Ltr ? style::EFloat::Left : style::EFloat::Right;
  if (f == style::EFloat::InlineEnd) return direction == TextDirection::Ltr ? style::EFloat::Right : style::EFloat::Left;
  return f;
}

style::EClear resolvedClear(const style::ComputedStyle& s, TextDirection direction) {
  const style::EClear c = s.clear();
  if (c == style::EClear::InlineStart) return direction == TextDirection::Ltr ? style::EClear::Left : style::EClear::Right;
  if (c == style::EClear::InlineEnd) return direction == TextDirection::Ltr ? style::EClear::Right : style::EClear::Left;
  return c;
}

}  // namespace web::layout
