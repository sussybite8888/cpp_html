// HTML §4.2.6 the style element. The sheet is created from the element's child text content ("update a style block"):
// CSS Syntax parsing happens in css::CSSStyleSheet::createInline; its @imports are fetched by SheetLoader and the
// element fires load (or error) once they are done.
#include "html/elements/metadata/html_style_element.h"

#include "css/conditional/media_query.h"
#include "dom/collections.h"
#include "html/elements/embedded/embedded_support.h"
#include "html/elements/metadata/html_link_element.h"
#include "html/elements/sections/core_support.h"

namespace web::html {

SheetOwnerState sheetOwnerState(const dom::Element& element) {
  if (!element.isHTMLElement()) return {};
  const auto& html = static_cast<const HTMLElement&>(element);
  if (html.isLinkElement()) return static_cast<const HTMLLinkElement&>(html).ownerState();
  if (html.isStyleElement()) return {static_cast<const HTMLStyleElement&>(html).sheet(), false, false};
  return {};
}

HTMLStyleElement::HTMLStyleElement(dom::Document& document, const dom::QualifiedName& name, bool createdByParser)
    : HTMLElement(document, name),
      parserInserted_(createdByParser),
      // Only the HTML parser reports when it pops the element (parsingFinished); an XML parser does not, so there the
      // style block is processed as its text arrives.
      parsingFinished_(!createdByParser || !document.isHTMLDocument()) {}
HTMLStyleElement::~HTMLStyleElement() {
  if (loader_) loader_->cancel();
}

bool HTMLStyleElement::disabled() const { return sheet_ && sheet_->disabled(); }
void HTMLStyleElement::setDisabled(bool value) {
  if (!sheet_ || sheet_->disabled() == value) return;
  sheet_->setDisabled(value);
  document().setStyleSheetsDirty(true);
}

dom::DOMTokenList* HTMLStyleElement::blocking() {
  if (!blocking_)
    blocking_ = makeRef<dom::DOMTokenList>(*this, CORE_ATTR("blocking"), [](const String& t) { return t.equalsIgnoringASCIICase(u"render"); });
  return blocking_.get();
}

void HTMLStyleElement::parsingFinished() {
  parsingFinished_ = true;
  updateStyleBlock();
}

void HTMLStyleElement::insertedInto(dom::ContainerNode& insertionPoint) {
  HTMLElement::insertedInto(insertionPoint);
  if (isConnected()) updateStyleBlock();
}

void HTMLStyleElement::removedFrom(dom::ContainerNode& insertionPoint) {
  HTMLElement::removedFrom(insertionPoint);
  if (loader_) loader_->cancel();
  releaseBlocking();
  clearSheet();
}

void HTMLStyleElement::childrenChanged(const ChildrenChange& change) {
  HTMLElement::childrenChanged(change);
  updateStyleBlock();
}

void HTMLStyleElement::attributeChanged(const dom::AttributeModification& mod) {
  HTMLElement::attributeChanged(mod);
  if (!mod.name.namespaceURI().isNull()) return;
  const AtomicString& n = mod.name.localName();
  if (n == "media" || n == "title" || n == "type") updateStyleBlock();
}

void HTMLStyleElement::clearSheet() {
  sheetText_ = String();
  if (!sheet_) return;
  sheet_->setOwnerNode(nullptr);
  sheet_ = nullptr;
  document().setStyleSheetsDirty(true);
}

void HTMLStyleElement::releaseBlocking() {
  if (scriptBlocking_) document().removeScriptBlockingStyleSheet();
  if (renderBlocking_) document().removeRenderBlockingResource();
  scriptBlocking_ = renderBlocking_ = false;
  delay_ = nullptr;
  loading_ = false;
}

// HTML §4.2.6 "update a style block".
void HTMLStyleElement::updateStyleBlock() {
  if (!parsingFinished_) return;  // the parser appends the text node by node: processed when popped
  dom::Document& doc = document();
  if (!isConnected()) {
    clearSheet();
    return;
  }
  // Step 4: a type other than the empty string or text/css (ASCII case-insensitive) is not a CSS style sheet.
  const AtomicString& type = getAttribute(CORE_ATTR("type"));
  if (!type.isNull() && !type.isEmpty() && !type.string().stripWhitespace().equalsIgnoringASCIICase(u"text/css")) {
    if (loader_) loader_->cancel();
    releaseBlocking();
    clearSheet();
    return;
  }
  String text = core::childTextContent(*this);
  const AtomicString& media = getAttribute(CORE_ATTR("media"));
  const AtomicString& title = getAttribute(CORE_ATTR("title"));
  if (sheet_ && text == sheetText_) {
    // Only the media or title changed: reflect them into the sheet (steps 5 and 6).
    sheet_->setMediaQueries(css::MediaQuerySet::parse(media.isNull() ? StringView() : media.view()));
    sheet_->setTitle(title.isNull() ? String() : title.string());
    doc.setStyleSheetsDirty(true);
    return;
  }
  if (loader_) loader_->cancel();
  releaseBlocking();
  if (sheet_) sheet_->setOwnerNode(nullptr);
  css::ParserContext ctx;
  ctx.mode = doc.inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards;
  ctx.baseURL = doc.baseURL();
  sheet_ = css::CSSStyleSheet::createInline(*this, text.view(), ctx);
  sheetText_ = text;
  if (!sheet_) return;
  sheet_->setMediaQueries(css::MediaQuerySet::parse(media.isNull() ? StringView() : media.view()));
  sheet_->setTitle(title.isNull() ? String() : title.string());
  doc.setStyleSheetsDirty(true);

  if (sheet_->pendingImports().empty() || !doc.host()) {  // no browsing context: imports are not fetched
    RefPtr<css::CSSStyleSheet> mine = sheet_;
    core::queueTask(*this, [this, mine]() {
      if (sheet_ == mine) core::fireEvent(*this, "load");
    });
    return;
  }
  // The @imports are critical subresources: they delay the load event and, for a parser-inserted style, block scripts
  // and (in the head) rendering until they are done.
  if (parserInserted_) {
    doc.addScriptBlockingStyleSheet();
    scriptBlocking_ = true;
    if (parentElement() && parentElement()->isHTMLElement() && parentElement()->localName() == "head") {
      doc.addRenderBlockingResource();
      renderBlocking_ = true;
    }
  }
  delay_ = makeRef<LoadDelay>(doc);
  loading_ = true;
  if (!loader_) loader_ = makeRef<SheetLoader>(doc);
  RefPtr<css::CSSStyleSheet> mine = sheet_;
  loader_->loadImports(*sheet_, true, SheetFetchOptions{}, [this, mine]() {
    if (sheet_ != mine) return;
    releaseBlocking();
    document().setStyleSheetsDirty(true);
    core::queueTask(*this, [this, mine]() {
      if (sheet_ == mine) core::fireEvent(*this, "load");
    });
  });
}

}  // namespace web::html
