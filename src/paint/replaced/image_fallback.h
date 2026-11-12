// Broken-image rendering (HTML §15.4.1 "Images": "If the element does not represent an image..."; Blink's
// HTMLImageFallbackHelper): the broken-image icon, a thin border for a sized replaced box, and the alt text.
#pragma once

#include "layout/fragment/physical_fragment.h"
#include "layout/layout_object.h"
#include "paint/box/box_geometry.h"
#include "paint/paint_context.h"

namespace web::paint::replaced {

// Whether layout treats the <img> as a broken or source-less image whose fallback content paint draws.
bool paintsImageFallback(const layout::LayoutReplaced&);
// Draws the fallback inside `geometry.contentBox` (the caller has clipped to it).
void paintImageFallback(const layout::LayoutReplaced&, const layout::PhysicalBoxFragment&, layout::PhysicalOffset,
                        const box::BoxGeometry& geometry, PaintContext&);

}  // namespace web::paint::replaced
