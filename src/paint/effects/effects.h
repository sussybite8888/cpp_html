// Effects -> EffectNode -> LayerParams (docs/design/paint.md §3.3 step 3, §4 Effects): opacity, filter (with url()
// references through ForeignPainter), backdrop-filter, mix-blend-mode, isolation, clip-path shapes, masks, mask-border
// and -webkit-box-reflect. Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include <optional>
#include <vector>

#include "layout/geometry/physical.h"
#include "paint/display_list.h"
#include "paint/paint_context.h"
#include "paint/property_trees.h"

namespace web::style {
class ComputedStyle;
class FilterOperations;
}

namespace web::paint {

// True when the box needs an EffectNode (and so a stacking context and a raster layer when painted).
bool styleHasEffects(const style::ComputedStyle&);
bool styleHasMaskImage(const style::ComputedStyle&);   // CSS Masking 1 §6.1: some mask-image layer is not `none`
// The effect node a box or layered inline creates, or nullopt. `parent`, `transform` and `outputClip` are node ids.
// `paintOffset` places the object's reference boxes in `transform`'s space. `isolate`: a blending descendant needs the group.
std::optional<EffectNode> effectNodeFor(const layout::LayoutObject&, uint32_t parent, uint32_t transform, uint32_t outputClip,
                                        bool isolate, layout::PhysicalOffset paintOffset);
// CSS Compositing 1 / Filter Effects 1: the raster layer for an effect node (bounds left empty for the builder; clip path,
// masks and reflection are added by the painter, which knows the plane they are recorded in).
LayerParams layerParamsFor(const EffectNode&);
// Filter Effects 1 §6: `filter` or `backdrop-filter` values to gfx filters (CSS px).
gfx::FilterChain filterChainFor(const style::FilterOperations&, const layout::LayoutObject&);
// A filter chain drawn under a scale: its lengths scale with it.
void scaleFilterChain(gfx::FilterChain&, float scaleX, float scaleY);

// CSS Masking 1 §5: the clip-path of an object as a path in the paint-offset's space (empty path = everything clipped),
// or nullopt when it has none (a reference no resource answers is ignored, as Chrome does).
struct ClipPathShape {
  gfx::Path path;
  gfx::FillRule rule = gfx::FillRule::NonZero;
};
std::optional<ClipPathShape> clipPathFor(const layout::LayoutObject&, layout::PhysicalOffset paintOffset);
// The object's border box in the paint-offset's space; for an inline the union of its fragments.
gfx::Rect borderBoxFor(const layout::LayoutObject&, layout::PhysicalOffset paintOffset);
// The border edge as a shape (backdrop-filter is limited by the rounded border, Filter Effects 2 §3).
gfx::RoundedRect roundedBorderFor(const layout::LayoutObject&, layout::PhysicalOffset paintOffset);

// CSS Masking 1 §6 mask-image and the mask-* longhands, plus §7 mask-border (Blink's -webkit-mask-box-image), recorded as
// lists in `plane`'s space. `transform` is the node the paint offset is relative to.
std::vector<MaskLayerPaint> recordMaskLayers(const layout::LayoutObject&, layout::PhysicalOffset paintOffset, uint32_t transform,
                                             uint32_t plane, PaintContext&);
// -webkit-box-reflect of a box, with its optional mask, in `plane`'s space (a translation of `transform`'s).
std::optional<Reflection> reflectionFor(const layout::LayoutObject&, layout::PhysicalOffset paintOffset, uint32_t transform,
                                        uint32_t plane, PaintContext&);

}  // namespace web::paint
