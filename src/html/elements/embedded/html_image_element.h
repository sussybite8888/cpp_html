// HTMLImageElement (HTML §4.8.4.3 "The img element"): the update-the-image-data algorithm with the "list of available
// images", current and pending image requests, srcset/sizes/<picture> source selection, lazy loading, decode(), and
// the Image() legacy factory. Intrinsic size and the decoded image are exposed to layout and paint through
// imageResource()/intrinsicSize().
#pragma once

#include <optional>
#include <vector>

#include "base/promise.h"
#include "gfx/image.h"
#include "html/elements/embedded/image_source_set.h"
#include "html/elements/html_element.h"
#include "loader/image_resource.h"

namespace web::dom {
class ExecutionContext;
}

namespace web::html {

class LoadDelay;

class HTMLImageElement final : public HTMLElement, private loader::ImageResourceObserver {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLImageElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLImageElement() override;

  // Legacy factory function `Image(width, height)` (HTML §4.8.4.3 "new Image()").
  static RefPtr<HTMLImageElement> createImage(dom::ExecutionContext& context, std::optional<uint32_t> width,
                                              std::optional<uint32_t> height, ExceptionState& es);

  // --- IDL ------------------------------------------------------------------------------------------------
  String src() const;  // [ReflectURL]
  void setSrc(const String& value);
  String lowsrc() const;
  void setLowsrc(const String& value);
  String longDesc() const;
  void setLongDesc(const String& value);
  String crossOrigin() const;  // DOMString? -> null when absent
  void setCrossOrigin(const String& value);
  String decoding() const;     // "async" | "sync" | "auto"
  void setDecoding(const String& value);
  String loading() const;      // "eager" | "lazy"
  void setLoading(const String& value);
  String fetchPriority() const;  // "high" | "low" | "auto"
  void setFetchPriority(const String& value);
  String referrerPolicy() const;
  void setReferrerPolicy(const String& value);
  uint32_t width() const;   // [ReflectSetter]: rendered width when rendered, else the attribute / natural width
  void setWidth(uint32_t value);
  uint32_t height() const;
  void setHeight(uint32_t value);
  uint32_t naturalWidth() const;
  uint32_t naturalHeight() const;
  bool complete() const;
  String currentSrc() const;
  RefPtr<Promise> decode();

  // --- for layout, paint and canvas -----------------------------------------------------------------------------
  // The current request's image data (null while unavailable or broken); its intrinsic size is density-corrected.
  RefPtr<loader::ImageResource> imageResource() const;
  RefPtr<gfx::Image> image() const;
  gfx::IntrinsicSize intrinsicSize() const;
  float currentPixelDensity() const;
  // True when the current request is broken (alt text / broken-image rendering applies).
  bool isBroken() const;
  // The cross-origin check of canvas drawImage / WebGL: false when the image came from another origin without CORS.
  bool isCORSSameOrigin() const;
  // Layout installs a provider for rendered content-box sizes (img.width/height, x, y use it).
  using RenderedSizeProvider = std::function<std::optional<gfx::IntSize>(const dom::Element&)>;
  static void setRenderedSizeProvider(RenderedSizeProvider provider);

  // --- element plumbing --------------------------------------------------------------------------------------------
  bool isImageElement() const override { return true; }
  bool isReplacedElement() const override { return true; }
  bool isInteractiveContent() const override;
  void attributeChanged(const dom::AttributeModification& mod) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void didMoveToNewDocument(dom::Document& oldDocument) override;
  void cloneNonAttributePropertiesFrom(const dom::Element& source) override;
  bool mayHavePendingActivity() const override { return true; }
  bool hasPendingActivity() const override;

  // <picture>/<source> mutations that can change the selected source ("relevant mutations", HTML §4.8.4.3).
  void sourceSetChanged();
  // A sibling <source>'s width or height attribute changed (HTML §15.4.3): restyle without reselecting.
  void sourceDimensionsChanged();
  // Lazy loading: starts the deferred fetch (called when the window `load` event has fired).
  void resumeLazyLoad();

 private:
  enum class RequestState : uint8_t { Unavailable, PartiallyAvailable, CompletelyAvailable, Broken };
  struct Request {
    RequestState state = RequestState::Unavailable;
    RefPtr<loader::ImageResource> resource;
    String currentURL;  // "current URL" (serialized; empty string initially)
    url::URL parsedURL;
    double density = 1.0;
    RefPtr<LoadDelay> delay;  // delays the document's load event while the request is in flight
  };

  // loader::ImageResourceObserver
  void imageChanged(loader::ImageResource&) override;
  void imageNotifyFinished(loader::ImageResource&) override;
  void imageLoadFailed(loader::ImageResource&) override;

  bool usesSrcsetOrPicture() const;
  bool inPictureParent() const;
  bool usesLazyLoading() const;
  void updateTheImageData();
  void continueUpdate(uint64_t instance);
  void startFetch(uint64_t instance, const url::URL& url, const String& urlString, double density);
  void beginFetchNow(Request& request);
  std::optional<SelectedImageSource> selectSource(String* sizesValueUsed) const;
  // The picture <source> that supplies the selected image source (nullptr: the img's own src/srcset does).
  const dom::Element* matchingPictureSource(const css::MediaEnvironment& env, std::vector<ImageCandidate>* candidatesOut) const;
  void abortRequest(Request& request);
  void markBroken(Request& request, const String& currentURL, bool fireError);
  void useAvailableImage(const RefPtr<loader::ImageResource>& image, const String& urlString, const url::URL& url, double density);
  void promotePendingToCurrent();
  void queueEvent(bool success, RefPtr<LoadDelay> delay);
  void settleDecodePromises(bool rejectAll = false);
  void invalidateRendering(bool sizeChanged);
  Request* requestFor(loader::ImageResource& resource);

  Request current_, pending_;
  bool hasPending_ = false;
  uint64_t updateInstance_ = 0;
  String lastSelectedSource_;
  double selectedDensity_ = 1.0;
  bool lazyDeferred_ = false;
  bool lastWasInPicture_ = false;
  bool needsInitialUpdate_ = false;  // attributes set by the parser or by cloning: update once the element is inserted
  bool microtaskPending_ = false;
  std::vector<RefPtr<Promise>> decodePromises_;
  uint32_t pendingEventTasks_ = 0;
};

// Bounded per-document "list of available images" (HTML §4.8.4.3): successfully decoded image data keyed by URL
// and CORS mode. Exposed for canvas, tests and CSS images that want to share decodes.
RefPtr<loader::ImageResource> availableImage(const dom::Document& document, const std::string& key);

}  // namespace web::html
