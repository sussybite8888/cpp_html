#include "paint/effects/effects.h"

#include <algorithm>

#include "style/computed_style.h"

namespace web::paint {

// CSS Color 4 §4.2 / CSS 2.1 Appendix E: opacity < 1 groups the element and its descendants (a stacking context
// rendered offscreen and composited with the opacity).
bool styleHasEffects(const style::ComputedStyle& s) { return s.opacity() < 1; }

std::optional<EffectNode> effectNodeFor(const style::ComputedStyle& s, uint32_t parent, uint32_t transform,
                                        uint32_t outputClip) {
  if (!styleHasEffects(s)) return std::nullopt;
  EffectNode node;
  node.parent = parent;
  node.transform = transform;
  node.outputClip = outputClip;
  node.opacity = std::clamp(s.opacity(), 0.0f, 1.0f);
  return node;
}

LayerParams layerParamsFor(const EffectNode& e) {
  LayerParams p;
  p.opacity = e.opacity;
  p.blend = e.blend;
  p.isolate = e.isolates;
  p.filters = e.filters;
  p.backdropFilters = e.backdropFilters;
  p.mask = e.mask;
  return p;
}

}  // namespace web::paint
