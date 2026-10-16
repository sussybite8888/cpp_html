// CanvasGradient (HTML §4.12.5.1.10). The gradient geometry is in user space of the context that created it; the
// context supplies the current transform when it paints (Base2D::paintFor). Owner after wave 0: canvas2d.
#pragma once

#include <vector>

#include "base/exception_state.h"
#include "base/script_wrappable.h"
#include "gfx/gradient.h"

namespace web::canvas2d {

class CanvasGradient final : public RefCounted<CanvasGradient>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<CanvasGradient> createLinear(double x0, double y0, double x1, double y1);
  // Two-circle radial (r0, r1 already validated non-negative by the context).
  static RefPtr<CanvasGradient> createRadial(double x0, double y0, double r0, double x1, double y1, double r1);
  static RefPtr<CanvasGradient> createConic(double startAngle, double x, double y);
  // IndexSizeError for an offset outside [0, 1] or not finite; SyntaxError for an unparsable colour. Stops with equal
  // offsets keep insertion order.
  void addColorStop(double offset, const String& color, ExceptionState&);
  // The resolved gfx::Gradient (Canvas gradients interpolate in sRGB, non-premultiplied-legacy, HTML §4.12.5.1.10).
  // Radial geometry: `start` and `end` are the centres of circles 0 and 1 (`focal`/`focalRadius` mirror circle 0,
  // `radii` is circle 1); conic: `start` is the centre.
  gfx::Gradient toGradient() const;

 private:
  CanvasGradient() = default;
  gfx::Gradient gradient_;
};

}  // namespace web::canvas2d
