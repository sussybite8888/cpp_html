// CanvasPattern (HTML §4.12.5.1.11). Owner after wave 0: canvas2d.
#pragma once

#include "base/exception_state.h"
#include "base/script_wrappable.h"
#include "canvas2d/canvas_types.h"
#include "gfx/bitmap.h"
#include "gfx/matrix.h"

namespace web::canvas2d {

class CanvasPattern final : public RefCounted<CanvasPattern>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  // `repetition`: "repeat" (also ""), "repeat-x", "repeat-y", "no-repeat"; anything else is a SyntaxError and
  // returns null. A null or empty `image` returns null (HTML: createPattern of an unusable image yields null).
  // The pattern keeps a copy: later changes to the source do not affect it (HTML §4.12.5.1.11).
  static RefPtr<CanvasPattern> create(const gfx::Bitmap* image, const String& repetition, bool originClean, ExceptionState&);
  // setTransform(DOMMatrix2DInit): a non-finite member makes the call a no-op.
  void setTransform(const dom::DOMMatrix2DInit&, ExceptionState&);
  const gfx::AffineTransform& transform() const { return transform_; }
  const RefPtr<gfx::Bitmap>& image() const { return image_; }
  bool repeatX() const { return repeatX_; }
  bool repeatY() const { return repeatY_; }
  bool originClean() const { return originClean_; }

 private:
  CanvasPattern() = default;
  RefPtr<gfx::Bitmap> image_;
  gfx::AffineTransform transform_;
  bool repeatX_ = true, repeatY_ = true, originClean_ = true;
};

}  // namespace web::canvas2d
