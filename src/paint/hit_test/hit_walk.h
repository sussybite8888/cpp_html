// The hit-test walk (docs/design/paint.md §7): CSS 2.1 Appendix E backwards. It mirrors paint's traversal in
// stacking/layer_painter.cpp piece by piece (the same layers, fragments, phases and property-tree states), so what is on top
// on the screen is what is found first.
#pragma once

#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "layout/fragment/physical_fragment.h"
#include "paint/hit_test/hit_space.h"
#include "paint/hit_test/hit_test.h"
#include "paint/paint_layer.h"

namespace web::paint {

// Walks one frame. `depth` counts the frames entered so far (a frame owner cycle must end).
class HitWalk {
 public:
  HitWalk(const PaintLayerTree&, const PropertyTrees&, gfx::DoublePoint viewportPoint, const HitTestRequest&, HitTestResult&, int depth);
  // True when the walk found its answer (a hit, unless the request is list-based).
  bool run();

 private:
  // The order paint draws a box's content in, from the top: inline content, floats, block backgrounds (Appendix E).
  enum class Phase { Foreground, Float, Background };

  bool hitLayer(const PaintLayer&);
  bool hitLayerContents(const PaintLayer&, const BoxPaintProperties&);
  bool hitBoxLayerContents(const PaintLayer&, const BoxPaintProperties&);
  bool hitInlineLayerContents(const PaintLayer&, const BoxPaintProperties&);
  bool hit3dContext(const PaintLayer&);
  bool hitList(const std::vector<PaintLayer*>&);

  bool hitChildren(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PropertyTreeState contents, Phase);
  bool hitBox(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, Phase, PropertyTreeState inherited);
  bool hitAtomically(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PropertyTreeState inherited);
  bool hitLineBox(const layout::PhysicalLineBoxFragment&, layout::PhysicalOffset, PropertyTreeState);
  bool hitLineChild(const layout::PhysicalFragmentLink&, layout::PhysicalOffset lineOffset, PropertyTreeState);
  bool hitText(const layout::PhysicalTextFragment&, layout::PhysicalOffset, PropertyTreeState);
  bool hitSelfForeground(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PropertyTreeState local);
  bool hitSelfBackground(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PropertyTreeState local);
  bool hitSelfRect(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PropertyTreeState local);
  bool hitForeign(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, PropertyTreeState local);
  bool hitReplacedContent(const layout::PhysicalBoxFragment&, layout::PhysicalOffset, const PlanePoint& local);

  bool visibleToHit(const layout::LayoutObject&, const style::ComputedStyle&);
  bool isInert(const layout::LayoutObject&);
  const BoxPaintProperties* propertiesOf(const layout::PhysicalBoxFragment&) const;
  bool ownsSelfPaintingLayer(const layout::LayoutObject*) const;
  bool belongsToInlineLayer(const layout::LayoutObject*) const;
  // Fills the result for `object`'s node (or `nodeOverride`, an image map's area); true when the walk should stop.
  bool record(const layout::LayoutObject& object, dom::Node* nodeOverride, layout::PhysicalOffset offset, const PlanePoint& local,
              const layout::PhysicalBoxFragment* box, bool addToList = true);

  const PaintLayerTree& layers_;
  const PropertyTrees& trees_;
  const HitTestRequest& request_;
  HitTestResult* result_;
  HitSpaces spaces_;
  int depth_;
  std::unordered_set<const dom::Element*> listed_;
  std::unordered_map<const dom::Element*, bool> inert_;
  // The line box being walked, so a hit on one of its children can start the nearest-position search there.
  const layout::PhysicalLineBoxFragment* line_ = nullptr;
  gfx::DoublePoint lineOrigin_;
};

// Frame content (hit_test.cpp): the hit test of the document a frame owner shows, for a point in the owner's content box.
bool hitChildFrame(const layout::LayoutObject& owner, gfx::DoublePoint pointInContentBox, const HitTestRequest&, HitTestResult&, int depth);
// Image maps (hit_image_map.cpp, HTML §4.8.14): the <area> of the map `image` uses under a point in its content box.
dom::Element* imageMapAreaAt(const layout::LayoutObject& image, const layout::PhysicalBoxFragment&, gfx::DoublePoint pointInBorderBox);
// The document-level hit test behind the elementFromPoint family (hit_test.cpp): brings the document up to date, rejects a
// point outside the viewport (CSSOM View §5) and walks the frame. False when nothing was laid out or the point is outside.
bool hitDocumentAt(dom::Document&, double x, double y, uint32_t flags, HitTestResult&);
// Text (hit_text.cpp): the DOM position of the caret nearest to `along`, the coordinate along the fragment's inline axis.
std::optional<std::pair<dom::Node*, uint32_t>> textPositionAt(const layout::PhysicalTextFragment&, gfx::DoublePoint pointInFragment);

}  // namespace web::paint
