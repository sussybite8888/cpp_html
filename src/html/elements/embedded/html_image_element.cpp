#include "html/elements/embedded/html_image_element.h"

#include <algorithm>
#include <cmath>

#include "base/string_utils.h"
#include "dom/execution_context.h"
#include "html/elements/embedded/embedded_support.h"
#include "loader/resource_loader.h"

namespace web::html {

using namespace embedded;
using dom::QualifiedName;

namespace {

// --- list of available images (HTML §4.8.4.3 "list of available images") ----------------------------------------

class AvailableImages final : public RefCounted<AvailableImages> {
 public:
  static constexpr size_t kMaxEntries = 64;
  static constexpr size_t kMaxBytes = 48u << 20;
  RefPtr<loader::ImageResource> find(const std::string& key) const {
    for (const Entry& e : entries_)
      if (e.key == key) return e.resource;
    return nullptr;
  }
  void add(const std::string& key, const RefPtr<loader::ImageResource>& resource) {
    if (!resource || !resource->isLoaded()) return;
    size_t bytes = costOf(*resource);
    if (bytes > kMaxBytes) return;
    for (auto it = entries_.begin(); it != entries_.end(); ++it)
      if (it->key == key) {
        total_ -= it->bytes;
        entries_.erase(it);
        break;
      }
    entries_.push_back({key, resource, bytes});
    total_ += bytes;
    while (entries_.size() > kMaxEntries || total_ > kMaxBytes) {
      total_ -= entries_.front().bytes;
      entries_.erase(entries_.begin());
    }
  }

