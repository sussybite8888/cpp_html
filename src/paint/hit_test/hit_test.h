// Hit testing (docs/design/paint.md §7, CSSOM View §5 elementFromPoint family). Walks the PaintLayer tree in
// reverse paint order and maps the point through the same property trees paint uses. Created by w0-paint; owned
// afterwards by paint-hit-test.
#pragma once

#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "base/ref_counted.h"
#include "gfx/geometry.h"

namespace web::dom {
class CaretPosition;
class Document;
class Element;
class Node;
}  // namespace web::dom
namespace web::layout {
class LayoutObject;
class LayoutView;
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
};

// Callers update the lifecycle to PrePaint first (hit testing never needs paint). The first overload runs
// pre-paint itself; the second uses the frame's trees.
bool hitTest(const layout::LayoutView&, gfx::LayoutPoint pointInViewport, const HitTestRequest&, HitTestResult&);
bool hitTest(const layout::LayoutView&, const PaintLayerTree&, const PropertyTrees&, gfx::LayoutPoint pointInViewport,
             const HitTestRequest&, HitTestResult&);
dom::Element* elementFromPoint(dom::Document&, double x, double y);
std::vector<dom::Element*> elementsFromPoint(dom::Document&, double x, double y);
RefPtr<dom::CaretPosition> caretPositionFromPoint(dom::Document&, double x, double y);

}  // namespace web::paint
