// Z-order lists of a stacking context (CSS 2.1 Appendix E, Blink's PaintLayerStackingNode).
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

namespace web::paint {

class PaintLayer;

// Collects the stacked layers that belong to `stackingContext`: its descendants reached without entering another
// stacking context, split into negative, zero/auto (tree order) and positive z-index lists, each stable-sorted.
void rebuildZOrderLists(PaintLayer& stackingContext);

}  // namespace web::paint
