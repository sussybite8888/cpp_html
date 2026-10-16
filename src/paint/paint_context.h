// PaintPhase, PaintOptions and PaintContext (docs/design/paint.md §3.3): what every painter receives.
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include <cstdint>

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
  bool paintSelection = true;
  bool paintCaret = true;
  bool paintFocusRings = true;
  const dom::Range* selection = nullptr;
  double animationTime = 0;
  bool headless = true;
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
  // The current conservative clip mapped into the current transform space (for culling fragments).
  const gfx::Rect& cullRectInLocalSpace() const { return localCull_; }
  const layout::LayoutView& view() const { return view_; }
  // CSS Backgrounds 3 §2.11.2: the box whose background was painted as the canvas background (the root element,
  // or <body> in HTML when the root's background is transparent); BoxPainter skips its background.
  const layout::LayoutObject* canvasBackgroundSource() const { return canvasBackgroundSource_; }
  void setCanvasBackgroundSource(const layout::LayoutObject* o) { canvasBackgroundSource_ = o; }

 private:
  DisplayListBuilder& builder_;
  const PaintOptions& options_;
  const PropertyTrees& trees_;
  const PaintLayerTree& layers_;
  const layout::LayoutView& view_;
  PaintPhase phase_ = PaintPhase::BlockBackground;
  PropertyTreeState state_;
  gfx::Rect localCull_;
  const layout::LayoutObject* canvasBackgroundSource_ = nullptr;
};

}  // namespace web::paint
