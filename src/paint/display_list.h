// The display list (docs/design/paint.md §2): a flat vector of DisplayItems with explicit push/pop structure,
// recorded in CSS px. Every item carries the property-tree state it was recorded under (its coordinates are in that
// state's transform space; document content lives under the viewport scroll translation, so the root space is the
// frame's viewport space); DisplayListBuilder materializes state changes as Save/Transform/Clip*/Restore items so the raster
// interpreter (raster.h) stays a simple stack machine. Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <variant>
#include <vector>

#include "base/ref_counted.h"
#include "fonts/font.h"
#include "generated/css/keyword_ids.h"
#include "gfx/bitmap.h"
#include "gfx/canvas_ext.h"
#include "gfx/color.h"
#include "gfx/geometry.h"
#include "gfx/image.h"
#include "gfx/matrix.h"
#include "gfx/path.h"

namespace web::paint {

class PropertyTrees;

enum class DisplayItemType : uint8_t { Save, Restore, Transform, ClipRect, ClipRoundedRect, ClipPath, ClipOutRoundedRect,
  BeginLayer, EndLayer, FillRect, FillRoundedRect, FillPath, StrokePath, DrawBorder, DrawImage, DrawImageTiled,
  DrawGlyphs, DrawBoxShadow, DrawPathShadow, DrawChildFrame, DrawCanvasBitmap, DrawCaret, DrawFocusRing };

// image-rendering pixelated/crisp-edges -> Nearest, auto/smooth -> HighQuality (Chrome's medium filter quality),
// canvas smoothing -> Bilinear.
using gfx::ImageSampling;

// Node ids in PropertyTrees (0 = the root node of each tree).
struct PropertyTreeState {
  uint32_t transform = 0, clip = 0, effect = 0;
  bool operator==(const PropertyTreeState&) const = default;
};

struct BorderEdge {
  gfx::Color color;
  css::Keyword style = css::Keyword::None;
  float width = 0;
  // CSS Backgrounds 3 §4.3: a side with width 0 or style none/hidden draws nothing.
  bool isPresent() const { return width > 0 && style != css::Keyword::None && style != css::Keyword::Hidden; }
};

class DisplayList;

struct SaveItem {};
struct RestoreItem {};
struct TransformItem { gfx::AffineTransform transform; };   // 2D only; concatenated with the current transform
struct ClipRectItem { gfx::Rect rect; };
struct ClipRoundedRectItem { gfx::RoundedRect rect; };
struct ClipPathItem { gfx::Path path; gfx::FillRule rule = gfx::FillRule::NonZero; };
struct ClipOutRoundedRectItem { gfx::RoundedRect rect; };
// -webkit-box-reflect (Chrome compat, Blink's BoxReflection): the group is drawn twice, mirrored under the normal copy. The
// mirror line is `offset` / 2 beyond the edge of `box`. The mask is in the box's own (unmirrored) space and mirrors with it.
struct Reflection {
  enum class Direction : uint8_t { Above, Below, Left, Right };
  Direction direction = Direction::Below;
  float offset = 0;                      // CSS px
  gfx::Rect box;                         // the reflected border box, in the layer's space
  RefPtr<const DisplayList> maskList;    // optional mask content, recorded in the layer's space
  // The mirror about the line, in the layer's space (CSS px).
  gfx::AffineTransform mirror() const;
};
// CSS Masking 1 §6.8 mask-composite: how a mask layer combines with the layers below it.
enum class MaskCompositeOp : uint8_t { Add, Subtract, Intersect, Exclude };
// One mask layer as display items in the layer's space (a mask image, a mask-border raster). Rendered at raster time at the
// layer's device resolution, so masks stay sharp at every device scale and under the layer's transforms.
struct MaskLayerPaint {
  RefPtr<const DisplayList> list;        // null: transparent black (CSS Masking 1 §6.1 `none` among other layers)
  bool luminance = false;                // mask-mode: luminance
  MaskCompositeOp composite = MaskCompositeOp::Add;
};
// Effects as recorded in the display list: CSS px, converted to device-space gfx::LayerOptions by rasterize().
struct LayerParams {
  float opacity = 1;
  gfx::BlendMode blend = gfx::BlendMode::Normal;   // paint.md's SrcOver: gfx spells source-over Normal
  bool isolate = false;
  gfx::FilterChain filters;            // CSS px lengths; FilterOp::Reference for url(#f)
  gfx::FilterChain backdropFilters;    // mirror edge mode for blur
  std::optional<gfx::Path> clipPath;   // CSS px, in the layer's space
  gfx::FillRule clipRule = gfx::FillRule::NonZero;
  RefPtr<const gfx::Bitmap> mask;      // a raster mask placed at maskRect (CSS px); nothing shows outside it
  gfx::Rect maskRect;
  bool luminanceMask = false;
  std::vector<MaskLayerPaint> maskLayers;   // painted bottom layer last, as the mask-* lists are written
  std::optional<gfx::Transform> transform3d;   // non-affine transforms and preserve-3d planes
  // Ink overflow of the layer's subtree intersected with the cull rect, root-space CSS px. Empty when the painter does not
  // know it: DisplayListBuilder::endLayer then fills in the union of the recorded items' bounds.
  gfx::Rect bounds;
  std::optional<Reflection> reflection;        // -webkit-box-reflect: direction, offset, mask
  bool keepWhenEmpty = false;          // paints without content: a backdrop filter, a reference filter's flood
  // True when the only effect is group opacity (candidate for folding into a single child item).
  bool isOpacityOnly() const {
    return (blend == gfx::BlendMode::Normal || blend == gfx::BlendMode::SourceOver) && !isolate && filters.empty() &&
           backdropFilters.empty() && !clipPath && !mask && maskLayers.empty() && !transform3d && !reflection;
  }
};
// Where a layer's output goes and how its content is recorded (Blink's EffectPaintPropertyNode output clip and local
// transform space, resolved by PaintChunksToCcLayer).
struct LayerPlacement {
  // The content is recorded in this transform node's space (a "plane"): a 3D transform, a preserve-3d plane, a pixel-moving
  // filter under a rotation. LayerParams::transform3d maps the plane into the enclosing layer's plane, bounds are in the plane.
  std::optional<uint32_t> plane;
  // The clip chain of the current state applies to the layer's output and is left out of the content (a blur must spread
  // across the clip edge and then be cut by it). Otherwise every item inside re-establishes its own clips, which lets an
  // abspos descendant inside the group escape an overflow clip around the group (paint.md §3.2).
  bool applyOutputClip = false;
  // Pixels outside the visible area can move into it (filters, reflections, warps): nothing inside is culled.
  bool noCull = false;
};
struct BeginLayerItem { LayerParams params; };
struct EndLayerItem {};
struct FillRectItem { gfx::Rect rect; gfx::Paint paint; };
struct FillRoundedRectItem { gfx::RoundedRect rect; gfx::Paint paint; };
struct FillPathItem { gfx::Path path; gfx::FillRule rule = gfx::FillRule::NonZero; gfx::Paint paint; };
struct StrokePathItem { gfx::Path path; gfx::StrokeStyle stroke; gfx::Paint paint; };
// Pre-resolved ring geometry: outer = border box, inner = padding box (radii already adjusted).
struct DrawBorderItem { gfx::RoundedRect outer, inner; std::array<BorderEdge, 4> edges; };  // top, right, bottom, left
struct DrawImageItem { RefPtr<const gfx::Image> image; gfx::Rect dest, src; ImageSampling sampling = ImageSampling::HighQuality;
                       float opacity = 1; double animationTime = 0; };
struct DrawImageTiledItem { RefPtr<const gfx::Image> image; gfx::Rect tile, area; gfx::Size spacing;
                            ImageSampling sampling = ImageSampling::HighQuality; };
// Glyph outlines point into `font`'s path cache, which the item keeps alive.
struct DrawGlyphsItem { std::vector<gfx::ExtCanvas::GlyphDraw> glyphs; RefPtr<const fonts::Font> font; gfx::Paint paint;
                        std::optional<gfx::StrokeStyle> stroke; bool colorGlyphs = false;
                        bool invisible = false; /* font block period */ };
struct DrawBoxShadowItem { gfx::RoundedRect box; gfx::Shadow shadow; bool inset = false; gfx::RoundedRect clipOut; };
struct DrawPathShadowItem { gfx::Path path; gfx::Shadow shadow; };
struct DrawChildFrameItem { RefPtr<const DisplayList> list; gfx::Rect clip; gfx::Point offset; };
struct DrawCanvasBitmapItem { RefPtr<const gfx::Bitmap> bitmap; gfx::Rect dest; ImageSampling sampling = ImageSampling::Bilinear; };
struct DrawCaretItem { gfx::Rect rect; gfx::Color color; };
struct DrawFocusRingItem { std::vector<gfx::RoundedRect> rings; gfx::Color color; float width = 1; };

// Alternative order equals DisplayItemType.
using DisplayItem = std::variant<SaveItem, RestoreItem, TransformItem, ClipRectItem, ClipRoundedRectItem, ClipPathItem,
  ClipOutRoundedRectItem, BeginLayerItem, EndLayerItem, FillRectItem, FillRoundedRectItem, FillPathItem, StrokePathItem,
  DrawBorderItem, DrawImageItem, DrawImageTiledItem, DrawGlyphsItem, DrawBoxShadowItem, DrawPathShadowItem,
  DrawChildFrameItem, DrawCanvasBitmapItem, DrawCaretItem, DrawFocusRingItem>;

inline DisplayItemType typeOf(const DisplayItem& item) { return static_cast<DisplayItemType>(item.index()); }
// Conservative bounds of a draw item in its own (current-transform) space; nullopt for structural items.
std::optional<gfx::Rect> drawItemBounds(const DisplayItem&);
// How far a filter chain can move pixels in each direction (the filter region of Filter Effects 1), in the chain's px.
float filterChainOutset(const gfx::FilterChain&);

class DisplayList final : public RefCounted<DisplayList> {
 public:
  const std::vector<DisplayItem>& items() const { return items_; }
  const std::vector<PropertyTreeState>& states() const { return states_; }  // per item
  gfx::Rect bounds() const { return bounds_; }   // union of the draw items' clipped bounds, in the builder's root plane
  size_t byteSize() const;
  // `next` drawn after `first`, in one list (both balanced at their root). The items are moved when nothing else holds them.
  static RefPtr<const DisplayList> concatenate(RefPtr<const DisplayList> first, RefPtr<const DisplayList> next);

