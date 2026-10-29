// HTML §4.2.4 the link element, §4.6.7 link types: "stylesheet" (fetch and process the linked resource, the alternate
// style sheet and blocking rules), "preload" / "modulepreload" / "prefetch" (fetch only, with load and error events).
// "icon" and "manifest" are ignored (a headless renderer has no tab to show them), as are dns-prefetch and preconnect.
#include "html/elements/metadata/html_link_element.h"

#include <set>

#include "base/string_utils.h"
#include "css/conditional/media_query.h"
#include "dom/collections.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/embedded/image_source_set.h"
#include "html/elements/sections/core_support.h"

namespace web::html {

using core::fireEvent;
using core::queueTask;

namespace {

bool supportedRelToken(const String& token) {
  // Chrome 156 (tests/probes/html-elements-core): link.relList.supports() is true for exactly these.
  static const char* const kTokens[] = {"alternate", "canonical", "dns-prefetch", "icon", "manifest", "modulepreload",
                                        "preconnect", "prefetch", "preload", "stylesheet"};
  for (const char* t : kTokens)
    if (token.equalsIgnoringASCIICase(String(t).view())) return true;
  return false;
}

bool isHead(const dom::Element& e) { return e.isHTMLElement() && e.localName() == "head"; }

}  // namespace

HTMLLinkElement::HTMLLinkElement(dom::Document& document, const dom::QualifiedName& name, bool createdByParser)
    : HTMLElement(document, name), parserInserted_(createdByParser) {}
HTMLLinkElement::~HTMLLinkElement() {
  if (loader_) loader_->cancel();
  if (preloader_) preloader_->cancel();
}

String HTMLLinkElement::href() const { return core::reflectedURL(*this, CORE_ATTR("href")); }
void HTMLLinkElement::setHref(const String& value) { setAttribute(CORE_ATTR("href"), AtomicString(value)); }

String HTMLLinkElement::crossOrigin() const {
  const AtomicString& v = getAttribute(CORE_ATTR("crossorigin"));
  if (v.isNull()) return String();
  return v.equalsIgnoringASCIICase(u"use-credentials") ? String("use-credentials") : String("anonymous");
}
void HTMLLinkElement::setCrossOrigin(const String& value) {
  if (value.isNull()) removeAttribute(CORE_ATTR("crossorigin"));
  else setAttribute(CORE_ATTR("crossorigin"), AtomicString(value));
}

String HTMLLinkElement::as() const {
  // Chrome limits the known destinations to these (probe), not the whole request destination list.
  return core::enumerated(*this, CORE_ATTR("as"), {"fetch", "font", "image", "script", "style", "track"}, nullptr, nullptr);
}
void HTMLLinkElement::setAs(const String& value) { setAttribute(CORE_ATTR("as"), AtomicString(value)); }

dom::DOMTokenList* HTMLLinkElement::relList() {
  if (!relList_) relList_ = makeRef<dom::DOMTokenList>(*this, CORE_ATTR("rel"), supportedRelToken);
  return relList_.get();
}
dom::DOMTokenList* HTMLLinkElement::sizes() {
  if (!sizes_) sizes_ = makeRef<dom::DOMTokenList>(*this, CORE_ATTR("sizes"));
  return sizes_.get();
}
dom::DOMTokenList* HTMLLinkElement::blocking() {
  if (!blocking_)
    blocking_ = makeRef<dom::DOMTokenList>(*this, CORE_ATTR("blocking"), [](const String& t) { return t.equalsIgnoringASCIICase(u"render"); });
  return blocking_.get();
}

String HTMLLinkElement::referrerPolicy() const {
  return core::enumerated(*this, CORE_ATTR("referrerpolicy"),
                          {"no-referrer", "no-referrer-when-downgrade", "same-origin", "origin", "strict-origin",
                           "origin-when-cross-origin", "strict-origin-when-cross-origin", "unsafe-url"},
                          nullptr, nullptr);
}
void HTMLLinkElement::setReferrerPolicy(const String& value) { setAttribute(CORE_ATTR("referrerpolicy"), AtomicString(value)); }
String HTMLLinkElement::fetchPriority() const { return core::enumerated(*this, CORE_ATTR("fetchpriority"), {"high", "low", "auto"}, "auto", "auto"); }
void HTMLLinkElement::setFetchPriority(const String& value) { setAttribute(CORE_ATTR("fetchpriority"), AtomicString(value)); }

// --- link types ---------------------------------------------------------------------------------------------------------

std::vector<String> HTMLLinkElement::relKeywords() const {
  std::vector<String> out;
  std::set<String> seen;
  for (const String& t : getAttribute(CORE_ATTR("rel")).string().splitOnWhitespace()) {
    String lower = t.toLowerASCII();
    if (seen.insert(lower).second) out.push_back(lower);
  }
  return out;
}
bool HTMLLinkElement::isStyleSheetLink() const {
  for (const String& k : relKeywords())
    if (k == "stylesheet") return true;
  return false;
}
bool HTMLLinkElement::isAlternate() const {
  bool alternate = false, stylesheet = false;
  for (const String& k : relKeywords()) {
    alternate |= k == "alternate";
    stylesheet |= k == "stylesheet";
  }
  return alternate && stylesheet;
}

bool HTMLLinkElement::mediaMatches() const {
  const AtomicString& media = getAttribute(CORE_ATTR("media"));
  if (media.isNull() || media.isEmpty()) return true;
  return css::MediaQuerySet::parse(media.view())->evaluate(mediaEnvironmentFor(document()));
}

// --- processing ---------------------------------------------------------------------------------------------------------

void HTMLLinkElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  if (isConnected()) process();
}

void HTMLLinkElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  // HTML §4.2.4: the link is no longer connected: its style sheet is removed from the document's list.
  stopLoading();
  currentKey_ = String();
  clearSheet();
}

void HTMLLinkElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  if (n == "disabled") {
    // A sheet stays disabled while the attribute is present; clearing it from script enables an alternate sheet.
    enabledViaScript_ = mod.newValue.isNull();
    if (sheet_) {
      sheet_->setDisabled(!mod.newValue.isNull());
      document().setStyleSheetsDirty(true);
    } else if (isConnected()) {
      process();
    }
  } else if (n == "media" || n == "title") {
    applySheetProperties();
    if (sheet_) document().setStyleSheetsDirty(true);
  } else if (isConnected() && (n == "href" || n == "rel" || n == "type" || n == "crossorigin" || n == "integrity" || n == "referrerpolicy" ||
                               n == "as" || n == "imagesrcset" || n == "imagesizes" || n == "blocking" || n == "charset")) {
    process();
  }
}

void HTMLLinkElement::process() {
  // A document without a browsing context (DOMParser, createHTMLDocument) never fetches (HTML §4.6.7 "link processing").
  if (!isConnected() || !document().host()) return;
  bool stylesheet = isStyleSheetLink(), module = false, preload = false;
  for (const String& k : relKeywords()) {
    module |= k == "modulepreload";
    preload |= k == "preload" || k == "prefetch";
  }
  if (stylesheet) {
    processStyleSheet();
    return;
  }
  // Not a style sheet (any more): drop what an earlier rel produced.
  stopLoading();
  clearSheet();
  if (module || preload) processPreload(module);
  else currentKey_ = String();
}

void HTMLLinkElement::applySheetProperties() {
  if (!sheet_) return;
  const AtomicString& media = getAttribute(CORE_ATTR("media"));
  sheet_->setMediaQueries(css::MediaQuerySet::parse(media.isNull() ? StringView() : media.view()));
  const AtomicString& title = getAttribute(CORE_ATTR("title"));
  sheet_->setTitle(title.isNull() ? String() : title.string());
}

void HTMLLinkElement::clearSheet() {
  if (!sheet_) return;
  sheet_->setOwnerNode(nullptr);
  sheet_ = nullptr;
  document().setStyleSheetsDirty(true);
}

void HTMLLinkElement::releaseBlocking() {
  if (scriptBlocking_) document().removeScriptBlockingStyleSheet();
  if (renderBlocking_) document().removeRenderBlockingResource();
  scriptBlocking_ = renderBlocking_ = false;
  delay_ = nullptr;
  loading_ = false;
}

void HTMLLinkElement::stopLoading() {
  if (loader_) loader_->cancel();
  if (preloader_) preloader_->cancel();
  releaseBlocking();
}

