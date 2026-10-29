// HTMLFrameOwnerElement and the per-document FrameOwnerHost registry
// (owner: html-elements-embedded).
#include "html/frame_owner.h"

#include <memory>
#include <unordered_map>

#include "dom/document.h"
#include "html/elements/embedded/embedded_support.h"

namespace web::html {

namespace {
// Removes the document's entry when its context is destroyed, so a later
// document at the same address never sees a stale host.
class HostEntry final : public dom::ContextDestroyedObserver {
 public:
  HostEntry(dom::Document& document, FrameOwnerHost* host) : document(&document), host(host) {}
  void contextDestroyed(dom::ExecutionContext&) override;
  dom::Document* document;
  FrameOwnerHost* host;
};

std::unordered_map<const dom::Document*, std::unique_ptr<HostEntry>>& hosts() {
  static auto* map = new std::unordered_map<const dom::Document*, std::unique_ptr<HostEntry>>();
  return *map;
}

void HostEntry::contextDestroyed(dom::ExecutionContext&) { hosts().erase(document); }
}  // namespace

void setFrameOwnerHost(dom::Document& document, FrameOwnerHost* host) {
  auto& map = hosts();
  auto it = map.find(&document);
  if (it != map.end()) {
    document.removeContextDestroyedObserver(it->second.get());
    map.erase(it);
  }
  if (!host || document.isContextDestroyed()) return;
  auto entry = std::make_unique<HostEntry>(document, host);
  document.addContextDestroyedObserver(entry.get());
  map.emplace(&document, std::move(entry));
}

FrameOwnerHost* frameOwnerHost(const dom::Document& document) {
  auto it = hosts().find(&document);
  return it == hosts().end() ? nullptr : it->second->host;
}

HTMLFrameOwnerElement::HTMLFrameOwnerElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
HTMLFrameOwnerElement::~HTMLFrameOwnerElement() = default;

dom::Document* HTMLFrameOwnerElement::contentDocument() const {
  FrameOwnerHost* host = frameOwnerHost(document());
  return host ? host->contentDocument(*this) : nullptr;
}

dom::EventTarget* HTMLFrameOwnerElement::contentWindow() const {
  FrameOwnerHost* host = frameOwnerHost(document());
  return host ? host->contentWindow(*this) : nullptr;
}

void HTMLFrameOwnerElement::navigateContentFrame(const FrameNavigation& navigation) {
  lastNavigation_ = navigation;
  if (!isConnected()) return;
  if (FrameOwnerHost* host = frameOwnerHost(document())) host->navigateFrameOwner(*this, navigation);
}

void HTMLFrameOwnerElement::didFinishInsertingIntoDocument() {
  HTMLElement::didFinishInsertingIntoDocument();
  if (FrameOwnerHost* host = frameOwnerHost(document())) {
    host->frameOwnerInserted(*this);
    hasContentNavigable_ = true;
  }
}

void HTMLFrameOwnerElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  if (!insertionPoint.isConnected() || isConnected()) return;
  hasContentNavigable_ = false;
  if (FrameOwnerHost* host = frameOwnerHost(document())) host->frameOwnerRemoved(*this);
}

bool HTMLFrameOwnerElement::frameNavigationAllowed(const url::URL& url) const {
  FrameOwnerHost* host = frameOwnerHost(document());
  if (!host) return false;
  // Blink refuses to create frames nested deeper than 10 levels (kMaxFrameDepth).
  if (host->frameDepth(*this) >= 10) return false;
  const std::string serialized = url.serialize();
  const bool isBlank = serialized == "about:blank" || serialized == "about:srcdoc";
  // A navigation to an ancestor's URL would recurse forever.
  if (!isBlank && host->ancestorHasURL(*this, url.withoutFragment())) return false;
  return true;
}

