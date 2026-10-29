// Per-TreeScope style sheets (CSSOM §6.2 "document or shadow root CSS style sheets" and "final CSS style sheets",
// HTML §4.2.6 the style element, §4.2.7 style sheet sets, SVG 2 §6.2 the style element; docs/design/style.md §3).
// Created by w0-style; owned by style-cascade.
#pragma once

#include <cstdint>
#include <vector>

#include "base/ref_counted.h"
#include "css/conditional/media_query.h"
#include "css/om/css_style_sheet.h"

namespace web::dom {
class Document;
class Element;
class TreeScope;
}  // namespace web::dom

namespace web::style {

class StyleSheetCollection {
 public:
  explicit StyleSheetCollection(dom::TreeScope&);
  ~StyleSheetCollection();
  dom::TreeScope& treeScope() const { return scope_; }

  // Re-collects the scope's sheets: the sheets of its <style> elements (HTML and SVG) in tree order, then
  // adoptedStyleSheets in array order. A sheet is active when it is not disabled, its media list matches and it is
  // not an alternate or non-preferred titled sheet. Returns true when the active list or any active sheet changed.
  bool update(const css::MediaEnvironment&);
  // The final CSS style sheets the cascade uses, in order.
  const std::vector<RefPtr<css::CSSStyleSheet>>& activeSheets() const { return active_; }
  // document.styleSheets / shadowRoot.styleSheets: the owner-node sheets in tree order (adopted sheets excluded,
  // disabled and non-matching ones included, CSSOM §6.2).
  css::StyleSheetList& styleSheetList();
  // Which environment inputs the sheet-level media lists read.
  const css::MediaQueryResultFlags& mediaFlags() const { return mediaFlags_; }

 private:
  struct OwnedSheet {
    const dom::Element* owner = nullptr;
    String text;
    AtomicString media;
    AtomicString title;
    RefPtr<css::CSSStyleSheet> sheet;
  };
  dom::TreeScope& scope_;
  std::vector<OwnedSheet> owned_;  // sheets this collection created for <style> elements, reused while unchanged
  std::vector<RefPtr<css::CSSStyleSheet>> all_;
  std::vector<RefPtr<css::CSSStyleSheet>> active_;
  std::vector<uint64_t> activeVersions_;
  RefPtr<css::StyleSheetList> list_;
  css::MediaQueryResultFlags mediaFlags_;
};

}  // namespace web::style