// HTML §4.6.7.? "fetch and process the linked resource" for the stylesheet link type, with Blink's refinements.
void HTMLLinkElement::processStyleSheet() {
  dom::Document& doc = document();
  const AtomicString& hrefAttr = getAttribute(CORE_ATTR("href"));
  const AtomicString& typeAttr = getAttribute(CORE_ATTR("type"));
  url::URL url;
  if (!hrefAttr.isNull() && !hrefAttr.isEmpty()) url = embedded::parseAttributeURL(doc, hrefAttr.string());
  // Not fetched: no usable href, a type other than text/css, or the disabled attribute (fetched when it is cleared).
  bool typeOK = typeAttr.isNull() || typeAttr.isEmpty() || typeAttr.string().stripWhitespace().equalsIgnoringASCIICase(u"text/css");
  if (!url.isValid() || !typeOK || hasAttribute(CORE_ATTR("disabled"))) {
    stopLoading();
    currentKey_ = String();
    clearSheet();
    return;
  }
  embedded::CORSMode cors = embedded::corsModeOf(getAttribute(CORE_ATTR("crossorigin")));
  loader::ReferrerPolicy policy = embedded::referrerPolicyOf(getAttribute(CORE_ATTR("referrerpolicy")));
  String integrity = getAttribute(CORE_ATTR("integrity")).string();
  String key = url.toString() + "|" + String::number(static_cast<int>(cors)) + "|" + String::number(static_cast<int>(policy)) + "|" + integrity;
  if (key == currentKey_ && (sheet_ || loading_)) {
    applySheetProperties();
    return;
  }
  stopLoading();
  clearSheet();
  currentKey_ = key;

  bool alternate = isAlternate();
  const AtomicString& blockingAttr = getAttribute(CORE_ATTR("blocking"));
  bool blocksRender = false;
  for (const String& t : blockingAttr.string().splitOnWhitespace()) blocksRender |= t.equalsIgnoringASCIICase(u"render");
  bool applies = !alternate && mediaMatches();
  if (parserInserted_ && applies) {
    // Script-blocking (HTML §4.2.7): the parser waits for it before running a script.
    doc.addScriptBlockingStyleSheet();
    scriptBlocking_ = true;
  }
  // Render-blocking (HTML §4.2.7): blocking=render, or a parser-inserted sheet in the head.
  if (applies && (blocksRender || (parserInserted_ && parentElement() && isHead(*parentElement())))) {
    doc.addRenderBlockingResource();
    renderBlocking_ = true;
  }
  delay_ = makeRef<LoadDelay>(doc);
  loading_ = true;

  if (!loader_) loader_ = makeRef<SheetLoader>(doc);
  loader::ResourceRequest request;
  request.url = url;
  request.type = loader::ResourceType::Stylesheet;
  request.mode = cors == embedded::CORSMode::None ? loader::RequestMode::NoCors : loader::RequestMode::Cors;
  request.credentials = cors == embedded::CORSMode::UseCredentials ? loader::CredentialsMode::Include
                        : cors == embedded::CORSMode::Anonymous     ? loader::CredentialsMode::SameOrigin
                                                                    : loader::CredentialsMode::Include;
  request.referrerPolicy = policy;
  request.referrer = doc.url();
  request.origin = doc.origin();
  request.integrity = integrity.toUtf8();
  request.priority = applies ? loader::Priority::VeryHigh : loader::Priority::Low;
  loader_->fetchMain(std::move(request), [this](loader::Resource& r) { didFetchSheet(r); });
}

void HTMLLinkElement::didFetchSheet(loader::Resource& resource) {
  dom::Document& doc = document();
  const loader::ResourceResponse& response = resource.response();
  bool ok = resource.status() == loader::Resource::Status::Finished && (response.status == 0 || (response.status >= 200 && response.status < 300));
  // HTML §4.6.7.? "process the linked resource": the type must be text/css, except for a same-origin sheet in quirks mode.
  if (ok && response.mimeType != "text/css") {
    bool sameOrigin = response.url.isValid() && doc.origin() != "null" && response.url.origin() == doc.origin();  // opaque origins are never same-origin
    ok = doc.inQuirksMode() && sameOrigin;
  }
  if (!ok) {
    sheetFinished(false);
    return;
  }
  css::ParserContext ctx;
  ctx.mode = doc.inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards;
  ctx.baseURL = response.url;
  originClean_ = response.corsAllowed && (resource.request().mode == loader::RequestMode::Cors || (doc.origin() != "null" && response.url.origin() == doc.origin()));
  sheet_ = css::CSSStyleSheet::createLinked(*this, response.url.isValid() ? response.url : resource.request().url,
                                            decodeStyleSheetText(resource, doc), ctx, originClean_);
  applySheetProperties();
  sheet_->setDisabled(hasAttribute(CORE_ATTR("disabled")));
  doc.setStyleSheetsDirty(true);
  // The sheet's critical subresources are its @imports: the element stays "loading" until they are done.
  SheetFetchOptions options;
  options.mode = resource.request().mode;
  options.credentials = resource.request().credentials;
  options.referrerPolicy = resource.request().referrerPolicy;
  RefPtr<css::CSSStyleSheet> mine = sheet_;
  loader_->loadImports(*sheet_, originClean_, options, [this, mine]() {
    if (sheet_ != mine) return;
    sheetFinished(true);
  });
}