 private:
  friend class DisplayListBuilder;
  std::vector<DisplayItem> items_;
  std::vector<PropertyTreeState> states_;
  gfx::Rect bounds_;
};

class DisplayListBuilder {
 public:
  // `trees` resolves PropertyTreeStates into Transform/Clip items; without trees, states are only recorded.
  // `cullRect` (root-space CSS px; empty = no culling) bounds what is recorded. `rootPlane`: the transform node whose space
  // the list is recorded in (a mask list records in the plane of the layer it masks).
  explicit DisplayListBuilder(const PropertyTrees* trees = nullptr, gfx::Rect cullRect = {}, uint32_t rootPlane = 0);
  ~DisplayListBuilder();

  void setState(PropertyTreeState);    // the property-tree state for the items that follow
  PropertyTreeState state() const { return requested_; }
  uint32_t plane() const { return scopes_.back().plane; }   // the transform node the current layer records in
  // Painter-local state; every save() must be restored before the next setState().
  void save(); void restore(); void transform(const gfx::AffineTransform&);
  void clipRect(const gfx::Rect&); void clipRoundedRect(const gfx::RoundedRect&); void clipPath(gfx::Path, gfx::FillRule);
  void clipOutRoundedRect(const gfx::RoundedRect&);
  // Effect groups. Layers are recorded at the enclosing layer's base state; the items inside re-establish their clips
  // and transforms relative to it (see LayerPlacement).
  void beginLayer(LayerParams, LayerPlacement = {}); void endLayer();
  void fillRect(const gfx::Rect&, const gfx::Paint&); void fillRoundedRect(const gfx::RoundedRect&, const gfx::Paint&);
  void fillPath(gfx::Path, gfx::FillRule, const gfx::Paint&); void strokePath(gfx::Path, const gfx::StrokeStyle&, const gfx::Paint&);
  void drawBorder(DrawBorderItem); void drawImage(DrawImageItem); void drawImageTiled(DrawImageTiledItem);
  void drawGlyphs(DrawGlyphsItem); void drawBoxShadow(DrawBoxShadowItem); void drawPathShadow(DrawPathShadowItem);
  void drawChildFrame(DrawChildFrameItem); void drawCanvasBitmap(DrawCanvasBitmapItem);
  void drawCaret(DrawCaretItem); void drawFocusRing(DrawFocusRingItem);
  RefPtr<const DisplayList> finish();

