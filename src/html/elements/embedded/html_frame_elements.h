// HTMLIFrameElement (HTML §4.8.5) and HTMLFrameElement (HTML §15.? obsolete frame): nested browsing contexts created
// through the FrameOwnerHost the browser installs (html/frame_owner.h).
#pragma once

#include "html/frame_owner.h"

namespace web::dom {
class DOMTokenList;
}

namespace web::html {

class HTMLIFrameElement final : public HTMLFrameOwnerElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLIFrameElement(dom::Document& document, const dom::QualifiedName& name);
  ~HTMLIFrameElement() override;

  String src() const;  // [ReflectURL]
  void setSrc(const String& value);
  String srcdoc() const;  // (TrustedHTML or DOMString): the string form
  void setSrcdoc(const String& value);
  dom::DOMTokenList* sandbox();
  String referrerPolicy() const;
  void setReferrerPolicy(const String& value);
  String loading() const;
  void setLoading(const String& value);
  String longDesc() const;
  void setLongDesc(const String& value);
  dom::Document* getSVGDocument() const;
  // The sandboxing flag set of the sandbox attribute (SandboxFlag bits; 0 without the attribute).
  uint32_t sandboxingFlags() const override;

  bool isReplacedElement() const override { return true; }
  void attributeChanged(const dom::AttributeModification& mod) override;
  bool isPresentationAttribute(const dom::QualifiedName& name) const override;
  void collectPresentationalHints(dom::PresentationalHintCollector& out) const override;
  void contentFrameLoaded() override;
  bool mayHavePendingActivity() const override { return false; }

 protected:
  void didFinishInsertingIntoDocument() override;

 private:
  RefPtr<dom::DOMTokenList> sandbox_;
};

class HTMLFrameElement final : public HTMLFrameOwnerElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLFrameElement(dom::Document& document, const dom::QualifiedName& name) : HTMLFrameOwnerElement(document, name) {}
  String src() const;
  void setSrc(const String& value);
  String longDesc() const;
  void setLongDesc(const String& value);
  bool isReplacedElement() const override { return true; }
  void attributeChanged(const dom::AttributeModification& mod) override;
  void contentFrameLoaded() override;
  bool mayHavePendingActivity() const override { return false; }

 protected:
  void didFinishInsertingIntoDocument() override;
};

}  // namespace web::html