 private:
  struct Entry {
    std::string key;
    RefPtr<loader::ImageResource> resource;
    size_t bytes;
  };
  static size_t costOf(const loader::ImageResource& r) {
    gfx::IntrinsicSize s = r.intrinsicSize();
    double w = s.width.value_or(0) * std::max(1.0f, r.density()), h = s.height.value_or(0) * std::max(1.0f, r.density());
    return static_cast<size_t>(w * h * 4) * std::max<size_t>(1, r.frameCount());
  }
  std::vector<Entry> entries_;
  size_t total_ = 0;
};

const void* availableImagesKey() {
  static const char key = 0;
  return &key;
}

AvailableImages& availableImagesOf(dom::Document& document) {
  if (auto* existing = static_cast<AvailableImages*>(document.supplement(availableImagesKey()))) return *existing;
  RefPtr<AvailableImages> created = makeRef<AvailableImages>();
  document.setSupplement(availableImagesKey(), created);
  return *created;
}

std::string availableKey(const dom::Document& document, const url::URL& url, CORSMode mode) {
  std::string key = url.serialize();
  key += mode == CORSMode::None ? "|n" : mode == CORSMode::Anonymous ? "|a" : "|u";
  if (mode != CORSMode::None) key += "|" + document.origin();
  return key;
}

HTMLImageElement::RenderedSizeProvider& renderedSizeProvider() {
  static auto* provider = new HTMLImageElement::RenderedSizeProvider();
  return *provider;
}

bool isHTMLTag(const dom::Element& e, const char* local) { return e.isHTMLElement() && e.localName() == AtomicString(local); }

}  // namespace

RefPtr<loader::ImageResource> availableImage(const dom::Document& document, const std::string& key) {
  auto* existing = static_cast<AvailableImages*>(document.supplement(availableImagesKey()));
  return existing ? existing->find(key) : nullptr;
}

void HTMLImageElement::setRenderedSizeProvider(RenderedSizeProvider provider) { renderedSizeProvider() = std::move(provider); }

// ------------------------------------------------------------------------------------------------------------------

HTMLImageElement::HTMLImageElement(dom::Document& document, const QualifiedName& name) : HTMLElement(document, name) {}

HTMLImageElement::~HTMLImageElement() {
  for (Request* r : {&current_, &pending_})
    if (r->resource) r->resource->removeObserver(this);
}

// HTML §4.8.4.3 "Image(width, height)": a new img element in the associated document with the dimensions set.
RefPtr<HTMLImageElement> HTMLImageElement::createImage(dom::ExecutionContext& context, std::optional<uint32_t> width,
                                                       std::optional<uint32_t> height, ExceptionState& es) {
  dom::Document* document = context.responsibleDocument();
  if (!document) {
    es.throwDOMException(DOMExceptionCode::InvalidStateError, "The document is not available.");
    return nullptr;
  }
  RefPtr<dom::Element> element = document->createElement(QualifiedName::html(AtomicString("img")), false);
  auto* image = static_cast<HTMLImageElement*>(element.get());
  if (width) image->setAttribute(widthAttr(), AtomicString(String::number(*width)));
  if (height) image->setAttribute(heightAttr(), AtomicString(String::number(*height)));
  return RefPtr<HTMLImageElement>(image);
}

// --- reflection ---------------------------------------------------------------------------------------------------

String HTMLImageElement::src() const { return reflectedURL(*this, srcAttr()); }
void HTMLImageElement::setSrc(const String& value) { setAttribute(srcAttr(), AtomicString(value)); }
String HTMLImageElement::lowsrc() const { return reflectedURL(*this, QualifiedName::attribute(AtomicString("lowsrc"))); }
void HTMLImageElement::setLowsrc(const String& value) { setAttribute(QualifiedName::attribute(AtomicString("lowsrc")), AtomicString(value)); }
String HTMLImageElement::longDesc() const { return reflectedURL(*this, QualifiedName::attribute(AtomicString("longdesc"))); }
void HTMLImageElement::setLongDesc(const String& value) { setAttribute(QualifiedName::attribute(AtomicString("longdesc")), AtomicString(value)); }

// HTML §2.6 crossOrigin: a limited-to-known-values attribute with missing default null and invalid default anonymous.
String HTMLImageElement::crossOrigin() const {
  const AtomicString& v = getAttribute(crossoriginAttr());
  if (v.isNull()) return String();
  return v.equalsIgnoringASCIICase(u"use-credentials") ? String("use-credentials") : String("anonymous");
}
void HTMLImageElement::setCrossOrigin(const String& value) {
  if (value.isNull()) removeAttribute(crossoriginAttr());
  else setAttribute(crossoriginAttr(), AtomicString(value));
}
String HTMLImageElement::decoding() const { return enumeratedValue(getAttribute(decodingAttr()), {"sync", "async", "auto"}, "auto", "auto"); }
void HTMLImageElement::setDecoding(const String& value) { setAttribute(decodingAttr(), AtomicString(value)); }
String HTMLImageElement::loading() const { return enumeratedValue(getAttribute(loadingAttr()), {"eager", "lazy", "auto"}, "auto", "auto"); }
void HTMLImageElement::setLoading(const String& value) { setAttribute(loadingAttr(), AtomicString(value)); }
String HTMLImageElement::fetchPriority() const { return enumeratedValue(getAttribute(fetchpriorityAttr()), {"high", "low", "auto"}, "auto", "auto"); }
void HTMLImageElement::setFetchPriority(const String& value) { setAttribute(fetchpriorityAttr(), AtomicString(value)); }
String HTMLImageElement::referrerPolicy() const {
  return enumeratedValue(getAttribute(referrerpolicyAttr()),
                         {"no-referrer", "no-referrer-when-downgrade", "same-origin", "origin", "strict-origin", "origin-when-cross-origin",
                          "strict-origin-when-cross-origin", "unsafe-url"},
                         "", "");
}
void HTMLImageElement::setReferrerPolicy(const String& value) { setAttribute(referrerpolicyAttr(), AtomicString(value)); }

void HTMLImageElement::setWidth(uint32_t value) {
  setAttribute(widthAttr(), AtomicString(String::number(value > 2147483647u ? 0u : value)));
}
void HTMLImageElement::setHeight(uint32_t value) {
  setAttribute(heightAttr(), AtomicString(String::number(value > 2147483647u ? 0u : value)));
}

// HTML §4.8.4.3 width/height getters: the rendered size when the element is being rendered; otherwise the
// attribute's value when it is a valid non-negative integer, otherwise the natural size (Blink HTMLImageElement::width).
uint32_t HTMLImageElement::width() const {
  if (renderedSizeProvider()) {
    if (auto size = renderedSizeProvider()(*this)) return static_cast<uint32_t>(std::max(0, size->width));
  }
  if (auto v = parseHTMLNonNegativeInteger(getAttribute(widthAttr()).view())) return *v;
  return naturalWidth();
}
uint32_t HTMLImageElement::height() const {
  if (renderedSizeProvider()) {
    if (auto size = renderedSizeProvider()(*this)) return static_cast<uint32_t>(std::max(0, size->height));
  }
  if (auto v = parseHTMLNonNegativeInteger(getAttribute(heightAttr()).view())) return *v;
  return naturalHeight();
}

// HTML §4.8.4.3 naturalWidth: "the density-corrected natural width of the image, in CSS pixels, if the image has
// associated data and ... 0 otherwise"; Chrome truncates the fractional part (probed: 30px at 2.34x is 12).
uint32_t HTMLImageElement::naturalWidth() const {
  if (current_.state != RequestState::PartiallyAvailable && current_.state != RequestState::CompletelyAvailable) return 0;
  gfx::IntrinsicSize size = intrinsicSize();
  return size.width ? static_cast<uint32_t>(std::max(0.0f, std::floor(*size.width + 0.001f))) : 0;
}
uint32_t HTMLImageElement::naturalHeight() const {
  if (current_.state != RequestState::PartiallyAvailable && current_.state != RequestState::CompletelyAvailable) return 0;
  gfx::IntrinsicSize size = intrinsicSize();
  return size.height ? static_cast<uint32_t>(std::max(0.0f, std::floor(*size.height + 0.001f))) : 0;
}

// HTML §4.8.4.3 "complete".
bool HTMLImageElement::complete() const {
  const bool hasSrc = hasAttribute(srcAttr()), hasSrcset = hasAttribute(srcsetAttr());
  if (!hasSrc && !hasSrcset) return true;
  if (!hasSrcset && getAttribute(srcAttr()).isEmpty()) return true;
  if (!hasPending_ && (current_.state == RequestState::CompletelyAvailable || current_.state == RequestState::Broken)) return true;
  return false;
}

String HTMLImageElement::currentSrc() const { return current_.currentURL.isNull() ? String::emptyString() : current_.currentURL; }

RefPtr<loader::ImageResource> HTMLImageElement::imageResource() const {
  if (current_.state == RequestState::Unavailable || current_.state == RequestState::Broken) return nullptr;
  return current_.resource;
}
RefPtr<gfx::Image> HTMLImageElement::image() const {
  RefPtr<loader::ImageResource> r = imageResource();
  return r ? r->image() : nullptr;
}
// The intrinsic size in CSS pixels: the image's pixel size divided by the current request's pixel density. The resource
// may be shared (the list of available images) and was decoded with the density of the request that fetched it, so its
// own density is divided out first.
gfx::IntrinsicSize HTMLImageElement::intrinsicSize() const {
  RefPtr<loader::ImageResource> r = imageResource();
  if (!r) return gfx::IntrinsicSize();
  gfx::IntrinsicSize size = r->intrinsicSize();
  const float scale = r->density() / static_cast<float>(current_.density > 0 ? current_.density : 1.0);
  if (size.width) size.width = *size.width * scale;
  if (size.height) size.height = *size.height * scale;
  return size;
}
float HTMLImageElement::currentPixelDensity() const { return static_cast<float>(current_.density); }
bool HTMLImageElement::isBroken() const { return current_.state == RequestState::Broken; }

bool HTMLImageElement::isCORSSameOrigin() const {
  if (!current_.resource) return true;
  const url::URL& u = current_.parsedURL;
  if (u.isDataURL() || u.isBlobURL()) return true;
  if (u.isValid() && u.origin() == document().origin() && u.origin() != "null") return true;
  if (corsModeOf(getAttribute(crossoriginAttr())) != CORSMode::None) return current_.resource->resource() ? current_.resource->resource()->response().corsAllowed : true;
  return false;
}

bool HTMLImageElement::isInteractiveContent() const { return hasAttribute(usemapAttr()); }

bool HTMLImageElement::hasPendingActivity() const {
  if (lazyDeferred_ || pendingEventTasks_ > 0 || microtaskPending_) return true;
  for (const Request* r : {&current_, &pending_})
    if (r->resource && r->resource->isLoading()) return true;
  return false;
}

// --- presentational hints (HTML §15.4.3 "Images") ------------------------------------------------------------

bool HTMLImageElement::isPresentationAttribute(const QualifiedName& name) const {
  const AtomicString& n = name.localName();
  return n == "width" || n == "height" || n == "border" || n == "vspace" || n == "hspace" || n == "align" || n == "valign";
}

void HTMLImageElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLElement::collectPresentationalHints(out);
  const AtomicString none;
  const AtomicString* widthSource = &getAttribute(widthAttr());
  const AtomicString* heightSource = &getAttribute(heightAttr());
  // HTML §4.8.4.3 "dimension attribute source" and §15.4.3: when the selected image source comes from a <source> that
  // has a width or height attribute, that element supplies both dimensions (the img's own attributes are ignored);
  // a source value that is not a valid dimension falls back to the img's, as in Chrome.
  if (usesSrcsetOrPicture() && inPictureParent()) {
    if (const dom::Element* source = matchingPictureSource(mediaEnvironmentFor(document()), nullptr)) {
      const AtomicString& sw = source->getAttribute(widthAttr());
      const AtomicString& sh = source->getAttribute(heightAttr());
      if (!sw.isNull() || !sh.isNull()) {
        widthSource = !sw.isNull() && parseHTMLDimension(sw.view()) ? &sw : (sw.isNull() ? &none : widthSource);
        heightSource = !sh.isNull() && parseHTMLDimension(sh.view()) ? &sh : (sh.isNull() ? &none : heightSource);
      }
    }
  }
  const AtomicString& width = *widthSource;
  const AtomicString& height = *heightSource;
  if (!width.isNull()) out.addDimension("width", width);
  if (!height.isNull()) out.addDimension("height", height);
  // Chrome (HTMLImageElement::ApplyAspectRatioToStyle): both dimensions valid integers (non-percentage) map the
  // intrinsic aspect ratio `auto w / h`.
  if (!width.isNull() && !height.isNull()) {
    auto w = parseHTMLDimension(width.view());
    auto h = parseHTMLDimension(height.view());
    if (w && h && !w->isPercentage && !h->isPercentage && w->value > 0 && h->value > 0)
      out.add("aspect-ratio", "auto " + String::number(w->value) + " / " + String::number(h->value));
  }
  const AtomicString& hspace = getAttribute(QualifiedName::attribute(AtomicString("hspace")));
  if (!hspace.isNull()) {
    out.addDimension("margin-left", hspace);
    out.addDimension("margin-right", hspace);
  }
  const AtomicString& vspace = getAttribute(QualifiedName::attribute(AtomicString("vspace")));
  if (!vspace.isNull()) {
    out.addDimension("margin-top", vspace);
    out.addDimension("margin-bottom", vspace);
  }
  const AtomicString& border = getAttribute(QualifiedName::attribute(AtomicString("border")));
  if (!border.isNull()) {
    out.addDimension("border-width", border);
    out.add("border-style", "solid");
  }
  const AtomicString& align = getAttribute(QualifiedName::attribute(AtomicString("align")));
  if (!align.isNull()) {
    // HTML §15.3 "align" on images maps to float or vertical-align (Blink ApplyAlignmentAttributeToStyle).
    if (align.equalsIgnoringASCIICase(u"left")) out.add("float", "left");
    else if (align.equalsIgnoringASCIICase(u"right")) out.add("float", "right");
    else if (align.equalsIgnoringASCIICase(u"absmiddle") || align.equalsIgnoringASCIICase(u"abscenter")) out.add("vertical-align", "middle");
    else if (align.equalsIgnoringASCIICase(u"absbottom")) out.add("vertical-align", "bottom");
    else if (align.equalsIgnoringASCIICase(u"bottom") || align.equalsIgnoringASCIICase(u"baseline")) out.add("vertical-align", "baseline");
    else if (align.equalsIgnoringASCIICase(u"middle")) out.add("vertical-align", "-webkit-baseline-middle");
    else if (align.equalsIgnoringASCIICase(u"top")) out.add("vertical-align", "top");
    else if (align.equalsIgnoringASCIICase(u"texttop")) out.add("vertical-align", "text-top");
  }
}

