// The query engine behind querySelector/querySelectorAll/matches/closest (docs/design/style.md §6), reached through
// dom::SelectorEngine (implemented by StyleEngine in selector_query.cpp). Declared by w0-style; owned by
// style-selectors-invalidation (LRU cache and #id / class / tag fast paths).
#pragma once

#include "css/selectors/selector.h"
#include "dom/document.h"

namespace web::style {

class CompiledSelectorList final : public dom::SelectorEngine::Compiled {
 public:
  explicit CompiledSelectorList(RefPtr<const css::SelectorList> list) : list_(std::move(list)) {}
  const css::SelectorList& list() const { return *list_; }

 private:
  RefPtr<const css::SelectorList> list_;
};

// Parses a selector list for the DOM APIs (Selectors 4 §17 "parse a selector"); null on failure.
RefPtr<const css::SelectorList> parseSelectorsForQuery(const String& text, const dom::Document&);

}  // namespace web::style
