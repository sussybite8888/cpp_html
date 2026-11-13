// SVGImage: gfx::Image for SVG documents used as images (docs/design/svg.md §7): <img src=x.svg>, CSS images
// (backgrounds, masks, list markers, border images, content), SVG <image> and canvas drawImage. Installed as the SVG
// factory of loader::ImageResource by registerSVGImages().
//
// The bytes are parsed as an XML document of its own, with its own StyleEngine and LayoutView, no scripts and no
// external resources but data: URLs. draw() lays the document out at the concrete object size (Blink's SVGImage
// container size: the outermost svg fills it, whatever its width and height say; the viewBox then scales the content)
// and rasterizes it at the canvas's device scale, so the image stays sharp at any device pixel ratio. Rasters are
// cached per (size, scale); a few are kept.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "base/bytes.h"
#include "gfx/bitmap.h"
#include "gfx/image.h"
#include "url/url.h"

namespace web::svg {

class SVGImage final : public gfx::Image {
 public:
  // Null when `data` is not a well-formed XML document whose root is an SVG <svg> element.
  static RefPtr<SVGImage> create(ByteSpan data, const url::URL& url);
  ~SVGImage() override;
  // CSS Images 3 §4 / SVG 2 §8.1: absolute width and height attributes are natural dimensions; the viewBox gives the
  // natural aspect ratio (else both dimensions do).
  gfx::IntrinsicSize intrinsicSize() const override { return intrinsic_; }
  void draw(gfx::ExtCanvas& canvas, const gfx::Rect& dest, const gfx::Rect& src, bool smooth, double time) const override;
  const std::string& source() const { return source_; }
  // The rendering of the whole image laid out at `size` (CSS px) with `scale` device px per CSS px (null when empty
  // or too large). Exposed for tests.
  RefPtr<gfx::Bitmap> render(gfx::DoubleSize size, double scale, double* usedScale = nullptr) const;

  static constexpr double kMaxRasterPixels = 4096.0 * 4096.0;
  static constexpr size_t kMaxCachedRasters = 3;

 private:
  struct Document;
  struct Raster {
    double width, height, scale;
    RefPtr<gfx::Bitmap> bitmap;
  };
  SVGImage(std::string source, url::URL url);
  std::string source_;
  url::URL url_;
  gfx::IntrinsicSize intrinsic_;
  mutable std::unique_ptr<Document> document_;
  mutable std::vector<Raster> rasters_;
};

}  // namespace web::svg
