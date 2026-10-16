// CanvasPath mixin (HTML §4.12.5.1.8) on gfx::Path: shared by the 2D contexts and Path2D. arcTo, ellipse and
// roundRect follow the spec algorithms here, never cpp_canvas's arcTo (capabilities §9). Owner after wave 0: canvas2d.
#pragma once

#include "base/exception_state.h"
#include "canvas2d/canvas_types.h"
#include "gfx/path.h"

namespace web::canvas2d {

class CanvasPath {
 public:
  void closePath();
  void moveTo(double x, double y);
  void lineTo(double x, double y);
  void quadraticCurveTo(double cpx, double cpy, double x, double y);
  void bezierCurveTo(double cp1x, double cp1y, double cp2x, double cp2y, double x, double y);
  void arcTo(double x1, double y1, double x2, double y2, double radius, ExceptionState&);
  void rect(double x, double y, double w, double h);
  void roundRect(double x, double y, double w, double h, const RoundRectRadii& radii, ExceptionState&);
  void arc(double x, double y, double radius, double startAngle, double endAngle, bool anticlockwise, ExceptionState&);
  void ellipse(double x, double y, double radiusX, double radiusY, double rotation, double startAngle, double endAngle,
               bool anticlockwise, ExceptionState&);
  const gfx::Path& path() const { return path_; }
  void beginPath() { path_.clear(); }

 protected:
  CanvasPath() = default;
  gfx::Path path_;
};

}  // namespace web::canvas2d
