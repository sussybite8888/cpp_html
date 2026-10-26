// CSSStyleSheet (CSSOM §6.1): creation for every origin, rule insertion and
// deletion with their hierarchy checks, constructable sheets (§6.1.2), and
// AdoptedStyleSheets.
#include "css/om/css_style_sheet.h"

#include "base/promise.h"
#include "css/om/media_list.h"
#include "dom/document.h"
#include "dom/node.h"

namespace web::css {

RefPtr<CSSStyleSheet> CSSStyleSheet::createDetached(StringView text, const ParserContext& ctx) {
  RefPtr<CSSStyleSheet> s = adoptRef(new CSSStyleSheet());
  s->mode_ = ctx.mode;
  s->baseURL_ = ctx.baseURL;
  s->media_ = MediaQuerySet::create({});
  buildStyleSheet(*s, text, true);
  return s;
}

RefPtr<CSSStyleSheet> CSSStyleSheet::createInline(dom::Node& owner, StringView text, const ParserContext& ctx) {
  RefPtr<CSSStyleSheet> s = createDetached(text, ctx);
  s->ownerNode_ = &owner;
  return s;
}

RefPtr<CSSStyleSheet> CSSStyleSheet::createLinked(dom::Node& owner, const url::URL& url, StringView text,
                                                  const ParserContext& ctx, bool originClean) {
  ParserContext c = ctx;
  c.baseURL = url;
  RefPtr<CSSStyleSheet> s = createDetached(StringView(), c);
  s->ownerNode_ = &owner;
  s->href_ = url.toString();
  s->originClean_ = originClean;
  buildStyleSheet(*s, text, true);
  return s;
}

RefPtr<CSSStyleSheet> CSSStyleSheet::createConstructed(dom::Document& document, const String& baseURL,
                                                       const String& media, bool disabled) {
  ParserContext ctx;
  ctx.baseURL = document.baseURL();
  if (!baseURL.isNull()) ctx.baseURL = url::URL::parse(baseURL.view(), &document.baseURL());
  RefPtr<CSSStyleSheet> s = createDetached(StringView(), ctx);
  s->constructed_ = true;
  s->constructorDocument_ = &document;
  s->media_ = MediaQuerySet::parse(media.view());
  s->disabled_ = disabled;
  return s;
}

RefPtr<CSSStyleSheet> CSSStyleSheet::createImported(CSSImportRule& owner, const url::URL& url, StringView text,
                                                    bool originClean) {
  ParserContext ctx;
  ctx.baseURL = url;
  if (CSSStyleSheet* parent = owner.parentStyleSheet()) ctx.mode = parent->mode();
  RefPtr<CSSStyleSheet> s = createDetached(StringView(), ctx);
  s->ownerRule_ = &owner;
  s->href_ = url.toString();
  s->originClean_ = originClean;
  buildStyleSheet(*s, text, true);
  return s;
}

CSSStyleSheet::~CSSStyleSheet() {
  resetRules();
  if (ruleList_) ruleList_->detach();
  if (mediaList_) mediaList_->detach();
}

CSSStyleSheet* CSSStyleSheet::parentStyleSheet() const { return ownerRule_ ? ownerRule_->parentStyleSheet() : nullptr; }

const ScriptWrappable* CSSStyleSheet::wrapperOwner() const {
  if (ownerNode_) return ownerNode_;
  return ownerRule_;
}

MediaList* CSSStyleSheet::media() {
  if (!mediaList_)
    mediaList_ = makeRef<MediaList>([this] { return media_; }, [this](RefPtr<const MediaQuerySet> m) { setMediaQueries(std::move(m)); }, this);
  return mediaList_.get();
}

void CSSStyleSheet::setMediaQueries(RefPtr<const MediaQuerySet> m) {
  media_ = std::move(m);
  didMutate();
}

void CSSStyleSheet::setDisabled(bool d) {
  if (d == disabled_) return;
  disabled_ = d;
  didMutate();
}

ParserContext CSSStyleSheet::parserContext() const {
  ParserContext ctx;
  ctx.mode = mode_;
  ctx.baseURL = baseURL_;
  ctx.namespaces = namespaces_.empty() ? nullptr : &namespaces_;
  return ctx;
}

void CSSStyleSheet::didMutate() {
  ++version_;
  if (ownerNode_) ownerNode_->document().setStyleSheetsDirty(true);
  if (constructorDocument_) constructorDocument_->setStyleSheetsDirty(true);
  if (CSSStyleSheet* parent = parentStyleSheet()) parent->didMutate();
}

void CSSStyleSheet::setOwnerNode(dom::Node* n) { ownerNode_ = n; }

CSSRuleList* CSSStyleSheet::cssRules(ExceptionState& es) {
  if (!originClean_) {
    es.throwSecurityError("Cannot access rules of a cross-origin style sheet.");
    return nullptr;
  }
  if (!ruleList_) ruleList_ = makeRef<CSSRuleList>(&rules_, this);
  return ruleList_.get();
}

// CSSOM §6.1 insertRule() -> "insert a CSS rule" (§6.4.3) with the top-level ordering constraints.
unsigned CSSStyleSheet::insertRule(const String& text, unsigned index, ExceptionState& es) {
  if (!originClean_) {
    es.throwSecurityError("Cannot modify a cross-origin style sheet.");
    return 0;
  }
  if (index > rules_.size()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The index is larger than the number of rules.");
    return 0;
  }
  RefPtr<CSSRule> rule = parseRuleText(text, this, nullptr, es);
  if (!rule) return 0;
  using T = CSSRule::Type;
  if (constructed_ && rule->type() == T::Import) {
    es.throwDOMException(DOMExceptionCode::SyntaxError, "Can't insert @import rules into a constructed stylesheet.");
    return 0;
  }
  // Chrome is stricter than the CSSOM text: only @import rules may precede an inserted @import (an @layer
  // statement does not count), though a parsed sheet accepts @import after @layer statements.
  auto isEarly = [](const CSSRule& r) { return r.type() == T::Import || r.type() == T::LayerStatement; };
  bool hierarchyError = false;
  if (rule->type() == T::Import) {
    for (unsigned i = 0; i < index; ++i) hierarchyError |= rules_[i]->type() != T::Import;
  } else if (rule->type() == T::Namespace) {
    for (const RefPtr<CSSRule>& r : rules_)
      if (r->type() != T::Import && r->type() != T::Namespace && r->type() != T::LayerStatement) {
        es.throwDOMException(DOMExceptionCode::InvalidStateError, "@namespace must precede all other rules.");
        return 0;
      }
    for (unsigned i = 0; i < index; ++i) hierarchyError |= rules_[i]->type() != T::Import && !isEarly(*rules_[i]) && rules_[i]->type() != T::Namespace;
  } else {
    for (unsigned i = index; i < rules_.size(); ++i)
      hierarchyError |= rules_[i]->type() == T::Import || rules_[i]->type() == T::Namespace;
  }
  if (hierarchyError) {
    es.throwDOMException(DOMExceptionCode::HierarchyRequestError, "The rule cannot be inserted at this index.");
    return 0;
  }
  rule->setParent(nullptr, this);
  rules_.insert(rules_.begin() + index, std::move(rule));
  didMutate();
  return index;
}

void CSSStyleSheet::deleteRule(unsigned index, ExceptionState& es) {
  if (!originClean_) {
    es.throwSecurityError("Cannot modify a cross-origin style sheet.");
    return;
  }
  if (index >= rules_.size()) {
    es.throwDOMException(DOMExceptionCode::IndexSizeError, "The index is out of range.");
    return;
  }
  if (rules_[index]->type() == CSSRule::Type::Namespace) {
    for (const RefPtr<CSSRule>& r : rules_)
      if (r->type() != CSSRule::Type::Namespace && r->type() != CSSRule::Type::Import) {
        es.throwDOMException(DOMExceptionCode::InvalidStateError, "Cannot delete @namespace while other rules exist.");
        return;
      }
  }
  rules_[index]->setParent(nullptr, nullptr);
  rules_.erase(rules_.begin() + index);
  didMutate();
}

// CSSOM §6.1.2 replace(): wave 0 parses synchronously and settles the promise at once.
RefPtr<Promise> CSSStyleSheet::replace(const String& text) {
  if (!constructed_) {
    RefPtr<Promise> p = Promise::create();
    p->rejectWithDOMException(DOMExceptionCode::NotAllowedError, "Can't call replace on non-constructed CSSStyleSheets.");
    return p;
  }
  parseText(text.view(), false);
  return Promise::resolved(WrappableRef::of(this));
}

void CSSStyleSheet::replaceSync(const String& text, ExceptionState& es) {
  if (!constructed_) {
    es.throwDOMException(DOMExceptionCode::NotAllowedError, "Can't call replaceSync on non-constructed CSSStyleSheets.");
    return;
  }
  parseText(text.view(), false);
}

std::vector<CSSImportRule*> CSSStyleSheet::pendingImports() const {
  std::vector<CSSImportRule*> out;
  for (const RefPtr<CSSRule>& r : rules_)
    if (r->type() == CSSRule::Type::Import && !static_cast<CSSImportRule*>(r.get())->styleSheet())
      out.push_back(static_cast<CSSImportRule*>(r.get()));
  return out;
}

void CSSStyleSheet::resetRules() {
  for (RefPtr<CSSRule>& r : rules_) r->setParent(nullptr, nullptr);
  rules_.clear();
  namespaces_ = NamespaceMap();
}

void CSSStyleSheet::parseText(StringView text, bool allowImports) {
  resetRules();
  buildStyleSheet(*this, text, allowImports);
  didMutate();
}

void CSSStyleSheet::appendParsedRule(RefPtr<CSSRule> rule) {
  rule->setParent(nullptr, this);
  rules_.push_back(std::move(rule));
}

void AdoptedStyleSheets::setSheets(std::vector<RefPtr<CSSStyleSheet>> sheets, dom::Document& scopeDocument,
                                   ExceptionState& es) {
  for (const RefPtr<CSSStyleSheet>& s : sheets) {
    if (!s->isConstructed() || s->constructorDocument() != &scopeDocument) {
      es.throwDOMException(DOMExceptionCode::NotAllowedError,
                           "Sharing constructed stylesheets in multiple documents is not allowed");
      return;
    }
  }
  sheets_ = std::move(sheets);
  ++version_;
  scopeDocument.setStyleSheetsDirty(true);
}

}  // namespace web::css