// --- relevant mutations -----------------------------------------------------------------------------------------

bool HTMLImageElement::inPictureParent() const {
  dom::Element* parent = parentElement();
  return parent && isHTMLTag(*parent, "picture");
}

bool HTMLImageElement::usesSrcsetOrPicture() const { return hasAttribute(srcsetAttr()) || inPictureParent(); }

bool HTMLImageElement::usesLazyLoading() const {
  // HTML §2 "lazy loading attribute": loading=lazy, and scripting is enabled (the lazy-load steps need it).
  if (!getAttribute(loadingAttr()).equalsIgnoringASCIICase(u"lazy")) return false;
  return document().scriptingEnabled();
}

void HTMLImageElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  const AtomicString& n = mod.name.localName();
  if (!mod.name.namespaceURI().isNull()) return;
  // HTML §4.8.4.3 relevant mutations: src, srcset, sizes, crossorigin and referrerpolicy changes (src set to the
  // same value included: the algorithm runs for every set).
  if (n == "src" || n == "srcset" || n == "sizes" || n == "crossorigin" || n == "referrerpolicy") {
    // Attributes appended by the parser or by cloning are processed once, when the element is inserted (parser) or
    // when the clone is complete (cloning steps), like Blink's ParserDidSetAttributes.
    if (mod.reason != dom::AttributeModification::Reason::Directly) {
      needsInitialUpdate_ = true;
      return;
    }
    updateTheImageData();
  } else if (n == "loading") {
    // lazy -> eager: the deferred load starts now (HTML "lazy load resumption steps").
    if (lazyDeferred_ && !usesLazyLoading()) resumeLazyLoad();
  }
}