// HTML §4.8.5 "process the iframe attributes" with the "shared attribute processing steps for iframe and frame
// elements".
bool HTMLFrameOwnerElement::processFrameAttributes(bool initialInsertion, const String* srcdoc, const AtomicString& src, bool lazy) {
  FrameOwnerHost* host = frameOwnerHost(document());
  if (!isConnected() || !host || !hasContentNavigable_) return false;
  FrameNavigation navigation;
  navigation.replace = initialInsertion;
  // Step 1: a srcdoc attribute navigates to the srcdoc document ("about:srcdoc").
  if (srcdoc) {
    navigation.isSrcdoc = true;
    navigation.srcdoc = *srcdoc;
    navigation.url = url::URL::parse(std::string_view("about:srcdoc"));
    // The depth limit applies to srcdoc frames too; Chrome does not defer srcdoc documents for loading=lazy
    // (the content is an in-memory string, there is nothing to fetch).
    if (!frameNavigationAllowed(navigation.url)) return false;
    navigateContentFrame(navigation);
    return true;
  }
  // Shared steps 1-2: the URL is about:blank unless the src attribute is non-empty and parses.
  url::URL url = url::URL::parse(std::string_view("about:blank"));
  if (!src.isNull() && !src.isEmpty()) {
    url::URL parsed = embedded::parseAttributeURL(document(), src.string());
    if (parsed.isValid()) url = parsed;
  }
  const bool isBlank = url.serialize() == "about:blank";
  // Depth limit and shared step 3 (ancestor URL).
  if (!frameNavigationAllowed(url)) return false;
  // Shared step 4: the initial about:blank is not navigated to; the iframe load event steps run.
  if (isBlank && initialInsertion) {
    navigation.url = url;
    lastNavigation_ = navigation;
    contentFrameLoaded();
    return false;
  }
  navigation.url = url;
  if (lazy && !isBlank) {
    // Lazy-loaded navigations start after the window load event (headless "eager at settle"); the parent's load
    // event is not delayed in the meantime.
    RefPtr<HTMLFrameOwnerElement> self(this);
    embedded::deferUntilWindowLoadFinished(*this, [self, navigation]() {
      if (self->isConnected()) self->navigateContentFrame(navigation);
    });
    lastNavigation_ = navigation;
    return false;
  }
  navigateContentFrame(navigation);
  return true;
}

// HTML §7.6 "parse a sandboxing directive" (the allow-* keywords are ASCII case-insensitive).
uint32_t parseSandboxingDirective(const String& value) {
  uint32_t flags = kSandboxAll;
  for (const String& token : value.splitOnWhitespace()) {
    String t = token.toLowerASCII();
    if (t == "allow-same-origin") flags &= ~kSandboxOrigin;
    else if (t == "allow-downloads") flags &= ~kSandboxDownloads;
    else if (t == "allow-forms") flags &= ~kSandboxForms;
    else if (t == "allow-modals") flags &= ~kSandboxModals;
    else if (t == "allow-orientation-lock") flags &= ~kSandboxOrientationLock;
    else if (t == "allow-pointer-lock") flags &= ~kSandboxPointerLock;
    else if (t == "allow-popups") flags &= ~kSandboxAuxiliaryNavigation;
    else if (t == "allow-popups-to-escape-sandbox") flags &= ~kSandboxPropagatesToAuxiliaryBrowsingContexts;
    else if (t == "allow-presentation") flags &= ~kSandboxPresentationController;
    else if (t == "allow-scripts") flags &= ~(kSandboxScripts | kSandboxAutomaticFeatures);
    else if (t == "allow-top-navigation") flags &= ~(kSandboxTopLevelNavigationWithoutUserActivation | kSandboxTopLevelNavigationWithUserActivation);
    else if (t == "allow-top-navigation-by-user-activation") flags &= ~kSandboxTopLevelNavigationWithUserActivation;
    else if (t == "allow-top-navigation-to-custom-protocols") flags &= ~kSandboxCustomProtocolsNavigation;
  }
  return flags;
}

}  // namespace web::html
