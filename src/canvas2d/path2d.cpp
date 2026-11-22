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

RefPtr<Path2D> Path2D::create(const std::optional<std::variant<RefPtr<Path2D>, String>>& init) {
  if (!init) return create();
  if (const auto* other = std::get_if<RefPtr<Path2D>>(&*init)) return *other ? create(**other) : create();
  return create(std::get<String>(*init));
}

void Path2D::addPath(const Path2D& other) { path_.addPath(other.path_); }

void Path2D::addPath(const Path2D& other, const dom::DOMMatrix2DInit& m, ExceptionState& es) {
  if (matrix2DInitConflicts(m)) return es.throwTypeError("The 2D matrix members and their aliases disagree.");
  if (std::optional<gfx::AffineTransform> t = toAffineTransform(m)) path_.addPath(other.path_, *t);
}

}  // namespace web::canvas2d
