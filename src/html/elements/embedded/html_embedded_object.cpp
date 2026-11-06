#include "html/elements/embedded/html_embedded_object.h"

#include "dom/document.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/embedded/image_source_set.h"

namespace web::html {

using namespace embedded;
using dom::QualifiedName;

namespace {
QualifiedName attrName(const char* name) { return QualifiedName::attribute(AtomicString(name)); }

// HTML §4.8.6/§4.8.7: types the user agent handles without a plugin: images, HTML/XML documents and text.
bool isNestedDocumentType(const std::string& essence) {
  return essence == "text/html" || essence == "application/xhtml+xml" || essence == "text/xml" || essence == "application/xml" ||
         essence == "image/svg+xml" || essence == "text/plain" || (essence.size() > 4 && essence.compare(essence.size() - 4, 4, "+xml") == 0);
}
}  // namespace

HTMLEmbeddedObjectBase::HTMLEmbeddedObjectBase(dom::Document& document, const QualifiedName& name, bool isObject)
    : HTMLFrameOwnerElement(document, name), isObject_(isObject) {}

HTMLEmbeddedObjectBase::~HTMLEmbeddedObjectBase() {
  if (resource_) resource_->removeClient(this);
}

gfx::IntrinsicSize HTMLEmbeddedObjectBase::intrinsicSize() const {
  return content_ == EmbeddedContent::Image && image_ ? image_->intrinsicSize() : gfx::IntrinsicSize();
}

dom::Document* HTMLEmbeddedObjectBase::getSVGDocument() const {
  dom::Document* doc = contentDocument();
  return doc && doc->isSVGDocument() ? doc : nullptr;
}

void HTMLEmbeddedObjectBase::invalidateRendering() {
  // HTML section 4.8.7 "represents": an object shows its fallback content instead of the resource (and back) as boxes,
  // so the layout tree of the element is rebuilt when that flips; any other change keeps its boxes.
  const bool fallbackFlipped = useFallback_ != renderedFallback_;
  renderedFallback_ = useFallback_;
  setNeedsStyleRecalc(fallbackFlipped ? dom::StyleChangeType::Reattach : dom::StyleChangeType::LocalChange);
  document().setNeedsLayout();
  if (dom::DocumentHost* host = document().host()) host->scheduleRenderingUpdate();
}

// A plugin-less insertion: the content navigable is created only if the resource turns out to be a document
// (HTMLFrameOwnerElement's insertion would create a child frame for every embed/object).
void HTMLEmbeddedObjectBase::didFinishInsertingIntoDocument() {
  reload();
}

void HTMLEmbeddedObjectBase::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLFrameOwnerElement::removedFrom(insertionPoint);
  if (!isConnected()) stopLoading();
}

void HTMLEmbeddedObjectBase::stopLoading() {
  ++generation_;
  if (resource_) {
    resource_->removeClient(this);
    if (resource_->clientCount() == 0 && !resource_->isLoaded()) resource_->cancel();
    resource_ = nullptr;
  }
  delay_ = nullptr;
}

void HTMLEmbeddedObjectBase::attributeChangedForResource(const dom::AttributeModification& mod) {
  if (!mod.name.namespaceURI().isNull() || !isConnected()) return;
  const AtomicString& n = mod.name.localName();
  if (mod.reason == dom::AttributeModification::Reason::ByParser) return;
  // HTML §4.8.7: the data (embed: src) or type attribute being set, changed or removed reloads the resource.
  if (n == resourceAttribute().localName() || n == "type") reload();
}

