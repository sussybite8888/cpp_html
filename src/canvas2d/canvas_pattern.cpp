#include "canvas2d/canvas_pattern.h"

namespace web::canvas2d {

RefPtr<CanvasPattern> CanvasPattern::create(const gfx::Bitmap* image, const String& repetition, bool originClean,
                                            ExceptionState& es) {
  bool x = true, y = true;
  if (repetition == "repeat-x") y = false;
  else if (repetition == "repeat-y") x = false;
  else if (repetition == "no-repeat") x = y = false;
  else if (repetition != "repeat" && !repetition.isEmpty()) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "The provided type ('" + repetition + "') is not one of 'repeat', 'no-repeat', 'repeat-x', or 'repeat-y'.");
    return nullptr;
  }
  if (!image || image->isEmpty()) return nullptr;
  RefPtr<CanvasPattern> p = adoptRef(new CanvasPattern());
  p->image_ = image->clone();
  p->repeatX_ = x;
  p->repeatY_ = y;
  p->originClean_ = originClean;
  return p;
}

void CanvasPattern::setTransform(const dom::DOMMatrix2DInit& m, ExceptionState& es) {
  if (matrix2DInitConflicts(m)) return es.throwTypeError("The 2D matrix members and their aliases disagree.");
  if (std::optional<gfx::AffineTransform> t = toAffineTransform(m)) transform_ = *t;
}

}  // namespace web::canvas2d
