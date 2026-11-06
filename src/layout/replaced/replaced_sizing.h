// Replaced elements: natural sizes, the image fallback (broken image and alt text) and the `object-fit` concrete object
// size helpers that paint shares (docs/design/layout.md §11 Replaced; CSS Images 3 §4-§5; HTML §15.4.1 "Images";
// Blink's LayoutReplaced / HTMLImageFallbackHelper). Owned by layout-replaced-forms.
#pragma once

#include <optional>

#include "base/string.h"
#include "gfx/image.h"
#include "layout/geometry/physical.h"
#include "layout/layout_object.h"

namespace web::layout {

// CSS Images 3 §4 "natural dimensions" of what a replaced box shows, with the page zoom applied. <img> (density
// corrected by the element), <canvas> (its bitmap size), <video> (the poster's, else the 300x150 default object size),
// <audio controls> (300x54), <iframe>/<frame> (300x150, no ratio), <embed>/<object> (the image when the resource is
// one, else 300x150 without a ratio). An <img> that is unavailable, still loading or broken has no natural size.
gfx::IntrinsicSize replacedNaturalSize(const LayoutReplaced&);

// HTML §15.4.1 "If the element does not represent an image ...": how a broken <img> is rendered. Blink
// (HTMLImageFallbackHelper::CustomStyleForAltText) keeps it a replaced box when it has dimensions from CSS or the
// attributes and either no alt attribute text or the document is in quirks mode; otherwise it becomes a non-replaced
// inline box whose content is the alt text.
enum class ImageFallbackMode : uint8_t {
  None,        // the element shows an image, or is not an <img>
  Replaced,    // a replaced box of the specified size (the broken-image icon, painted by paint)
  AltText,     // an inline box that wraps the alt text (and the icon when it fits, painted by paint)
};
ImageFallbackMode imageFallbackModeOf(const LayoutReplaced&);
// The `alt` attribute of the <img> (null String when absent).
String imageAltText(const LayoutReplaced&);

// CSS Images 3 §5.3 "default sizing algorithm" with `defaultSize` as the default object size: the concrete object size
// of an image with the given natural size and ratio. Never negative.
PhysicalSize concreteObjectSize(const gfx::IntrinsicSize& natural, PhysicalSize defaultSize);

// CSS Images 3 §5.5 `object-fit` and `object-position`: where an image with natural size `natural` is drawn inside a
// content box of `contentSize`, in the content box's coordinates. The rectangle can extend beyond the content box
// (`cover`, `none`): paint clips to the content box. `contentSize` empty gives an empty rectangle.
PhysicalRect objectFitRect(const style::ComputedStyle&, PhysicalSize contentSize, const gfx::IntrinsicSize& natural);

}  // namespace web::layout
