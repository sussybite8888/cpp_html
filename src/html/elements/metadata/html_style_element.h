// HTMLStyleElement (HTML §4.2.6 the style element, "update a style block") and LinkStyle for it.
#pragma once

#include "dom/collections.h"
#include "html/elements/html_element.h"
#include "html/elements/metadata/style_sheet_owner.h"

namespace web::dom {
class DOMTokenList;
}

namespace web::html {

class LoadDelay;

class HTMLStyleElement final : public HTMLElement {
  DEFINE_WRAPPERTYPEINFO();

 public:
  HTMLStyleElement(dom::Document& document, const dom::QualifiedName& name, bool createdByParser = false);
  ~HTMLStyleElement() override;

  bool disabled() const;  // LinkStyle.disabled: the sheet's flag
  void setDisabled(bool value);
  dom::DOMTokenList* blocking();
  css::CSSStyleSheet* sheet() const { return sheet_.get(); }
  // The parser popped the element: its text is complete, so the style block is processed now (Blink's
  // FinishParsingChildren).
  void parsingFinished();
  // HTML "update a style block".
  void updateStyleBlock();
  bool isLoading() const { return loading_; }

  bool isStyleElement() const override { return true; }
  void insertedInto(dom::ContainerNode& insertionPoint) override;
  void removedFrom(dom::ContainerNode& insertionPoint) override;
  void childrenChanged(const ChildrenChange& change) override;
  void attributeChanged(const dom::AttributeModification& mod) override;

 private:
  void clearSheet();
  void releaseBlocking();

  RefPtr<css::CSSStyleSheet> sheet_;
  RefPtr<SheetLoader> loader_;
  RefPtr<dom::DOMTokenList> blocking_;
  RefPtr<LoadDelay> delay_;
  String sheetText_;
  bool parserInserted_, parsingFinished_, loading_ = false, scriptBlocking_ = false, renderBlocking_ = false;
};

}  // namespace web::html
