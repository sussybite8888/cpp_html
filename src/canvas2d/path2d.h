// Path2D (HTML §4.12.5.1.9): a standalone CanvasPath. Owner after wave 0: canvas2d.
#pragma once

#include "base/script_wrappable.h"
#include "canvas2d/canvas_path.h"
#include "dom/geometry/dom_matrix.h"

namespace web::canvas2d {

class Path2D final : public RefCounted<Path2D>, public ScriptWrappable, public CanvasPath {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<Path2D> create();
  static RefPtr<Path2D> create(const Path2D& copy);
  // Path2D(DOMString d): SVG path data, geometry up to the first error is kept (HTML §4.12.5.1.9).
  static RefPtr<Path2D> create(const String& svgPathData);
  // addPath(path, transform): appends `other` mapped through the transform (a non-finite matrix member is ignored
  // as the spec says: the whole call does nothing).
  void addPath(const Path2D& other, const dom::DOMMatrix2DInit& transform, ExceptionState&);
  void addPath(const Path2D& other);
  // The outline as the gfx::Path the context fills (user space).
  using CanvasPath::path;

 private:
  Path2D() = default;
};

}  // namespace web::canvas2d
