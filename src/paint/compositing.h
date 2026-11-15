// Paint for the compositor (docs/design/compositor.md §3; Blink's PaintArtifactCompositor and CullRectUpdater). The frame
// is painted with the viewport's scroll translation at zero, so the root scroller's contents are recorded in document space
// and stay valid at every scroll offset, for an interest rect around the viewport instead of the viewport alone. The list is
// cut into segments wherever what the items move with changes (SegmentKey): the scrolling contents, viewport-fixed content,
// content under a sticky translation, the viewport's scrollbar. Each segment becomes a composited layer, or the frame is
// painted the ordinary way when something cannot be composited (`unsupported` says what).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "base/ref_counted.h"
#include "gfx/color.h"
#include "gfx/geometry.h"
#include "paint/display_list.h"
#include "paint/paint_context.h"

namespace web::layout {
class LayoutView;
}

namespace web::paint {

class PaintLayerTree;
class PropertyTrees;

enum class SegmentKind : uint8_t { Contents, Fixed, Sticky, Scrollbar, Unsupported };

struct SegmentKey {
  SegmentKind kind = SegmentKind::Contents;
  uint32_t node = 0;   // Sticky: the innermost sticky translation node to the viewport
  // The first clip around the items that moves with an outer space (a document clip around sticky content): it and the clips
  // above it are the layer's clip, applied when the compositor draws it (cc's clip node), not recorded. 0: none.
  uint32_t layerClip = 0;
  bool operator==(const SegmentKey&) const = default;
  uint64_t encode() const { return static_cast<uint64_t>(kind) | static_cast<uint64_t>(node) << 3 | static_cast<uint64_t>(layerClip) << 32; }
  static SegmentKey decode(uint64_t v) {
    return {static_cast<SegmentKind>(v & 7), static_cast<uint32_t>(v >> 3) & 0x1fffffffu, static_cast<uint32_t>(v >> 32)};
  }
};

// How the content of a property-tree state moves when the viewport scrolls: the nearest sticky translation to the viewport
// or the viewport's scroll translation above its transform node; viewport space when neither. A clip in a space that moves
// differently from the content (a document clip around sticky content) cannot be baked into the layer: when it and every
// clip above it are rectangles of one outer space, they become the layer's clip; otherwise Unsupported.
class SegmentClassifier {
 public:
  explicit SegmentClassifier(const PropertyTrees& trees) : trees_(trees) {}
  SegmentKey keyFor(PropertyTreeState);
  // The layer clip of a key (its layerClip and the clips above it) as one rectangle, root space of the zero-scroll paint, and
  // whether that space scrolls with the viewport.
  std::optional<std::pair<gfx::Rect, bool>> layerClipRect(const SegmentKey&) const;
  SegmentKey keyForTransform(uint32_t transform);

 private:
  const PropertyTrees& trees_;
  std::unordered_map<uint64_t, SegmentKey> cache_;
  std::unordered_map<uint32_t, SegmentKey> transforms_;
};

struct PaintSegment {
  RefPtr<const DisplayList> list;   // root space with the viewport scroll at zero: document space for Contents
  SegmentKey key;
  bool scrollsWithViewport = false; // Contents, and Sticky inside the scrolling contents
  std::optional<gfx::Rect> clip;    // the layer clip (SegmentKey::layerClip): document space if clipScrolls, else viewport
  bool clipScrolls = false;
  // A group at its top reads what is below (a backdrop filter, a blend mode): the compositor cannot, so it shows the engine's
  // last full repaint of the layer's area (docs/design/compositor.md §3).
  bool readsBackdrop = false;
  std::vector<std::pair<uint32_t, gfx::Point>> stickies;   // Sticky: each sticky translation node up the chain, with the
                                                          // stick offset the recording has baked in
};

struct CompositedPaint {
  std::vector<PaintSegment> segments;   // paint order
  std::string unsupported;              // why these segments cannot be composited (empty: they can)
  gfx::Color background;                // the canvas background over white (shown where tiles are missing)
};

// Paints `view` for the compositor. `trees` must have the viewport scroll translation at zero (Frame does that around the
// call). options.cullRect is the viewport (viewport space) and options.interestRect the document-space rect recorded for
// content that scrolls with the viewport.
CompositedPaint paintDocumentForCompositing(const layout::LayoutView&, const PaintLayerTree&, const PropertyTrees&, const PaintOptions&);

// The segments as one list at the viewport scroll offset `scroll`: each drawn where the compositor draws its layer (the scroll
// offset for what scrolls, each sticky translation's change since the recording read from `trees`, which hold the current
// offsets). This is the full repaint the composited frame must equal.
RefPtr<const DisplayList> composeSegments(const CompositedPaint&, const PropertyTrees&, gfx::Point scroll);
// The viewport's overlay scrollbar alone, as paintDocument paints it last (a scroll changes only this segment).
RefPtr<const DisplayList> paintViewportScrollbar(const layout::LayoutView&, const PaintLayerTree&, const PropertyTrees&, const PaintOptions&);

// The viewport's vertical overlay scrollbar thumb as ScrollPainter paints it (null when it shows none): the compositor moves
// the recorded thumb along the track.
struct ViewportThumb {
  float trackLength = 0, thumbLength = 0, visible = 0, content = 0, minOffset = 0, offset = 0;
};
std::optional<ViewportThumb> viewportThumb(const layout::LayoutView&);

}  // namespace web::paint
