// ImageResource: a fetched image and its decoded gfx::Image (ARCHITECTURE.md §12
// "Images", §3.8). Used by <img>, CSS images, <video poster>, canvas sources and
// SVG-in-<image>. Created by w0-lower-modules (functional); loader-core extends it.
//
// Lifecycle: ImageResource::fetch() starts a load through a ResourceFetcher and
// registers itself as the ResourceClient. While bytes stream in, the intrinsic
// size becomes known as soon as the header parses (observers get imageChanged).
// On finish the bytes are decoded: SVG (response MIME image/svg+xml) through the
// factory installed with setSVGImageFactory (by svg), everything else through
// codec::decodeImage on the main thread. Observers then get imageNotifyFinished,
// or imageLoadFailed when the transfer failed or the bytes are not an image.
// Animated images advance by document timeline time: the owner passes the time
// to gfx::Image::frameAt/draw.
//
// Threading: main thread only. Observers are raw pointers and must remove
// themselves before they are destroyed.
#pragma once

#include <functional>
#include <optional>
#include <vector>

#include "base/ref_counted.h"
#include "gfx/image.h"
#include "loader/resource_loader.h"

namespace web::loader {

class ImageResource;

class ImageResourceObserver {
 public:
  virtual ~ImageResourceObserver() = default;
  // Intrinsic size or pixel content changed (header parsed, first decode, new frame).
  virtual void imageChanged(ImageResource&) {}
  // The image finished loading and decoded successfully (`image()` is non-null).
  virtual void imageNotifyFinished(ImageResource&) {}
  // The load failed or the data is not a decodable image (`error()` tells which).
  virtual void imageLoadFailed(ImageResource&) {}
};

// Builds a vector image from SVG bytes; installed by svg (SVGImage). Returns null
// when the data is not a usable SVG document.
using SVGImageFactory = std::function<RefPtr<gfx::Image>(ByteSpan data, const url::URL& url)>;
void setSVGImageFactory(SVGImageFactory factory);
bool hasSVGImageFactory();

class ImageResource final : public RefCounted<ImageResource>, private ResourceClient {
 public:
  enum class State : uint8_t { Loading, Loaded, Failed };

  // Starts the load of `request` (type forced to Image) through `fetcher`.
  // `densityHint` is applied to BitmapImage::density (srcset 2x, image-set()).
  static RefPtr<ImageResource> fetch(ResourceFetcher& fetcher, ResourceRequest request, float densityHint = 1);
  // Wraps bytes that are already in hand (data already fetched, tests): decodes
  // synchronously and is Loaded or Failed on return. `mimeType` selects SVG.
  static RefPtr<ImageResource> createFromData(ByteSpan data, const std::string& mimeType, const url::URL& url,
                                              float densityHint = 1);
  ~ImageResource() override;

  State state() const { return state_; }
  bool isLoading() const { return state_ == State::Loading; }
  bool isLoaded() const { return state_ == State::Loaded; }
  bool hasFailed() const { return state_ == State::Failed; }
  LoadError error() const { return error_; }
  const url::URL& url() const { return url_; }
  float density() const { return density_; }
  // The underlying resource (null for createFromData).
  const RefPtr<Resource>& resource() const { return resource_; }

  // Decoded image; null until Loaded.
  RefPtr<gfx::Image> image() const { return image_; }
  // Intrinsic size: from the decoded image when Loaded, else from the header
  // parsed so far (width and height only), else empty.
  gfx::IntrinsicSize intrinsicSize() const;
  bool hasIntrinsicSize() const { return intrinsicSize().hasAnyDimension(); }

  // Animation (GIF/APNG/animated WebP): the owner passes document-timeline seconds to frameAt / gfx::Image::draw.
  bool isAnimated() const;
  size_t frameCount() const;
  RefPtr<gfx::Bitmap> frameAt(double time) const;

  void addObserver(ImageResourceObserver* observer);
  void removeObserver(ImageResourceObserver* observer);
  size_t observerCount() const { return observers_.size(); }
  // Stops the transfer and drops the observers; the state becomes Failed/Cancelled.
  void cancel();

 private:
  ImageResource(float densityHint);
  // ResourceClient
  void responseReceived(Resource&, const ResourceResponse&) override;
  void dataReceived(Resource&, ByteSpan chunk) override;
  void loadFinished(Resource&) override;
  void loadFailed(Resource&, LoadError) override;

  void finishWithData(ByteSpan data, const std::string& mimeType);
  void fail(LoadError error);
  enum class Event { Changed, Finished, Failed };
  void notify(Event event);

  RefPtr<Resource> resource_;
  url::URL url_;
  float density_ = 1;
  State state_ = State::Loading;
  LoadError error_ = LoadError::None;
  RefPtr<gfx::Image> image_;
  std::optional<gfx::IntSize> headerSize_;
  size_t headerBytesSeen_ = 0;
  std::string mimeType_;
  std::vector<ImageResourceObserver*> observers_;
};

}  // namespace web::loader