void HTMLLinkElement::sheetFinished(bool ok) {
  dom::Document& doc = document();
  releaseBlocking();
  if (ok) doc.setStyleSheetsDirty(true);
  // HTML §4.6.7: queue an element task to fire load (or error) at the link element.
  queueTask(*this, [this, ok]() { fireEvent(*this, ok ? "load" : "error"); });
}

void HTMLLinkElement::processPreload(bool module) {
  dom::Document& doc = document();
  const AtomicString& hrefAttr = getAttribute(CORE_ATTR("href"));
  url::URL url;
  if (!hrefAttr.isNull() && !hrefAttr.isEmpty()) url = embedded::parseAttributeURL(doc, hrefAttr.string());
  if (!url.isValid() || !mediaMatches()) return;
  String as = module ? String("script") : this->as();
  bool prefetch = false;
  for (const String& k : relKeywords()) prefetch |= k == "prefetch";
  // HTML §4.6.7.? preload: "as" selects the request destination; an unknown or missing one is an error.
  loader::ResourceType type = as == "style"     ? loader::ResourceType::Stylesheet
                              : as == "script"  ? loader::ResourceType::Script
                              : as == "image"   ? loader::ResourceType::Image
                              : as == "font"    ? loader::ResourceType::Font
                              : as == "fetch"   ? loader::ResourceType::Fetch
                              : as == "audio" || as == "video" ? loader::ResourceType::Media
                              : as == "track"   ? loader::ResourceType::Track
                                                : loader::ResourceType::Other;
  if (!prefetch && !module && (as.isEmpty() || type == loader::ResourceType::Other) && as != "document" && as != "embed" && as != "object") {
    queueTask(*this, [this]() { fireEvent(*this, "error"); });
    return;
  }
  embedded::CORSMode cors = embedded::corsModeOf(getAttribute(CORE_ATTR("crossorigin")));
  String key = "preload|" + url.toString() + "|" + as + "|" + String::number(static_cast<int>(cors));
  if (key == currentKey_) return;
  currentKey_ = key;
  delay_ = makeRef<LoadDelay>(doc);
  loading_ = true;
  auto finish = [this](bool ok) {
    loading_ = false;
    delay_ = nullptr;
    queueTask(*this, [this, ok]() { fireEvent(*this, ok ? "load" : "error"); });
  };
  if (module && doc.scriptHost()) {
    dom::ModuleSource source;
    source.url = url;
    source.baseURL = doc.baseURL();
    dom::ModuleFetchOptions options;
    options.credentials = cors == embedded::CORSMode::UseCredentials ? loader::CredentialsMode::Include : loader::CredentialsMode::SameOrigin;
    options.integrity = getAttribute(CORE_ATTR("integrity")).string();
    options.referrerPolicy = embedded::referrerPolicyOf(getAttribute(CORE_ATTR("referrerpolicy")));
    RefPtr<HTMLLinkElement> self(this);
    doc.scriptHost()->fetchModuleGraph(doc, source, options, [self, finish](RefPtr<dom::ModuleScript> script) {
      finish(script != nullptr);
    });
    return;
  }
  if (!preloader_) preloader_ = makeRef<SheetLoader>(doc);
  loader::ResourceRequest request;
  request.url = url;
  request.type = type;
  request.mode = cors == embedded::CORSMode::None ? loader::RequestMode::NoCors : loader::RequestMode::Cors;
  request.credentials = cors == embedded::CORSMode::UseCredentials ? loader::CredentialsMode::Include : loader::CredentialsMode::SameOrigin;
  request.referrerPolicy = embedded::referrerPolicyOf(getAttribute(CORE_ATTR("referrerpolicy")));
  request.referrer = doc.url();
  request.origin = doc.origin();
  request.integrity = getAttribute(CORE_ATTR("integrity")).string().toUtf8();
  request.priority = prefetch ? loader::Priority::VeryLow : fetchPriority() == "low" ? loader::Priority::Low : loader::Priority::High;
  preloader_->fetchMain(std::move(request), [finish](loader::Resource& r) {
    finish(r.status() == loader::Resource::Status::Finished && (r.response().status == 0 || (r.response().status >= 200 && r.response().status < 300)));
  });
}

}  // namespace web::html
