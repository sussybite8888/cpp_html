// html, head, title, base and meta (HTML §4.1.1-§4.2.5).
#pragma once

#include <vector>

#include "html/elements/html_element.h"
#include "url/url.h"

namespace web::html {

class HTMLHtmlElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using HTMLElement::HTMLElement;  // the `manifest` attribute is ignored (HTML §4.1.1, obsolete)
};

class HTMLHeadElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using HTMLElement::HTMLElement;
};

// HTML §4.2.2 the title element: document.title reads the first one in the document.
class HTMLTitleElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using HTMLElement::HTMLElement;
  String text() const;  // child text content
  void setText(const String& value);
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void childrenChanged(const ChildrenChange& change) override;

 private:
  void titleChanged();
};

// HTML §4.2.3 the base element: the first one with an href sets the document base URL.
class HTMLBaseElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using HTMLElement::HTMLElement;
  String href() const;  // [ReflectSetter]: the URL parsed against the document's fallback base URL
  void setHref(const String& value);
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void attributeChanged(const dom::AttributeModification& mod) override;
  // HTML "set the frozen base URL" for the document: first connected base element with an href attribute.
  static void updateDocumentBaseURL(dom::Document& document);
};

// HTML §4.2.5 the meta element and its pragma directives.
class HTMLMetaElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  using HTMLElement::HTMLElement;
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void attributeChanged(const dom::AttributeModification& mod) override;

 private:
  void process();
};

// HTML §4.2.5.3 "shared declarative refresh steps" parsing: the delay in seconds and the target URL (the document URL
// when none is given); nullopt when `input` is not a valid refresh value.
struct RefreshDirective {
  double seconds = 0;
  url::URL url;
};
std::optional<RefreshDirective> parseRefreshContent(StringView input, const url::URL& documentURL);

// The serialized policies of the document's <meta http-equiv="content-security-policy"> elements, in tree order.
// They are parsed into directive lists but not enforced: the engine has no policy enforcement (documented gap).
std::vector<String> metaContentSecurityPolicies(const dom::Document& document);

}  // namespace web::html
