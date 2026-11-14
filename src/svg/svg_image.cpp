// SVGImage (svg_image.h).
#include "svg/svg_image.h"

#include <algorithm>
#include <cmath>

#include "canvas.h"
#include "css/conditional/media_query.h"
#include "dom/document.h"
#include "gfx/canvas_ext.h"
#include "html/xml/xml_parser.h"
#include "layout/layout_tree_builder.h"
#include "layout/layout_view.h"
#include "loader/image_resource.h"
#include "paint/painter.h"
#include "paint/raster.h"
#include "style/style_engine.h"
#include "svg/dom_types/svg_length_context.h"
#include "svg/elements/svg_svg_element.h"
#include "svg/layout/svg_geometry.h"
#include "svg/parsing/svg_parsing.h"
#include "svg/registration.h"

namespace web::svg {

// The isolated document an SVGImage renders: its own style engine and layout view, no host (so no scripts, no
// fetches, no frame), laid out at whatever size the last draw asked for.
struct SVGImage::Document {
  RefPtr<dom::Document> doc;
  std::unique_ptr<style::StyleEngine> engine;
  std::unique_ptr<layout::LayoutView> view;
  bool built = false;
  AtomicString authorStyle;   // the root's own style attribute, which the container size is appended to
  gfx::DoubleSize laidOutAt{-1, -1};
  // Blink's SVGSVGElement::CurrentViewBoxRect/CurrentPreserveAspectRatio for an SVGImage root without a valid viewBox:
  // a viewBox of the root's width and height (each an absolute length, or a fraction of the container) is synthesized,
  // with preserveAspectRatio none, so the content scales to the container instead of being cut off.
  bool synthesizeViewBox = false;
  std::optional<double> fixedWidth, fixedHeight;
  double widthFraction = 1, heightFraction = 1;

  ~Document() {
    view.reset();
    if (doc) {
      doc->setRenderingHost(nullptr);
      doc->setSelectorEngine(nullptr);
    }
  }

  dom::Element* root() const { return doc ? doc->documentElement() : nullptr; }

