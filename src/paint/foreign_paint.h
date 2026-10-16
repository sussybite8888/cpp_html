// Foreign painting (docs/design/paint.md §8): content whose layout objects produce no CSS fragments (SVG) is
// painted and hit-tested by a painter registered per namespace (svg registers at initializeEngine).
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include "base/atomic_string.h"
#include "gfx/geometry.h"
#include "layout/geometry/physical.h"
#include "paint/paint_context.h"

namespace web::layout {
class LayoutObject;
}

namespace web::paint {

struct HitTestRequest;
struct HitTestResult;

class ForeignPainter {
 public:
  virtual ~ForeignPainter() = default;
  virtual void paint(const layout::LayoutObject& root, layout::PhysicalOffset, PaintPhase, PaintContext&) = 0;
  virtual bool hitTest(const layout::LayoutObject& root, gfx::LayoutPoint localPoint, const HitTestRequest&,
                       HitTestResult&) = 0;
  virtual gfx::Rect inkOverflow(const layout::LayoutObject& root) const = 0;
};

// Main thread only. A null painter unregisters.
void registerForeignPainter(const AtomicString& namespaceURI, ForeignPainter*);
ForeignPainter* foreignPainterFor(const AtomicString& namespaceURI);
// The painter for an object's element namespace (null for HTML content and anonymous objects).
ForeignPainter* foreignPainterFor(const layout::LayoutObject&);

}  // namespace web::paint
