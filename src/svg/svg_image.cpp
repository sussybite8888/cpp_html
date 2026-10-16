#include "svg/svg_image.h"

#include "loader/image_resource.h"
#include "svg/registration.h"

namespace web::svg {

RefPtr<SVGImage> SVGImage::create(ByteSpan data, const url::URL& url) {
  std::string text(asStringView(data));
  if (text.find("<svg") == std::string::npos) return nullptr;  // not an SVG document
  return adoptRef(new SVGImage(std::move(text), url));
}

gfx::IntrinsicSize SVGImage::intrinsicSize() const {
  gfx::IntrinsicSize size;
  size.width = 300;
  size.height = 150;
  size.aspectRatio = 2;
  return size;
}

void SVGImage::draw(gfx::ExtCanvas&, const gfx::Rect&, const gfx::Rect&, bool, double) const {}

void registerSVGImages() {
  loader::setSVGImageFactory([](ByteSpan data, const url::URL& url) -> RefPtr<gfx::Image> { return SVGImage::create(data, url); });
}

}  // namespace web::svg