void HTMLImageElement::cloneNonAttributePropertiesFrom(const dom::Element&) {
  if (needsInitialUpdate_) {
    needsInitialUpdate_ = false;
    updateTheImageData();
  }
}

void HTMLImageElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  bool inPicture = inPictureParent();
  if (needsInitialUpdate_) {
    needsInitialUpdate_ = false;
    lastWasInPicture_ = inPicture;
    updateTheImageData();
    return;
  }
  if (inPicture != lastWasInPicture_) {
    lastWasInPicture_ = inPicture;
    if (hasAttribute(srcAttr()) || hasAttribute(srcsetAttr()) || inPicture) updateTheImageData();
    return;
  }
  // A not-yet-loaded image becomes loadable when it enters a document with a frame.
  if (isConnected() && current_.state == RequestState::Unavailable && !hasPending_ && lastSelectedSource_.isNull() &&
      (hasAttribute(srcAttr()) || hasAttribute(srcsetAttr())))
    updateTheImageData();
}

void HTMLImageElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  bool inPicture = inPictureParent();
  if (inPicture != lastWasInPicture_) {
    lastWasInPicture_ = inPicture;
    updateTheImageData();
  }
}

// HTML "relevant mutations": the element was adopted into a new document.
void HTMLImageElement::didMoveToNewDocument(dom::Document& oldDocument) {
  HTMLElement::didMoveToNewDocument(oldDocument);
  needsInitialUpdate_ = false;
  if (hasAttribute(srcAttr()) || hasAttribute(srcsetAttr()) || inPictureParent()) {
    abortRequest(current_);
    abortRequest(pending_);
    hasPending_ = false;
    current_ = Request();
    lazyDeferred_ = false;
    updateTheImageData();
  }
}

