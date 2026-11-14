// Replaced elements (CSS 2.1 §10.3.2 / §10.6.2, CSS Images 3 §5, HTML §15.4): the box takes its used size from
// computeReplacedSize (natural size and ratio from replacedNaturalSize through LayoutReplaced::intrinsicSize()), has no
// children and is monolithic. A broken <img> with alt text is the exception: it lays out as the inline box of its text
// (Blink's HTMLImageFallbackHelper), with the text baseline.
#include <algorithm>
#include <cmath>

#include "layout/fragment/box_fragment_builder.h"
#include "layout/inline/items/text_shaping.h"
#include "layout/layout_algorithm.h"
#include "layout/layout_object.h"
#include "layout/length_utils.h"
#include "layout/replaced/replaced_sizing.h"

namespace web::layout {

namespace {

// HTML §4.8.4.3 alt text, as the fallback's text node shows it: runs of ASCII white space collapse (white-space:
// normal), leading and trailing ones go.
std::u16string collapsedAlt(const String& alt) {
  std::u16string out;
  bool pendingSpace = false;
  for (char16_t c : alt.view()) {
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') {
      pendingSpace = !out.empty();
      continue;
    }
    if (pendingSpace) out.push_back(u' ');
    pendingSpace = false;
    out.push_back(c);
  }
  return out;
}

float textWidth(const style::ComputedStyle& style, std::u16string_view text) {
  if (text.empty()) return 0;
  const ShapedText shaped = shapeGeneratedText(style, style.direction(), StringView(text.data(), text.size()));
  return shaped.result ? shaped.result->width : 0.f;
}

// The widest single word of the text (its min-content width: the box wraps between words).
float longestWord(const style::ComputedStyle& style, std::u16string_view text) {
  float widest = 0;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(u' ', start);
    if (end == std::u16string_view::npos) end = text.size();
    widest = std::max(widest, textWidth(style, text.substr(start, end - start)));
    start = end + 1;
  }
  return widest;
}

struct AltTextSizes {
  LayoutUnit minContent, maxContent;
};

// Chrome shows the 16x16 broken-image icon before the alt text of an inline <img> (measured: "alt text" 41.25px wide
// gives a 57.25px box).
constexpr float kBrokenImageIconWidth = 16;

AltTextSizes altTextContentWidths(const LayoutReplaced& box) {
  const std::u16string text = collapsedAlt(imageAltText(box));
  return {LayoutUnit::fromFloatCeil(longestWord(box.style(), text) + kBrokenImageIconWidth),
          LayoutUnit::fromFloatCeil(textWidth(box.style(), text) + kBrokenImageIconWidth)};
}

// The used border-box size of an alt-text image: its text, wrapped at the available width, unless CSS gives a size.
struct AltTextLayout {
  LogicalSize size;
  LayoutUnit baseline;  // from the border-box block start
};

AltTextLayout layoutAltTextBox(const BlockNode& node, const ConstraintSpace& space, const BoxStrut& bp) {
  const auto& box = static_cast<const LayoutReplaced&>(*node.box());
  const style::ComputedStyle& s = node.style();
  const AltTextSizes widths = altTextContentWidths(box);
  const MinMaxSizesResult intrinsic{{widths.minContent + bp.inlineSum(), widths.maxContent + bp.inlineSum()}, false};
  // Blink drops `width` and `height` of an inline <img> in this state; a block or inline-block one keeps them.
  const bool inlineBox = s.display() == style::EDisplay::Inline;
  const style::Length& main = inlineBox ? style::Length() : logicalWidthLength(s, LengthKind::Main);
  LayoutUnit inlineSize;
  if (space.isFixedInlineSize()) {
    inlineSize = space.availableSize().inlineSize;
  } else if (main.isSpecified() || main.isIntrinsic()) {
    inlineSize = resolveInlineLength(space, s, bp, [&] { return intrinsic; }, main, LengthKind::Main);
  } else {
    // An inline box: as wide as its text, wrapped at the line width (CSS Text 3 §5).
    const LayoutUnit available = space.availableSize().inlineSize;
    inlineSize = available == kIndefiniteSize ? intrinsic.sizes.maxSize : intrinsic.sizes.shrinkToFit(available);
  }
  const MinMaxSizes limits = computeMinMaxInlineSizes(space, node, bp);
  inlineSize = gfx::layoutMax(gfx::layoutMax(limits.minSize, gfx::layoutMin(inlineSize, limits.maxSize)), bp.inlineSum());
  const LayoutUnit lineHeight = computedLineHeight(s);
  const LayoutUnit contentInline = (inlineSize - bp.inlineSum()).clampNegativeToZero();
  int lines = 1;
  if (widths.maxContent > contentInline && contentInline > LayoutUnit())
    lines = std::max(1, static_cast<int>(std::ceil(widths.maxContent.toDouble() / contentInline.toDouble())));
  if (widths.maxContent == LayoutUnit()) lines = 0;
  const LayoutUnit textBlock = lineHeight * lines + bp.blockSum();
  LayoutUnit blockSize = inlineBox ? textBlock : computeBlockSizeForFragment(space, node, bp, textBlock, inlineSize);
  if (blockSize == kIndefiniteSize) blockSize = textBlock;
  const FontHeight metrics = inlineBoxHeight(s);
  return {{inlineSize, blockSize}, bp.blockStart + metrics.ascent};
}

