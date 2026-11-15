// PaintPhase, PaintOptions and PaintContext (docs/design/paint.md §3.3): what every painter receives.
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "gfx/geometry.h"
#include "paint/display_list.h"

namespace web::dom {
class Range;
}
namespace web::layout {
class LayoutObject;
class LayoutView;
}  // namespace web::layout

namespace web::paint {

class PaintLayerTree;
class PropertyTrees;

// CSS 2.1 Appendix E phases as Blink names them: block backgrounds (E.2 step 4), floats (step 5), inline content
// (step 7), outlines of descendants (step 10) and of the box itself, masks, and overlay (scrollbars).
enum class PaintPhase : uint8_t { BlockBackground, Float, Foreground, Outline, SelfOutline, Mask, Overlay };

struct PaintOptions {
  gfx::Rect cullRect;          // root (viewport) space CSS px; empty = paint everything
  // Paint for the compositor (paint/compositing.h): the viewport's scroll translation is at zero, content that scrolls with
  // the viewport is culled to this document-space rect instead of cullRect, and the canvas covers `canvasRect` (the whole
  // scrollable document). Empty: ordinary paint.
  gfx::Rect interestRect, canvasRect;
  bool paintSelection = true;
  bool paintCaret = true;
  bool paintFocusRings = true;
  const dom::Range* selection = nullptr;
  double animationTime = 0;
  bool headless = true;
  // Device pixels per CSS px (the raster's RasterOptions::deviceScaleFactor): mask-border rasters and baseline snapping.
  float deviceScaleFactor = 1;
  // Overlay scrollbars while they are shown, interactive mode only (macOS fades them after scrolling).
  float scrollbarOpacity = 1;
  // The display list of the frame hosted by a replaced box (<iframe>, <frame>): paint.md §3.3 step 5. It is drawn at the
  // box's content box. The child Frame paints it before its parent (ARCHITECTURE.md §8.1). Null: child frames stay empty.
  std::function<RefPtr<const DisplayList>(const layout::LayoutObject& owner)> childFrameList;
};

class PaintContext {
 public:
  PaintContext(DisplayListBuilder& builder, const PaintOptions& options, const PropertyTrees& trees,
               const PaintLayerTree& layers, const layout::LayoutView& view);

  DisplayListBuilder& builder() { return builder_; }
  const PaintOptions& options() const { return options_; }
  const PropertyTrees& trees() const { return trees_; }
  const PaintLayerTree& layers() const { return layers_; }
  PaintPhase phase() const { return phase_; }
  void setPhase(PaintPhase p) { phase_ = p; }
  PropertyTreeState state() const { return state_; }
  void setState(PropertyTreeState);
  // The current conservative clip mapped into the current transform space (for culling fragments). Infinite where pixels
  // can move into view (filters, reflections) and under non-affine transforms.
  const gfx::Rect& cullRectInLocalSpace() const { return localCull_; }
  // Painting inside a group whose pixels can move: nothing is culled until the matching endNoCull().
  void beginNoCull();
  void endNoCull();
  const layout::LayoutView& view() const { return view_; }
  bool compositing() const { return !options_.interestRect.isEmpty(); }
  // Something painted depends on the viewport's scroll offset in a way a composited layer cannot follow
  // (background-attachment: fixed, Chrome's main-thread scrolling reason kHasBackgroundAttachmentFixedObjects).
  void noteScrollDependentPaint() { scrollDependent_ = true; }
  bool paintedScrollDependent() const { return scrollDependent_; }
  // CSS Backgrounds 3 §2.11.2: the box whose background was painted as the canvas background (the root element,
  // or <body> in HTML when the root's background is transparent); BoxPainter skips its background.
  const layout::LayoutObject* canvasBackgroundSource() const { return canvasBackgroundSource_; }
  void setCanvasBackgroundSource(const layout::LayoutObject* o) { canvasBackgroundSource_ = o; }

  // Driver state of the Appendix E walk (stacking/layer_painter.cpp).
  // The box whose decorations were painted ahead of the negative z-order lists (it carries the canvas background images).
  const layout::LayoutObject* earlyPaintedBox() const { return earlyPaintedBox_; }
  void setEarlyPaintedBox(const layout::LayoutObject* o) { earlyPaintedBox_ = o; }
  // The canvas background fill while it waits for the root element's effect group, which wraps it (see paintDocument).
  const std::function<void()>& pendingCanvasBackground() const { return pendingCanvasBackground_; }
  void setPendingCanvasBackground(std::function<void()> f) { pendingCanvasBackground_ = std::move(f); }
  // Per line box walked for a self-painting inline: the indexes of the children each such inline owns.
  using InlineLayerChildren = std::unordered_map<const layout::LayoutObject*, std::vector<uint32_t>>;
  std::unordered_map<const void*, InlineLayerChildren>& inlineLayerChildrenByLine() { return inlineLayerChildrenByLine_; }

 private:
  void updateLocalCull();

  DisplayListBuilder& builder_;
  const PaintOptions& options_;
  const PropertyTrees& trees_;
  const PaintLayerTree& layers_;
  const layout::LayoutView& view_;
  PaintPhase phase_ = PaintPhase::BlockBackground;
  PropertyTreeState state_;
  gfx::Rect localCull_;
  bool localCullValid_ = false;
  int noCullDepth_ = 0;
  bool scrollDependent_ = false;
  std::unordered_map<uint64_t, gfx::Rect> cullCache_;   // by (transform, clip): a walk alternates between few states
  const layout::LayoutObject* canvasBackgroundSource_ = nullptr;
  const layout::LayoutObject* earlyPaintedBox_ = nullptr;
  std::function<void()> pendingCanvasBackground_;
  std::unordered_map<const void*, InlineLayerChildren> inlineLayerChildrenByLine_;
};

}  // namespace web::paint
