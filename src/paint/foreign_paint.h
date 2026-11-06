// Foreign painting (docs/design/paint.md §8): content whose layout objects produce no CSS fragments (SVG) is
// painted and hit-tested by a painter registered per namespace (svg registers at initializeEngine).
// Created by w0-paint; owned afterwards by paint-core.
#pragma once

#include <memory>
#include <optional>

#include "base/atomic_string.h"
#include "gfx/canvas_ext.h"
#include "gfx/geometry.h"
#include "gfx/path.h"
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
  // CSS references into this namespace's resources from `referencing`'s same-document url(#fragment) (Filter Effects 1 §5,
  // CSS Masking 1 §5.1, §6.1). The defaults answer "no such resource", which CSS treats as no effect.
  virtual std::shared_ptr<const gfx::BitmapFilter> filterFor(const layout::LayoutObject& referencing, const AtomicString& fragment) {
    (void)referencing; (void)fragment;
    return nullptr;
  }
  virtual std::optional<gfx::Path> clipPathFor(const layout::LayoutObject& referencing, const AtomicString& fragment,
                                               const gfx::Rect& referenceBox) {
    (void)referencing; (void)fragment; (void)referenceBox;
    return std::nullopt;
  }
  // Draws a <mask> resource into `builder` (the masked box's space, luminance values, §6.2 match-source); false: no such resource.
  virtual bool paintMaskFor(const layout::LayoutObject& referencing, const AtomicString& fragment, const gfx::Rect& referenceBox,
                            DisplayListBuilder& builder) {
    (void)referencing; (void)fragment; (void)referenceBox; (void)builder;
    return false;
  }
};

// Main thread only. A null painter unregisters.
void registerForeignPainter(const AtomicString& namespaceURI, ForeignPainter*);
ForeignPainter* foreignPainterFor(const AtomicString& namespaceURI);
// The painter for an object's element namespace (null for HTML content and anonymous objects).
ForeignPainter* foreignPainterFor(const layout::LayoutObject&);
const AtomicString& svgNamespace();   // the namespace CSS url(#id) references resolve in

}  // namespace web::paint