void HTMLImageElement::sourceSetChanged() {
  updateTheImageData();
  sourceDimensionsChanged();
}

// The selected <source> (or its width/height) may have changed: the presentational hints depend on it.
void HTMLImageElement::sourceDimensionsChanged() {
  if (isConnected()) setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
}

// --- source selection (HTML "update the source set" + "select an image source") ------------------------------------

// "Update the source set" steps 1-4: the first source child of the picture parent, before this element, that has a
// srcset, a supported type, a matching media and at least one candidate.
const dom::Element* HTMLImageElement::matchingPictureSource(const css::MediaEnvironment& env, std::vector<ImageCandidate>* candidatesOut) const {
  dom::Element* parent = parentElement();
  if (!parent || !isHTMLTag(*parent, "picture")) return nullptr;
  for (dom::Node* child = parent->firstChild(); child && child != this; child = child->nextSibling()) {
    if (!child->isElementNode()) continue;
    auto* source = static_cast<dom::Element*>(child);
    if (!isHTMLTag(*source, "source")) continue;
    const AtomicString& srcset = source->getAttribute(srcsetAttr());
    if (srcset.isNull()) continue;
    const AtomicString& type = source->getAttribute(typeAttr());
    if (!type.isEmpty() && !supportedImageType(type.string())) continue;
    const AtomicString& media = source->getAttribute(mediaAttr());
    if (!media.isEmpty()) {
      RefPtr<const css::MediaQuerySet> query = css::MediaQuerySet::parse(media.view());
      if (!query || !query->evaluate(env)) continue;
    }
    std::vector<ImageCandidate> candidates = parseSrcsetAttribute(srcset.view());
    if (candidates.empty()) continue;
    if (candidatesOut) *candidatesOut = std::move(candidates);
    return source;
  }
  return nullptr;
}

std::optional<SelectedImageSource> HTMLImageElement::selectSource(String* sizesValueUsed) const {
  css::MediaEnvironment env = mediaEnvironmentFor(document());
  const double dpr = env.devicePixelRatio > 0 ? env.devicePixelRatio : 1.0;
  if (!usesSrcsetOrPicture()) {
    const AtomicString& src = getAttribute(srcAttr());
    if (src.isNull() || src.isEmpty()) return std::nullopt;
    return SelectedImageSource{src.string(), 1.0};
  }
  std::vector<ImageCandidate> sourceCandidates;
  if (const dom::Element* source = matchingPictureSource(env, &sourceCandidates)) {
    double sourceSize = parseSizesAttribute(source->getAttribute(sizesAttr()).view(), env);
    if (sizesValueUsed) *sizesValueUsed = source->getAttribute(sizesAttr()).string();
    return selectImageSource(std::move(sourceCandidates), String(), sourceSize, dpr);
  }
  std::vector<ImageCandidate> candidates = parseSrcsetAttribute(getAttribute(srcsetAttr()).view());
  const AtomicString& src = getAttribute(srcAttr());
  double sourceSize = parseSizesAttribute(getAttribute(sizesAttr()).view(), env);
  if (sizesValueUsed) *sizesValueUsed = getAttribute(sizesAttr()).string();
  return selectImageSource(std::move(candidates), src.isNull() ? String() : src.string(), sourceSize, dpr);
}

