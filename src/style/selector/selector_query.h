// The query engine behind querySelector/querySelectorAll/matches/closest (docs/design/style.md §6), reached through
// dom::SelectorEngine (implemented by StyleEngine in selector_query.cpp). Declared by w0-style; owned by
// style-selectors-invalidation: an LRU cache of compiled selectors and #id / class / tag fast paths.
#pragma once

#include "css/selectors/selector.h"
#include "dom/document.h"

namespace web::style {

class CompiledSelectorList final : public dom::SelectorEngine::Compiled {
 public:
  explicit CompiledSelectorList(RefPtr<const css::SelectorList> list);
  const css::SelectorList& list() const { return *list_; }

  // What the fast paths need, worked out once at compile time.
  enum class Shape : uint8_t { General, Id, Class, Tag, Universal };
  Shape shape() const { return shape_; }
  const AtomicString& key() const { return key_; }            // the id or class; the tag as written
  const AtomicString& lowerKey() const { return lowerKey_; }  // the tag ASCII-lowercased
  // `#x .y` (a single complex selector): the id on the subject's ancestor chain, whose subtree holds every match.
  const AtomicString& ancestorId() const { return ancestorId_; }

 private:
  RefPtr<const css::SelectorList> list_;
  Shape shape_ = Shape::General;
  AtomicString key_, lowerKey_, ancestorId_;
};

// Parses a selector list for the DOM APIs (Selectors 4 §17 "parse a selector"); null on failure.
RefPtr<const css::SelectorList> parseSelectorsForQuery(const String& text, const dom::Document&);

// The engine for documents without a StyleEngine (DOMParser, createHTMLDocument, template contents owner): queries
// only read the DOM. Stateless; lives for the process.
dom::SelectorEngine& sharedSelectorEngine();

}  // namespace web::style
