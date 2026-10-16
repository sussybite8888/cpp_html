// Paint property trees (docs/design/paint.md §3.2), Blink's model: transform, clip, effect and scroll nodes built
// every frame by PaintPropertyTreeBuilder from the box tree and the PaintLayer tree. Effects follow DOM/layer
// ancestry; clips and scroll translations follow the containing-block chain. Transforms come only from
// layout::transformForBox and scroll offsets only from layout::ScrollableArea (layout.md §16).
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "base/ref_counted.h"
#include "gfx/bitmap.h"
#include "gfx/canvas_ext.h"
#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "gfx/path.h"
#include "layout/geometry/physical.h"
#include "paint/display_list.h"

namespace web::layout {
class LayoutBox;
class LayoutObject;
class LayoutView;
class ScrollableArea;
}  // namespace web::layout

namespace web::paint {

class PaintLayerTree;

// A transform space. `matrix` maps this node's local space into its parent's space. Paint offsets inside the space
// are measured from `spaceOrigin`, the untransformed document position (layout::fragmentOffsetInRoot) of the
// space's origin, so a box's paint offset is fragmentOffsetInRoot(box) - spaceOrigin.
struct TransformNode {
  uint32_t parent = 0;
  gfx::Transform matrix;
  gfx::Point origin;                        // transform-origin in the local space (informational)
  bool flattensInheritedTransform = true;
  uint32_t renderingContextId = 0;          // preserve-3d
  bool backfaceHidden = false;
  uint32_t scrollNode = 0;                  // non-zero for scroll translations
  gfx::Point spaceOrigin;                   // document CSS px (untransformed, unscrolled)
};
struct ClipNode {
  uint32_t parent = 0;
  uint32_t transform = 0;                   // the space clipRect is expressed in
  gfx::RoundedRect clipRect;
  std::optional<gfx::Path> clipPath;
};
struct EffectNode {
  uint32_t parent = 0;
  uint32_t transform = 0;
  uint32_t outputClip = 0;
  float opacity = 1;
  gfx::BlendMode blend = gfx::BlendMode::Normal;
  gfx::FilterChain filters, backdropFilters;
  RefPtr<const gfx::Bitmap> mask;
  bool isolates = false;
};
struct ScrollNode {
  uint32_t parent = 0;
  const layout::ScrollableArea* area = nullptr;
  gfx::Point offset;
  gfx::Rect containerRect, contentsRect;    // in the scroller's transform space (before scrolling)
};

// What the property-tree builder records for each LayoutBox (Blink's FragmentData).
struct BoxPaintProperties {
  PropertyTreeState local;      // painting the box itself: after its own transform and effect
  PropertyTreeState contents;   // its in-flow descendants: plus its overflow clip and scroll translation
  layout::PhysicalOffset paintOffset;   // border-box origin in local.transform's space
  uint32_t ownTransform = 0, ownEffect = 0, ownClip = 0, ownScroll = 0;   // 0 = none created by this box
};

class PropertyTrees {
 public:
  PropertyTrees();
  const TransformNode& transform(uint32_t id) const { return transforms_[id < transforms_.size() ? id : 0]; }
  const ClipNode& clip(uint32_t id) const { return clips_[id < clips_.size() ? id : 0]; }
  const EffectNode& effect(uint32_t id) const { return effects_[id < effects_.size() ? id : 0]; }
  const ScrollNode& scroll(uint32_t id) const { return scrolls_[id < scrolls_.size() ? id : 0]; }
  // Maps `node`'s space into `ancestor`'s space (identity when equal; `ancestor` must be on node's chain, else the
  // mapping to the root is returned).
  gfx::Transform transformToAncestor(uint32_t node, uint32_t ancestor) const;
  // Conservative bounding box of the clip chain ending at `clip`, expressed in `transform`'s space; a huge rect
  // when nothing clips (for culling and hit testing).
  gfx::Rect clipRectInTransformSpace(uint32_t clip, uint32_t transform) const;

  size_t transformCount() const { return transforms_.size(); }
  size_t clipCount() const { return clips_.size(); }
  size_t effectCount() const { return effects_.size(); }
  size_t scrollCount() const { return scrolls_.size(); }
  const BoxPaintProperties* propertiesFor(const layout::LayoutObject&) const;

  // Building (PaintPropertyTreeBuilder).
  void clear();
  uint32_t addTransform(TransformNode);
  uint32_t addClip(ClipNode);
  uint32_t addEffect(EffectNode);
  uint32_t addScroll(ScrollNode);
  void setProperties(const layout::LayoutObject&, const BoxPaintProperties&);

  // Fixed node ids of the frame: transform 0 = root (viewport space, where fixed-position content paints);
  // kViewportScrollTranslation = the viewport's scroll translation, under which document content paints.
  static constexpr uint32_t kViewportScrollTranslation = 1;

 private:
  std::vector<TransformNode> transforms_;
  std::vector<ClipNode> clips_;
  std::vector<EffectNode> effects_;
  std::vector<ScrollNode> scrolls_;
  std::unordered_map<const layout::LayoutObject*, BoxPaintProperties> properties_;
};

inline constexpr float kInfiniteExtent = 1.0e7f;
inline gfx::Rect infiniteRect() { return {-kInfiniteExtent, -kInfiniteExtent, 2 * kInfiniteExtent, 2 * kInfiniteExtent}; }

class PaintPropertyTreeBuilder {
 public:
  void update(const layout::LayoutView&, PaintLayerTree&, PropertyTrees&);   // every frame in v1
};

}  // namespace web::paint
