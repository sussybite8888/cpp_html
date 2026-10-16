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

 protected:
  HTMLFrameOwnerElement(dom::Document& document, const dom::QualifiedName& name);
  // Post-connection steps: create the child navigable.
  void didFinishInsertingIntoDocument() override;
  // Removing steps: destroy the child navigable.
  void removedFrom(dom::ContainerNode& insertionPoint) override;
};

}  // namespace web::html
