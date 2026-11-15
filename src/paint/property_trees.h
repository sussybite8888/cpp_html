// Paint property trees (docs/design/paint.md §3.2), Blink's model: transform, clip, effect and scroll nodes built
// every frame by PaintPropertyTreeBuilder from the box tree and the PaintLayer tree. Effects follow DOM/layer
// ancestry; clips and scroll translations follow the containing-block chain. Transforms come only from
// layout::transformForBox, scroll offsets only from layout::ScrollableArea, sticky offsets only from layout's
// StickyConstraints and anchor scroll adjustments only from AnchorScrollData (layout.md §16).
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
struct StickyConstraints;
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
  // A sticky translation (CSS Position 3 §3.4): layout's constraints for the box (alive while its layout is), so a scroll
  // updates the offset in place (PropertyTrees::updateScrollOffsets); there is one for every sticky box, even at offset 0.
  const layout::StickyConstraints* sticky = nullptr;
  bool stickyToViewport = false;            // its scroll container is the viewport: the compositor moves it (compositor.md §3)
  // An anchor-scroll translation (CSS Anchor Positioning 1 §3.5): the box whose AnchorScrollData it follows, likewise in place.
  const layout::LayoutBox* anchorScrollBox = nullptr;
};
struct ClipNode {
  uint32_t parent = 0;
  uint32_t transform = 0;                   // the space clipRect is expressed in
  gfx::RoundedRect clipRect;
  std::optional<gfx::Path> clipPath;
};
// A group effect (CSS Compositing 1, Filter Effects 1/2, CSS Masking 1). clip-path and masks are effects, not clips: they
// apply to every descendant in layout-tree order, whatever its containing block (paint.md §3.2).
struct EffectNode {
  uint32_t parent = 0;
  uint32_t transform = 0;                   // the space the effect's geometry is expressed in
  uint32_t outputClip = 0;
  float opacity = 1;
  gfx::BlendMode blend = gfx::BlendMode::Normal;
  gfx::FilterChain filters, backdropFilters;
  RefPtr<const gfx::Bitmap> mask;
  bool isolates = false;
  std::optional<gfx::Path> clipPath;        // clip-path in `transform`'s space
  gfx::FillRule clipRule = gfx::FillRule::NonZero;
  bool movesPixels = false;                 // blur, drop-shadow, url(): the content must not be clipped before the filter
  bool hasMask = false, hasReflection = false;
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
  uint32_t ownSticky = 0;       // sticky or anchor-scroll translation (CSS Position 3 §3.4, Anchor Positioning 1)
  uint32_t ownCssClip = 0;      // legacy clip: rect() (CSS 2.1 §11.1.2)
  // CSS Transforms 2 3D rendering contexts: the context the box's plane takes part in (0 = flat) and the one its
  // children extend (0 = they flatten into it).
  uint32_t renderingContext = 0, contentsContext = 0;
  bool plane = false;           // drawn through a layer in its own transform's space (non-affine, or in a 3D context)
  bool contextRoot = false;     // preserve-3d starting a new context: paints its planes in depth order
  bool backfaceHidden = false;  // backface-visibility: hidden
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
  bool isAffineToRoot(uint32_t node) const { return rootAffine_[node < rootAffine_.size() ? node : 0] != 0; }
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
  TransformNode& mutableTransform(uint32_t id) { return transforms_[id < transforms_.size() ? id : 0]; }   // before its children are added
  uint32_t addClip(ClipNode);
  uint32_t addEffect(EffectNode);
  uint32_t addScroll(ScrollNode);
  void setProperties(const layout::LayoutObject&, const BoxPaintProperties&);

  // Fixed node ids of the frame: transform 0 = root (viewport space, where fixed-position content paints);
  // kViewportScrollTranslation = the viewport's scroll translation, under which document content paints.
  static constexpr uint32_t kViewportScrollTranslation = 1;

  // Brings every scroll translation, sticky translation and anchor-scroll translation up to date with the scroll offsets of
  // the ScrollableAreas, in place: a scroll needs no rebuild (Blink updates only the scroll translation node). Returns
  // kScrollMoved and/or kAnchorMoved (an anchored box moved: what the compositor recorded for it is stale), 0 for nothing.
  static constexpr int kScrollMoved = 1, kAnchorMoved = 2;
  int updateScrollOffsets();
  // Paint for the compositor records the scrolling contents with the viewport scrolled to `offset` (zero: document space);
  // hit testing and geometry need the real offset back afterwards (Frame does both).
  void setViewportScrollTranslation(gfx::Point offset);

 private:
  std::vector<TransformNode> transforms_;
  std::vector<gfx::Transform> toRoot_;      // each node's accumulated matrix, for O(1) mapping to the root
  std::vector<uint8_t> rootAffine_;
  std::vector<ClipNode> clips_;
  std::vector<EffectNode> effects_;
  std::vector<ScrollNode> scrolls_;
  std::unordered_map<const layout::LayoutObject*, BoxPaintProperties> properties_;
  void recomputeToRoot();
};

inline constexpr float kInfiniteExtent = 1.0e7f;
inline gfx::Rect infiniteRect() { return {-kInfiniteExtent, -kInfiniteExtent, 2 * kInfiniteExtent, 2 * kInfiniteExtent}; }

class PaintPropertyTreeBuilder {
 public:
  void update(const layout::LayoutView&, PaintLayerTree&, PropertyTrees&);   // every frame in v1
};

}  // namespace web::paint
