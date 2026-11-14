// The seam between svg-layout-paint and svg-text (docs/design/svg.md §3 "LayoutSVGText"): text layout, painting and
// hit testing of a <text> element's subtree are svg-text's. Until hooks are installed, text paints nothing, hits
// nothing and has no bounding box (a <text> element still has its layout object and a zero box).
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "gfx/geometry.h"
#include "gfx/matrix.h"
#include "gfx/path.h"
#include "style/computed_style.h"

namespace web::dom {
class Text;
}
namespace web::paint {
class DisplayListBuilder;
}

namespace web::svg {

class SVGElement;

// What the SVG painter offers text painting: the target builder, the current user-to-target transform with the active
// viewport and clip-path clips, and SVG paint (fill/stroke with paint servers, paint-order, opacity) on an outline.
class SVGTextPaintContext {
 public:
  virtual ~SVGTextPaintContext() = default;
  virtual paint::DisplayListBuilder& builder() = 0;
  // The text element's user space to the builder's space.
  virtual const gfx::AffineTransform& userToTarget() const = 0;
  // Runs `draw` with the active clips applied and userToTarget() * `local` as the current transform (Save ... Restore).
  virtual void withUserSpace(const gfx::AffineTransform& local, const std::function<void()>& draw) = 0;
  // Paints `outline` (user space of `styleSource`'s text element, after `local`) as SVG 2 §13 says for `style`:
  // fill and stroke paints including gradients and patterns against `objectBox`, paint-order, opacities.
  virtual void paintOutline(const SVGElement& styleSource, const style::ComputedStyle& style, const gfx::Path& outline,
                            const gfx::DoubleRect& objectBox, const gfx::AffineTransform& local) = 0;
};

class SVGTextLayoutHooks {
 public:
  virtual ~SVGTextLayoutHooks() = default;
  // The object bounding box of a text content element (text, tspan, textPath) in the user space of its <text>
  // element; nullopt when it has no characters laid out.
  virtual std::optional<gfx::DoubleRect> boundingBox(const SVGElement& textContent) = 0;
  // Paints a <text> element (its own style and transform are already applied by the caller).
  virtual void paint(const SVGElement& text, SVGTextPaintContext& context) = 0;
  // The text content element under `userPoint` (user space of `text`), honouring pointer-events; null when none.
  virtual const SVGElement* hitTest(const SVGElement& text, gfx::DoublePoint userPoint) = 0;
  // layout::ForeignGeometryProvider::textQuads: the rects of the characters [start, end) of `node` (a child of the
  // text content element `owner`) in the user space of the <text> element.
  virtual std::vector<gfx::DoubleQuad> textQuads(const SVGElement& owner, const dom::Text& node, uint32_t start, uint32_t end) {
    (void)owner; (void)node; (void)start; (void)end;
    return {};
  }
  // CSS Masking 1 §5.1: the clipping outline a <text> child of a <clipPath> contributes (the union of its visible glyph
  // outlines in the text element's user space, before its own transform); nullopt when it contributes nothing.
  virtual std::optional<gfx::Path> clipOutline(const SVGElement& text) {
    (void)text;
    return std::nullopt;
  }
  // The <text> element whose user space the quads of `textContent` are in (itself for a text element).
  static const SVGElement* textElementOf(const SVGElement& textContent);
};

// Installs svg-text's hooks (owned by the caller, alive for the process). Null removes them.
void setSVGTextLayoutHooks(SVGTextLayoutHooks*);
SVGTextLayoutHooks* svgTextLayoutHooks();

}  // namespace web::svg
