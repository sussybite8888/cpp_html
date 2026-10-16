// CSSStyleSheet (CSSOM §6.1, constructable sheets §6.1.2), StyleSheetList and
// AdoptedStyleSheets, plus the rule builder entry points (om/sheet_builder.cpp).
#pragma once

#include <cstdint>
#include <vector>

#include "base/exception_state.h"
#include "base/ref_counted.h"
#include "base/script_wrappable.h"
#include "base/string.h"
#include "css/om/css_rule.h"
#include "css/parser/parser_context.h"
#include "url/url.h"

namespace web {
class Promise;
}
namespace web::dom {
class Document;
class Node;
}

namespace web::css {

class CSSStyleSheet final : public RefCounted<CSSStyleSheet>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  static RefPtr<CSSStyleSheet> createInline(dom::Node& owner, StringView text, const ParserContext&);
  static RefPtr<CSSStyleSheet> createLinked(dom::Node& owner, const url::URL& url, StringView text,
                                            const ParserContext&, bool originClean);
  static RefPtr<CSSStyleSheet> createConstructed(dom::Document&, const String& baseURL, const String& media,
                                                 bool disabled);           // new CSSStyleSheet()
  static RefPtr<CSSStyleSheet> createImported(CSSImportRule& owner, const url::URL&, StringView text, bool originClean);
  // A sheet that no node owns (the UA and user sheets style builds; tests).
  static RefPtr<CSSStyleSheet> createDetached(StringView text, const ParserContext&);
  ~CSSStyleSheet() override;

  dom::Node* ownerNode() const { return ownerNode_; }
  CSSRule* ownerRule() const { return ownerRule_; }
  CSSStyleSheet* parentStyleSheet() const;
  String href() const { return href_; }                 // null for inline and constructed sheets
  String title() const { return title_; }
  void setTitle(const String& t) { title_ = t; }        // html: the owner's title attribute
  class MediaList* media();
  const MediaQuerySet& mediaQueries() const { return *media_; }
  void setMediaQueries(RefPtr<const MediaQuerySet>);    // html: the owner's media attribute
  bool disabled() const { return disabled_; }
  void setDisabled(bool);
  const std::vector<RefPtr<CSSRule>>& rules() const { return rules_; }
  class CSSRuleList* cssRules(ExceptionState&);         // SecurityError if !originClean
  unsigned insertRule(const String&, unsigned index, ExceptionState&);
  void deleteRule(unsigned, ExceptionState&);
  RefPtr<Promise> replace(const String& text);
  void replaceSync(const String& text, ExceptionState&);
  const NamespaceMap& namespaces() const { return namespaces_; }
  NamespaceMap& mutableNamespaces() { return namespaces_; }   // the builder (@namespace)
  const url::URL& baseURL() const { return baseURL_; }
  ParserMode mode() const { return mode_; }
  ParserContext parserContext() const;
  bool isConstructed() const { return constructed_; }
  bool originClean() const { return originClean_; }
  dom::Document* constructorDocument() const { return constructorDocument_; }
  uint64_t version() const { return version_; }         // bumped by any mutation of the sheet or its rules
  void didMutate();
  void setOwnerNode(dom::Node*);                        // cleared when the owner element is removed
  std::vector<CSSImportRule*> pendingImports() const;   // for the loader (html metadata package)
  // Replaces every rule with the result of parsing `text` (allowImports false: @import is ignored, §6.1.2).
  void parseText(StringView text, bool allowImports);
  void appendParsedRule(RefPtr<CSSRule>);               // the builder
  const ScriptWrappable* wrapperOwner() const override;

 private:
  CSSStyleSheet() = default;
  void resetRules();

  dom::Node* ownerNode_ = nullptr;
  CSSImportRule* ownerRule_ = nullptr;
  dom::Document* constructorDocument_ = nullptr;
  String href_, title_;
  RefPtr<const MediaQuerySet> media_;
  RefPtr<class MediaList> mediaList_;
  bool disabled_ = false, constructed_ = false, originClean_ = true;
  std::vector<RefPtr<CSSRule>> rules_;
  RefPtr<CSSRuleList> ruleList_;
  NamespaceMap namespaces_;
  url::URL baseURL_;
  ParserMode mode_ = ParserMode::Standards;
  uint64_t version_ = 0;
};

// document.styleSheets / shadowRoot.styleSheets: the list is built by style from tree order.
class StyleSheetList final : public RefCounted<StyleSheetList>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  unsigned length() const { return static_cast<unsigned>(sheets_.size()); }
  CSSStyleSheet* item(unsigned i) const { return i < sheets_.size() ? sheets_[i].get() : nullptr; }
  const std::vector<RefPtr<CSSStyleSheet>>& sheets() const { return sheets_; }
  void setSheets(std::vector<RefPtr<CSSStyleSheet>> s) { sheets_ = std::move(s); }

 private:
  std::vector<RefPtr<CSSStyleSheet>> sheets_;
};

// document.adoptedStyleSheets / shadowRoot.adoptedStyleSheets, stored in dom::TreeScope::adoptedStyleSheetsData().
class AdoptedStyleSheets final : public RefCounted<AdoptedStyleSheets> {
 public:
  const std::vector<RefPtr<CSSStyleSheet>>& sheets() const { return sheets_; }
  // CSSOM §6.1.2: every sheet must be constructed with the same constructor document (else NotAllowedError).
  void setSheets(std::vector<RefPtr<CSSStyleSheet>> sheets, dom::Document& scopeDocument, ExceptionState&);
  uint64_t version() const { return version_; }

 private:
  std::vector<RefPtr<CSSStyleSheet>> sheets_;
  uint64_t version_ = 0;
};

// What a build kept and dropped (tests, UA-sheet checks, tooling).
struct SheetBuildStats {
  unsigned rules = 0, droppedRules = 0, declarations = 0, droppedDeclarations = 0;
  unsigned droppedInFalseSupports = 0;   // of droppedRules: inside an @supports that evaluated false
  std::vector<String> dropped;   // the first few dropped preludes / declaration names
};
// om/sheet_builder.cpp: CSS Syntax §5.3.3 + the at-rule grammars, building rules into `sheet`.
void buildStyleSheet(CSSStyleSheet& sheet, StringView text, bool allowImports, SheetBuildStats* stats = nullptr);
// CSSOM "parse a CSS rule" for insertRule(): one rule in the context of `parent` (null at top level).
RefPtr<CSSRule> parseRuleText(const String& text, CSSStyleSheet* sheet, CSSRule* parent, ExceptionState&);

}  // namespace web::css