// --- update the image data (HTML §4.8.4.3 "Updating the image data") ---------------------------------------------------

void HTMLImageElement::updateTheImageData() {
  dom::Document& doc = document();
  const uint64_t instance = ++updateInstance_;  // step 2: a later instance supersedes this one
  // Step 1: not fully active (a document without a frame, or a destroyed one): the algorithm waits until the element
  // is adopted into a fully active document (didMoveToNewDocument runs it again).
  if (!doc.hasHost() || doc.isContextDestroyed()) return;

  std::optional<SelectedImageSource> selected = selectSource(nullptr);
  lastSelectedSource_ = selected ? selected->url : String();
  selectedDensity_ = selected ? selected->density : 1.0;
  if (selected) {
    // Steps 6.1-6.3: an entry in the list of available images resolves synchronously. (Fresh data: URLs do not: Chrome
    // completes them in the microtask, probed in images.chrome.json.)
    url::URL url = parseAttributeURL(doc, selected->url);
    if (url.isValid()) {
      const CORSMode cors = corsModeOf(getAttribute(crossoriginAttr()));
      const std::string key = availableKey(doc, url, cors);
      RefPtr<loader::ImageResource> available = availableImage(doc, key);
      if (available) {
        useAvailableImage(available, url.toString(), url, selected->density);
        return;
      }
    }
  }
  // Step 7: queue a microtask to perform the rest of the algorithm.
  microtaskPending_ = true;
  RefPtr<HTMLImageElement> self(this);
  doc.eventLoop().queueMicrotask([self, instance]() { self->continueUpdate(instance); });
}

void HTMLImageElement::continueUpdate(uint64_t instance) {
  // Step 8: another instance started after this one: return.
  if (instance != updateInstance_) return;
  microtaskPending_ = false;
  dom::Document& doc = document();
  if (!doc.hasHost() || doc.isContextDestroyed()) return;
  // Step 11: no selected source.
  if (lastSelectedSource_.isNull()) {
    abortRequest(current_);
    abortRequest(pending_);
    hasPending_ = false;
    settleDecodePromises();
    const bool fireError = hasAttribute(srcAttr()) || usesSrcsetOrPicture();
    markBroken(current_, String::emptyString(), fireError);
    return;
  }
  // Step 12: parse the selected source relative to the node document.
  url::URL url = parseAttributeURL(doc, lastSelectedSource_);
  if (!url.isValid()) {
    abortRequest(current_);
    abortRequest(pending_);
    hasPending_ = false;
    settleDecodePromises();
    markBroken(current_, lastSelectedSource_, true);
    return;
  }
  const String urlString = url.toString();
  // Steps 14-15: the same URL as the pending request, or as the current request when nothing is pending.
  if (hasPending_ && pending_.currentURL == urlString) return;
  if (!hasPending_ && current_.state != RequestState::Broken && !current_.currentURL.isNull() && current_.currentURL == urlString &&
      current_.state != RequestState::Unavailable) {
    current_.density = selectedDensity_;
    return;
  }
  if (!hasPending_ && current_.state == RequestState::Unavailable && current_.resource && current_.currentURL == urlString) {
    current_.density = selectedDensity_;
    return;
  }
  startFetch(instance, url, urlString, selectedDensity_);
}

// Steps 16-19 (image request creation, current/pending assignment and the fetch).
void HTMLImageElement::startFetch(uint64_t, const url::URL& url, const String& urlString, double density) {
  Request request;
  request.currentURL = urlString;
  request.parsedURL = url;
  request.density = density;
  // A new request replaces the one decode() was waiting for.
  settleDecodePromises(true);
  Request* target;
  if (current_.state == RequestState::Unavailable || current_.state == RequestState::Broken) {
    abortRequest(current_);
    abortRequest(pending_);
    hasPending_ = false;
    current_ = std::move(request);
    target = &current_;
  } else {
    abortRequest(pending_);
    pending_ = std::move(request);
    hasPending_ = true;
    target = &pending_;
  }
  if (usesLazyLoading()) {
    // Lazy loading (HTML §2 "lazy loading attributes"): the fetch starts later, from the lazy-load resumption steps.
    lazyDeferred_ = true;
    RefPtr<HTMLImageElement> self(this);
    deferUntilWindowLoadFinished(*this, [self]() { self->resumeLazyLoad(); });
    return;
  }
  beginFetchNow(*target);
}

