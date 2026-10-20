// Selector parsing (Selectors 4 §17 grammar, CSS Nesting 1 §3, CSS Paged
// Media 3 @page selectors). `nested`: the selector of a nested style rule
// (absolutized with "&"); `relative`: a <relative-selector-list>; `forgiving`:
// drop invalid items (Selectors 4 §3.4) instead of failing the list.
#pragma once

#include "base/ref_counted.h"
#include "css/parser/parser_context.h"
#include "css/parser/token_range.h"
#include "css/selectors/selector.h"

namespace web::css {

struct SelectorParserContext { ParserMode mode; const NamespaceMap* namespaces; bool nested; bool relative;
                               bool forgiving; bool allowPseudoElements = true; };

RefPtr<const SelectorList> parseSelectorList(TokenRange, const SelectorParserContext&);  // null when invalid
RefPtr<const SelectorList> parsePageSelectors(TokenRange);     // @page :first/:left/:right/:blank and names

}  // namespace web::css
