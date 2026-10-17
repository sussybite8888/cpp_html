// Owner: loader-core. ImageResource: decode-on-finish image loading with observers
// and the SVG factory hook (ARCHITECTURE.md §12). Created by w0-lower-modules.
#include "loader/image_resource.h"

#include <algorithm>

#include "codec/image_decoder.h"

namespace web::loader {

namespace {
SVGImageFactory& svgFactory() {
  static SVGImageFactory* factory = new SVGImageFactory();
  return *factory;
}

bool isSVGMime(const std::string& mime) { return mime == "image/svg+xml"; }
}  // namespace

void setSVGImageFactory(SVGImageFactory factory) { svgFactory() = std::move(factory); }
bool hasSVGImageFactory() { return static_cast<bool>(svgFactory()); }

ImageResource::ImageResource(float densityHint) : density_(densityHint) {}

ImageResource::~ImageResource() {
  if (resource_) resource_->removeClient(this);
}

RefPtr<ImageResource> ImageResource::fetch(ResourceFetcher& fetcher, ResourceRequest request, float densityHint) {
  RefPtr<ImageResource> image(new ImageResource(densityHint));
  request.type = ResourceType::Image;
  image->url_ = request.url;
  // The resource holds the client raw pointer; ~ImageResource removes it.
  image->resource_ = fetcher.fetch(request, image.get());
  return image;
}

RefPtr<ImageResource> ImageResource::createFromData(ByteSpan data, const std::string& mimeType, const url::URL& url,
                                                    float densityHint) {
  RefPtr<ImageResource> image(new ImageResource(densityHint));
  image->url_ = url;
  image->finishWithData(data, mimeType);
  return image;
}

gfx::IntrinsicSize ImageResource::intrinsicSize() const {
  if (image_) return image_->intrinsicSize();
  gfx::IntrinsicSize size;
  if (headerSize_ && headerSize_->width > 0 && headerSize_->height > 0) {
    // Header sizes are in image pixels; BitmapImage divides by the density hint.
    size.width = static_cast<float>(headerSize_->width) / density_;
    size.height = static_cast<float>(headerSize_->height) / density_;
    size.aspectRatio = static_cast<float>(headerSize_->width) / static_cast<float>(headerSize_->height);
  }
  return size;
}

void ImageResource::addObserver(ImageResourceObserver* observer) {
  if (observer && std::find(observers_.begin(), observers_.end(), observer) == observers_.end()) observers_.push_back(observer);
}

void ImageResource::removeObserver(ImageResourceObserver* observer) {
  observers_.erase(std::remove(observers_.begin(), observers_.end(), observer), observers_.end());
}

void ImageResource::cancel() {
  if (resource_) {
    // Other ImageResources may share the transfer: only abort it when nobody else listens.
    resource_->removeClient(this);
    if (resource_->clientCount() == 0) resource_->cancel();
  }
  observers_.clear();
  if (state_ == State::Loading) {
    state_ = State::Failed;
    error_ = LoadError::Cancelled;
  }
}

void ImageResource::notify(Event event) {
  RefPtr<ImageResource> keepAlive(this);
  std::vector<ImageResourceObserver*> copy = observers_;  // observers may unregister during a callback
  for (ImageResourceObserver* observer : copy) {
    if (std::find(observers_.begin(), observers_.end(), observer) == observers_.end()) continue;
    switch (event) {
      case Event::Changed: observer->imageChanged(*this); break;
      case Event::Finished: observer->imageNotifyFinished(*this); break;
      case Event::Failed: observer->imageLoadFailed(*this); break;
    }
  }
}

void ImageResource::responseReceived(Resource&, const ResourceResponse& response) {
  mimeType_ = response.mimeType;
  if (response.url.isValid()) url_ = response.url;
}

void ImageResource::dataReceived(Resource&, ByteSpan chunk) {
  // Learn the intrinsic size from the header as soon as enough bytes arrived
  // (progressive display and layout before the load completes).
  if (state_ != State::Loading || headerSize_ || isSVGMime(mimeType_)) return;
  headerBytesSeen_ += chunk.size();
  ByteSpan all = resource_ ? resource_->dataSpan() : chunk;
  if (auto header = codec::readImageHeader(all)) {
    if (header->width > 0 && header->height > 0) {
      headerSize_ = gfx::IntSize(header->width, header->height);
      notify(Event::Changed);
    }
  }
}

void ImageResource::loadFinished(Resource& resource) {
  // HTTP error statuses are not images even when the body decodes (Fetch: response.ok).
  int status = resource.response().status;
  if (status >= 400) {
    fail(LoadError::NetworkError);
    return;
  }
  std::string mime = resource.response().mimeType;
  finishWithData(resource.dataSpan(), mime);
}

bool ImageResource::isAnimated() const { return image_ && image_->isAnimated(); }
size_t ImageResource::frameCount() const { return image_ ? image_->frameCount() : 0; }
RefPtr<gfx::Bitmap> ImageResource::frameAt(double time) const { return image_ ? image_->frameAt(time) : nullptr; }

void ImageResource::loadFailed(Resource&, LoadError error) { fail(error); }

void ImageResource::finishWithData(ByteSpan data, const std::string& mimeType) {
  mimeType_ = mimeType;
  RefPtr<gfx::Image> decoded;
  if (isSVGMime(mimeType)) {
    // SVG bytes go to the factory installed by svg; without it SVG is undecodable.
    if (svgFactory()) decoded = svgFactory()(data, url_);
  } else {
    decoded = codec::decodeImage(data, density_);
  }
  // A decoded image without any pixels (zero-sized) is as unusable as undecodable data.
  if (decoded && decoded->frameCount() == 0) decoded = nullptr;
  if (!decoded) {
    fail(LoadError::DecodingError);
    return;
  }
  image_ = std::move(decoded);
  state_ = State::Loaded;
  error_ = LoadError::None;
  notify(Event::Changed);
  notify(Event::Finished);
}

void ImageResource::fail(LoadError error) {
  state_ = State::Failed;
  error_ = error;
  image_ = nullptr;
  notify(Event::Failed);
}

}  // namespace web::loader