// HTML §4.8.7 "When the element is inserted / its attributes change, the user agent must queue an element task ...
// to run the object's resource selection": fetch, classify by the response, then image / nested document / fallback.
void HTMLEmbeddedObjectBase::reload() {
  stopLoading();
  const uint64_t generation = generation_;
  const bool wasFrame = content_ == EmbeddedContent::Frame;
  content_ = EmbeddedContent::None;
  image_ = nullptr;
  useFallback_ = false;
  decidedFrame_ = false;
  if (wasFrame) {
    if (FrameOwnerHost* host = frameOwnerHost(document())) host->frameOwnerRemoved(*this);
  }
  invalidateRendering();
  FrameOwnerHost* host = frameOwnerHost(document());
  if (!isConnected() || !host || document().isContextDestroyed()) {
    useFallback_ = isObject_;
    return;
  }
  const AtomicString& value = getAttribute(resourceAttribute());
  const String type = getAttribute(typeAttr()).isNull() ? String() : getAttribute(typeAttr()).string();
  if (value.isNull() || value.isEmpty()) {
    // No resource: the fallback content, with no error event.
    useFallback_ = isObject_;
    return;
  }
  url_ = parseAttributeURL(document(), value.string());
  if (!url_.isValid()) {
    fail(true);
    return;
  }
  // An explicit type the engine cannot handle without a plugin goes straight to the fallback.
  if (!type.isEmpty()) {
    std::string essence = type.stripWhitespace().toLowerASCII().toUtf8();
    size_t semicolon = essence.find(';');
    if (semicolon != std::string::npos) essence = essence.substr(0, semicolon);
    while (!essence.empty() && essence.back() == ' ') essence.pop_back();
    if (!supportedImageType(String::fromUtf8(essence)) && !isNestedDocumentType(essence)) {
      useFallback_ = isObject_;
      invalidateRendering();
      return;
    }
  }
  loader::ResourceRequest request;
  request.url = url_;
  request.type = loader::ResourceType::Other;
  request.origin = document().origin();
  request.referrer = document().url();
  delay_ = makeRef<LoadDelay>(document());
  resource_ = document().fetcher().fetch(request, this);
  (void)generation;
}

void HTMLEmbeddedObjectBase::responseReceived(loader::Resource&, const loader::ResourceResponse& response) {
  if (response.status >= 400) return;  // loadFinished reports the failure
  const std::string& mime = response.mimeType;
  if (loader::isImageMimeType(mime) && mime != "image/svg+xml") return;  // decoded in loadFinished
  if (!isNestedDocumentType(mime)) return;                               // unsupported in loadFinished
  // A nested document: the child frame fetches it again (served from the memory cache).
  FrameOwnerHost* host = frameOwnerHost(document());
  if (!host) return;
  decidedFrame_ = true;
  RefPtr<HTMLEmbeddedObjectBase> keepAlive(this);
  // The same nesting guards as iframe: depth limit and ancestor URL. A refused nested document takes the failure path.
  if (!frameNavigationAllowed(url_)) {
    fail(true);
    return;
  }
  stopLoading();
  content_ = EmbeddedContent::Frame;
  useFallback_ = false;
  FrameNavigation navigation;
  navigation.url = url_;
  navigateContentFrame(navigation);
  invalidateRendering();
}

void HTMLEmbeddedObjectBase::loadFinished(loader::Resource& resource) {
  if (decidedFrame_) return;
  RefPtr<HTMLEmbeddedObjectBase> keepAlive(this);
  const loader::ResourceResponse& response = resource.response();
  if (response.status >= 400) {
    fail(true);
    return;
  }
  if (loader::isImageMimeType(response.mimeType) && response.mimeType != "image/svg+xml") {
    RefPtr<loader::ImageResource> decoded = loader::ImageResource::createFromData(resource.dataSpan(), response.mimeType, url_);
    if (!decoded->isLoaded()) {
      fail(true);
      return;
    }
    image_ = decoded;
    succeed(EmbeddedContent::Image);
    return;
  }
  fail(isObject_ || true);
}

void HTMLEmbeddedObjectBase::loadFailed(loader::Resource&, loader::LoadError) {
  if (decidedFrame_) return;
  fail(true);
}

// HTML §4.8.7: the resource could not be used: fallback content, and an `error` event.
void HTMLEmbeddedObjectBase::fail(bool fireError) {
  RefPtr<HTMLEmbeddedObjectBase> keepAlive(this);
  RefPtr<LoadDelay> delay = std::move(delay_);
  if (resource_) {
    resource_->removeClient(this);
    resource_ = nullptr;
  }
  content_ = EmbeddedContent::None;
  useFallback_ = isObject_;
  invalidateRendering();
  if (fireError)
    queueElementTask(*this, [keepAlive, delay]() { fireSimpleEvent(*keepAlive, "error"); });
}

