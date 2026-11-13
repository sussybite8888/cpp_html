// SVG <image> requests (svg_image_loader.h).
#include "svg/layout/svg_image_loader.h"

#include <memory>
#include <unordered_map>

#include "dom/document.h"
#include "html/elements/embedded/embedded_support.h"
#include "layout/layout_object.h"
#include "loader/image_resource.h"
#include "svg/elements/svg_element.h"
#include "svg/layout/layout_svg_root.h"
#include "svg/layout/svg_geometry.h"
#include "url/url.h"

namespace web::svg {
namespace {

struct Request final : loader::ImageResourceObserver {
  RefPtr<SVGElement> element;          // kept alive while the request exists (purged once nothing else holds it)
  url::URL url;
  RefPtr<loader::ImageResource> resource;
  RefPtr<html::LoadDelay> delay;       // HTML §4.8.4.3 "delay the load event" while the fetch is in flight
  ~Request() override {
    if (resource) resource->removeObserver(this);
  }
  void settle() {
    if (resource) resource->removeObserver(this);
    delay = nullptr;
    // The picture changed: the outermost svg lays out (and so paints) again at the next rendering update.
    if (LayoutSVGRoot* root = rootLayoutOf(*element)) root->setNeedsLayout();
    dom::Document& doc = element->document();
    doc.setNeedsLayout();
    if (dom::DocumentHost* host = doc.host()) host->scheduleRenderingUpdate();
  }
  void imageNotifyFinished(loader::ImageResource&) override { settle(); }
  void imageLoadFailed(loader::ImageResource&) override { settle(); }
};

std::unordered_map<const SVGElement*, std::unique_ptr<Request>>& requests() {
  static auto* map = new std::unordered_map<const SVGElement*, std::unique_ptr<Request>>();
  return *map;
}

// SVG 2 §12.3 / §5.6 href: `href` wins over xlink:href.
String hrefOf(const SVGElement& e) {
  const AtomicString* href = &e.getAttribute(AtomicString("href"));
  if (href->isNull()) href = &e.getAttributeNS(AtomicString("http://www.w3.org/1999/xlink"), AtomicString("href"));
  return href->isNull() ? String() : href->string();
}

Request* requestFor(const SVGElement& e) {
  const String href = hrefOf(e);
  if (href.isNull() || href.stripWhitespace().isEmpty()) {
    requests().erase(&e);
    return nullptr;
  }
  dom::Document& doc = e.document();
  url::URL url = html::embedded::parseAttributeURL(doc, href);
  auto it = requests().find(&e);
  if (it != requests().end() && it->second->url == url) return it->second.get();
  purgeSVGImageRequests();   // drops requests of removed or otherwise unreferenced elements (and their documents)
  auto r = std::make_unique<Request>();
  r->element = const_cast<SVGElement*>(&e);
  r->url = url;
  if (!url.isValid()) {
    // An invalid URL is a broken image: nothing to draw.
  } else if (url.isDataURL()) {
    std::optional<url::DataURLResult> data = url::processDataURL(url);
    r->resource = data ? loader::ImageResource::createFromData(ByteSpan(data->body.data(), data->body.size()), data->mimeType, url)
                       : loader::ImageResource::createFromData(ByteSpan(), "", url);
  } else if (doc.host() && !doc.isContextDestroyed()) {
    // docs/design/svg.md §7: an SVG document used as an image has no host and fetches nothing.
    loader::ResourceRequest rr;
    rr.url = url;
    rr.type = loader::ResourceType::Image;
    rr.origin = doc.origin();
    rr.referrer = doc.url();
    rr.mode = loader::RequestMode::NoCors;
    r->delay = makeRef<html::LoadDelay>(doc);
    r->resource = loader::ImageResource::fetch(doc.fetcher(), rr);
    if (r->resource->isLoading()) r->resource->addObserver(r.get());
    else r->delay = nullptr;
  }
  Request* out = r.get();
  requests()[&e] = std::move(r);
  return out;
}

}  // namespace

void purgeSVGImageRequests() {
  for (auto it = requests().begin(); it != requests().end();) {
    if (it->second->element->hasOneRef() || !it->second->element->isConnected()) it = requests().erase(it);
    else ++it;
  }
}

size_t svgImageRequestCount() { return requests().size(); }

RefPtr<gfx::Image> svgImageFor(const SVGElement& e) {
  Request* r = requestFor(e);
  if (!r || !r->resource || !r->resource->isLoaded()) return nullptr;
  return r->resource->image();
}

std::optional<gfx::DoubleSize> svgImageNaturalSize(const SVGElement& e) {
  RefPtr<gfx::Image> image = svgImageFor(e);
  if (!image) return std::nullopt;
  gfx::IntrinsicSize s = image->intrinsicSize();
  if (s.width && s.height) return gfx::DoubleSize(*s.width, *s.height);
  if (s.width && s.aspectRatio && *s.aspectRatio > 0) return gfx::DoubleSize(*s.width, *s.width / *s.aspectRatio);
  if (s.height && s.aspectRatio) return gfx::DoubleSize(*s.height * *s.aspectRatio, *s.height);
  // CSS Images 3 §5.1 default object size for an image without natural dimensions.
  if (s.aspectRatio && *s.aspectRatio > 0) return gfx::DoubleSize(300 * 1.0, 300 / *s.aspectRatio);
  return gfx::DoubleSize(300, 150);
}

}  // namespace web::svg