  // Blink's SVGImage container size: the outermost svg is laid out at the concrete object size.
  void layoutAt(gfx::DoubleSize size) {
    if (size == laidOutAt && built) return;
    laidOutAt = size;
    dom::Element* r = root();
    if (!r) return;
    char buffer[160];
    const double vw = fixedWidth ? *fixedWidth : widthFraction * size.width, vh = fixedHeight ? *fixedHeight : heightFraction * size.height;
    if (synthesizeViewBox && vw > 0 && vh > 0 && std::isfinite(vw) && std::isfinite(vh)) {
      std::snprintf(buffer, sizeof(buffer), "0 0 %.6g %.6g", vw, vh);
      r->setAttribute(dom::QualifiedName::attribute(AtomicString("viewBox")), AtomicString(buffer));
      r->setAttribute(dom::QualifiedName::attribute(AtomicString("preserveAspectRatio")), AtomicString("none"));
    }
    std::snprintf(buffer, sizeof(buffer), ";width:%.4fpx !important;height:%.4fpx !important;display:block !important", size.width, size.height);
    std::string style = authorStyle.isNull() ? std::string() : authorStyle.toUtf8();
    style += buffer;
    r->setAttribute(dom::QualifiedName::attribute(AtomicString("style")), AtomicString(String::fromUtf8(style)));
    css::MediaEnvironment env;
    env.viewportWidth = env.deviceWidth = size.width;
    env.viewportHeight = env.deviceHeight = size.height;
    engine->setMediaEnvironment(env);
    view->setViewportSize({gfx::LayoutUnit(size.width), gfx::LayoutUnit(size.height)});
    engine->recalcStyle();
    std::vector<style::StyleRecalcChange> changes = engine->takeRecalcChanges();
    if (!built) view->treeBuilder().rebuildAll(*doc);
    else view->treeBuilder().update(*doc, changes);
    built = true;
    view->layout();
  }
};

SVGImage::SVGImage(std::string source, url::URL url) : source_(std::move(source)), url_(std::move(url)) {}
SVGImage::~SVGImage() = default;

RefPtr<SVGImage> SVGImage::create(ByteSpan data, const url::URL& url) {
  std::string text(asStringView(data));
  if (text.find("<svg") == std::string::npos) return nullptr;   // not an SVG document
  RefPtr<SVGImage> image = adoptRef(new SVGImage(std::move(text), url));
  auto d = std::make_unique<Document>();
  dom::Document::Init init;
  init.url = url;
  init.type = dom::DocumentType_::XML;
  init.contentType = "image/svg+xml";
  init.inertScripting = true;
  d->doc = dom::Document::create(init);
  // An image that is not well-formed XML, or whose root is not an SVG svg element, is a broken image.
  if (!html::parseXMLDocument(*d->doc, String::fromUtf8(image->source_).view())) return nullptr;
  dom::Element* root = d->doc->documentElement();
  if (!root || !isSVGElementNamed(*root, "svg")) return nullptr;
  d->authorStyle = root->getAttribute(AtomicString("style"));
  d->engine = std::make_unique<style::StyleEngine>(*d->doc);
  d->doc->setRenderingHost(d->engine.get());
  d->doc->setSelectorEngine(d->engine.get());
  d->view = std::make_unique<layout::LayoutView>(*d->doc, *d->engine);
  // Natural size (CSS Images 3 §4, Blink's SVGSVGElement::IntrinsicWidth/Height): absolute lengths only. Font-relative
  // lengths (em, ex) resolve against the root's computed font-size, so the document's style is computed first; the
  // synthesized viewBox below follows from the same resolved lengths.
  d->engine->recalcStyle();
  auto dimension = [&](const char* attribute, double* fraction = nullptr) -> std::optional<float> {
    SVGLengthValue v;
    if (!parseLength(root->getAttribute(AtomicString(attribute)).view(), v) || v.number < 0) return std::nullopt;
    if (v.unit == SVGLengthType::Percentage) {
      if (fraction) *fraction = v.number / 100;
      return std::nullopt;
    }
    double px = 0;
    if (!SVGLengthContext(static_cast<const SVGElement*>(root)).resolve(v, SVGLengthMode::Other, px) || !std::isfinite(px)) return std::nullopt;
    return static_cast<float>(px);
  };
  image->intrinsic_.width = dimension("width", &d->widthFraction);
  image->intrinsic_.height = dimension("height", &d->heightFraction);
  const std::optional<gfx::DoubleRect> viewBox = viewBoxOf(*root);
  if (!viewBox && (image->intrinsic_.width || image->intrinsic_.height || d->widthFraction != 1 || d->heightFraction != 1)) {
    d->synthesizeViewBox = true;
    d->fixedWidth = image->intrinsic_.width;
    d->fixedHeight = image->intrinsic_.height;
  }
  if (viewBox && viewBox->width > 0 && viewBox->height > 0)
    image->intrinsic_.aspectRatio = static_cast<float>(viewBox->width / viewBox->height);
  else if (image->intrinsic_.width && image->intrinsic_.height && *image->intrinsic_.height > 0)
    image->intrinsic_.aspectRatio = *image->intrinsic_.width / *image->intrinsic_.height;
  // Nothing at all to size by: Blink's SVGImage reports the 300x150 default object size (img.naturalWidth is 300).
  if (!image->intrinsic_.width && !image->intrinsic_.height && !image->intrinsic_.aspectRatio) {
    image->intrinsic_.width = 300;
    image->intrinsic_.height = 150;
    image->intrinsic_.aspectRatio = 2;
  }
  image->document_ = std::move(d);
  return image;
}

RefPtr<gfx::Bitmap> SVGImage::render(gfx::DoubleSize size, double scale, double* usedScale) const {
  const double requested = scale;
  if (!(size.width > 0) || !(size.height > 0) || !(scale > 0) || !document_) return nullptr;
  if (!std::isfinite(size.width) || !std::isfinite(size.height) || size.width > 1e6 || size.height > 1e6) return nullptr;
  double w = std::ceil(size.width * scale - 1e-6), h = std::ceil(size.height * scale - 1e-6);
  if (w * h > kMaxRasterPixels) {
    scale *= std::sqrt(kMaxRasterPixels / (w * h));
    w = std::ceil(size.width * scale - 1e-6);
    h = std::ceil(size.height * scale - 1e-6);
  }
  const int pw = std::max(1, static_cast<int>(w)), ph = std::max(1, static_cast<int>(h));
  if (pw > 16384 || ph > 16384) return nullptr;
  if (usedScale) *usedScale = scale;
  for (const Raster& r : rasters_)
    if (r.width == size.width && r.height == size.height && r.scale == requested) return r.bitmap;
  document_->layoutAt(size);
  paint::PaintOptions options;
  options.deviceScaleFactor = static_cast<float>(scale);
  RefPtr<const paint::DisplayList> list = paint::paintDocument(*document_->view, options);
  ::Canvas surface = ::Canvas::createVirtual(pw, ph);
  gfx::ExtCanvas canvas(surface);
  paint::RasterOptions raster;
  raster.deviceScaleFactor = static_cast<float>(scale);
  raster.baseBackground = gfx::Color::transparent();
  if (list) paint::rasterize(*list, canvas, raster);
  RefPtr<gfx::Bitmap> bitmap = canvas.readPixels(gfx::IntRect(0, 0, pw, ph));
  if (!bitmap) return nullptr;
  if (rasters_.size() >= kMaxCachedRasters) rasters_.erase(rasters_.begin());
  rasters_.push_back({size.width, size.height, requested, bitmap});
  return bitmap;
}

void SVGImage::draw(gfx::ExtCanvas& canvas, const gfx::Rect& dest, const gfx::Rect& src, bool smooth, double) const {
  if (dest.isEmpty() || !document_) return;
  // Blink draws an SVG image "for a container": the concrete object size is the size it is laid out at. A source rect
  // that is the whole natural image asks for exactly that (dest is the concrete size); a smaller one (a sprite, a canvas
  // drawImage source rect) cuts it out of the image laid out at its natural size.
  const bool natural = intrinsic_.width && intrinsic_.height;
  const bool whole = !natural || src.isEmpty() ||
                     (std::fabs(src.x) < 0.01f && std::fabs(src.y) < 0.01f && std::fabs(src.width - *intrinsic_.width) < 0.01f &&
                      std::fabs(src.height - *intrinsic_.height) < 0.01f);
  gfx::DoubleSize layoutSize = whole ? gfx::DoubleSize(dest.width, dest.height) : gfx::DoubleSize(*intrinsic_.width, *intrinsic_.height);
  gfx::Rect from = whole ? gfx::Rect(0, 0, dest.width, dest.height) : src;
  if (from.isEmpty()) return;
  // Device pixels per layout px at the destination: the canvas transform (DSF, zoom, CSS transforms) times the
  // dest/src scaling.
  const gfx::AffineTransform& t = canvas.transform();
  const double scale = std::max(t.xScale() * dest.width / from.width, t.yScale() * dest.height / from.height);
  if (!(scale > 0) || !std::isfinite(scale)) return;
  // A scale that differs from a cached one only in rounding reuses it (avoids re-rendering per tile or frame).
  const double quantized = std::max(1.0 / 64, std::round(scale * 64) / 64);
  double k = quantized;
  RefPtr<gfx::Bitmap> bitmap = render(layoutSize, quantized, &k);
  if (!bitmap) return;
  const gfx::Rect pixels(static_cast<float>(from.x * k), static_cast<float>(from.y * k), static_cast<float>(from.width * k),
                         static_cast<float>(from.height * k));
  canvas.drawBitmap(*bitmap, dest, pixels, smooth ? gfx::ImageSampling::HighQuality : gfx::ImageSampling::Nearest);
}

void registerSVGImages() {
  loader::setSVGImageFactory([](ByteSpan data, const url::URL& url) -> RefPtr<gfx::Image> { return SVGImage::create(data, url); });
}

}  // namespace web::svg
