// HTMLFrameOwnerElement: the base of the navigable containers (iframe,
// frame, object, embed; HTML §7.3.1 "navigable containers"), and
// FrameOwnerHost, through which browser::Frame creates, navigates and
// destroys child frames. html cannot depend on browser, so each Frame
// installs itself for its document with setFrameOwnerHost().
// Owner after wave 0: html-elements-embedded.
#pragma once

#include "html/elements/html_element.h"
#include "url/url.h"

namespace web::html {

class HTMLFrameOwnerElement;

// HTML §7 sandboxing flag set: a set bit means the feature is blocked ("sandboxed ... browsing context flag").
// Computed from an iframe's sandbox attribute (parse a sandboxing directive); the host applies it to the child.
enum SandboxFlag : uint32_t {
  kSandboxNavigation = 1u << 0,
  kSandboxAuxiliaryNavigation = 1u << 1,
  kSandboxTopLevelNavigationWithoutUserActivation = 1u << 2,
  kSandboxTopLevelNavigationWithUserActivation = 1u << 3,
  kSandboxPlugins = 1u << 4,
  kSandboxOrigin = 1u << 5,
  kSandboxForms = 1u << 6,
  kSandboxPointerLock = 1u << 7,
  kSandboxScripts = 1u << 8,
  kSandboxAutomaticFeatures = 1u << 9,
  kSandboxDocumentDomain = 1u << 10,
  kSandboxPropagatesToAuxiliaryBrowsingContexts = 1u << 11,
  kSandboxModals = 1u << 12,
  kSandboxOrientationLock = 1u << 13,
  kSandboxPresentationController = 1u << 14,
  kSandboxDownloads = 1u << 15,
  kSandboxCustomProtocolsNavigation = 1u << 16,
  kSandboxAll = (1u << 17) - 1,
};
// HTML §7.6 "parse a sandboxing directive": all flags, minus those unset by the recognised allow-* tokens.
uint32_t parseSandboxingDirective(const String& value);

// One navigation of a child navigable (HTML §4.8.5 "process the iframe
// attributes", §7.4 navigate).
struct FrameNavigation {
  url::URL url;          // about:blank when the element has no usable URL
  bool isSrcdoc = false;
  String srcdoc;         // the srcdoc document's source when isSrcdoc
  bool replace = false;  // historyHandling "replace" (initial about:blank, lazy-load restart)
};

class FrameOwnerHost {
 public:
  virtual ~FrameOwnerHost() = default;
  // The owner became connected: create its child navigable (HTML §7.3.1
  // "create a new child navigable"), initially about:blank.
  virtual void frameOwnerInserted(HTMLFrameOwnerElement& owner) = 0;
  // The owner was removed from a connected tree: destroy the child
  // navigable ("destroy a child navigable").
  virtual void frameOwnerRemoved(HTMLFrameOwnerElement& owner) = 0;
  virtual void navigateFrameOwner(HTMLFrameOwnerElement& owner, const FrameNavigation& navigation) = 0;
  // The child navigable's active document, or null.
  virtual dom::Document* contentDocument(const HTMLFrameOwnerElement& owner) = 0;
  // The child navigable's WindowProxy (a browser::Window), or null.
  virtual dom::EventTarget* contentWindow(const HTMLFrameOwnerElement& owner) = 0;
  // Nesting depth of the owner's document (0 for a top-level document's frame owners). Blink stops creating frames
  // beyond depth 10 (kMaxFrameDepth); the default (0) never refuses.
  virtual unsigned frameDepth(const HTMLFrameOwnerElement& owner) { return 0; }
  // HTML §4.8.5 shared attribute processing step 3: some inclusive ancestor navigable's active document has this URL
  // (fragment excluded), so navigating to it would recurse forever. The default (false) disables the check.
  virtual bool ancestorHasURL(const HTMLFrameOwnerElement& owner, const url::URL& url) { return false; }
};

// The host for the frame owners of `document` (null when the document has no
// frame, e.g. DOMParser documents). Cleared automatically when the document's
// execution context is destroyed.
void setFrameOwnerHost(dom::Document& document, FrameOwnerHost* host);
FrameOwnerHost* frameOwnerHost(const dom::Document& document);

class HTMLFrameOwnerElement : public HTMLElement {
 public:
  ~HTMLFrameOwnerElement() override;
  bool isFrameElementBase() const override { return true; }
  // HTML: contentDocument returns null unless the child document's origin
  // is same origin-domain with this element's document (browser decides).
  dom::Document* contentDocument() const;
  dom::EventTarget* contentWindow() const;
  // Subclasses call this when their src/srcdoc/data changes.
  void navigateContentFrame(const FrameNavigation& navigation);
  // Called by the host when the child's load event has fired ("iframe load
  // event steps"); subclasses fire `load` at the element.
  virtual void contentFrameLoaded() {}
  // The sandboxing flag set of the element's content (SandboxFlag bits); 0 for elements without a sandbox attribute.
  virtual uint32_t sandboxingFlags() const { return 0; }
  // The most recent navigation request this owner passed to the host (for tests and diagnostics).
  const FrameNavigation& lastNavigation() const { return lastNavigation_; }

 protected:
  HTMLFrameOwnerElement(dom::Document& document, const dom::QualifiedName& name);
  // HTML §4.8.5 "process the iframe attributes" / shared attribute processing steps for iframe and frame: navigates the
  // child to the srcdoc document (when `srcdoc` is non-null) or to `src` (about:blank when absent, empty or
  // unparsable). `initialInsertion` is true for the first run after insertion, where about:blank is not navigated to
  // and `load` is fired directly. Returns false when nothing was navigated.
  bool processFrameAttributes(bool initialInsertion, const String* srcdoc, const AtomicString& src, bool lazy);
  // Blink's frame-nesting guards shared by every frame owner (kMaxFrameDepth of 10, and HTML §4.8.5 shared step 3: no
  // inclusive ancestor navigable already shows `url`, fragment excluded). about:blank and about:srcdoc skip the
  // ancestor check. Returns false when the navigation must be refused.
  bool frameNavigationAllowed(const url::URL& url) const;
  // True once the owner's content navigable was created (the first insertion) and while it is connected.
  bool hasContentNavigable() const { return hasContentNavigable_; }
  FrameNavigation lastNavigation_;
  bool hasContentNavigable_ = false;
  // Post-connection steps: create the child navigable.
  void didFinishInsertingIntoDocument() override;
  // Removing steps: destroy the child navigable.
  void removedFrom(dom::ContainerNode& insertionPoint) override;
};

}  // namespace web::html
