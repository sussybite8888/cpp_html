#include "canvas2d/path2d.h"

namespace web::canvas2d {

RefPtr<Path2D> Path2D::create() { return adoptRef(new Path2D()); }

RefPtr<Path2D> Path2D::create(const Path2D& copy) {
  RefPtr<Path2D> p = create();
  p->path_ = copy.path_;
  return p;
}

RefPtr<Path2D> Path2D::create(const String& svgPathData) {
  RefPtr<Path2D> p = create();
  p->path_.parseSvgPathData(svgPathData.toUtf8());
  return p;
}

void Path2D::addPath(const Path2D& other) { path_.addPath(other.path_); }

void Path2D::addPath(const Path2D& other, const dom::DOMMatrix2DInit& m, ExceptionState&) {
  if (std::optional<gfx::AffineTransform> t = toAffineTransform(m)) path_.addPath(other.path_, *t);
}

}  // namespace web::canvas2d
