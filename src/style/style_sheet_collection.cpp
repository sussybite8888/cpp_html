// StyleSheetCollection (CSSOM §6.2 "document or shadow root CSS style sheets", HTML §4.2.6 the style element).
// Created by w0-style; later owned by style-cascade.
#include "style/style_sheet_collection.h"

#include "dom/document.h"
#include "dom/node_traversal.h"

namespace web::style {

StyleSheetCollection::StyleSheetCollection(dom::TreeScope& scope) : scope_(scope) {}
StyleSheetCollection::~StyleSheetCollection() = default;

// HTML §4.2.6 "update a style block": every connected HTML <style> in tree order whose `media` matches contributes
// one sheet with its child text content. The wave-0 engine creates these sheets itself; html-elements-core moves
// creation into HTMLStyleElement and this then reads the elements' sheets.
bool StyleSheetCollection::update(const css::MediaEnvironment& env) {
  dom::Document& document = scope_.scopeDocument();
  std::vector<OwnedSheet> owned;
  std::vector<RefPtr<css::CSSStyleSheet>> active;
  for (dom::Element* e = dom::ElementTraversal::firstWithin(scope_.rootNode()); e;
       e = dom::ElementTraversal::next(*e, &scope_.rootNode())) {
    if (!e->isHTMLElement() || !(e->localName() == "style")) continue;
    const AtomicString& media = e->getAttribute(dom::QualifiedName::attribute("media"));
    if (!media.isNull()) {
      auto queries = css::MediaQuerySet::parse(media.view());
      if (queries && !queries->evaluate(env)) continue;
    }
    String text = e->textContent();
    RefPtr<css::CSSStyleSheet> sheet;
    for (const auto& o : owned_) {
      if (o.owner == e && o.text == text) sheet = o.sheet;
    }
    if (!sheet) {
      css::ParserContext ctx;
      ctx.mode = document.inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards;
      ctx.baseURL = document.baseURL();
      sheet = css::CSSStyleSheet::createInline(*e, text.view(), ctx);
    }
    if (!sheet) continue;
    owned.push_back({e, text, sheet});
    if (!sheet->disabled()) active.push_back(sheet);
  }
  owned_ = std::move(owned);
  bool changed = active.size() != active_.size();
  for (size_t i = 0; !changed && i < active.size(); ++i) changed = active[i] != active_[i];
  active_ = std::move(active);
  if (changed && list_) list_->setSheets(active_);
  return changed;
}

css::StyleSheetList& StyleSheetCollection::styleSheetList() {
  if (!list_) {
    list_ = makeRef<css::StyleSheetList>();
    list_->setSheets(active_);
  }
  return *list_;
}

}  // namespace web::style