void HTMLEmbeddedObjectBase::succeed(EmbeddedContent content) {
  RefPtr<HTMLEmbeddedObjectBase> keepAlive(this);
  RefPtr<LoadDelay> delay = std::move(delay_);
  if (resource_) {
    resource_->removeClient(this);
    resource_ = nullptr;
  }
  content_ = content;
  useFallback_ = false;
  invalidateRendering();
  queueElementTask(*this, [keepAlive, delay]() { fireSimpleEvent(*keepAlive, "load"); });
}

void HTMLEmbeddedObjectBase::contentFrameLoaded() { fireSimpleEvent(*this, "load"); }

bool HTMLEmbeddedObjectBase::isDimensionAttribute(const QualifiedName& name) {
  const AtomicString& n = name.localName();
  return n == "width" || n == "height" || n == "hspace" || n == "vspace" || n == "align";
}

// HTML §15.4 "Embedded content": width/height are dimension hints; hspace/vspace set margins; align floats.
void HTMLEmbeddedObjectBase::collectDimensionHints(dom::PresentationalHintCollector& out) const {
  const AtomicString& width = getAttribute(widthAttr());
  const AtomicString& height = getAttribute(heightAttr());
  if (!width.isNull()) out.addDimension("width", width);
  if (!height.isNull()) out.addDimension("height", height);
  const AtomicString& hspace = getAttribute(attrName("hspace"));
  if (!hspace.isNull()) {
    out.addDimension("margin-left", hspace);
    out.addDimension("margin-right", hspace);
  }
  const AtomicString& vspace = getAttribute(attrName("vspace"));
  if (!vspace.isNull()) {
    out.addDimension("margin-top", vspace);
    out.addDimension("margin-bottom", vspace);
  }
  const AtomicString& align = getAttribute(attrName("align"));
  if (!align.isNull()) {
    if (align.equalsIgnoringASCIICase(u"left")) out.add("float", "left");
    else if (align.equalsIgnoringASCIICase(u"right")) out.add("float", "right");
    else if (align.equalsIgnoringASCIICase(u"top")) out.add("vertical-align", "top");
    else if (align.equalsIgnoringASCIICase(u"middle") || align.equalsIgnoringASCIICase(u"absmiddle")) out.add("vertical-align", "middle");
    else if (align.equalsIgnoringASCIICase(u"bottom") || align.equalsIgnoringASCIICase(u"absbottom")) out.add("vertical-align", "bottom");
  }
}

// --- embed -------------------------------------------------------------------------------------------------------------

const QualifiedName& HTMLEmbedElement::resourceAttribute() const { return srcAttr(); }
String HTMLEmbedElement::src() const { return reflectedURL(*this, srcAttr()); }
void HTMLEmbedElement::setSrc(const String& value) { setAttribute(srcAttr(), AtomicString(value)); }

void HTMLEmbedElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFrameOwnerElement::attributeChanged(mod);
  attributeChangedForResource(mod);
}
bool HTMLEmbedElement::isPresentationAttribute(const QualifiedName& name) const { return isDimensionAttribute(name); }
void HTMLEmbedElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLFrameOwnerElement::collectPresentationalHints(out);
  collectDimensionHints(out);
}

// --- object ------------------------------------------------------------------------------------------------------------

const QualifiedName& HTMLObjectElement::resourceAttribute() const { return dataAttr(); }
String HTMLObjectElement::data() const { return reflectedURL(*this, dataAttr()); }
void HTMLObjectElement::setData(const String& value) { setAttribute(dataAttr(), AtomicString(value)); }
String HTMLObjectElement::codeBase() const { return reflectedURL(*this, attrName("codebase")); }
void HTMLObjectElement::setCodeBase(const String& value) { setAttribute(attrName("codebase"), AtomicString(value)); }

void HTMLObjectElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLFrameOwnerElement::attributeChanged(mod);
  attributeChangedForResource(mod);
}
bool HTMLObjectElement::isPresentationAttribute(const QualifiedName& name) const {
  return isDimensionAttribute(name) || name.localName() == "border";
}
void HTMLObjectElement::collectPresentationalHints(dom::PresentationalHintCollector& out) const {
  HTMLFrameOwnerElement::collectPresentationalHints(out);
  collectDimensionHints(out);
  const AtomicString& border = getAttribute(attrName("border"));
  if (!border.isNull()) {
    out.addDimension("border-width", border);
    out.add("border-style", "solid");
  }
}

}  // namespace web::html
