// Effects -> EffectNode -> LayerParams (docs/design/paint.md §3.3 step 3, §4 Effects). Wave 0 handles group
// opacity; paint-core adds filter, backdrop-filter, blend, isolation, mask, mask-border, clip-path and
// -webkit-box-reflect as their computed values land. Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include <optional>

#include "paint/display_list.h"
#include "paint/property_trees.h"

namespace web::style {
class ComputedStyle;
}

namespace web::paint {

// True when the box needs an EffectNode (and so a stacking context and a raster layer when painted).
bool styleHasEffects(const style::ComputedStyle&);
// The effect node a box creates, or nullopt. `parent`, `transform` and `outputClip` are node ids.
std::optional<EffectNode> effectNodeFor(const style::ComputedStyle&, uint32_t parent, uint32_t transform, uint32_t outputClip);
// CSS Compositing 1 / Filter Effects 1: the raster layer for an effect node (bounds left empty for the builder).
LayerParams layerParamsFor(const EffectNode&);

}  // namespace web::paint
