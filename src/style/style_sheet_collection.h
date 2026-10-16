// Per-TreeScope active style sheets and their StyleSheetList (CSSOM §6.2, docs/design/style.md §3). Created by
// w0-style (document-scope <style> sheets only); later owned by style-cascade (<link>, SVG <style>,
// adoptedStyleSheets, alternate and disabled sheets, media).
#pragma once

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
  // Collects the scope's sheets in tree order; returns true when the active list changed.
  bool update(const css::MediaEnvironment&);
  const std::vector<RefPtr<css::CSSStyleSheet>>& activeSheets() const { return active_; }
  css::StyleSheetList& styleSheetList();

 private:
  struct OwnedSheet {
    const dom::Element* owner;
    String text;
    RefPtr<css::CSSStyleSheet> sheet;
  };
  dom::TreeScope& scope_;
  std::vector<OwnedSheet> owned_;  // <style> sheets created by the stub engine, reused while their text is unchanged
  std::vector<RefPtr<css::CSSStyleSheet>> active_;
  RefPtr<css::StyleSheetList> list_;
};

}  // namespace web::style
