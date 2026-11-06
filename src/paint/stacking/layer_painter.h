// The CSS 2.1 Appendix E phase driver over the PaintLayer tree (docs/design/paint.md §3.3).
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include "layout/geometry/physical.h"
#include "paint/paint_context.h"

namespace web::layout {
class PhysicalBoxFragment;
}

namespace web::paint {

class PaintLayer;

// Paints a layer: for a stacking context its background, negative z-order layers, normal-flow content in the block
// background / float / foreground / outline phases, its own outline, z = 0 and positioned layers and positive z-order layers
// (Chrome's order); for a positioned layer that is not a stacking context the same without z-order lists (its stacked
// descendants belong to the enclosing stacking context). The layer's EffectNode wraps everything in BeginLayer/EndLayer, in its
// own plane when the transform is 3D; a preserve-3d root paints its context's planes back to front.
void paintLayer(const PaintLayer&, PaintContext&);

// One phase of a fragment subtree in normal-flow order: skips boxes that own self-painting layers, paints floats
// (Float phase) and atomic inlines (Foreground phase) atomically as pseudo stacking contexts.
void paintFragmentPhase(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PaintPhase, PaintContext&);

}  // namespace web::paint
