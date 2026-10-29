// Text-level semantics (HTML §4.5): a, data, time, span, br, ins and del. q, bdi, bdo and the phrasing elements with no
// IDL members are HTMLElement (q is HTMLQuoteElement, with blockquote, in sections/).
#pragma once

#include "dom/collections.h"
#include "html/elements/html_element.h"
#include "url/url.h"

namespace web::dom {
class DOMTokenList;
}

namespace web::html {

// HTML §4.6 hyperlinks: `a` with HyperlinkElementUtils (URL decomposition) and HTMLHyperlinkElementUtils.
class HTMLAnchorElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLAnchorElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  ~HTMLAnchorElement() override;

  String text() const { return textContent(); }
  void setText(const String& value);
  dom::DOMTokenList* relList();
  String referrerPolicy() const;
  void setReferrerPolicy(const String& value);

  // HTML §4.6.5 "Hyperlink URL decomposition IDL attributes".
  String href() const;  // ReflectSetter + stringifier
  void setHref(const String& value);
  String toString() const { return href(); }
  String origin() const;
  String protocol() const;
  void setProtocol(const String& value);
  String username() const;
  void setUsername(const String& value);
  String password() const;
  void setPassword(const String& value);
  String host() const;
  void setHost(const String& value);
  String hostname() const;
  void setHostname(const String& value);
  String port() const;
  void setPort(const String& value);
  String pathname() const;
  void setPathname(const String& value);
  String search() const;
  void setSearch(const String& value);
  String hash() const;
  void setHash(const String& value);
  // The href parsed against the document base URL (invalid when absent or unparsable).
  url::URL parsedHref() const;

  bool isAnchorElement() const override { return true; }
  bool isLink() const override { return hasAttribute(dom::QualifiedName::attribute(AtomicString("href"))); }
  bool isInteractiveContent() const override { return isLink(); }
  bool supportsFocus() const override { return isLink() || HTMLElement::supportsFocus(); }
  int tabIndex() const override;  // 0 unless a tabindex attribute says otherwise, with or without href (Chrome)
  bool hasActivationBehavior() const override { return isLink(); }
  void activationBehavior(dom::Event& event) override;
  void attributeChanged(const dom::AttributeModification& mod) override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;

 private:
  void setURLComponent(void (url::URL::*setter)(StringView), const String& value);
  RefPtr<dom::DOMTokenList> relList_;
};

// HTML §4.6.? "get an element's target": the target attribute, else the target of the document's first base element.
String hyperlinkTarget(const dom::Element& element);

class HTMLBRElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLBRElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
};

class HTMLDataElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLDataElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
};

class HTMLTimeElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLTimeElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
};

class HTMLSpanElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLSpanElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
};

// ins and del.
class HTMLModElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLModElement(dom::Document& document, const dom::QualifiedName& name) : HTMLElement(document, name) {}
  String cite() const;  // [ReflectURL]
  void setCite(const String& value);
};

}  // namespace web::html