  // Compositing (docs/design/compositor.md §3): the recording is cut into one list per run of items with the same segment key
  // (what they move with when the viewport scrolls), at the root scope only. A group holding items of another key than its own
  // makes the segments mixed (they cannot be composited). The override replaces the key while it is set (the scrollbar).
  // The segmenter's choice for a state: its key, and the clip node the segment starts its clip chains below (clips above it
  // are applied by the compositor when it draws the layer, Blink's layer clip).
  struct SegmentChoice {
    uint64_t key = 0;
    uint32_t baseClip = 0;
  };
  void setSegmenter(std::function<SegmentChoice(PropertyTreeState)> segmenter) { segmenter_ = std::move(segmenter); }
  void setSegmentOverride(std::optional<uint64_t> key) { override_ = key; }
  struct Segment {
    RefPtr<const DisplayList> list;
    uint64_t key = 0;
  };
  std::vector<Segment> finishSegments();
  bool segmentsMixed() const { return mixed_; }

 private:
  // One recording target: the list itself (scopes_[0]) or an open layer.
  struct Scope {
    size_t firstIndex = 0;    // where the group starts (its output-clip save, or the BeginLayer)
    size_t beginIndex = 0;    // the BeginLayer item
    uint32_t plane = 0;       // transform node the content is recorded in
    uint32_t baseClip = 0;    // clips up to here are applied outside the group
    bool outputSave = false;  // a Save + clips precede the BeginLayer
    gfx::Rect outputClip;     // their bounds in the enclosing plane
    std::optional<gfx::Rect> visible;   // what can be visible, in the plane; nullopt = unknown, nothing is culled
    gfx::Rect ink;            // union of the contained draws, in the plane
    size_t drawCount = 0;
  };
  struct Resolved {          // requested_ under the current scope, before any item is pushed
    gfx::AffineTransform transform;
    std::optional<gfx::Rect> clip;
  };
  const Resolved& resolved();
  std::vector<uint32_t> clipChain(uint32_t clip, uint32_t base) const;
  void pushClipChain(const std::vector<uint32_t>& chain, uint32_t plane);
  void ensureState();
  void closeStateSave();
  void push(DisplayItem item);
  void pushDraw(DisplayItem item);
  void clearApplied();
  void cutSegment();   // before an item: a new list when the segment key changes at the root scope
  RefPtr<const DisplayList> takeList();
  RefPtr<DisplayList> list_;
  const PropertyTrees* trees_;
  PropertyTreeState requested_, applied_;
  bool stateSaveOpen_ = false;
  int localSaveDepth_ = 0;
  gfx::AffineTransform localTransform_;              // painter-local transform inside save()
  std::vector<gfx::AffineTransform> localStack_;
  std::optional<Resolved> resolved_;                 // reset when the state or the scope changes
  std::vector<Scope> scopes_;
  std::function<SegmentChoice(PropertyTreeState)> segmenter_;
  std::optional<uint64_t> override_, segmentKey_;
  std::vector<Segment> segments_;
  bool mixed_ = false;
};

}  // namespace web::paint
