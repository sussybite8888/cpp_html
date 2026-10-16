// SVGImage: gfx::Image for SVG documents used as images (docs/design/svg.md §7). Installed as the SVG factory of
// loader::ImageResource by registerSVGImages(). Owner after wave 0: svg-layout-paint (isolated Document, StyleEngine
// and LayoutView of its own; rasterisation cached per size).
#pragma once

#include <string>

#include "base/bytes.h"
#include "gfx/image.h"
#include "url/url.h"

namespace web::svg {

class SVGImage final : public gfx::Image {
 public:
  // Null when `data` is not a usable SVG document.
  static RefPtr<SVGImage> create(ByteSpan data, const url::URL& url);
  // Wave 0: the 300x150 default of an <svg> without width/height (CSS Images 3 §5.1) and no pixels.
  gfx::IntrinsicSize intrinsicSize() const override;
  void draw(gfx::ExtCanvas& canvas, const gfx::Rect& dest, const gfx::Rect& src, bool smooth, double time) const override;
  const std::string& source() const { return source_; }

 private:
  SVGImage(std::string source, url::URL url) : source_(std::move(source)), url_(std::move(url)) {}
  std::string source_;
  url::URL url_;
};

}  // namespace web::svg