void HTMLImageElement::resumeLazyLoad() {
  if (!lazyDeferred_) return;
  lazyDeferred_ = false;
  Request& r = hasPending_ ? pending_ : current_;
  if (r.resource || !r.parsedURL.isValid()) return;
  beginFetchNow(r);
  notifyPendingActivity(*this);
}

// HTML "potentially CORS-enabled fetch" of an image request (initiator type "img").
void HTMLImageElement::beginFetchNow(Request& request) {
  dom::Document& doc = document();
  loader::ResourceRequest rr;
  rr.url = request.parsedURL;
  rr.type = loader::ResourceType::Image;
  rr.origin = doc.origin();
  rr.referrer = doc.url();
  rr.referrerPolicy = referrerPolicyOf(getAttribute(referrerpolicyAttr()));
  const CORSMode cors = corsModeOf(getAttribute(crossoriginAttr()));
  if (cors == CORSMode::None) {
    rr.mode = loader::RequestMode::NoCors;
  } else {
    rr.mode = loader::RequestMode::Cors;
    rr.credentials = cors == CORSMode::UseCredentials ? loader::CredentialsMode::Include : loader::CredentialsMode::SameOrigin;
  }
  const String priority = fetchPriority();
  rr.priority = priority == "high" ? loader::Priority::High : priority == "low" ? loader::Priority::Low : loader::Priority::Medium;
  request.delay = makeRef<LoadDelay>(doc);
  if (request.parsedURL.isDataURL()) {
    // Blink resolves a data: URL inside the update microtask (no transfer), so the load event is queued in element
    // order together with the other microtask results.
    std::optional<url::DataURLResult> data = url::processDataURL(request.parsedURL);
    request.resource = data ? loader::ImageResource::createFromData(ByteSpan(data->body.data(), data->body.size()), data->mimeType,
                                                                   request.parsedURL, static_cast<float>(request.density))
                            : loader::ImageResource::createFromData(ByteSpan(), "", request.parsedURL, static_cast<float>(request.density));
    if (request.resource->isLoaded()) imageNotifyFinished(*request.resource);
    else imageLoadFailed(*request.resource);
    return;
  }
  request.resource = loader::ImageResource::fetch(doc.fetcher(), rr, static_cast<float>(request.density));
  request.resource->addObserver(this);
  // The transfer is asynchronous, but be robust to a resource that is already settled.
  if (request.resource->isLoaded()) imageNotifyFinished(*request.resource);
  else if (request.resource->hasFailed()) imageLoadFailed(*request.resource);
}

HTMLImageElement::Request* HTMLImageElement::requestFor(loader::ImageResource& resource) {
  if (current_.resource.get() == &resource) return &current_;
  if (hasPending_ && pending_.resource.get() == &resource) return &pending_;
  return nullptr;
}

void HTMLImageElement::abortRequest(Request& request) {
  if (request.resource) {
    request.resource->removeObserver(this);
    if (request.resource->isLoading()) request.resource->cancel();
  }
  request = Request();
}

// Step 7.? "upgrade the pending request to the current request".
void HTMLImageElement::promotePendingToCurrent() {
  if (!hasPending_) return;
  abortRequest(current_);
  current_ = std::move(pending_);
  pending_ = Request();
  hasPending_ = false;
}

void HTMLImageElement::imageChanged(loader::ImageResource& resource) {
  Request* r = requestFor(resource);
  if (!r || r->state == RequestState::CompletelyAvailable) return;
  if (r->state == RequestState::Unavailable && resource.hasIntrinsicSize()) {
    r->state = RequestState::PartiallyAvailable;
    if (r == &pending_) promotePendingToCurrent();
    invalidateRendering(true);
  }
}

void HTMLImageElement::imageNotifyFinished(loader::ImageResource& resource) {
  Request* r = requestFor(resource);
  if (!r || r->state == RequestState::CompletelyAvailable) return;
  RefPtr<loader::ImageResource> keep(&resource);
  const CORSMode cors = corsModeOf(getAttribute(crossoriginAttr()));
  availableImagesOf(document()).add(availableKey(document(), r->parsedURL, cors), keep);
  r->state = RequestState::CompletelyAvailable;
  r->resource->removeObserver(this);
  RefPtr<LoadDelay> delay = std::move(r->delay);
  if (r == &pending_) promotePendingToCurrent();
  queueEvent(true, std::move(delay));
  invalidateRendering(true);
  settleDecodePromises();
}

