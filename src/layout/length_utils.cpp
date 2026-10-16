// Sizing helpers (docs/design/layout.md §8). Created by w0-layout; owned afterwards by layout-block-sizing.
#include "layout/length_utils.h"

#include "layout/layout_object.h"

namespace web::layout {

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

// CSS Box Sizing 3 §4: a specified size is the content box unless box-sizing: border-box; the border box can never
// be smaller than borders + padding.
static LayoutUnit toBorderBox(const style::ComputedStyle& s, LayoutUnit v, LayoutUnit bpSum) {
  if (s.boxSizing() == style::EBoxSizing::BorderBox) return gfx::layoutMax(v, bpSum);
  return v.clampNegativeToZero() + bpSum;
}

LayoutUnit resolveInlineLength(const ConstraintSpace& space, const style::ComputedStyle& s, const BoxStrut& bp,
                               std::function<MinMaxSizesResult()> intrinsic, const style::Length& l, LengthKind kind) {
  using T = style::Length::Type;
  if (l.isAuto() || l.isNone()) return kind == LengthKind::Max ? LayoutUnit::max() : bp.inlineSum();
  if (l.isSpecified())
    return toBorderBox(s, l.resolve(space.percentageResolutionSize().inlineSize.clampNegativeToZero()), bp.inlineSum());
  // CSS Sizing 3 §5.1 intrinsic keywords (border-box sizes from the intrinsic callback).
  const LayoutUnit available = space.availableSize().inlineSize;
  if (l.type() == T::Stretch) return gfx::layoutMax(available, bp.inlineSum());
  MinMaxSizes sizes = intrinsic ? intrinsic().sizes : MinMaxSizes{bp.inlineSum(), bp.inlineSum()};
  switch (l.type()) {
    case T::MinContent: case T::MinIntrinsic: return sizes.minSize;
    case T::MaxContent: return sizes.maxSize;
    default: return sizes.shrinkToFit(available);  // fit-content, content, calc-size
  }
}

LayoutUnit resolveBlockLength(const ConstraintSpace& space, const style::ComputedStyle& s, const BoxStrut& bp,
                              const style::Length& l, LayoutUnit intrinsicBlockSize, LengthKind kind) {
  if (l.isSpecified()) {
    const LayoutUnit base = space.percentageResolutionSize().blockSize;
    // CSS 2.1 §10.5: a percentage of an indefinite containing block height behaves as auto (none for max).
    if (!(l.hasPercent() && base < LayoutUnit())) return toBorderBox(s, l.resolve(base), bp.blockSum());
  } else if (l.type() == style::Length::Type::Stretch && space.availableSize().blockSize >= LayoutUnit()) {
    return space.availableSize().blockSize;
  }
  if (kind == LengthKind::Max) return LayoutUnit::max();
  if (kind == LengthKind::Min) return bp.blockSum();
  return intrinsicBlockSize;
}

MinMaxSizes computeMinMaxInlineSizes(const ConstraintSpace& space, const BlockNode& node, const BoxStrut&) {
  return node.computeMinMaxSizes(space.writingDirection().mode, MinMaxSizesType::Content, space).sizes;
}

// CSS 2.1 §10.3.3 (in-flow blocks stretch: available minus margins) and §10.3.5/§10.3.7/§10.3.9 (floats, abspos and
// inline-blocks shrink to fit), then min/max clamping (§10.4).
LayoutUnit computeInlineSizeForFragment(const ConstraintSpace& space, const BlockNode& node, const BoxStrut& bp,
                                        const MinMaxSizes* overrideIntrinsic) {
  if (space.isFixedInlineSize()) return space.availableSize().inlineSize;
  if (node.isReplaced()) return computeReplacedSize(node, space, bp).inlineSize;
  const style::ComputedStyle& s = node.style();
  auto intrinsic = [&]() -> MinMaxSizesResult {
    if (overrideIntrinsic) return {*overrideIntrinsic, false};
    return {computeMinMaxInlineSizes(space, node, bp), false};
  };
  const BoxStrut margins = computeMarginsFor(space, s, space);
  const LayoutUnit available = (space.availableSize().inlineSize - margins.inlineSum()).clampNegativeToZero();
  const style::Length& main = logicalWidthLength(s, LengthKind::Main);
  LayoutUnit extent;
  if (main.isAuto()) {
    extent = space.inlineAutoBehavior() == AutoSizeBehavior::FitContent ? intrinsic().sizes.shrinkToFit(available)
                                                                        : available;
  } else {
    extent = resolveInlineLength(space, s, bp, intrinsic, main, LengthKind::Main);
  }
  auto limit = [&](LengthKind k) { return resolveInlineLength(space, s, bp, intrinsic, logicalWidthLength(s, k), k); };
  LayoutUnit maxv = limit(LengthKind::Max), minv = limit(LengthKind::Min);
  return gfx::layoutMax(gfx::layoutMax(minv, gfx::layoutMin(extent, maxv)), bp.inlineSum());
}

LayoutUnit computeBlockSizeForFragment(const ConstraintSpace& space, const BlockNode& node, const BoxStrut& bp,
                                       LayoutUnit intrinsicBlockSize, std::optional<LayoutUnit>) {
  if (space.isFixedBlockSize()) return space.availableSize().blockSize;
  if (node.isReplaced()) return computeReplacedSize(node, space, bp).blockSize;
  const style::ComputedStyle& s = node.style();
  LayoutUnit extent = resolveBlockLength(space, s, bp, logicalHeightLength(s, LengthKind::Main), intrinsicBlockSize,
                                         LengthKind::Main);
  LayoutUnit maxv = resolveBlockLength(space, s, bp, logicalHeightLength(s, LengthKind::Max), extent, LengthKind::Max);
  LayoutUnit minv = resolveBlockLength(space, s, bp, logicalHeightLength(s, LengthKind::Min), extent, LengthKind::Min);
  return gfx::layoutMax(gfx::layoutMax(minv, gfx::layoutMin(extent, maxv)), bp.blockSum());
}

// CSS 2.1 §10.3.2 / §10.6.2 with the natural size and ratio (CSS Images 3 §5.2 default sizing); 300x150 default.
LogicalSize computeReplacedSize(const BlockNode& node, const ConstraintSpace& space, const BoxStrut& bp) {
  const style::ComputedStyle& s = node.style();
  gfx::IntrinsicSize natural;
  if (node.box() && node.box()->isReplaced()) natural = static_cast<const LayoutReplaced*>(node.box())->intrinsicSize();
  std::optional<LayoutUnit> w, h;
  const style::Length& wl = logicalWidthLength(s, LengthKind::Main);
  const style::Length& hl = logicalHeightLength(s, LengthKind::Main);
  if (wl.isSpecified())
    w = toBorderBox(s, wl.resolve(space.percentageResolutionSize().inlineSize.clampNegativeToZero()), bp.inlineSum()) -
        bp.inlineSum();
  if (hl.isSpecified() && !(hl.hasPercent() && space.percentageResolutionSize().blockSize < LayoutUnit()))
    h = toBorderBox(s, hl.resolve(space.percentageResolutionSize().blockSize), bp.blockSum()) - bp.blockSum();
  std::optional<float> ratio = natural.aspectRatio;
  if (!ratio && natural.width && natural.height && *natural.height > 0) ratio = *natural.width / *natural.height;
  if (!w && !h) {
    if (natural.width) w = LayoutUnit(*natural.width);
    if (natural.height) h = LayoutUnit(*natural.height);
  }
  if (!w) w = h && ratio ? LayoutUnit(h->toFloat() * *ratio) : LayoutUnit(natural.width.value_or(300));
  if (!h) h = ratio && *ratio > 0 ? LayoutUnit(w->toFloat() / *ratio) : LayoutUnit(natural.height.value_or(150));
  return {*w + bp.inlineSum(), *h + bp.blockSum()};
}

BoxStrut computeBorders(const ConstraintSpace& space, const BlockNode& node) {
  if (!node.box()) return {};
  return node.box()->borderWidths().toLogical(space.writingDirection());
}

BoxStrut computePadding(const ConstraintSpace& space, const style::ComputedStyle& s) {
  return computePhysicalPadding(s, space.percentageResolutionSize().inlineSize).toLogical(space.writingDirection());
}

BoxStrut computeMarginsFor(const ConstraintSpace& space, const style::ComputedStyle& s, const ConstraintSpace& parent) {
  return computePhysicalMargins(s, parent.percentageResolutionSize().inlineSize).toLogical(space.writingDirection());
}

BoxStrut computeScrollbars(const ConstraintSpace&, const BlockNode&) { return {}; }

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

}  // namespace web::layout
