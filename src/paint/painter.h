// paintDocument: the PAINT step of the rendering pipeline (ARCHITECTURE.md §8.1, docs/design/paint.md §3.3).
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include "base/ref_counted.h"
#include "paint/display_list.h"
#include "paint/paint_context.h"

namespace web::layout {
class LayoutView;
}

namespace web::paint {

class PaintLayerTree;
class PropertyTrees;

// Runs pre-paint (PaintLayerTree::update, PaintPropertyTreeBuilder::update) and paints.
RefPtr<const DisplayList> paintDocument(const layout::LayoutView&, const PaintOptions&);
// Paints with trees the caller's pre-paint step already built for this frame.
RefPtr<const DisplayList> paintDocument(const layout::LayoutView&, const PaintLayerTree&, const PropertyTrees&,
                                        const PaintOptions&);
// The canvas background and the root layer into `ctx` (paintDocument, paintDocumentForCompositing); `canvasColor` receives
// the canvas background (white when it is transparent).
void paintDocumentContents(const layout::LayoutView&, const PaintLayerTree&, const PropertyTrees&, PaintContext&, gfx::Color* canvasColor);

}  // namespace web::paint