void HTMLImageElement::imageLoadFailed(loader::ImageResource& resource) {
  Request* r = requestFor(resource);
  if (!r) return;
  r->resource->removeObserver(this);
  RefPtr<LoadDelay> delay = std::move(r->delay);
  if (r == &pending_) promotePendingToCurrent();
  current_.state = RequestState::Broken;
  current_.resource = nullptr;
  lazyDeferred_ = false;
  queueEvent(false, std::move(delay));
  invalidateRendering(true);
  settleDecodePromises();
}

// Spec "available images" hit (and Blink's immediate loads): the current request becomes completely available with
// the cached data and `load` is queued.
void HTMLImageElement::useAvailableImage(const RefPtr<loader::ImageResource>& image, const String& urlString, const url::URL& url,
                                         double density) {
  abortRequest(current_);
  abortRequest(pending_);
  hasPending_ = false;
  lazyDeferred_ = false;
  settleDecodePromises(true);
  current_.state = RequestState::CompletelyAvailable;
  current_.resource = image;
  current_.currentURL = urlString;
  current_.parsedURL = url;
  current_.density = density;
  queueEvent(true, makeRef<LoadDelay>(document()));
  invalidateRendering(true);
  settleDecodePromises();
}

// "Set the current request's state to broken" with the queued error event (steps 11-12 of the update algorithm).
void HTMLImageElement::markBroken(Request& request, const String& currentURL, bool fireError) {
  request.state = RequestState::Broken;
  request.resource = nullptr;
  Request* target = &request;
  (void)target;
  RefPtr<HTMLImageElement> self(this);
  RefPtr<LoadDelay> delay = fireError ? makeRef<LoadDelay>(document()) : nullptr;
  ++pendingEventTasks_;
  queueElementTask(*this, [self, currentURL, fireError, delay]() {
    self->current_.currentURL = currentURL;
    --self->pendingEventTasks_;
    if (fireError) fireSimpleEvent(*self, "error");
    notifyPendingActivity(*self);
  });
  invalidateRendering(true);
}

void HTMLImageElement::queueEvent(bool success, RefPtr<LoadDelay> delay) {
  RefPtr<HTMLImageElement> self(this);
  ++pendingEventTasks_;
  if (!delay) delay = makeRef<LoadDelay>(document());
  queueElementTask(*this, [self, success, delay]() {
    --self->pendingEventTasks_;
    fireSimpleEvent(*self, success ? "load" : "error");
    notifyPendingActivity(*self);
  });
}

void HTMLImageElement::invalidateRendering(bool sizeChanged) {
  (void)sizeChanged;
  setNeedsStyleRecalc(dom::StyleChangeType::LocalChange);
  document().setNeedsLayout();
  if (dom::DocumentHost* host = document().host()) host->scheduleRenderingUpdate();
}

// --- decode() (HTML §4.8.4.3 "decode()") ------------------------------------------------------------------------

RefPtr<Promise> HTMLImageElement::decode() {
  RefPtr<Promise> promise = Promise::create();
  RefPtr<HTMLImageElement> self(this);
  document().eventLoop().queueMicrotask([self, promise]() {
    if (!self->document().hasHost() || self->document().isContextDestroyed()) {
      promise->rejectWithDOMException(DOMExceptionCode::EncodingError, "The source image cannot be decoded.");
      return;
    }
    self->decodePromises_.push_back(promise);
    self->settleDecodePromises();
  });
  return promise;
}

// Settles the promises of decode() that can be settled now; with `rejectAll`, those still waiting are rejected
// (the request they waited for was replaced).
void HTMLImageElement::settleDecodePromises(bool rejectAll) {
  if (decodePromises_.empty()) return;
  std::vector<RefPtr<Promise>> waiting;
  waiting.swap(decodePromises_);
  for (RefPtr<Promise>& p : waiting) {
    bool done = false, ok = false;
    if (rejectAll) {
      done = true;
    } else if (!hasPending_ && current_.state == RequestState::CompletelyAvailable) {
      done = ok = true;
    } else if (!hasPending_ && current_.state == RequestState::Broken) {
      done = true;
    } else if (!hasPending_ && current_.state == RequestState::Unavailable && lastSelectedSource_.isNull() && !microtaskPending_) {
      done = true;  // nothing to decode
    }
    if (!done) {
      decodePromises_.push_back(p);
    } else if (ok) {
      p->resolve(std::monostate());
    } else {
      p->rejectWithDOMException(DOMExceptionCode::EncodingError, "The source image cannot be decoded.");
    }
  }
}

}  // namespace web::html