// Blink's LayoutListMarkerImage::DefaultSize: a marker image without a natural size or ratio (a gradient) is a square
// of half the font's ascent. Measured in Chrome 156 (tests/probes/layout-replaced-forms/marker.chrome.json): the text
// after an inside marker starts at 14, 22, 12 and 30.5 px for 16, 32, 10 and 50px Helvetica, i.e. ascent / 2 + the 7px
// gap of the marker.
std::optional<LayoutUnit> markerImageDefaultSize(const LayoutReplaced& box) {
  const LayoutObject* parent = box.parent();
  if (!parent || !box.isAnonymous()) return std::nullopt;
  const bool inMarker = parent->isListMarker() || (parent->isPseudoElement() && parent->pseudoKey().id == dom::PseudoId::Marker);
  if (!inMarker) return std::nullopt;
  const gfx::IntrinsicSize natural = box.intrinsicSize();
  if (natural.width || natural.height || natural.aspectRatio) return std::nullopt;
  return LayoutUnit::fromFloatRound(box.style().primaryFontMetrics().ascent / 2.f);
}

}  // namespace

RefPtr<const LayoutResult> layoutReplaced(const BlockNode& node, const ConstraintSpace& space, const BlockBreakToken*) {
  BoxFragmentBuilder builder(node, space, space.writingDirection());
  const BoxStrut borders = computeBorders(space, node), padding = computePadding(space, node.style());
  const BoxStrut bp = borders + padding;
  builder.setBorders(borders);
  builder.setPadding(padding);
  const auto* replaced = node.box()->isReplaced() ? static_cast<const LayoutReplaced*>(node.box()) : nullptr;
  if (replaced && imageFallbackModeOf(*replaced) == ImageFallbackMode::AltText) {
    // HTML §15.4.1: the element does not represent an image; it is a phrasing element holding the alt text.
    const AltTextLayout alt = layoutAltTextBox(node, space, bp);
    builder.setInlineSize(alt.size.inlineSize);
    builder.setFragmentBlockSize(alt.size.blockSize);
    builder.setIntrinsicBlockSize(alt.size.blockSize);
    builder.setBaselines(alt.baseline, alt.baseline);
    builder.setIsMonolithic(true);
    return builder.toBoxFragment();
  }
  // CSS 2.1 §10.3.2, §10.6.2: sizes from the natural size and ratio; a replaced box's baseline is its bottom margin edge
  // (CSS 2.1 §10.8.1), which an unset baseline gives.
  const std::optional<LayoutUnit> markerSide = replaced ? markerImageDefaultSize(*replaced) : std::nullopt;
  const LayoutUnit inlineSize = markerSide ? *markerSide + bp.inlineSum() : computeInlineSizeForFragment(space, node, bp);
  const LayoutUnit blockSize =
      markerSide ? *markerSide + bp.blockSum() : computeBlockSizeForFragment(space, node, bp, kIndefiniteSize, inlineSize);
  builder.setInlineSize(inlineSize);
  builder.setFragmentBlockSize(blockSize);
  builder.setIntrinsicBlockSize(blockSize);
  builder.setIsMonolithic(true);
  return builder.toBoxFragment();
}

MinMaxSizesResult computeMinMaxSizesReplaced(const BlockNode& node, const ConstraintSpace& space, MinMaxSizesType) {
  const BoxStrut bp = computeBorders(space, node) + computePadding(space, node.style());
  const auto* replaced = node.box()->isReplaced() ? static_cast<const LayoutReplaced*>(node.box()) : nullptr;
  if (replaced && imageFallbackModeOf(*replaced) == ImageFallbackMode::AltText) {
    const AltTextSizes widths = altTextContentWidths(*replaced);
    return {{widths.minContent + bp.inlineSum(), widths.maxContent + bp.inlineSum()}, false};
  }
  if (replaced)
    if (const std::optional<LayoutUnit> side = markerImageDefaultSize(*replaced)) return {{*side + bp.inlineSum(), *side + bp.inlineSum()}, false};
  // A box with a ratio and no natural size answers 0 here (its stretch-fit size is for layout only), whatever the available
  // size of the space that asks, so the cached contents stay right for every caller.
  const LayoutUnit inlineSize = computeReplacedSize(node, space, bp, ReplacedSizeMode::Intrinsic).inlineSize;
  return {{inlineSize, inlineSize}, false};
}

}  // namespace web::layout
