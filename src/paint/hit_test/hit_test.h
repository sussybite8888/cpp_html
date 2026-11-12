// Hit testing (docs/design/paint.md §7, CSSOM View §5 elementFromPoint family). Walks the PaintLayer tree in
// reverse paint order and maps the point through the same property trees paint uses. Created by w0-paint; owned
// afterwards by paint-hit-test.
//
// Layout of the package:
//   hit_test.cpp      the public entry points below, the trees the walk runs over, scope retargeting
//   hit_walk.cpp      the reverse paint-order walk (HitWalk, hit_walk.h)
//   hit_space.cpp     point-to-space mapping, clips, clip-path and border shapes (hit_space.h)
//   hit_text.cpp      text offsets, nearest-position search, caret positions and rectangles
//   hit_image_map.cpp image map areas
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "base/ref_counted.h"
#include "gfx/geometry.h"

namespace web::dom {
class CaretPosition;
class DOMRect;
class Document;
class Element;
class Node;
class Range;
class ShadowRoot;
class TreeScope;
}  // namespace web::dom
namespace web::layout {
class LayoutObject;
class LayoutView;
class PhysicalBoxFragment;
class PhysicalLineBoxFragment;
}  // namespace web::layout

namespace web::paint {

class PaintLayerTree;
class PropertyTrees;

struct HitTestRequest {
  enum Flags : uint32_t { ReadOnly = 1, Active = 2, Move = 4, Release = 8, ListBased = 16,
    IgnorePointerEventsNone = 32, AllowChildFrameContent = 64, TextOffsets = 128 };
  uint32_t flags = ReadOnly;
  bool has(Flags f) const { return (flags & f) != 0; }
};

struct HitTestResult {
  dom::Node* innerNode = nullptr; dom::Element* innerElement = nullptr;   // retargeted by callers as needed
  gfx::LayoutPoint localPoint; const layout::LayoutObject* layoutObject = nullptr;
  std::optional<std::pair<dom::Node*, uint32_t>> textPosition;           // for caret positions
  std::vector<dom::Element*> listBased;                                  // elementsFromPoint
  bool isOverScrollbar = false;
  // Where a hit on something that is not text lies, for the nearest-position search of caretPositionFromPoint: the box
  // fragment (null for a text hit) and the line box being walked (null outside inline content), each with its origin in the
  // space `spacePoint`, the point itself, is measured in.
  const layout::PhysicalBoxFragment* boxFragment = nullptr;
  const layout::PhysicalLineBoxFragment* lineBox = nullptr;
  gfx::DoublePoint boxOrigin, lineOrigin, spacePoint;
  // The document whose tree holds innerNode: the child frame's document when AllowChildFrameContent went into a frame.
  dom::Document* document = nullptr;
};

// Lets the frame that owns a document supply the PaintLayerTree and PropertyTrees its pre-paint step built, so that a
// script's elementFromPoint and the input handler's hit tests do not rebuild them. Without a source (or when it answers
// false) hit testing builds the trees itself for the call (about 0.5 us per layout object).
class HitTestTreeSource {
 public:
  virtual ~HitTestTreeSource() = default;
  // Brings `view`'s frame to PrePaint and returns its trees; false when the frame cannot (detached, not laid out).
  virtual bool treesFor(const layout::LayoutView& view, const PaintLayerTree*& layers, const PropertyTrees*& trees) = 0;
};
void setHitTestTreeSource(HitTestTreeSource*);

// Callers update the lifecycle to PrePaint first (hit testing never needs paint). The first overload runs
// pre-paint itself; the second uses the frame's trees.
bool hitTest(const layout::LayoutView&, gfx::LayoutPoint pointInViewport, const HitTestRequest&, HitTestResult&);
bool hitTest(const layout::LayoutView&, const PaintLayerTree&, const PropertyTrees&, gfx::LayoutPoint pointInViewport,
             const HitTestRequest&, HitTestResult&);

// CSSOM View §5 (Document and, through DocumentOrShadowRoot, ShadowRoot): the elements are retargeted against the
// scope, so a hit inside a shadow tree below it answers its host; a hit outside the scope answers nothing.
dom::Element* elementFromPoint(dom::Document&, double x, double y);
std::vector<dom::Element*> elementsFromPoint(dom::Document&, double x, double y);
dom::Element* elementFromPoint(dom::TreeScope&, double x, double y);
std::vector<dom::Element*> elementsFromPoint(dom::TreeScope&, double x, double y);

// CSSOM View §7: `shadowRoots` are the shadow trees the caller may see into; a position in any other shadow tree is
// answered from the host that hides it.
struct CaretPositionFromPointOptions {
  std::vector<RefPtr<dom::ShadowRoot>> shadowRoots;
};
RefPtr<dom::CaretPosition> caretPositionFromPoint(dom::Document&, double x, double y);
RefPtr<dom::CaretPosition> caretPositionFromPoint(dom::Document&, double x, double y, const CaretPositionFromPointOptions&);
// document.caretRangeFromPoint (Chrome/WebKit): the collapsed range at the same position, with no shadow-root opt-in.
RefPtr<dom::Range> caretRangeFromPoint(dom::Document&, double x, double y);
// CaretPosition.getClientRect() (CSSOM View §7): the caret's rectangle in viewport coordinates, null when it is not rendered.
RefPtr<dom::DOMRect> caretClientRect(dom::CaretPosition&);

}  // namespace web::paint
