// HTMLLinkElement (HTML §4.2.4 the link element, §4.6.7 link types) and the "stylesheet", "preload", "modulepreload"
// and "prefetch" link processing. LinkStyle (CSSOM §6.2.1): `sheet`.
#pragma once

#include "dom/collections.h"
#include "html/elements/html_element.h"
#include "html/elements/metadata/style_sheet_owner.h"

namespace web::dom {
class DOMTokenList;
}

namespace web::html {

class LoadDelay;

class HTMLLinkElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLLinkElement(dom::Document& document, const dom::QualifiedName& name, bool createdByParser = false);
  ~HTMLLinkElement() override;

  // --- IDL ------------------------------------------------------------------------------------------------------
  String href() const;  // [ReflectURL]
  void setHref(const String& value);
  String crossOrigin() const;  // DOMString?: null / "anonymous" / "use-credentials"
  void setCrossOrigin(const String& value);
  String as() const;
  void setAs(const String& value);
  dom::DOMTokenList* relList();
  dom::DOMTokenList* sizes();
  dom::DOMTokenList* blocking();
  String referrerPolicy() const;
  void setReferrerPolicy(const String& value);
  String fetchPriority() const;
  void setFetchPriority(const String& value);
  // LinkStyle.sheet: the CSS style sheet this link created, or null.
  css::CSSStyleSheet* sheet() const { return sheet_.get(); }

  // --- processing -------------------------------------------------------------------------------------------------
  // The lowercased, deduplicated tokens of `rel` (HTML §4.6.7 "link type" keywords).
  std::vector<String> relKeywords() const;
  bool isStyleSheetLink() const;  // rel has stylesheet (alternate stylesheet included)
  bool isAlternate() const;       // rel has alternate and stylesheet
  SheetOwnerState ownerState() const { return {sheet_.get(), isAlternate(), enabledViaScript_}; }
  // True while the main resource or an @import of the sheet is still loading.
  bool isLoading() const { return loading_; }

  bool isLinkElement() const override { return true; }
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void attributeChanged(const dom::AttributeModification& mod) override;
  bool mayHavePendingActivity() const override { return loading_; }

 private:
  void process();        // HTML §4.6.7 "link processing" for the current rel/href
  void processStyleSheet();
  void processPreload(bool module);
  void stopLoading();    // cancels fetches and releases blocking counts
  void clearSheet();
  void didFetchSheet(loader::Resource& resource);
  void sheetFinished(bool ok);
  void releaseBlocking();
  bool mediaMatches() const;
  void applySheetProperties();

  RefPtr<dom::DOMTokenList> relList_, sizes_, blocking_;
  RefPtr<css::CSSStyleSheet> sheet_;
  RefPtr<SheetLoader> loader_, preloader_;
  RefPtr<LoadDelay> delay_;
  String currentKey_;  // the (url, request options) of the fetch in flight or completed
  bool parserInserted_, loading_ = false, scriptBlocking_ = false, renderBlocking_ = false, enabledViaScript_ = false;
  bool originClean_ = true;
};

}  // namespace web::html
