// dom::SelectorEngine implementation (DOM §4.2.6 "scope-match a selectors string", Selectors 4 §17). Created by
// w0-style without caching; owned by style-selectors-invalidation.
#include "style/selector/selector_query.h"

#include "css/parser/tokenizer.h"
#include "css/selectors/selector_parser.h"
#include "dom/node_traversal.h"
#include "style/selector/selector_checker.h"
#include "style/style_engine.h"

namespace web::style {

RefPtr<const css::SelectorList> parseSelectorsForQuery(const String& text, const dom::Document& document) {
  RefPtr<const css::TokenizedText> tokens = css::TokenizedText::tokenize(text.view());
  css::SelectorParserContext ctx{document.inQuirksMode() ? css::ParserMode::Quirks : css::ParserMode::Standards,
                                 nullptr, false, false, false, true};
  return css::parseSelectorList(tokens->range(), ctx);
}

RefPtr<dom::SelectorEngine::Compiled> StyleEngine::compile(const String& selectors, dom::Document& document,
                                                           ExceptionState& es) {
  RefPtr<const css::SelectorList> list = parseSelectorsForQuery(selectors, document);
  if (!list) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, String("The selector is not a valid selector list."));
    return nullptr;
  }
  return makeRef<CompiledSelectorList>(std::move(list));
}

bool StyleEngine::matches(const Compiled& compiled, dom::Element& element, const dom::Node* scope) {
  MatchContext ctx;
  ctx.forQuery = true;
  ctx.scope = scope && scope->isElementNode() ? static_cast<const dom::Element*>(scope) : nullptr;
  return SelectorChecker::matchList(static_cast<const CompiledSelectorList&>(compiled).list(), element, ctx);
}

// DOM §4.2.6: matching descendants of the root in tree order (the root itself is the :scope element).
void StyleEngine::queryAll(const Compiled& compiled, dom::ContainerNode& root, std::vector<dom::Element*>& out,
                           bool firstOnly) {
  const css::SelectorList& list = static_cast<const CompiledSelectorList&>(compiled).list();
  MatchContext ctx;
  ctx.forQuery = true;
  ctx.scope = root.isElementNode() ? static_cast<const dom::Element*>(static_cast<dom::Node*>(&root)) : nullptr;
  for (dom::Element* e = dom::ElementTraversal::firstWithin(root); e; e = dom::ElementTraversal::next(*e, &root)) {
    if (SelectorChecker::matchList(list, *e, ctx)) {
      out.push_back(e);
      if (firstOnly) return;
    }
  }
}

}  // namespace web::style
