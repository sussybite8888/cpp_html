// HTMLFrameOwnerElement and the per-document FrameOwnerHost registry
// (owner: html-elements-embedded).
#include "html/frame_owner.h"

#include <memory>
#include <unordered_map>

#include "dom/document.h"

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
  if (!isConnected()) return;
  if (FrameOwnerHost* host = frameOwnerHost(document())) host->navigateFrameOwner(*this, navigation);
}

void HTMLFrameOwnerElement::didFinishInsertingIntoDocument() {
  HTMLElement::didFinishInsertingIntoDocument();
  if (FrameOwnerHost* host = frameOwnerHost(document())) host->frameOwnerInserted(*this);
}

void HTMLFrameOwnerElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  if (!insertionPoint.isConnected() || isConnected()) return;
  if (FrameOwnerHost* host = frameOwnerHost(document())) host->frameOwnerRemoved(*this);
}

}  // namespace web::html
